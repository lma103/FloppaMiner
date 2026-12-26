#include "net/btc_stratum_client.hpp"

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

BtcStratumClient::BtcStratumClient(unsigned diff1_extra_bits, std::string label, unsigned min_zero_prefix_bytes)
    : diff1_extra_bits_(diff1_extra_bits), min_zero_prefix_bytes_(min_zero_prefix_bytes), label_(std::move(label)) {}

BtcStratumClient::~BtcStratumClient() {
    disconnect();
}

void BtcStratumClient::perform_handshake() {
    {
        std::lock_guard<std::mutex> lock(job_mutex_);
        authorized_ = false;
        subscription_ = BtcSubscription{};
        difficulty_ = 0.0;
        has_template_ = false;
    }
    std::vector<nlohmann::json> early;

    const int subscribe_id = next_request_id();
    conn_.send_line(btc_subscribe_line(subscribe_id, kFloppaUserAgent));
    const nlohmann::json subscribed =
        await_message([subscribe_id](const nlohmann::json& m) { return is_response_to(m, subscribe_id); }, "mining.subscribe", early);
    if (subscribed.contains("error") && !subscribed["error"].is_null())
        throw std::runtime_error("Pool rejected mining.subscribe: " + sanitize_for_console(subscribed["error"].dump().substr(0, 200)));
    BtcSubscription subscription;
    std::string error;
    if (!subscribed.contains("result") || !parse_btc_subscribe_result(subscribed["result"], subscription, error))
        throw std::runtime_error("mining.subscribe: " + error);

    const int authorize_id = next_request_id();
    conn_.send_line(btc_authorize_line(authorize_id, login_, password_));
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
        subscription_ = std::move(subscription);
        authorized_ = true;
    }
    ConsoleOutput::instance().log_line(std::string(kAnsiGreen) + tag() + "authorize accepted for " + mask_for_log(login_) +
                                       ", extranonce1 " + (subscription_.extranonce1.empty() ? std::string("none") : to_hex(subscription_.extranonce1.data(), subscription_.extranonce1.size())) +
                                       ", extranonce2 size " + std::to_string(subscription_.extranonce2_size) + kAnsiReset);
    for (const auto& message : early) handle_message(message);
}

bool BtcStratumClient::build_job_locked(PowJob& job) const {
    if (!authorized_ || !has_template_ || difficulty_ <= 0.0) return false;
    std::vector<uint8_t> extranonce2(subscription_.extranonce2_size, 0);
    uint8_t header[kBtcHeaderSize];
    btc_build_header(template_, subscription_, extranonce2, header);
    job = PowJob{};
    job.job_id = template_.job_id;
    job.blob.assign(header, header + kBtcHeaderSize);
    job.time_hex = template_.ntime_text;
    job.extra_hex = to_hex(extranonce2.data(), extranonce2.size());
    job.target = btc_require_zero_prefix(btc_share_target(difficulty_, diff1_extra_bits_), min_zero_prefix_bytes_);
    job.nonce_size = 8;
    if (subscription_.extranonce2_size < 4) job.nonce_prefix.assign(4 - subscription_.extranonce2_size, 0);
    job.header_source = std::make_shared<const BtcHeaderSource>(template_, subscription_);
    job.clean_jobs = template_.clean;
    job.source_generation = conn_.connection_generation();
    return true;
}

void BtcStratumClient::handle_message(const nlohmann::json& message) {
    const auto method = message.find("method");
    if (method != message.end()) {
        if (!method->is_string()) {
            note_ignored_message(message, "method is not a string");
            return;
        }
        const std::string& name = method->get_ref<const std::string&>();
        const auto params = message.find("params");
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
        if (params == message.end()) {
            note_ignored_message(message, "notification without params");
            return;
        }
        if (name == "mining.notify") {
            handle_notify(*params);
        } else if (name == "mining.set_difficulty") {
            double difficulty = 0.0;
            if (!parse_btc_set_difficulty(*params, difficulty)) {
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
            if (changed) {
                ConsoleOutput::instance().log_line(tag() + "share difficulty " + std::to_string(difficulty));
                republish_locked_template();
            }
        } else if (name == "mining.set_extranonce") {
            BtcSubscription updated;
            std::string error;
            if (!parse_btc_set_extranonce(*params, updated, error)) {
                ConsoleOutput::instance().log_error(std::string(kAnsiRed) + tag() + "ignoring invalid extranonce: " + error + kAnsiReset);
                return;
            }
            {
                std::lock_guard<std::mutex> lock(job_mutex_);
                if (!authorized_) return;
                subscription_ = std::move(updated);
            }
            ConsoleOutput::instance().log_line(tag() + "extranonce updated");
            republish_locked_template();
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
    const BtcVerdict verdict = classify_btc_response(message, reason);
    if (verdict == BtcVerdict::Malformed) {
        note_ignored_message(message, reason);
        return;
    }
    record_verdict(id, verdict == BtcVerdict::Accepted, reason);
}

void BtcStratumClient::handle_notify(const nlohmann::json& params) {
    BtcTemplate tpl;
    std::string error;
    if (!parse_btc_notify(params, tpl, error)) {
        ConsoleOutput::instance().log_error(std::string(kAnsiRed) + tag() + "ignoring invalid job: " + error + kAnsiReset);
        return;
    }
    PowJob job;
    bool publish = false;
    std::string new_job_id;
    {
        std::lock_guard<std::mutex> lock(job_mutex_);
        if (!authorized_) return;
        template_ = std::move(tpl);
        has_template_ = true;
        if (template_.job_id != last_logged_job_id_) {
            last_logged_job_id_ = template_.job_id;
            new_job_id = template_.job_id;
        }
        publish = build_job_locked(job);
    }
    if (!new_job_id.empty()) ConsoleOutput::instance().log_line(tag() + "new job " + sanitize_for_console(new_job_id));
    if (publish) publish_job(std::move(job));
}

void BtcStratumClient::republish_locked_template() {
    PowJob job;
    bool publish = false;
    {
        std::lock_guard<std::mutex> lock(job_mutex_);
        publish = build_job_locked(job);
    }
    if (publish) publish_job(std::move(job));
}

std::string BtcStratumClient::submit_line(int request_id, const PowJob& job, uint64_t nonce) {
    return btc_submit_line(request_id, login_, job, nonce);
}

}
