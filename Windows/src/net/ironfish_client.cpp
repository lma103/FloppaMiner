#include "net/ironfish_client.hpp"

#include <limits>
#include <optional>
#include <stdexcept>

#include "crypto/hex.hpp"
#include "net/bounded_json.hpp"
#include "net/ironfish_protocol.hpp"
#include "util/console_color.hpp"
#include "util/console_output.hpp"
#include "util/log_masking.hpp"
#include "util/sanitize.hpp"
#include "version.hpp"

namespace floppa {

IronFishStratumClient::~IronFishStratumClient() { disconnect(); }

void IronFishStratumClient::perform_handshake() {
    {
        std::lock_guard<std::mutex> lock(job_mutex_);
        subscribed_ = false;
        xn_.clear();
        has_target_ = false;
        has_parked_job_ = false;
        has_last_job_ = false;
    }
    std::string address;
    std::string name;
    split_ironfish_login(login_, address, name);
    std::vector<nlohmann::json> early;
    const int subscribe_id = next_request_id();
    conn_.send_line(ironfish_subscribe_line(subscribe_id, address, name, kFloppaUserAgent));
    const nlohmann::json reply = await_message(
        [](const nlohmann::json& m) {
            if (m.contains("error") && m["error"].is_object()) return true;
            const auto method = m.find("method");
            return method != m.end() && method->is_string() &&
                   (method->get_ref<const std::string&>() == "mining.subscribed" ||
                    method->get_ref<const std::string&>() == "mining.disconnect");
        },
        "mining.subscribe", early);
    if (reply.contains("error") && reply["error"].is_object()) {
        const auto& error = reply["error"];
        const std::string message =
            error.contains("message") && error["message"].is_string() ? error["message"].get<std::string>() : error.dump();
        throw std::runtime_error("Pool rejected mining.subscribe: " + sanitize_for_console(message.substr(0, 200)));
    }
    const nlohmann::json body = reply.contains("body") ? reply["body"] : nlohmann::json();
    if (reply["method"].get<std::string>() == "mining.disconnect")
        throw std::runtime_error("Pool disconnected during mining.subscribe: " + sanitize_for_console(describe_ironfish_disconnect(body)));
    IronFishSubscription subscription;
    std::string error;
    if (!parse_ironfish_subscribed(body, subscription, error)) throw std::runtime_error("mining.subscribed: " + error);

    const std::string xn_hex = subscription.xn.empty() ? "none" : to_hex(subscription.xn.data(), subscription.xn.size());
    {
        std::lock_guard<std::mutex> lock(job_mutex_);
        xn_ = std::move(subscription.xn);
        subscribed_ = true;
    }
    ConsoleOutput::instance().log_line(std::string(kAnsiGreen) + tag() + "subscribed as " + mask_for_log(address) +
                                       ", client id " + std::to_string(subscription.client_id) + ", xn " + xn_hex + kAnsiReset);
    for (const auto& message : early) handle_message(message);
}

void IronFishStratumClient::handle_message(const nlohmann::json& message) {
    const auto method = message.find("method");
    if (method == message.end()) {
        if (message.contains("error") && message["error"].is_object()) {
            int id = 0;
            const auto& error = message["error"];
            const std::string reason =
                error.contains("message") && error["message"].is_string() ? error["message"].get<std::string>() : error.dump();
            if (message.contains("id") && json_integer_in_range(message["id"], 0, (std::numeric_limits<int>::max)(), id))
                record_verdict(id, false, reason);
            else
                note_ignored_message(message, "error answer without a usable id");
        } else {
            note_ignored_message(message, "neither a method nor an error answer");
        }
        return;
    }
    if (!method->is_string()) {
        note_ignored_message(message, "method is not a string");
        return;
    }
    const std::string& name = method->get_ref<const std::string&>();
    const nlohmann::json body = message.contains("body") ? message["body"] : nlohmann::json();
    if (name == "mining.notify") {
        handle_notify(body);
    } else if (name == "mining.set_target") {
        handle_set_target(body);
    } else if (name == "mining.wait_for_work") {
        handle_wait_for_work();
    } else if (name == "mining.submitted") {
        int id = 0;
        std::string reason;
        const IronFishVerdict verdict = classify_ironfish_submitted(body, id, reason);
        if (verdict != IronFishVerdict::Malformed) record_verdict(id, verdict == IronFishVerdict::Accepted, reason);
        else note_ignored_message(message, reason);
    } else if (name == "mining.disconnect") {
        ConsoleOutput::instance().log_error(std::string(kAnsiRed) + tag() + "pool asked to disconnect: " +
                                            sanitize_for_console(describe_ironfish_disconnect(body)) + kAnsiReset);
        conn_.close();
    } else {
        note_ignored_message(message, "unhandled method");
    }
}

void IronFishStratumClient::handle_set_target(const nlohmann::json& body) {
    U256Be target{};
    std::string error;
    if (!parse_ironfish_set_target(body, target, error)) {
        ConsoleOutput::instance().log_error(std::string(kAnsiRed) + tag() + "ignoring invalid mining.set_target: " + error + kAnsiReset);
        return;
    }
    std::optional<PowJob> publish;
    bool changed = false;
    {
        std::lock_guard<std::mutex> lock(job_mutex_);
        if (!subscribed_) return;
        changed = !has_target_ || target_ != target;
        target_ = target;
        has_target_ = true;
        if (has_parked_job_) {
            parked_job_.target = target;
            publish = parked_job_;
            last_job_ = parked_job_;
            has_last_job_ = true;
            has_parked_job_ = false;
        } else if (changed && has_last_job_ && last_job_.source_generation == conn_.connection_generation()) {
            last_job_.target = target;
            publish = last_job_;
        }
    }
    if (changed) {
        const double expected = 1.157920892373162e77 / (u256_be_to_double(target) + 1.0);
        ConsoleOutput::instance().log_line(tag() + "share target: about " + std::to_string(expected) +
                                           " hashes per share");
    }
    if (publish) publish_job(std::move(*publish));
}

void IronFishStratumClient::handle_notify(const nlohmann::json& body) {
    PowJob job;
    std::string error;
    if (!parse_ironfish_notify(body, job, error)) {
        ConsoleOutput::instance().log_error(std::string(kAnsiRed) + tag() + "ignoring invalid job: " + error + kAnsiReset);
        return;
    }
    job.source_generation = conn_.connection_generation();
    bool parked = false;
    {
        std::lock_guard<std::mutex> lock(job_mutex_);
        if (!subscribed_) return;
        job.nonce_prefix = xn_;
        if (!has_target_) {
            parked_job_ = job;
            has_parked_job_ = true;
            parked = true;
        } else {
            job.target = target_;
            last_job_ = job;
            has_last_job_ = true;
        }
    }
    if (parked) {
        ConsoleOutput::instance().log_line(tag() + "job received before any share target; waiting for mining.set_target");
        return;
    }
    ConsoleOutput::instance().log_line(tag() + "new job " + sanitize_for_console(job.job_id));
    publish_job(std::move(job));
}

void IronFishStratumClient::handle_wait_for_work() {
    PowJob paused;
    {
        std::lock_guard<std::mutex> lock(job_mutex_);
        if (!subscribed_) return;
        has_parked_job_ = false;
        if (!has_last_job_) return;
        last_job_.paused = true;
        paused = last_job_;
    }
    ConsoleOutput::instance().log_line(tag() + "pool has no work for now (mining.wait_for_work); pausing");
    publish_job(std::move(paused));
}

std::string IronFishStratumClient::submit_line(int request_id, const PowJob& job, uint64_t nonce) {
    return ironfish_submit_line(request_id, job, nonce);
}

}
