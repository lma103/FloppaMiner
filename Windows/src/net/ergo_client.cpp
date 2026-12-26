#include "net/ergo_client.hpp"

#include <limits>
#include <stdexcept>

#include "crypto/hex.hpp"
#include "net/bounded_json.hpp"
#include "net/ergo_protocol.hpp"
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

ErgoStratumClient::~ErgoStratumClient() {
    disconnect();
}

void ErgoStratumClient::perform_handshake() {
    {
        std::lock_guard<std::mutex> lock(job_mutex_);
        authorized_ = false;
        extranonce1_.clear();
        difficulty_ = 1.0;
        has_raw_job_ = false;
    }
    std::vector<nlohmann::json> early;

    const int subscribe_id = next_request_id();
    conn_.send_line(ergo_subscribe_line(subscribe_id, kFloppaUserAgent));
    const nlohmann::json subscribed =
        await_message([subscribe_id](const nlohmann::json& m) { return is_response_to(m, subscribe_id); }, "mining.subscribe", early);
    if (subscribed.contains("error") && !subscribed["error"].is_null())
        throw std::runtime_error("Pool rejected mining.subscribe: " + sanitize_for_console(subscribed["error"].dump().substr(0, 200)));
    ErgoSubscription subscription;
    std::string error;
    if (!subscribed.contains("result") || !parse_ergo_subscribe_result(subscribed["result"], subscription, error))
        throw std::runtime_error("mining.subscribe: " + error);

    const int authorize_id = next_request_id();
    conn_.send_line(ergo_authorize_line(authorize_id, login_, password_));
    const nlohmann::json authorized =
        await_message([authorize_id](const nlohmann::json& m) { return is_response_to(m, authorize_id); }, "mining.authorize", early);
    const auto result = authorized.find("result");
    if (result == authorized.end() || !result->is_boolean() || !result->get<bool>()) {
        const std::string detail =
            authorized.contains("error") && !authorized["error"].is_null() ? ": " + authorized["error"].dump().substr(0, 200) : "";
        throw std::runtime_error("Pool did not confirm mining.authorize (expected result: true)" + sanitize_for_console(detail));
    }

    const std::string extranonce_hex =
        subscription.extranonce1.empty() ? "none" : to_hex(subscription.extranonce1.data(), subscription.extranonce1.size());
    {
        std::lock_guard<std::mutex> lock(job_mutex_);
        extranonce1_ = std::move(subscription.extranonce1);
        authorized_ = true;
    }
    ConsoleOutput::instance().log_line(std::string(kAnsiGreen) + tag() + "authorize accepted for " + mask_for_log(login_) +
                                       ", extraNonce1 " + extranonce_hex + kAnsiReset);
    for (const auto& message : early) handle_message(message);
}

void ErgoStratumClient::handle_message(const nlohmann::json& message) {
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
                    conn_.send_line(
                        nlohmann::json{{"id", ping_id}, {"result", "pong"}, {"error", nullptr}}.dump());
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
        } else if (name == "client.show_message" && params->is_array() && !params->empty() && (*params)[0].is_string()) {
            ConsoleOutput::instance().log_line(tag() + "pool message: " +
                                               sanitize_for_console((*params)[0].get<std::string>().substr(0, 200)));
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
    const ErgoVerdict verdict = classify_ergo_response(message, reason);
    if (verdict == ErgoVerdict::Malformed) {
        note_ignored_message(message, reason);
        return;
    }
    record_verdict(id, verdict == ErgoVerdict::Accepted, reason);
}

void ErgoStratumClient::publish_scaled(PowJob job, double difficulty) {
    if (difficulty != 1.0) job.target = u256_be_scale(job.target, difficulty);
    publish_job(std::move(job));
}

void ErgoStratumClient::handle_notify(const nlohmann::json& params) {
    PowJob job;
    std::string error;
    if (!parse_ergo_notify(params, job, error)) {
        ConsoleOutput::instance().log_error(std::string(kAnsiRed) + tag() + "ignoring invalid job: " + error + kAnsiReset);
        return;
    }
    job.source_generation = conn_.connection_generation();
    double difficulty = 1.0;
    bool log_new = false;
    {
        std::lock_guard<std::mutex> lock(job_mutex_);
        if (!authorized_) return;
        job.nonce_prefix = extranonce1_;
        raw_job_ = job;
        has_raw_job_ = true;
        difficulty = difficulty_;
        log_new = job.job_id != last_logged_job_id_;
        if (log_new) last_logged_job_id_ = job.job_id;
    }
    if (log_new)
        ConsoleOutput::instance().log_line(tag() + "new job " + sanitize_for_console(job.job_id) + " height " +
                                           std::to_string(job.height) + (job.clean_jobs ? " (clean)" : ""));
    publish_scaled(std::move(job), difficulty);
}

void ErgoStratumClient::handle_set_difficulty(const nlohmann::json& params) {
    double difficulty = 0.0;
    if (!parse_ergo_set_difficulty(params, difficulty)) {
        ConsoleOutput::instance().log_error(std::string(kAnsiRed) + tag() + "ignoring invalid mining.set_difficulty" + kAnsiReset);
        return;
    }
    PowJob job;
    bool republish = false;
    bool changed = false;
    {
        std::lock_guard<std::mutex> lock(job_mutex_);
        if (!authorized_) return;
        changed = difficulty != difficulty_;
        difficulty_ = difficulty;
        if (changed && has_raw_job_ && raw_job_.source_generation == conn_.connection_generation()) {
            job = raw_job_;
            republish = true;
        }
    }
    if (changed) ConsoleOutput::instance().log_line(tag() + "share difficulty factor " + std::to_string(difficulty));
    if (republish) publish_scaled(std::move(job), difficulty);
}

std::string ErgoStratumClient::submit_line(int request_id, const PowJob& job, uint64_t nonce) {
    return ergo_submit_line(request_id, login_, job, nonce);
}

}
