#include "net/verus_client.hpp"

#include <algorithm>
#include <limits>
#include <optional>
#include <stdexcept>

#include "crypto/hex.hpp"
#include "net/bounded_json.hpp"
#include "net/reconnect_backoff.hpp"
#include "net/stale_reason.hpp"
#include "util/cancellation.hpp"
#include "util/console_color.hpp"
#include "util/console_output.hpp"
#include "util/interruptible_sleep.hpp"
#include "util/log_masking.hpp"
#include "util/sanitize.hpp"
#include "util/secure_wipe.hpp"
#include "version.hpp"

namespace floppa {
namespace {

constexpr auto kHandshakeTimeout = std::chrono::seconds(15);
constexpr auto kStaleConnectionTimeout = std::chrono::seconds(180);
constexpr int kMaxConsecutiveFailuresBeforeFailover = 3;
constexpr size_t kMaxPendingSubmits = 256;
constexpr auto kPendingSubmitTimeout = std::chrono::minutes(5);
constexpr size_t kRejectionWindowSize = 64;
constexpr size_t kMinAnsweredSharesForRejectionAlert = 8;
constexpr double kRejectionRateAlertThreshold = 0.25;
constexpr auto kRejectionAlertInterval = std::chrono::minutes(1);
constexpr size_t kMaxEarlyNotifications = 16;

int64_t steady_now_ms() {
    return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
}

std::string endpoint_text(const StratumEndpoint& endpoint) {
    return endpoint.host + ":" + std::to_string(endpoint.port) + (endpoint.use_tls ? " (TLS)" : "");
}

}

VerusStratumClient::~VerusStratumClient() {
    disconnect();
    secure_wipe(password_);
}

int VerusStratumClient::next_request_id() {
    const uint32_t raw = request_counter_.fetch_add(1, std::memory_order_relaxed);
    return static_cast<int>(raw % static_cast<uint32_t>((std::numeric_limits<int>::max)())) + 1;
}

void VerusStratumClient::perform_handshake() {
    {
        std::lock_guard<std::mutex> lock(job_mutex_);
        authorized_ = false;
        extranonce_.clear();
        has_target_ = false;
        has_parked_job_ = false;
    }
    std::vector<nlohmann::json> early;
    const auto await_response = [&](int id, const char* what) -> nlohmann::json {
        const auto deadline = std::chrono::steady_clock::now() + kHandshakeTimeout;
        std::string line;
        while (true) {
            throw_if_cancelled("Verus Stratum handshake");
            if (std::chrono::steady_clock::now() > deadline)
                throw std::runtime_error(std::string("Timed out waiting for the ") + what + " response");
            bool timed_out = false;
            if (!conn_.recv_line(line, &timed_out)) {
                if (timed_out) continue;
                throw std::runtime_error(std::string("Connection closed during ") + what);
            }
            nlohmann::json message;
            try {
                message = parse_network_json(line);
            } catch (const std::exception&) {
                continue;
            }
            if (!message.is_object()) continue;
            if (message.contains("method")) {
                if (early.size() < kMaxEarlyNotifications) early.push_back(std::move(message));
                continue;
            }
            int response_id = 0;
            if (!message.contains("id") ||
                !json_integer_in_range(message["id"], 1, (std::numeric_limits<int>::max)(), response_id) ||
                response_id != id)
                continue;
            if (message.contains("error") && !message["error"].is_null())
                throw std::runtime_error(std::string("Pool rejected ") + what + ": " + sanitize_for_console(message["error"].dump()));
            const auto result = message.find("result");
            return result == message.end() ? nlohmann::json() : *result;
        }
    };

    const int subscribe_id = next_request_id();
    conn_.send_line(verus_subscribe_line(subscribe_id, kFloppaUserAgent));
    const nlohmann::json subscribed = await_response(subscribe_id, "mining.subscribe");
    std::vector<uint8_t> extranonce;
    if (!parse_verus_extranonce(subscribed, extranonce))
        throw std::runtime_error("mining.subscribe result carries no usable extranonce: " +
                                 sanitize_for_console(subscribed.dump().substr(0, 120)));

    const int authorize_id = next_request_id();
    conn_.send_line(verus_authorize_line(authorize_id, worker_, password_));
    const nlohmann::json authorized = await_response(authorize_id, "mining.authorize");
    if (!authorized.is_boolean() || !authorized.get<bool>())
        throw std::runtime_error("Pool did not confirm mining.authorize (expected result: true)");

    const std::string extranonce_hex = extranonce.empty() ? "none" : to_hex(extranonce.data(), extranonce.size());
    {
        std::lock_guard<std::mutex> lock(job_mutex_);
        extranonce_ = std::move(extranonce);
        authorized_ = true;
    }
    ConsoleOutput::instance().log_line(std::string(kAnsiGreen) + tag() + "authorize accepted for " + mask_for_log(worker_) +
                                       ", extranonce " + extranonce_hex + kAnsiReset);
    for (const auto& message : early) dispatch_notification(message);
}

void VerusStratumClient::connect_and_login(const std::vector<StratumEndpoint>& endpoints, const std::string& worker,
                                           const std::string& password) {
    if (endpoints.empty()) throw std::runtime_error("Verus pool: no endpoints given");
    if (reader_thread_.joinable()) throw std::runtime_error("Verus pool: disconnect the active session first");
    endpoints_ = endpoints;
    current_endpoint_ = 0;
    reconnect_failures_ = 0;
    worker_ = worker;
    password_ = password;
    conn_.clear_abort();

    std::string last_error;
    for (size_t attempt = 0; attempt < endpoints_.size(); ++attempt) {
        const StratumEndpoint& endpoint = endpoints_[current_endpoint_];
        try {
            conn_.connect(endpoint.host, endpoint.port, endpoint.use_tls);
            try {
                perform_handshake();
            } catch (const OperationCancelled&) {
                throw;
            } catch (const std::exception&) {
                conn_.invalidate_cached_address();
                throw;
            }
            last_activity_ms_.store(steady_now_ms(), std::memory_order_relaxed);
            failback_.on_connected(current_endpoint_, std::chrono::steady_clock::now());
            connected_at_ = std::chrono::steady_clock::now();
            last_new_job_ms_.store(steady_now_ms(), std::memory_order_relaxed);
            logged_in_.store(true, std::memory_order_relaxed);
            running_.store(true, std::memory_order_relaxed);
            reader_thread_ = std::thread([this] { reader_loop(); });
            return;
        } catch (const OperationCancelled&) {
            conn_.close();
            throw;
        } catch (const std::exception& e) {
            last_error = e.what();
            conn_.close();
            ConsoleOutput::instance().log_error(std::string(kAnsiRed) + tag() + "connecting to " + endpoint_text(endpoint) +
                                                " failed: " + e.what() + kAnsiReset);
            current_endpoint_ = (current_endpoint_ + 1) % endpoints_.size();
        }
    }
    throw std::runtime_error("failed to log in to any configured pool (last error: " + last_error + ")");
}

void VerusStratumClient::disconnect() {
    running_.store(false, std::memory_order_relaxed);
    logged_in_.store(false, std::memory_order_relaxed);
    conn_.shutdown_socket_for_read();
    if (reader_thread_.joinable()) reader_thread_.join();
}

bool VerusStratumClient::wait_for_first_job(VerusJob& out, std::chrono::milliseconds timeout) {
    std::unique_lock<std::mutex> lock(job_mutex_);
    if (!job_cv_.wait_for(lock, timeout, [&] { return current_job_.sequence != 0; })) return false;
    out = current_job_;
    return true;
}

VerusJob VerusStratumClient::current_job() {
    std::lock_guard<std::mutex> lock(job_mutex_);
    return current_job_;
}

void VerusStratumClient::dispatch_notification(const nlohmann::json& message) {
    const auto method = message.find("method");
    const auto params = message.find("params");
    if (method == message.end() || !method->is_string() || params == message.end()) return;
    const std::string& name = method->get_ref<const std::string&>();
    if (name == "mining.notify")
        handle_notify(*params);
    else if (name == "mining.set_target")
        handle_set_target(*params);
}

void VerusStratumClient::handle_set_target(const nlohmann::json& params) {
    std::array<uint8_t, 32> target{};
    if (!params.is_array() || params.empty() || !params[0].is_string() ||
        !parse_verus_target(params[0].get_ref<const std::string&>(), target)) {
        ConsoleOutput::instance().log_error(std::string(kAnsiRed) + tag() + "ignoring invalid mining.set_target" + kAnsiReset);
        return;
    }
    bool changed = false;
    std::optional<VerusJob> promote;
    std::optional<VerusJob> retarget;
    {
        std::lock_guard<std::mutex> lock(job_mutex_);
        if (!authorized_) return;
        changed = !has_target_ || target_ != target;
        target_ = target;
        has_target_ = true;
        if (has_parked_job_) {
            promote = std::move(parked_job_);
            has_parked_job_ = false;
        } else if (changed && current_job_.sequence != 0 && current_job_.source_generation == conn_.connection_generation()) {
            retarget = current_job_;
        }
    }
    if (changed)
        ConsoleOutput::instance().log_line(tag() + "share target diff " +
                                           std::to_string(verus_hashes_per_share(target)));
    if (promote) {
        promote->target = target;
        adopt_job(std::move(*promote));
    } else if (retarget) {
        retarget->target = target;
        adopt_job(std::move(*retarget));
    }
}

void VerusStratumClient::handle_notify(const nlohmann::json& params) {
    VerusJob job;
    std::string error;
    if (!parse_verus_notify(params, job, error)) {
        ConsoleOutput::instance().log_error(std::string(kAnsiRed) + tag() + "ignoring invalid job: " + error + kAnsiReset);
        return;
    }
    job.source_generation = conn_.connection_generation();
    bool parked = false;
    {
        std::lock_guard<std::mutex> lock(job_mutex_);
        if (!authorized_) return;
        job.extranonce = extranonce_;
        if (!has_target_) {
            parked_job_ = std::move(job);
            has_parked_job_ = true;
            parked = true;
        } else {
            job.target = target_;
        }
    }
    if (parked) {
        ConsoleOutput::instance().log_line(tag() + "job received before any share target; waiting for mining.set_target");
        return;
    }
    adopt_job(std::move(job));
}

void VerusStratumClient::adopt_job(VerusJob job) {
    const std::string job_id = job.job_id;
    const bool clean = job.clean_jobs;
    const uint32_t version = verus_solution_version(job);
    bool new_work = true;
    {
        std::lock_guard<std::mutex> lock(job_mutex_);
        if (current_job_.sequence != 0 && verus_same_search_space(current_job_, job)) {
            if (current_job_.target == job.target) return;
            new_work = false;
        }
        job.sequence = current_job_.sequence + 1;
        current_job_ = std::move(job);
        job_sequence_.store(current_job_.sequence, std::memory_order_relaxed);
    }
    if (new_work) last_new_job_ms_.store(steady_now_ms(), std::memory_order_relaxed);
    job_cv_.notify_all();
    if (new_work)
        ConsoleOutput::instance().log_line(tag() + "new job " + sanitize_for_console(job_id) + " solution v" +
                                           std::to_string(version) + (clean ? " (clean)" : ""));
}

bool VerusStratumClient::submit(const VerusJob& job, const uint8_t nonce_space[kVerusNonceSpaceSize], unsigned agent_index) {
    if (job.sequence == 0 || job.source_generation == 0 || nonce_space == nullptr) return false;
    const int id = next_request_id();
    const std::string line = verus_submit_line(id, worker_, job, nonce_space);
    const auto now = std::chrono::steady_clock::now();
    {
        std::lock_guard<std::mutex> lock(submit_mutex_);
        if (pending_.size() >= kMaxPendingSubmits) pending_.pop_front();
        pending_.push_back({id, agent_index, now});
    }
    try {
        conn_.send_line(line, job.source_generation);
        return true;
    } catch (const std::exception&) {
        std::lock_guard<std::mutex> lock(submit_mutex_);
        pending_.erase(std::remove_if(pending_.begin(), pending_.end(), [&](const PendingSubmit& p) { return p.id == id; }),
                       pending_.end());
        return false;
    }
}

uint64_t VerusStratumClient::shares_accepted_for_agent(unsigned agent_index) const {
    std::lock_guard<std::mutex> lock(submit_mutex_);
    const auto it = accepted_by_agent_.find(agent_index);
    return it == accepted_by_agent_.end() ? 0 : it->second;
}

void VerusStratumClient::record_outcome_locked(bool accepted) {
    recent_outcomes_.push_back(accepted);
    while (recent_outcomes_.size() > kRejectionWindowSize) recent_outcomes_.pop_front();
}

void VerusStratumClient::maybe_warn_rejection_rate() {
    size_t answered = 0, rejected = 0;
    {
        std::lock_guard<std::mutex> lock(submit_mutex_);
        answered = recent_outcomes_.size();
        rejected = static_cast<size_t>(std::count(recent_outcomes_.begin(), recent_outcomes_.end(), false));
    }
    const auto now = std::chrono::steady_clock::now();
    if (answered < kMinAnsweredSharesForRejectionAlert ||
        static_cast<double>(rejected) / static_cast<double>(answered) <= kRejectionRateAlertThreshold ||
        now - last_rejection_warning_ < kRejectionAlertInterval)
        return;
    last_rejection_warning_ = now;
    ConsoleOutput::instance().log_error(std::string(kAnsiRed) + tag() + std::to_string(rejected) + " of the last " +
                                        std::to_string(answered) +
                                        " answered shares were rejected -- check the wallet, pool and algorithm" + kAnsiReset);
}

void VerusStratumClient::expire_pending_submits() {
    size_t expired = 0;
    {
        std::lock_guard<std::mutex> lock(submit_mutex_);
        const auto now = std::chrono::steady_clock::now();
        while (!pending_.empty() && now - pending_.front().sent_at > kPendingSubmitTimeout) {
            pending_.pop_front();
            ++expired;
        }
    }
    if (expired)
        ConsoleOutput::instance().log_error(std::string(kAnsiRed) + tag() + std::to_string(expired) +
                                            " share(s) were never answered by the pool" + kAnsiReset);
}

void VerusStratumClient::handle_message(const std::string& line) {
    nlohmann::json message;
    try {
        message = parse_network_json(line);
    } catch (const std::exception& e) {
        ConsoleOutput::instance().log_error(std::string(kAnsiRed) + tag() + "ignoring malformed message: " +
                                            sanitize_for_console(e.what()) + kAnsiReset);
        return;
    }
    if (!message.is_object()) return;
    if (message.contains("method")) {
        dispatch_notification(message);
        return;
    }

    int id = 0;
    if (!message.contains("id") || !json_integer_in_range(message["id"], 1, (std::numeric_limits<int>::max)(), id)) return;
    std::string reason;
    const VerusVerdict verdict = classify_verus_response(message, reason);
    if (verdict == VerusVerdict::Malformed) return;

    {
        std::lock_guard<std::mutex> lock(submit_mutex_);
        const auto it = std::find_if(pending_.begin(), pending_.end(), [&](const PendingSubmit& p) { return p.id == id; });
        if (it == pending_.end()) return;
        if (verdict == VerusVerdict::Accepted) ++accepted_by_agent_[it->agent_index];
        pending_.erase(it);
        record_outcome_locked(verdict == VerusVerdict::Accepted);
    }
    if (verdict == VerusVerdict::Accepted) {
        accepted_.fetch_add(1, std::memory_order_relaxed);
        ConsoleOutput::instance().log_line(std::string(kAnsiGreen) + tag() + "share accepted" + kAnsiReset);
    } else if (is_stale_rejection(reason)) {
        stale_.fetch_add(1, std::memory_order_relaxed);
        ConsoleOutput::instance().log_error(std::string(kAnsiRed) + tag() + "share STALE: " + sanitize_for_console(reason) +
                                            kAnsiReset);
        maybe_warn_rejection_rate();
    } else {
        rejected_.fetch_add(1, std::memory_order_relaxed);
        ConsoleOutput::instance().log_error(std::string(kAnsiRed) + tag() + "share REJECTED: " + sanitize_for_console(reason) +
                                            kAnsiReset);
        maybe_warn_rejection_rate();
    }
}

void VerusStratumClient::reader_loop() {
    std::string line;
    while (running_.load(std::memory_order_relaxed)) {
        if (!conn_.is_open()) {
            logged_in_.store(false, std::memory_order_relaxed);
            const bool immediate = skip_reconnect_delay_;
            skip_reconnect_delay_ = false;
            if (!immediate) {
                ConsoleOutput::instance().log_line(std::string(kAnsiRed) + tag() + "disconnected, reconnecting..." + kAnsiReset);
                interruptible_sleep(reconnect_backoff(reconnect_delay_, reconnect_failures_), [this] { return !running_.load(std::memory_order_relaxed); });
            }
            if (!running_.load(std::memory_order_relaxed)) break;
            const StratumEndpoint& endpoint = endpoints_[current_endpoint_];
            try {
                conn_.connect(endpoint.host, endpoint.port, endpoint.use_tls);
                {
                    std::lock_guard<std::mutex> lock(submit_mutex_);
                    pending_.clear();
                }
                try {
                    perform_handshake();
                } catch (const OperationCancelled&) {
                    throw;
                } catch (const std::exception&) {
                    conn_.invalidate_cached_address();
                    throw;
                }
                last_activity_ms_.store(steady_now_ms(), std::memory_order_relaxed);
                logged_in_.store(true, std::memory_order_relaxed);
                reconnect_failures_ = 0;
                const bool failed_back = failback_.probing();
                failback_.on_connected(current_endpoint_, std::chrono::steady_clock::now());
                connected_at_ = std::chrono::steady_clock::now();
                last_new_job_ms_.store(steady_now_ms(), std::memory_order_relaxed);
                ConsoleOutput::instance().log_line(std::string(kAnsiGreen) + tag() +
                                                   (failed_back ? "back on the preferred pool " : "reconnected to ") +
                                                   endpoint_text(endpoint) + kAnsiReset);
            } catch (const OperationCancelled&) {
                conn_.close();
                continue;
            } catch (const std::exception& e) {
                ConsoleOutput::instance().log_error(std::string(kAnsiRed) + tag() + "reconnect to " + endpoint_text(endpoint) +
                                                    " failed: " + e.what() + kAnsiReset);
                conn_.close();
                if (failback_.probing()) {
                    current_endpoint_ = failback_.probe_failed(std::chrono::steady_clock::now());
                    reconnect_failures_ = 0;
                    skip_reconnect_delay_ = true;
                    ConsoleOutput::instance().log_line(
                        std::string(kAnsiRed) + tag() + "preferred pool still unavailable; back to " +
                        endpoint_text(endpoints_[current_endpoint_]) + ", next try in " +
                        std::to_string(std::chrono::duration_cast<std::chrono::minutes>(failback_.interval()).count()) +
                        " min" + kAnsiReset);
                    continue;
                }
                if (++reconnect_failures_ >= kMaxConsecutiveFailuresBeforeFailover && endpoints_.size() > 1) {
                    current_endpoint_ = (current_endpoint_ + 1) % endpoints_.size();
                    reconnect_failures_ = 0;
                    ConsoleOutput::instance().log_line(std::string(kAnsiRed) + tag() + "switching to backup pool " +
                                                       endpoint_text(endpoints_[current_endpoint_]) + kAnsiReset);
                }
            }
            continue;
        }

        {
            const auto now = std::chrono::steady_clock::now();
            if (failback_.should_probe(current_endpoint_, endpoints_.size(), now)) {
                ConsoleOutput::instance().log_line(tag() + "trying the preferred pool " + endpoint_text(endpoints_[0]) + " again");
                current_endpoint_ = failback_.begin_probe(current_endpoint_);
                reconnect_failures_ = 0;
                skip_reconnect_delay_ = true;
                conn_.close();
                continue;
            }
            if (now - connected_at_ > no_new_job_timeout_ &&
                steady_now_ms() - last_new_job_ms_.load(std::memory_order_relaxed) > no_new_job_timeout_.count()) {
                ConsoleOutput::instance().log_error(
                    std::string(kAnsiRed) + tag() + "no new job from " + endpoint_text(endpoints_[current_endpoint_]) + " in " +
                    std::to_string(std::chrono::duration_cast<std::chrono::seconds>(no_new_job_timeout_).count()) +
                    " s although the connection is alive -- reconnecting" + kAnsiReset);
                if (endpoints_.size() > 1) current_endpoint_ = (current_endpoint_ + 1) % endpoints_.size();
                reconnect_failures_ = 0;
                conn_.close();
                continue;
            }
        }
        expire_pending_submits();

        bool timed_out = false;
        if (!conn_.recv_line(line, &timed_out)) {
            if (timed_out && steady_now_ms() - last_activity_ms_.load(std::memory_order_relaxed) >
                                 std::chrono::duration_cast<std::chrono::milliseconds>(kStaleConnectionTimeout).count()) {
                ConsoleOutput::instance().log_error(std::string(kAnsiRed) + tag() +
                                                    "no data from pool in 180 s, forcing reconnect" + kAnsiReset);
                conn_.abort_transport();
                conn_.close();
            }
            continue;
        }
        last_activity_ms_.store(steady_now_ms(), std::memory_order_relaxed);
        if (rate_limit_enabled_) {
            switch (message_rate_.note_message(std::chrono::steady_clock::now())) {
                case MessageRateLimiter::Verdict::Warn:
                    ConsoleOutput::instance().log_error(std::string(kAnsiRed) + tag() +
                                                        "pool is sending messages far faster than mining traffic warrants" +
                                                        kAnsiReset);
                    break;
                case MessageRateLimiter::Verdict::Excessive:
                    ConsoleOutput::instance().log_error(std::string(kAnsiRed) + tag() + "message flood from pool -- disconnecting" +
                                                        kAnsiReset);
                    conn_.close();
                    ++reconnect_failures_;
                    continue;
                case MessageRateLimiter::Verdict::Ok:
                    break;
            }
        }
        handle_message(line);
    }
    conn_.close();
}

}
