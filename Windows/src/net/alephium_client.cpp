#include "net/alephium_client.hpp"

#include <limits>
#include <stdexcept>

#include "crypto/hex.hpp"
#include "net/alephium_protocol.hpp"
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

AlephiumStratumClient::~AlephiumStratumClient() {
    disconnect();
}

void AlephiumStratumClient::perform_handshake() {
    {
        std::lock_guard<std::mutex> lock(job_mutex_);
        authorized_ = false;
        extranonce_.clear();
        has_raw_job_ = false;
        difficulty_ = 0.0;
    }
    std::vector<nlohmann::json> early;

    const int subscribe_id = next_request_id();
    conn_.send_line(alephium_subscribe_line(subscribe_id, kFloppaUserAgent));
    const nlohmann::json subscribed =
        await_message([subscribe_id](const nlohmann::json& m) { return is_response_to(m, subscribe_id); }, "mining.subscribe", early);
    if (subscribed.contains("error") && !subscribed["error"].is_null())
        throw std::runtime_error("Pool rejected mining.subscribe: " + sanitize_for_console(subscribed["error"].dump().substr(0, 200)));

    const int authorize_id = next_request_id();
    conn_.send_line(alephium_authorize_line(authorize_id, login_, password_));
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
        authorized_ = true;
    }
    ConsoleOutput::instance().log_line(std::string(kAnsiGreen) + tag() + "authorize accepted for " + mask_for_log(login_) +
                                       kAnsiReset);
    for (const auto& message : early) handle_message(message);
}

void AlephiumStratumClient::handle_message(const nlohmann::json& message) {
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
                    conn_.send_line(nlohmann::json{{"id", ping_id}, {"result", "pong"}, {"error", nullptr}}.dump());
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
            double difficulty = 0.0;
            if (!parse_alephium_set_difficulty(*params, difficulty)) {
                ConsoleOutput::instance().log_error(std::string(kAnsiRed) + tag() + "ignoring invalid mining.set_difficulty" + kAnsiReset);
                return;
            }
            bool changed = false;
            {
                std::lock_guard<std::mutex> lock(job_mutex_);
                changed = difficulty != difficulty_;
                difficulty_ = difficulty;
            }
            if (changed) ConsoleOutput::instance().log_line(tag() + "share difficulty " + std::to_string(difficulty));
        } else if (name == "mining.set_extranonce") {
            handle_set_extranonce(*params);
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
    const AlephiumVerdict verdict = classify_alephium_response(message, reason);
    if (verdict == AlephiumVerdict::Malformed) {
        note_ignored_message(message, reason);
        return;
    }
    record_verdict(id, verdict == AlephiumVerdict::Accepted, reason);
}

void AlephiumStratumClient::handle_notify(const nlohmann::json& params) {
    if (!params.is_array() || params.empty()) {
        ConsoleOutput::instance().log_error(std::string(kAnsiRed) + tag() + "ignoring invalid job: params are not a list of jobs" + kAnsiReset);
        return;
    }
    PowJob job;
    bool parsed = false;
    std::string error;
    for (const auto& entry : params) {
        PowJob candidate;
        if (parse_alephium_job(entry, candidate, error)) {
            job = std::move(candidate);
            parsed = true;
        }
    }
    if (!parsed) {
        ConsoleOutput::instance().log_error(std::string(kAnsiRed) + tag() + "ignoring invalid job: " + error + kAnsiReset);
        return;
    }
    job.source_generation = conn_.connection_generation();
    bool log_new = false;
    {
        std::lock_guard<std::mutex> lock(job_mutex_);
        if (!authorized_) return;
        job.nonce_prefix = extranonce_;
        raw_job_ = job;
        has_raw_job_ = true;
        log_new = job.job_id != last_logged_job_id_;
        if (log_new) last_logged_job_id_ = job.job_id;
    }
    if (log_new)
        ConsoleOutput::instance().log_line(tag() + "new job " + sanitize_for_console(job.job_id) + " chain " +
                                           std::to_string(job.chain_from) + "->" + std::to_string(job.chain_to) + " height " +
                                           std::to_string(job.height));
    publish_job(std::move(job));
}

void AlephiumStratumClient::handle_set_extranonce(const nlohmann::json& params) {
    std::vector<uint8_t> extranonce;
    std::string error;
    if (!parse_alephium_extranonce(params, extranonce, error)) {
        ConsoleOutput::instance().log_error(std::string(kAnsiRed) + tag() + "ignoring invalid extranonce: " + error + kAnsiReset);
        return;
    }
    PowJob job;
    bool republish = false;
    bool changed = false;
    {
        std::lock_guard<std::mutex> lock(job_mutex_);
        if (!authorized_) return;
        changed = extranonce != extranonce_;
        extranonce_ = extranonce;
        if (changed && has_raw_job_ && raw_job_.source_generation == conn_.connection_generation()) {
            raw_job_.nonce_prefix = extranonce_;
            job = raw_job_;
            republish = true;
        }
    }
    if (!changed) return;
    ConsoleOutput::instance().log_line(tag() + "extranonce " + (extranonce.empty() ? "none" : to_hex(extranonce.data(), extranonce.size())));
    if (republish) publish_job(std::move(job));
}

std::string AlephiumStratumClient::submit_line(int request_id, const PowJob& job, uint64_t nonce) {
    return alephium_submit_line(request_id, login_, job, nonce);
}

}
