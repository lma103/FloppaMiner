#pragma once

#include <array>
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

#include "net/cryptonote_protocol.hpp"
#include "net/failback_policy.hpp"
#include "net/message_rate.hpp"
#include "net/pool_link_gate.hpp"
#include "net/socket.hpp"
#include "net/stratum_client.hpp"

namespace floppa {

class CryptoNoteClient {
public:
    explicit CryptoNoteClient(std::string algorithm = "rx/0");
    ~CryptoNoteClient();
    CryptoNoteClient(const CryptoNoteClient&) = delete;
    CryptoNoteClient& operator=(const CryptoNoteClient&) = delete;

    void connect_and_login(const std::vector<StratumEndpoint>& endpoints, const std::string& login,
                           const std::string& password);
    void disconnect();

    bool wait_for_first_job(CryptoNoteJob& out, std::chrono::milliseconds timeout);
    CryptoNoteJob current_job();
    uint64_t job_sequence() const { return job_sequence_.load(std::memory_order_relaxed); }

    bool submit(const CryptoNoteJob& job, uint32_t nonce, const uint8_t hash[32], unsigned agent_index);

    uint64_t shares_accepted() const { return accepted_.load(std::memory_order_relaxed); }
    uint64_t shares_rejected() const { return rejected_.load(std::memory_order_relaxed); }
    uint64_t shares_accepted_for_agent(unsigned agent_index) const;
    bool connected() const {
        return running_.load(std::memory_order_relaxed) && logged_in_.load(std::memory_order_relaxed) && conn_.is_open();
    }
    bool pool_link_up() const { return link_gate_.poll(connected()); }

#if defined(FLOPPA_TESTING)
    void disable_message_rate_limit_for_test() { rate_limit_enabled_ = false; }
    void set_timing_for_test(std::chrono::milliseconds reconnect_delay, std::chrono::milliseconds keepalive_interval,
                             std::chrono::milliseconds seed_switch_interval) {
        reconnect_delay_ = reconnect_delay;
        keepalive_interval_ = keepalive_interval;
        seed_switch_interval_ = seed_switch_interval;
    }
    void set_failback_intervals_for_test(std::chrono::milliseconds initial, std::chrono::milliseconds maximum) {
        failback_.set_intervals(initial, maximum);
    }
    void set_no_new_job_timeout_for_test(std::chrono::milliseconds timeout) { no_new_job_timeout_ = timeout; }
#endif

private:
    void perform_login();
    void reader_loop();
    void handle_message(const std::string& line);
    void publish_job(const nlohmann::json& params);
    void adopt_job(CryptoNoteJob job);
    void promote_held_job();
    void maybe_send_keepalive();
    void expire_pending_submits();
    void record_outcome_locked(bool accepted);
    void maybe_warn_rejection_rate();
    int next_request_id();
    std::string tag() const;

    WinsockGuard winsock_;
    TcpConnection conn_;

    const std::string algorithm_;
    std::vector<StratumEndpoint> endpoints_;
    size_t current_endpoint_ = 0;
    int reconnect_failures_ = 0;
    FailbackPolicy failback_;
    bool skip_reconnect_delay_ = false;
    std::chrono::milliseconds no_new_job_timeout_{std::chrono::minutes(30)};
    std::chrono::steady_clock::time_point connected_at_{};
    std::atomic<int64_t> last_new_job_ms_{0};
    std::string login_;
    std::string password_;
    MessageRateLimiter message_rate_;
    bool rate_limit_enabled_ = true;
    std::chrono::milliseconds reconnect_delay_{5000};
    std::chrono::milliseconds keepalive_interval_{60000};
    std::chrono::milliseconds seed_switch_interval_{30000};

    std::atomic<uint32_t> request_counter_{0};

    std::mutex job_mutex_;
    std::condition_variable job_cv_;
    CryptoNoteJob current_job_;
    std::string rpc_id_ = "0";
    std::atomic<uint64_t> job_sequence_{0};

    bool has_accepted_seed_ = false;
    std::array<uint8_t, 32> accepted_seed_{};
    std::chrono::steady_clock::time_point last_seed_switch_{};
    bool has_held_job_ = false;
    CryptoNoteJob held_job_;

    std::atomic<int64_t> last_activity_ms_{0};
    std::atomic<int64_t> last_send_ms_{0};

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

    std::thread reader_thread_;
    std::atomic<bool> running_{false};
    std::atomic<bool> logged_in_{false};
    mutable PoolLinkGate link_gate_;
};

}
