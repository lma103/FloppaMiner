#pragma once

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <functional>
#include <map>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include <nlohmann/json.hpp>

#include "net/failback_policy.hpp"
#include "net/message_rate.hpp"
#include "net/pow_job.hpp"
#include "net/pool_link_gate.hpp"
#include "net/socket.hpp"
#include "net/stratum_client.hpp"

namespace floppa {

class LinePoolClient {
public:
    virtual ~LinePoolClient();
    LinePoolClient(const LinePoolClient&) = delete;
    LinePoolClient& operator=(const LinePoolClient&) = delete;

    void connect_and_login(const std::vector<StratumEndpoint>& endpoints, const std::string& login,
                           const std::string& password);
    void disconnect();

    bool wait_for_first_job(PowJob& out, std::chrono::milliseconds timeout);
    PowJob current_job();
    uint64_t job_sequence() const { return job_sequence_.load(std::memory_order_relaxed); }

    bool submit(const PowJob& job, uint64_t nonce, unsigned agent_index);

    uint64_t shares_accepted() const { return accepted_.load(std::memory_order_relaxed); }
    uint64_t shares_rejected() const { return rejected_.load(std::memory_order_relaxed); }
    uint64_t shares_accepted_for_agent(unsigned agent_index) const;

    bool connected() const {
        return running_.load(std::memory_order_relaxed) && logged_in_.load(std::memory_order_relaxed) && conn_.is_open();
    }
    bool pool_link_up() const { return link_gate_.poll(connected()); }

#if defined(FLOPPA_TESTING)
    void disable_message_rate_limit_for_test() { rate_limit_enabled_ = false; }
    void set_reconnect_delay_for_test(std::chrono::milliseconds delay) { reconnect_delay_ = delay; }
    void set_failback_intervals_for_test(std::chrono::milliseconds initial, std::chrono::milliseconds maximum) {
        failback_.set_intervals(initial, maximum);
    }
    void set_no_new_job_timeout_for_test(std::chrono::milliseconds timeout) { no_new_job_timeout_ = timeout; }
#endif

protected:
    LinePoolClient() = default;

    virtual std::string tag() const = 0;
    virtual void perform_handshake() = 0;
    virtual void handle_message(const nlohmann::json& message) = 0;
    virtual std::string submit_line(int request_id, const PowJob& job, uint64_t nonce) = 0;

    int next_request_id();
    nlohmann::json await_message(const std::function<bool(const nlohmann::json&)>& is_reply, const char* what,
                                 std::vector<nlohmann::json>& early);
    void publish_job(PowJob job);
    void record_verdict(int request_id, bool accepted, const std::string& reason);
    unsigned pending_agent(int request_id) const;
    void note_ignored_message(const nlohmann::json& message, const std::string& why);

    WinsockGuard winsock_;
    TcpConnection conn_;
    std::string login_;
    std::string password_;
    std::mutex job_mutex_;

private:
    void reader_loop();
    void expire_pending_submits();
    void maybe_warn_rejection_rate();
    void reset_pending();
    bool handshake_on_open_connection();

    std::vector<StratumEndpoint> endpoints_;
    size_t current_endpoint_ = 0;
    int reconnect_failures_ = 0;
    FailbackPolicy failback_;
    bool skip_reconnect_delay_ = false;
    std::chrono::milliseconds no_new_job_timeout_{std::chrono::minutes(30)};
    std::chrono::steady_clock::time_point connected_at_{};
    std::atomic<int64_t> last_new_job_ms_{0};
    MessageRateLimiter message_rate_;
    bool rate_limit_enabled_ = true;
    std::chrono::milliseconds reconnect_delay_{5000};

    std::atomic<uint32_t> request_counter_{0};
    int ignored_messages_logged_ = 0;

    std::condition_variable job_cv_;
    PowJob current_job_;
    std::atomic<uint64_t> job_sequence_{0};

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

    std::thread reader_thread_;
    std::atomic<bool> running_{false};
    std::atomic<bool> logged_in_{false};
    mutable PoolLinkGate link_gate_;
};

}
