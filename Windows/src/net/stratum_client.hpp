#pragma once

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <map>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <vector>

#include <nlohmann/json.hpp>

#include "crypto/keccak.hpp"
#include "net/failback_policy.hpp"
#include "net/message_rate.hpp"
#include "net/pool_link_gate.hpp"
#include "net/socket.hpp"
#include "net/work_source.hpp"

namespace floppa {

enum class StratumFlavor { KawPow, EthereumFamily };

struct StratumEndpoint {
    std::string host;
    uint16_t port = 0;
    bool use_tls = false;
};

struct StratumJob {
    std::string job_id;
    Hash256 header_hash{};
    int height = -1;
    Hash256 seed_hash{};
    Hash256 boundary{};
    bool clean_jobs = false;
    uint64_t sequence = 0;
    uint64_t source_generation = 0;
};

struct ExtranonceState {
    int bits = 0;
    uint64_t prefix = 0;
};

class StratumClient : public IWorkSource {
public:
    StratumClient();
    ~StratumClient() override;
    StratumClient(const StratumClient&) = delete;
    StratumClient& operator=(const StratumClient&) = delete;

#if defined(FLOPPA_TESTING)
    void disable_message_rate_limit_for_test() { message_rate_limit_enabled_ = false; }
    void set_failback_intervals_for_test(std::chrono::milliseconds initial, std::chrono::milliseconds maximum) {
        failback_.set_intervals(initial, maximum);
    }
    void set_no_new_job_timeout_for_test(std::chrono::milliseconds timeout) { no_new_job_timeout_ = timeout; }
    void set_reconnect_delay_for_test(std::chrono::milliseconds delay) { reconnect_delay_ = delay; }
#endif

    void connect_and_login(const std::vector<StratumEndpoint>& endpoints, const std::string& wallet_worker,
                            const std::string& password, StratumFlavor flavor = StratumFlavor::KawPow);

    void disconnect() override;

    bool wait_for_first_job(StratumJob& out, std::chrono::milliseconds timeout) override;

    StratumJob current_job() override;

    bool submit_share(const StratumJob& job, uint64_t nonce, const Hash256& mix_hash, unsigned agent_index = 0) override;

    uint64_t shares_accepted() const override;
    uint64_t shares_rejected() const override;

    uint64_t shares_accepted_for_agent(unsigned agent_index) const override;

    int extranonce_bits();

    uint64_t extranonce_prefix();

    ExtranonceState extranonce_state() override;

    uint64_t clean_job_signal() const override;

    bool connected() const {
        return running_.load(std::memory_order_relaxed) && logged_in_.load(std::memory_order_relaxed) && conn_.is_open();
    }
    bool pool_link_up() const override { return link_gate_.poll(connected()); }

private:
    void perform_handshake();
    void handshake_or_retire_address();
    void reader_loop();
    void handle_message(const std::string& line);
    void handle_notify_kawpow(const nlohmann::json& msg);
    void handle_notify_ethereum_family(const nlohmann::json& msg);
    void handle_set_difficulty(const nlohmann::json& msg);
    void warn_if_target_implausible(const Hash256& boundary);
    void handle_set_extranonce(const nlohmann::json& msg);
    void handle_set_target(const nlohmann::json& msg);
    void warn_if_no_target_yet();

    bool height_is_plausible_for_session(int height) const;
    void note_accepted_height(int height);
    bool height_passes_or_reanchors(int height);

    void record_submit(int id, const std::string& job_id, unsigned agent_index);
    std::optional<unsigned> take_pending_submit(int id);
    void maybe_warn_rejection_rate();
    void maybe_warn_unanswered_submits();
    void record_outcome_locked(bool accepted);
    void touch_activity();
    int64_t milliseconds_since_activity() const;

    WinsockGuard winsock_;
    TcpConnection conn_;

    std::string host_;
    uint16_t port_ = 0;
    bool tls_ = false;
    std::vector<StratumEndpoint> endpoints_;
    size_t current_endpoint_ = 0;
    int reconnect_failures_ = 0;
    FailbackPolicy failback_;
    bool skip_reconnect_delay_ = false;
    std::chrono::milliseconds no_new_job_timeout_{std::chrono::minutes(30)};
    std::chrono::milliseconds reconnect_delay_;
    std::chrono::steady_clock::time_point connected_at_{};
    std::atomic<int64_t> last_new_job_ms_{0};
    void note_new_job();
    MessageRateLimiter message_rate_;
#if defined(FLOPPA_TESTING)
    bool message_rate_limit_enabled_ = true;
#endif
    Hash256 last_warned_boundary_{};
    std::string wallet_worker_;
    std::string password_;
    StratumFlavor flavor_ = StratumFlavor::KawPow;

    std::atomic<int> next_id_{1};

    std::mutex job_mutex_;
    std::condition_variable job_cv_;
    StratumJob current_job_;
    uint32_t extranonce_value_ = 0;
    int extranonce_bits_ = 0;
    Hash256 current_target_{};

    StratumJob pending_job_;
    bool has_pending_job_ = false;

    std::chrono::steady_clock::time_point session_start_ = std::chrono::steady_clock::now();
    std::chrono::steady_clock::time_point last_no_target_warning_{};

    int session_reference_height_ = -1;
    int distant_height_ = -1;
    int distant_height_streak_ = 0;

    std::atomic<int64_t> last_activity_ms_{0};

    std::atomic<uint64_t> shares_accepted_{0};
    std::atomic<uint64_t> shares_rejected_{0};

    struct PendingSubmit {
        int id = 0;
        unsigned agent_index = 0;
        std::string job_id;
        std::chrono::steady_clock::time_point sent_at;
    };
    mutable std::mutex submit_mutex_;
    std::deque<bool> recent_outcomes_;
    uint64_t unanswered_submits_ = 0;
    std::deque<PendingSubmit> pending_submits_;
    std::map<unsigned, uint64_t> accepted_by_agent_;
    std::string last_reject_reason_;
    std::chrono::steady_clock::time_point last_rejection_warning_{};
    std::chrono::steady_clock::time_point last_unanswered_warning_{};

    std::atomic<uint64_t> clean_job_signal_{0};

    std::thread reader_thread_;
    std::atomic<bool> running_{false};
    std::atomic<bool> logged_in_{false};
    mutable PoolLinkGate link_gate_;
};

}
