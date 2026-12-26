#pragma once

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <map>
#include <mutex>
#include <string>
#include <thread>

#include "net/node_rpc.hpp"
#include "net/pool_link_gate.hpp"
#include "net/stratum_client.hpp"
#include "net/work_source.hpp"

namespace floppa {

class EthSoloClient : public IWorkSource {
public:
    EthSoloClient() = default;
    ~EthSoloClient() override;
    EthSoloClient(const EthSoloClient&) = delete;
    EthSoloClient& operator=(const EthSoloClient&) = delete;

    void connect(const NodeEndpoint& endpoint);

    bool wait_for_first_job(StratumJob& out, std::chrono::milliseconds timeout) override;
    StratumJob current_job() override;
    bool submit_share(const StratumJob& job, uint64_t nonce, const Hash256& mix_hash,
                       unsigned agent_index) override;
    uint64_t shares_accepted() const override;
    uint64_t shares_rejected() const override;
    uint64_t shares_accepted_for_agent(unsigned agent_index) const override;
    ExtranonceState extranonce_state() override;
    uint64_t clean_job_signal() const override;
    void disconnect() override;

    bool connected() const { return running_.load(std::memory_order_relaxed) && node_ok_.load(std::memory_order_relaxed); }
    bool pool_link_up() const override { return link_gate_.poll(connected()); }

private:
    void poll_loop();
    bool parse_work(const nlohmann::json& result, StratumJob& out) const;

    NodeRpcClient rpc_;
    NodeEndpoint endpoint_;

    mutable std::mutex job_mutex_;
    std::condition_variable job_cv_;
    StratumJob current_job_;

    std::atomic<uint64_t> clean_job_signal_{0};
    std::atomic<uint64_t> accepted_{0};
    std::atomic<uint64_t> rejected_{0};

    mutable std::mutex agent_mutex_;
    std::map<unsigned, uint64_t> accepted_by_agent_;

    std::thread poller_;
    std::atomic<bool> running_{false};
    std::atomic<bool> node_ok_{false};
    mutable PoolLinkGate link_gate_;
};

}
