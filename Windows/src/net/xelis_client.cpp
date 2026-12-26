#include "net/xelis_client.hpp"

#include <limits>
#include <stdexcept>

#include "crypto/hex.hpp"
#include "net/bounded_json.hpp"
#include "util/console_color.hpp"
#include "util/console_output.hpp"
#include "util/log_masking.hpp"
#include "util/sanitize.hpp"
#include "version.hpp"

namespace floppa {
namespace {

bool is_response_to(const nlohmann::json& message, int id) {
    if (message.contains("method")) return false;
    int response_id = 0;
    return message.contains("id") &&
           json_integer_in_range(message["id"], 1, (std::numeric_limits<int>::max)(), response_id) && response_id == id;
}

}

XelisStratumClient::~XelisStratumClient() {
    disconnect();
}

void XelisStratumClient::perform_handshake() {
    {
        std::lock_guard<std::mutex> lock(job_mutex_);
        authorized_ = false;
        session_ = XelisSession{};
        difficulty_ = 0;
        has_raw_job_ = false;
    }
    std::vector<nlohmann::json> early;

    const int subscribe_id = next_request_id();
    conn_.send_line(xelis_subscribe_line(subscribe_id, kFloppaUserAgent));
    const nlohmann::json subscribed =
        await_message([subscribe_id](const nlohmann::json& m) { return is_response_to(m, subscribe_id); }, "mining.subscribe", early);
    if (subscribed.contains("error") && !subscribed["error"].is_null())
        throw std::runtime_error("Pool rejected mining.subscribe: " + sanitize_for_console(subscribed["error"].dump().substr(0, 200)));
    XelisSession session;
    std::string error;
    if (!subscribed.contains("result") || !parse_xelis_subscribe_result(subscribed["result"], session, error))
        throw std::runtime_error("mining.subscribe: " + error);

    const int authorize_id = next_request_id();
    conn_.send_line(xelis_authorize_line(authorize_id, login_, password_));
    const nlohmann::json authorized =
        await_message([authorize_id](const nlohmann::json& m) { return is_response_to(m, authorize_id); }, "mining.authorize", early);
    const auto result = authorized.find("result");
    if (result == authorized.end() || !result->is_boolean() || !result->get<bool>()) {
        const std::string detail =
            authorized.contains("error") && !authorized["error"].is_null() ? ": " + authorized["error"].dump().substr(0, 200) : "";
        throw std::runtime_error("Pool did not confirm mining.authorize (expected result: true)" + sanitize_for_console(detail));
    }

    {
        std::lock_guard<std::mutex> lock(job_mutex_);
        session_ = std::move(session);
        authorized_ = true;
    }
    ConsoleOutput::instance().log_line(std::string(kAnsiGreen) + tag() + "authorize accepted for " + mask_for_log(login_) +
                                       kAnsiReset);
    for (const auto& message : early) handle_message(message);
}

void XelisStratumClient::handle_message(const nlohmann::json& message) {
    const auto method = message.find("method");
    if (method != message.end()) {
        if (!method->is_string()) {
            note_ignored_message(message, "method is not a string");
            return;
        }
        const std::string& name = method->get_ref<const std::string&>();
        if (name == "mining.ping") {
            int ping_id = 0;
            if (message.contains("id") &&
                json_integer_in_range(message["id"], 1, (std::numeric_limits<int>::max)(), ping_id)) {
                try {
                    conn_.send_line(nlohmann::json{{"id", ping_id}, {"method", "mining.pong"}, {"params", nlohmann::json::array()}}.dump());
                } catch (const std::exception&) {
                }
            }
            return;
        }
        const auto params = message.find("params");
        if (params == message.end()) {
            note_ignored_message(message, "notification without params");
            return;
        }
        if (name == "mining.notify") {
            handle_notify(*params);
        } else if (name == "mining.set_difficulty") {
            handle_set_difficulty(*params);
        } else if (name == "mining.set_extranonce") {
            handle_set_extranonce(*params);
        } else if (name == "mining.print" && params->is_array() && params->size() >= 2 && (*params)[1].is_string()) {
            ConsoleOutput::instance().log_line(tag() + "pool message: " +
                                               sanitize_for_console((*params)[1].get<std::string>().substr(0, 200)));
        } else {
            note_ignored_message(message, "unhandled method");
        }
        return;
    }
    int id = 0;
    if (!message.contains("id") || !json_integer_in_range(message["id"], 1, (std::numeric_limits<int>::max)(), id)) {
        note_ignored_message(message, "answer without a usable id");
        return;
    }
    std::string reason;
    const XelisVerdict verdict = classify_xelis_response(message, reason);
    if (verdict == XelisVerdict::Malformed) {
        note_ignored_message(message, reason);
        return;
    }
    record_verdict(id, verdict == XelisVerdict::Accepted, reason);
}

void XelisStratumClient::handle_notify(const nlohmann::json& params) {
    PowJob job;
    std::string error;
    if (!parse_xelis_notify(params, job, error)) {
        ConsoleOutput::instance().log_error(std::string(kAnsiRed) + tag() + "ignoring invalid job: " + error + kAnsiReset);
        return;
    }
    job.source_generation = conn_.connection_generation();
    bool log_new = false;
    {
        std::lock_guard<std::mutex> lock(job_mutex_);
        if (!authorized_) return;
        raw_job_ = job;
        has_raw_job_ = true;
        log_new = job.job_id != last_logged_job_id_;
        if (log_new) last_logged_job_id_ = job.job_id;
        if (difficulty_ == 0) return;
        xelis_apply_session(job, session_);
        job.target = xelis_share_target(difficulty_);
    }
    if (log_new) ConsoleOutput::instance().log_line(tag() + "new job " + sanitize_for_console(job.job_id));
    publish_job(std::move(job));
}

void XelisStratumClient::republish_current() {
    PowJob job;
    {
        std::lock_guard<std::mutex> lock(job_mutex_);
        if (!authorized_ || !has_raw_job_ || difficulty_ == 0 || raw_job_.source_generation != conn_.connection_generation())
            return;
        job = raw_job_;
        xelis_apply_session(job, session_);
        job.target = xelis_share_target(difficulty_);
    }
    publish_job(std::move(job));
}

void XelisStratumClient::handle_set_difficulty(const nlohmann::json& params) {
    uint64_t difficulty = 0;
    if (!parse_xelis_set_difficulty(params, difficulty)) {
        ConsoleOutput::instance().log_error(std::string(kAnsiRed) + tag() + "ignoring invalid mining.set_difficulty" + kAnsiReset);
        return;
    }
    bool changed = false;
    {
        std::lock_guard<std::mutex> lock(job_mutex_);
        if (!authorized_) return;
        changed = difficulty != difficulty_;
        difficulty_ = difficulty;
    }
    if (!changed) return;
    ConsoleOutput::instance().log_line(tag() + "share difficulty " + std::to_string(difficulty));
    republish_current();
}

void XelisStratumClient::handle_set_extranonce(const nlohmann::json& params) {
    XelisSession updated;
    {
        std::lock_guard<std::mutex> lock(job_mutex_);
        updated = session_;
    }
    std::string error;
    if (!parse_xelis_extranonce(params, updated, error)) {
        ConsoleOutput::instance().log_error(std::string(kAnsiRed) + tag() + "ignoring invalid extranonce: " + error + kAnsiReset);
        return;
    }
    bool changed = false;
    {
        std::lock_guard<std::mutex> lock(job_mutex_);
        if (!authorized_) return;
        changed = updated.extranonce != session_.extranonce || updated.public_key != session_.public_key;
        session_ = std::move(updated);
    }
    if (!changed) return;
    ConsoleOutput::instance().log_line(tag() + "extranonce updated");
    republish_current();
}

std::string XelisStratumClient::submit_line(int request_id, const PowJob& job, uint64_t nonce) {
    return xelis_submit_line(request_id, login_, job, nonce);
}

}
