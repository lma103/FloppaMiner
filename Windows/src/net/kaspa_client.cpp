#include "net/kaspa_client.hpp"

#include <limits>
#include <stdexcept>

#include "crypto/hex.hpp"
#include "net/bounded_json.hpp"
#include "net/kaspa_protocol.hpp"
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

KaspaStratumClient::~KaspaStratumClient() {
    disconnect();
}

void KaspaStratumClient::perform_handshake() {
    {
        std::lock_guard<std::mutex> lock(job_mutex_);
        authorized_ = false;
        extranonce_.clear();
        difficulty_ = 0.0;
        has_raw_job_ = false;
    }
    std::vector<nlohmann::json> early;

    const int subscribe_id = next_request_id();
    conn_.send_line(kaspa_subscribe_line(subscribe_id, kFloppaUserAgent));
    const nlohmann::json subscribed =
        await_message([subscribe_id](const nlohmann::json& m) { return is_response_to(m, subscribe_id); }, "mining.subscribe", early);
    if (subscribed.contains("error") && !subscribed["error"].is_null())
        throw std::runtime_error("Pool rejected mining.subscribe: " + sanitize_for_console(subscribed["error"].dump().substr(0, 200)));
    KaspaSubscription subscription;
    std::string error;
    if (subscribed.contains("result") && !parse_kaspa_subscribe_result(subscribed["result"], subscription, error))
        throw std::runtime_error("mining.subscribe: " + error);

    const int authorize_id = next_request_id();
    conn_.send_line(kaspa_authorize_line(authorize_id, login_, password_));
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
        extranonce_ = std::move(subscription.extranonce);
        authorized_ = true;
    }
    ConsoleOutput::instance().log_line(std::string(kAnsiGreen) + tag() + "authorize accepted for " + mask_for_log(login_) +
                                       kAnsiReset);
    for (const auto& message : early) handle_message(message);
}

void KaspaStratumClient::handle_message(const nlohmann::json& message) {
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
            handle_set_difficulty(*params);
        } else if (name == "mining.set_extranonce" || name == "set_extranonce") {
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
    const KaspaVerdict verdict = classify_kaspa_response(message, reason);
    if (verdict == KaspaVerdict::Malformed) {
        note_ignored_message(message, reason);
        return;
    }
    const bool accepted = verdict == KaspaVerdict::Accepted;
    const unsigned agent = pending_agent(id);
    record_verdict(id, accepted, reason);
    SentShare sent;
    bool known = false;
    {
        std::lock_guard<std::mutex> lock(form_mutex_);
        const auto it = sent_.find(id);
        if (it != sent_.end()) {
            sent = std::move(it->second);
            sent_.erase(it);
            known = true;
        }
    }
    if (!known) return;
    bool retry = false;
    KaspaNonceForm retry_form = sent.form;
    {
        std::lock_guard<std::mutex> lock(form_mutex_);
        if (accepted) {
            if (!form_confirmed_) {
                form_confirmed_ = true;
                nonce_form_ = sent.form;
                ConsoleOutput::instance().log_line(tag() + "the pool accepted the " +
                                                   (sent.form == KaspaNonceForm::Whole ? "whole 16-digit" : "after-extranonce") +
                                                   " nonce form; using it from now on");
            }
        } else if (!form_confirmed_ && !retry_exhausted_ && !sent.retry && retries_used_ < 3 &&
                   (reason.find("nvalid share") != std::string::npos || reason.find("ow diff") != std::string::npos)) {
            ++retries_used_;
            retry = true;
            retry_form = sent.form == KaspaNonceForm::Whole ? KaspaNonceForm::AfterExtranonce : KaspaNonceForm::Whole;
        } else if (!accepted && sent.retry) {
            retry_exhausted_ = true;
        }
    }
    if (!retry) return;
    ConsoleOutput::instance().log_line(tag() + "share rejected before any form was confirmed; resending the same nonce in the " +
                                       (retry_form == KaspaNonceForm::Whole ? "whole 16-digit" : "after-extranonce") + " form");
    retry_with_form(sent.job, sent.nonce, agent, retry_form);
}

void KaspaStratumClient::handle_notify(const nlohmann::json& params) {
    PowJob job;
    std::string error;
    if (!parse_kaspa_notify(params, job, error)) {
        ConsoleOutput::instance().log_error(std::string(kAnsiRed) + tag() + "ignoring invalid job: " + error + kAnsiReset);
        return;
    }
    job.source_generation = conn_.connection_generation();
    bool log_new = false;
    {
        std::lock_guard<std::mutex> lock(job_mutex_);
        if (!authorized_) return;
        job.nonce_prefix = extranonce_;
        job.target = kaspa_share_target(difficulty_);
        raw_job_ = job;
        has_raw_job_ = true;
        log_new = job.job_id != last_logged_job_id_;
        if (log_new) last_logged_job_id_ = job.job_id;
        if (difficulty_ <= 0.0) return;
    }
    if (log_new) ConsoleOutput::instance().log_line(tag() + "new job " + sanitize_for_console(job.job_id));
    publish_job(std::move(job));
}

void KaspaStratumClient::republish_locked_job() {
    PowJob job;
    {
        std::lock_guard<std::mutex> lock(job_mutex_);
        if (!authorized_ || !has_raw_job_ || difficulty_ <= 0.0 ||
            raw_job_.source_generation != conn_.connection_generation())
            return;
        raw_job_.nonce_prefix = extranonce_;
        raw_job_.target = kaspa_share_target(difficulty_);
        job = raw_job_;
    }
    publish_job(std::move(job));
}

void KaspaStratumClient::handle_set_difficulty(const nlohmann::json& params) {
    double difficulty = 0.0;
    if (!parse_kaspa_set_difficulty(params, difficulty)) {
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
    republish_locked_job();
}

void KaspaStratumClient::handle_set_extranonce(const nlohmann::json& params) {
    std::vector<uint8_t> extranonce;
    std::string error;
    if (!parse_kaspa_extranonce(params, extranonce, error)) {
        ConsoleOutput::instance().log_error(std::string(kAnsiRed) + tag() + "ignoring invalid extranonce: " + error + kAnsiReset);
        return;
    }
    bool changed = false;
    {
        std::lock_guard<std::mutex> lock(job_mutex_);
        if (!authorized_) return;
        changed = extranonce != extranonce_;
        extranonce_ = extranonce;
    }
    if (!changed) return;
    ConsoleOutput::instance().log_line(tag() + "extranonce " + (extranonce.empty() ? "none" : to_hex(extranonce.data(), extranonce.size())));
    republish_locked_job();
}

namespace {
thread_local bool g_forced_form_set = false;
thread_local KaspaNonceForm g_forced_form = KaspaNonceForm::Whole;
constexpr size_t kMaxSentShares = 256;
}

std::string KaspaStratumClient::submit_line(int request_id, const PowJob& job, uint64_t nonce) {
    KaspaNonceForm form;
    bool retry = false;
    {
        std::lock_guard<std::mutex> lock(form_mutex_);
        form = g_forced_form_set ? g_forced_form : nonce_form_;
        retry = g_forced_form_set;
        if (sent_.size() >= kMaxSentShares) sent_.erase(sent_.begin());
        sent_[request_id] = SentShare{job, nonce, form, retry};
    }
    return kaspa_submit_line(request_id, login_, job, nonce, form);
}

void KaspaStratumClient::retry_with_form(const PowJob& job, uint64_t nonce, unsigned agent, KaspaNonceForm form) {
    g_forced_form_set = true;
    g_forced_form = form;
    try {
        submit(job, nonce, agent);
    } catch (...) {
    }
    g_forced_form_set = false;
}

}
