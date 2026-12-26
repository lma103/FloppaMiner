#include "net/cryptonote_client.hpp"

#include <algorithm>
#include <limits>
#include <optional>
#include <stdexcept>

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

int64_t steady_now_ms() {
    return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
}

std::string endpoint_text(const StratumEndpoint& endpoint) {
    return endpoint.host + ":" + std::to_string(endpoint.port) + (endpoint.use_tls ? " (TLS)" : "");
}

}

CryptoNoteClient::CryptoNoteClient(std::string algorithm) : algorithm_(std::move(algorithm)) {}

CryptoNoteClient::~CryptoNoteClient() {
    disconnect();
    secure_wipe(password_);
}

std::string CryptoNoteClient::tag() const { return "[" + algorithm_ + " pool] "; }

int CryptoNoteClient::next_request_id() {
    const uint32_t raw = request_counter_.fetch_add(1, std::memory_order_relaxed);
    return static_cast<int>(raw % static_cast<uint32_t>((std::numeric_limits<int>::max)())) + 1;
}

void CryptoNoteClient::perform_login() {
    std::vector<nlohmann::json> early_jobs;
    const int id = next_request_id();
    conn_.send_line(cryptonote_login_line(id, login_, password_, kFloppaUserAgent, algorithm_));
    last_send_ms_.store(steady_now_ms(), std::memory_order_relaxed);

    const auto deadline = std::chrono::steady_clock::now() + kHandshakeTimeout;
    std::string line;
    while (true) {
        throw_if_cancelled("CryptoNote login");
        if (std::chrono::steady_clock::now() > deadline) throw std::runtime_error("Timed out waiting for the login response");
        bool timed_out = false;
        if (!conn_.recv_line(line, &timed_out)) {
            if (timed_out) continue;
            throw std::runtime_error("Connection closed during login");
        }
        nlohmann::json message;
        try {
            message = parse_network_json(line);
        } catch (const std::exception&) {
            continue;
        }
        if (!message.is_object()) continue;
        const auto method = message.find("method");
        if (method != message.end()) {
            if (method->is_string() && method->get_ref<const std::string&>() == "job" && message.contains("params") &&
                early_jobs.size() < 16)
                early_jobs.push_back(message["params"]);
            continue;
        }
        int response_id = 0;
        if (!message.contains("id") ||
            !json_integer_in_range(message["id"], 1, (std::numeric_limits<int>::max)(), response_id) || response_id != id)
            continue;
        if (message.contains("error") && !message["error"].is_null())
            throw std::runtime_error("Pool rejected login: " + sanitize_for_console(message["error"].dump()));
        const auto result = message.find("result");
        if (result == message.end() || !result->is_object()) throw std::runtime_error("Pool login response has no result object");
        const auto status = result->find("status");
        if (status != result->end() && (!status->is_string() || status->get_ref<const std::string&>() != "OK"))
            throw std::runtime_error("Pool login status is not OK: " + sanitize_for_console(status->dump()));

        std::string rpc_id = "0";
        const auto rid = result->find("id");
        if (rid != result->end() && rid->is_string() && !rid->get_ref<const std::string&>().empty() &&
            rid->get_ref<const std::string&>().size() <= kCryptoNoteMaxRpcIdBytes)
            rpc_id = rid->get<std::string>();
        {
            std::lock_guard<std::mutex> lock(job_mutex_);
            rpc_id_ = rpc_id;
        }
        const auto job = result->find("job");
        for (const auto& early_job : early_jobs) publish_job(early_job);
        if (job != result->end() && job->is_object()) publish_job(*job);
        ConsoleOutput::instance().log_line(std::string(kAnsiGreen) + tag() + "login accepted for " + mask_for_log(login_) + kAnsiReset);
        return;
    }
}

void CryptoNoteClient::connect_and_login(const std::vector<StratumEndpoint>& endpoints, const std::string& login,
                                         const std::string& password) {
    if (endpoints.empty()) throw std::runtime_error("CryptoNote pool: no endpoints given");
    if (reader_thread_.joinable()) throw std::runtime_error("CryptoNote pool: disconnect the active session first");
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
            try {
                perform_login();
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

void CryptoNoteClient::disconnect() {
    running_.store(false, std::memory_order_relaxed);
    logged_in_.store(false, std::memory_order_relaxed);
    conn_.shutdown_socket_for_read();
    if (reader_thread_.joinable()) reader_thread_.join();
}

bool CryptoNoteClient::wait_for_first_job(CryptoNoteJob& out, std::chrono::milliseconds timeout) {
    std::unique_lock<std::mutex> lock(job_mutex_);
    if (!job_cv_.wait_for(lock, timeout, [&] { return current_job_.sequence != 0; })) return false;
    out = current_job_;
    return true;
}

CryptoNoteJob CryptoNoteClient::current_job() {
    std::lock_guard<std::mutex> lock(job_mutex_);
    return current_job_;
}

void CryptoNoteClient::publish_job(const nlohmann::json& params) {
    CryptoNoteJob job;
    std::string error;
    if (!parse_cryptonote_job(params, algorithm_, job, error)) {
        ConsoleOutput::instance().log_error(std::string(kAnsiRed) + tag() + "ignoring invalid job: " + error + kAnsiReset);
        return;
    }
    job.source_generation = conn_.connection_generation();

    const auto now = std::chrono::steady_clock::now();
    const bool seed_changes = has_accepted_seed_ && job.seed_hash != accepted_seed_;
    if (seed_changes && now - last_seed_switch_ < seed_switch_interval_) {
        if (!has_held_job_)
            ConsoleOutput::instance().log_error(
                std::string(kAnsiRed) + tag() +
                "seed changed again within the rebuild interval; holding the new job until it elapses" + kAnsiReset);
        held_job_ = std::move(job);
        has_held_job_ = true;
        return;
    }
    adopt_job(std::move(job));
}

void CryptoNoteClient::adopt_job(CryptoNoteJob job) {
    if (has_accepted_seed_ && job.seed_hash != accepted_seed_) last_seed_switch_ = std::chrono::steady_clock::now();
    accepted_seed_ = job.seed_hash;
    has_accepted_seed_ = true;
    has_held_job_ = false;

    const std::string job_id = job.job_id;
    const bool has_height = job.has_height;
    const uint64_t height = job.height;
    const double difficulty = cryptonote_hashes_per_share(job.target);
    {
        std::lock_guard<std::mutex> lock(job_mutex_);
        if (current_job_.sequence != 0 && current_job_.job_id == job.job_id && current_job_.blob == job.blob &&
            current_job_.target == job.target && current_job_.seed_hash == job.seed_hash &&
            current_job_.source_generation == job.source_generation)
            return;
        job.sequence = current_job_.sequence + 1;
        current_job_ = std::move(job);
        job_sequence_.store(current_job_.sequence, std::memory_order_relaxed);
    }
    last_new_job_ms_.store(steady_now_ms(), std::memory_order_relaxed);
    job_cv_.notify_all();
    ConsoleOutput::instance().log_line(tag() + "new job " + sanitize_for_console(job_id) +
                                       (has_height ? " height " + std::to_string(height) : std::string()) + " diff " +
                                       std::to_string(difficulty));
}

void CryptoNoteClient::promote_held_job() {
    if (has_held_job_ && std::chrono::steady_clock::now() - last_seed_switch_ >= seed_switch_interval_) {
        CryptoNoteJob job = std::move(held_job_);
        has_held_job_ = false;
        if (job.source_generation == conn_.connection_generation()) adopt_job(std::move(job));
    }
}

bool CryptoNoteClient::submit(const CryptoNoteJob& job, uint32_t nonce, const uint8_t hash[32], unsigned agent_index) {
    if (job.sequence == 0 || job.source_generation == 0 || hash == nullptr) return false;
    if (job.nicehash && (nonce & 0xff000000u) != (job.pool_nonce & 0xff000000u)) return false;
    std::string rpc_id;
    {
        std::lock_guard<std::mutex> lock(job_mutex_);
        rpc_id = rpc_id_;
    }
    const int id = next_request_id();
    const std::string line = cryptonote_submit_line(id, rpc_id, job.job_id, nonce, hash);
    const auto now = std::chrono::steady_clock::now();
    {
        std::lock_guard<std::mutex> lock(submit_mutex_);
        if (pending_.size() >= kMaxPendingSubmits) pending_.pop_front();
        pending_.push_back({id, agent_index, now});
    }
    try {
        conn_.send_line(line, job.source_generation);
        last_send_ms_.store(steady_now_ms(), std::memory_order_relaxed);
        return true;
    } catch (const std::exception&) {
        std::lock_guard<std::mutex> lock(submit_mutex_);
        pending_.erase(std::remove_if(pending_.begin(), pending_.end(), [&](const PendingSubmit& p) { return p.id == id; }),
                       pending_.end());
        return false;
    }
}

uint64_t CryptoNoteClient::shares_accepted_for_agent(unsigned agent_index) const {
    std::lock_guard<std::mutex> lock(submit_mutex_);
    const auto it = accepted_by_agent_.find(agent_index);
    return it == accepted_by_agent_.end() ? 0 : it->second;
}

void CryptoNoteClient::record_outcome_locked(bool accepted) {
    recent_outcomes_.push_back(accepted);
    while (recent_outcomes_.size() > kRejectionWindowSize) recent_outcomes_.pop_front();
}

void CryptoNoteClient::maybe_warn_rejection_rate() {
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

void CryptoNoteClient::expire_pending_submits() {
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

void CryptoNoteClient::maybe_send_keepalive() {
    if (!conn_.is_open() || steady_now_ms() - last_send_ms_.load(std::memory_order_relaxed) < keepalive_interval_.count())
        return;
    std::string rpc_id;
    {
        std::lock_guard<std::mutex> lock(job_mutex_);
        rpc_id = rpc_id_;
    }
    try {
        conn_.send_line(cryptonote_keepalive_line(next_request_id(), rpc_id));
    } catch (const std::exception&) {
    }
    last_send_ms_.store(steady_now_ms(), std::memory_order_relaxed);
}

void CryptoNoteClient::handle_message(const std::string& line) {
    nlohmann::json message;
    try {
        message = parse_network_json(line);
    } catch (const std::exception& e) {
        ConsoleOutput::instance().log_error(std::string(kAnsiRed) + tag() + "ignoring malformed message: " +
                                            sanitize_for_console(e.what()) + kAnsiReset);
        return;
    }
    if (!message.is_object()) return;
    const auto method = message.find("method");
    if (method != message.end()) {
        if (method->is_string() && method->get_ref<const std::string&>() == "job" && message.contains("params"))
            publish_job(message["params"]);
        return;
    }

    int id = 0;
    if (!message.contains("id") || !json_integer_in_range(message["id"], 1, (std::numeric_limits<int>::max)(), id)) return;
    std::string reason;
    const CryptoNoteVerdict verdict = classify_cryptonote_response(message, reason);
    if (verdict == CryptoNoteVerdict::Malformed) return;

    std::optional<unsigned> agent;
    {
        std::lock_guard<std::mutex> lock(submit_mutex_);
        const auto it = std::find_if(pending_.begin(), pending_.end(), [&](const PendingSubmit& p) { return p.id == id; });
        if (it == pending_.end()) return;
        agent = it->agent_index;
        pending_.erase(it);
        if (verdict == CryptoNoteVerdict::Accepted) ++accepted_by_agent_[*agent];
        record_outcome_locked(verdict == CryptoNoteVerdict::Accepted);
    }
    if (verdict == CryptoNoteVerdict::Accepted) {
        accepted_.fetch_add(1, std::memory_order_relaxed);
        ConsoleOutput::instance().log_line(std::string(kAnsiGreen) + tag() + "share accepted" + kAnsiReset);
    } else if (is_stale_rejection(reason)) {
        stale_.fetch_add(1, std::memory_order_relaxed);
        ConsoleOutput::instance().log_error(std::string(kAnsiRed) + tag() + "share STALE: " + reason + kAnsiReset);
        maybe_warn_rejection_rate();
    } else {
        rejected_.fetch_add(1, std::memory_order_relaxed);
        ConsoleOutput::instance().log_error(std::string(kAnsiRed) + tag() + "share REJECTED: " + reason + kAnsiReset);
        maybe_warn_rejection_rate();
    }
}

void CryptoNoteClient::reader_loop() {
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
                has_held_job_ = false;
                try {
                    perform_login();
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
        maybe_send_keepalive();
        expire_pending_submits();
        promote_held_job();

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
