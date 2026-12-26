#pragma once

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <map>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include <nlohmann/json.hpp>

#include "net/btc_stratum_protocol.hpp"
#include "net/failback_policy.hpp"
#include "net/message_rate.hpp"
#include "net/pow_job.hpp"
#include "net/socket.hpp"
#include "net/stratum_endpoint.hpp"

namespace floppa {

class BtcStratumClient {
public:
    explicit BtcStratumClient(unsigned min_zero_prefix_bytes = 2);
    ~BtcStratumClient();
    BtcStratumClient(const BtcStratumClient&) = delete;
    BtcStratumClient& operator=(const BtcStratumClient&) = delete;

    void connect_and_login(const std::vector<StratumEndpoint>& endpoints, const std::string& worker,
                           const std::string& password);
    void disconnect();

    bool wait_for_first_job(PowJob& out, std::chrono::milliseconds timeout);
    PowJob current_job();
    uint64_t job_sequence() const { return job_sequence_.load(std::memory_order_relaxed); }

    bool submit(const PowJob& job, uint64_t nonce, unsigned agent_index);

    uint64_t shares_accepted() const { return accepted_.load(std::memory_order_relaxed); }
    uint64_t shares_rejected() const { return rejected_.load(std::memory_order_relaxed); }
    uint64_t shares_stale() const { return stale_.load(std::memory_order_relaxed); }
    bool connected() const {
        return running_.load(std::memory_order_relaxed) && logged_in_.load(std::memory_order_relaxed) && conn_.is_open();
    }
    uint64_t shares_accepted_for_agent(unsigned agent_index) const;

#if defined(FLOPPA_TESTING)
    void disable_message_rate_limit_for_test() { rate_limit_enabled_ = false; }
    void set_reconnect_delay_for_test(std::chrono::milliseconds delay) { reconnect_delay_ = delay; }
    void set_failback_intervals_for_test(std::chrono::milliseconds initial, std::chrono::milliseconds maximum) {
        failback_.set_intervals(initial, maximum);
    }
    void set_no_new_job_timeout_for_test(std::chrono::milliseconds timeout) { no_new_job_timeout_ = timeout; }
#endif

private:
    void perform_handshake();
    void reader_loop();
    void handle_message(const std::string& line);
    void dispatch_notification(const nlohmann::json& message);
    void handle_notify(const nlohmann::json& params);
    void handle_set_difficulty(const nlohmann::json& params);
    void handle_set_extranonce(const nlohmann::json& params);
    bool build_job_locked(PowJob& job) const;
    void republish_template();
    void adopt_job(PowJob job);
    void expire_pending_submits();
    void record_outcome_locked(bool accepted);
    void maybe_warn_rejection_rate();
    int next_request_id();
    std::string tag() const { return "[sha256 pool] "; }

    WinsockGuard winsock_;
    TcpConnection conn_;

    unsigned min_zero_prefix_bytes_;
    std::vector<StratumEndpoint> endpoints_;
    size_t current_endpoint_ = 0;
    int reconnect_failures_ = 0;
    FailbackPolicy failback_;
    bool skip_reconnect_delay_ = false;
    std::chrono::milliseconds no_new_job_timeout_{std::chrono::minutes(30)};
    std::chrono::steady_clock::time_point connected_at_{};
    std::atomic<int64_t> last_new_job_ms_{0};
    std::string worker_;
    std::string password_;
    MessageRateLimiter message_rate_;
    bool rate_limit_enabled_ = true;
    std::chrono::milliseconds reconnect_delay_{5000};

    std::atomic<uint32_t> request_counter_{0};

    std::mutex job_mutex_;
    std::condition_variable job_cv_;
    PowJob current_job_;
    std::atomic<uint64_t> job_sequence_{0};
    bool authorized_ = false;
    BtcSubscription subscription_;
    double difficulty_ = 0.0;
    bool has_template_ = false;
    BtcTemplate template_;
    std::string last_logged_job_id_;

    std::atomic<int64_t> last_activity_ms_{0};

    struct PendingSubmit {
        int id = 0;
        unsigned agent_index = 0;
        std::chrono::steady_clock::time_point sent_at;
    };
    mutable std::mutex submit_mutex_;
    std::deque<PendingSubmit> pending_;
    std::map<unsigned, uint64_t> accepted_by_agent_;
    std::deque<bool> recent_outcomes_;
    std::chrono::steady_clock::time_point last_rejection_warning_{};
    std::atomic<uint64_t> accepted_{0};
    std::atomic<uint64_t> rejected_{0};
    std::atomic<uint64_t> stale_{0};

    std::thread reader_thread_;
    std::atomic<bool> running_{false};
    std::atomic<bool> logged_in_{false};
};

}
