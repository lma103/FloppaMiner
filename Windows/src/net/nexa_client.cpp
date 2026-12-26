#include "net/nexa_client.hpp"

#include <limits>
#include <optional>
#include <stdexcept>

#include "crypto/hex.hpp"
#include "net/bounded_json.hpp"
#include "net/nexa_protocol.hpp"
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

NexaStratumClient::~NexaStratumClient() { disconnect(); }

void NexaStratumClient::perform_handshake() {
    {
        std::lock_guard<std::mutex> lock(job_mutex_);
        authorized_ = false;
        extranonce1_.clear();
        nonce_size_ = 16;
        difficulty_ = 1.0;
        has_job_ = false;
    }
    std::vector<nlohmann::json> early;
    const int subscribe_id = next_request_id();
    conn_.send_line(nexa_subscribe_line(subscribe_id, kFloppaUserAgent));
    const nlohmann::json subscribed =
        await_message([subscribe_id](const nlohmann::json& m) { return is_response_to(m, subscribe_id); }, "mining.subscribe", early);
    if (subscribed.contains("error") && !subscribed["error"].is_null())
        throw std::runtime_error("Pool rejected mining.subscribe: " + sanitize_for_console(subscribed["error"].dump().substr(0, 200)));
    NexaSubscription subscription;
    std::string error;
    if (!subscribed.contains("result") || !parse_nexa_subscribe_result(subscribed["result"], subscription, error))
        throw std::runtime_error("mining.subscribe: " + error);

    const int authorize_id = next_request_id();
    conn_.send_line(nexa_authorize_line(authorize_id, login_, password_));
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
        nonce_size_ = subscription.nonce_size;
        authorized_ = true;
    }
    ConsoleOutput::instance().log_line(std::string(kAnsiGreen) + tag() + "authorize accepted for " + mask_for_log(login_) +
                                       ", extranonce1 " + extranonce_hex + ", nonce " + std::to_string(subscription.nonce_size) +
                                       " bytes" + kAnsiReset);
    for (const auto& message : early) handle_message(message);
}

void NexaStratumClient::handle_message(const nlohmann::json& message) {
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
        } else if (name == "mining.set_extranonce") {
            handle_set_extranonce(*params);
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
    const NexaVerdict verdict = classify_nexa_response(message, reason);
    if (verdict == NexaVerdict::Malformed) {
        note_ignored_message(message, reason);
        return;
    }
    record_verdict(id, verdict == NexaVerdict::Accepted, reason);
}

void NexaStratumClient::handle_notify(const nlohmann::json& params) {
    PowJob job;
    std::string error;
    if (!parse_nexa_notify(params, job, error)) {
        ConsoleOutput::instance().log_error(std::string(kAnsiRed) + tag() + "ignoring invalid job: " + error + kAnsiReset);
        return;
    }
    job.source_generation = conn_.connection_generation();
    bool log_new = false;
    {
        std::lock_guard<std::mutex> lock(job_mutex_);
        if (!authorized_) return;
        job.nonce_prefix = extranonce1_;
        job.nonce_size = nonce_size_;
        job.target = nexa_target_for_difficulty(difficulty_);
        log_new = !has_job_ || last_job_.job_id != job.job_id;
        last_job_ = job;
        has_job_ = true;
    }
    if (log_new)
        ConsoleOutput::instance().log_line(tag() + "new job " + sanitize_for_console(job.job_id) +
                                           (job.height ? " height " + std::to_string(job.height) : std::string()));
    publish_job(std::move(job));
}

void NexaStratumClient::handle_set_difficulty(const nlohmann::json& params) {
    double difficulty = 0.0;
    if (!parse_nexa_set_difficulty(params, difficulty)) {
        ConsoleOutput::instance().log_error(std::string(kAnsiRed) + tag() + "ignoring invalid mining.set_difficulty" + kAnsiReset);
        return;
    }
    std::optional<PowJob> republish;
    bool changed = false;
    {
        std::lock_guard<std::mutex> lock(job_mutex_);
        if (!authorized_) return;
        changed = difficulty != difficulty_;
        difficulty_ = difficulty;
        if (changed && has_job_ && last_job_.source_generation == conn_.connection_generation()) {
            last_job_.target = nexa_target_for_difficulty(difficulty);
            republish = last_job_;
        }
    }
    if (changed) ConsoleOutput::instance().log_line(tag() + "share difficulty " + std::to_string(difficulty));
    if (republish) publish_job(std::move(*republish));
}

void NexaStratumClient::handle_set_extranonce(const nlohmann::json& params) {
    NexaSubscription subscription;
    std::string error;
    if (!params.is_array() || params.size() < 2 || !parse_nexa_extranonce(params[0], params[1], subscription, error)) {
        ConsoleOutput::instance().log_error(std::string(kAnsiRed) + tag() + "ignoring invalid mining.set_extranonce" + kAnsiReset);
        return;
    }
    std::lock_guard<std::mutex> lock(job_mutex_);
    if (!authorized_) return;
    extranonce1_ = std::move(subscription.extranonce1);
    nonce_size_ = subscription.nonce_size;
}

std::string NexaStratumClient::submit_line(int request_id, const PowJob& job, uint64_t nonce) {
    return nexa_submit_line(request_id, login_, job, nonce);
}

}
