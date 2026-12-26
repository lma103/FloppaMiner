#include "net/line_pool_client.hpp"

#include <algorithm>
#include <limits>
#include <stdexcept>

#include "net/bounded_json.hpp"
#include "net/reconnect_backoff.hpp"
#include "util/cancellation.hpp"
#include "util/console_color.hpp"
#include "util/console_output.hpp"
#include "util/interruptible_sleep.hpp"
#include "util/sanitize.hpp"
#include "util/secure_wipe.hpp"

namespace floppa {
namespace {

constexpr auto kHandshakeTimeout = std::chrono::seconds(15);
constexpr auto kStaleConnectionTimeout = std::chrono::seconds(600);
constexpr int kMaxConsecutiveFailuresBeforeFailover = 3;
constexpr size_t kMaxPendingSubmits = 256;
constexpr auto kPendingSubmitTimeout = std::chrono::minutes(5);
constexpr size_t kRejectionWindowSize = 64;
constexpr size_t kMinAnsweredSharesForRejectionAlert = 8;
constexpr double kRejectionRateAlertThreshold = 0.25;
constexpr auto kRejectionAlertInterval = std::chrono::minutes(1);
constexpr size_t kMaxEarlyMessages = 16;
constexpr int kMaxIgnoredMessageLogs = 20;

int64_t steady_now_ms() {
    return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
}

std::string endpoint_text(const StratumEndpoint& endpoint) {
    return endpoint.host + ":" + std::to_string(endpoint.port) + (endpoint.use_tls ? " (TLS)" : "");
}

}

LinePoolClient::~LinePoolClient() {
    disconnect();
    secure_wipe(password_);
}

int LinePoolClient::next_request_id() {
    const uint32_t raw = request_counter_.fetch_add(1, std::memory_order_relaxed);
    return static_cast<int>(raw % static_cast<uint32_t>((std::numeric_limits<int>::max)())) + 1;
}

nlohmann::json LinePoolClient::await_message(const std::function<bool(const nlohmann::json&)>& is_reply, const char* what,
                                             std::vector<nlohmann::json>& early) {
    const auto deadline = std::chrono::steady_clock::now() + kHandshakeTimeout;
    std::string line;
    while (true) {
        throw_if_cancelled("pool handshake");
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
        if (is_reply(message)) return message;
        if (early.size() < kMaxEarlyMessages) early.push_back(std::move(message));
    }
}

bool LinePoolClient::handshake_on_open_connection() {
    ignored_messages_logged_ = 0;
    try {
        perform_handshake();
        return true;
    } catch (const OperationCancelled&) {
        throw;
    } catch (const std::exception&) {
        conn_.invalidate_cached_address();
        throw;
    }
}

void LinePoolClient::connect_and_login(const std::vector<StratumEndpoint>& endpoints, const std::string& login,
                                       const std::string& password) {
    if (endpoints.empty()) throw std::runtime_error(tag() + "no endpoints given");
    if (reader_thread_.joinable()) throw std::runtime_error(tag() + "disconnect the active session first");
    endpoints_ = endpoints;
    current_endpoint_ = 0;
    reconnect_failures_ = 0;
    login_ = login;
    password_ = password;
    conn_.clear_abort();

    std::string last_error;
    for (size_t attempt = 0; attempt < endpoints_.size(); ++attempt) {
        const StratumEndpoint& endpoint = endpoints_[current_endpoint_];
        try {
            conn_.connect(endpoint.host, endpoint.port, endpoint.use_tls);
            handshake_on_open_connection();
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
                                                " failed: " + sanitize_for_console(e.what()) + kAnsiReset);
            current_endpoint_ = (current_endpoint_ + 1) % endpoints_.size();
        }
    }
    throw std::runtime_error("failed to log in to any configured pool (last error: " + sanitize_for_console(last_error) + ")");
}

void LinePoolClient::disconnect() {
    running_.store(false, std::memory_order_relaxed);
    logged_in_.store(false, std::memory_order_relaxed);
    conn_.shutdown_socket_for_read();
    if (reader_thread_.joinable()) reader_thread_.join();
}

bool LinePoolClient::wait_for_first_job(PowJob& out, std::chrono::milliseconds timeout) {
    std::unique_lock<std::mutex> lock(job_mutex_);
    if (!job_cv_.wait_for(lock, timeout, [&] { return current_job_.sequence != 0 && !current_job_.paused; })) return false;
    out = current_job_;
    return true;
}

PowJob LinePoolClient::current_job() {
    std::lock_guard<std::mutex> lock(job_mutex_);
    return current_job_;
}

void LinePoolClient::publish_job(PowJob job) {
    const bool paused = job.paused;
    bool new_work = true;
    {
        std::lock_guard<std::mutex> lock(job_mutex_);
        if (current_job_.sequence != 0 && pow_same_search_space(current_job_, job)) {
            if (current_job_.target == job.target) return;
            new_work = false;
        }
        job.sequence = current_job_.sequence + 1;
        current_job_ = std::move(job);
        job_sequence_.store(current_job_.sequence, std::memory_order_relaxed);
    }
    if (new_work && !paused) last_new_job_ms_.store(steady_now_ms(), std::memory_order_relaxed);
    job_cv_.notify_all();
}

bool LinePoolClient::submit(const PowJob& job, uint64_t nonce, unsigned agent_index) {
    if (job.sequence == 0 || job.source_generation == 0 || job.paused || !pow_nonce_has_prefix(job, nonce)) return false;
    const int id = next_request_id();
    const std::string line = submit_line(id, job, nonce);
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

uint64_t LinePoolClient::shares_accepted_for_agent(unsigned agent_index) const {
    std::lock_guard<std::mutex> lock(submit_mutex_);
    const auto it = accepted_by_agent_.find(agent_index);
    return it == accepted_by_agent_.end() ? 0 : it->second;
}

void LinePoolClient::note_ignored_message(const nlohmann::json& message, const std::string& why) {
    if (ignored_messages_logged_ >= kMaxIgnoredMessageLogs) return;
    ++ignored_messages_logged_;
    const std::string text = message.dump(-1, ' ', false, nlohmann::json::error_handler_t::replace);
    ConsoleOutput::instance().log_line(tag() + "ignored pool message (" + sanitize_for_console(why.substr(0, 80)) + "): " +
                                       sanitize_for_console(text.substr(0, 240)) +
                                       (ignored_messages_logged_ == kMaxIgnoredMessageLogs
                                            ? " [further ignored messages on this connection are not logged]"
                                            : ""));
}

unsigned LinePoolClient::pending_agent(int request_id) const {
    std::lock_guard<std::mutex> lock(submit_mutex_);
    const auto it = std::find_if(pending_.begin(), pending_.end(), [&](const PendingSubmit& p) { return p.id == request_id; });
    return it == pending_.end() ? 0 : it->agent_index;
}

void LinePoolClient::record_verdict(int request_id, bool accepted, const std::string& reason) {
    {
        std::unique_lock<std::mutex> lock(submit_mutex_);
        const auto it =
            std::find_if(pending_.begin(), pending_.end(), [&](const PendingSubmit& p) { return p.id == request_id; });
        if (it == pending_.end()) {
            lock.unlock();
            note_ignored_message(nlohmann::json{{"id", request_id}, {"accepted", accepted}, {"reason", reason.substr(0, 120)}},
                                 "answer matches no pending share");
            return;
        }
        if (accepted) ++accepted_by_agent_[it->agent_index];
        pending_.erase(it);
        recent_outcomes_.push_back(accepted);
        while (recent_outcomes_.size() > kRejectionWindowSize) recent_outcomes_.pop_front();
    }
    if (accepted) {
        accepted_.fetch_add(1, std::memory_order_relaxed);
        ConsoleOutput::instance().log_line(std::string(kAnsiGreen) + tag() + "share accepted" + kAnsiReset);
    } else {
        rejected_.fetch_add(1, std::memory_order_relaxed);
        ConsoleOutput::instance().log_error(std::string(kAnsiRed) + tag() + "share REJECTED: " +
                                            sanitize_for_console(reason.substr(0, 200)) + kAnsiReset);
        maybe_warn_rejection_rate();
    }
}

void LinePoolClient::maybe_warn_rejection_rate() {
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

void LinePoolClient::expire_pending_submits() {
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

void LinePoolClient::reset_pending() {
    std::lock_guard<std::mutex> lock(submit_mutex_);
    pending_.clear();
}

void LinePoolClient::reader_loop() {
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
                reset_pending();
                handshake_on_open_connection();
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
                                                    " failed: " + sanitize_for_console(e.what()) + kAnsiReset);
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
                ConsoleOutput::instance().log_error(std::string(kAnsiRed) + tag() + "no data from pool in " +
                                                    std::to_string(kStaleConnectionTimeout.count()) +
                                                    " s, forcing reconnect" + kAnsiReset);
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
        nlohmann::json message;
        try {
            message = parse_network_json(line);
        } catch (const std::exception& e) {
            ConsoleOutput::instance().log_error(std::string(kAnsiRed) + tag() + "ignoring malformed message: " +
                                                sanitize_for_console(e.what()) + kAnsiReset);
            continue;
        }
        if (!message.is_object()) continue;
        try {
            handle_message(message);
        } catch (const std::exception& e) {
            ConsoleOutput::instance().log_error(std::string(kAnsiRed) + tag() + "ignoring message: " +
                                                sanitize_for_console(e.what()) + kAnsiReset);
        }
    }
    conn_.close();
}

}
