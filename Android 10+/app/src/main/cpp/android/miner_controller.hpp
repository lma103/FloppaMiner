#pragma once

#include <atomic>
#include <cstdint>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "mining/session_stats.hpp"
#include "net/stratum_endpoint.hpp"

namespace floppa::android {

enum class Algorithm { RandomX, VerusHash, Sha256d };

struct StartRequest {
    Algorithm algorithm = Algorithm::RandomX;
    std::string label;
    std::vector<StratumEndpoint> endpoints;
    std::string login;
    std::string password;
    unsigned threads = 1;
    int dataset = 0;
    uint64_t memory_budget_bytes = 0;
    bool allow_jit = true;
    bool allow_hardware_aes = true;
    bool allow_verus_hardware = true;
    bool allow_sha256_hardware = true;
    bool performance = false;
};

class MinerController {
public:
    static MinerController& instance();

    bool start(const StartRequest& request, std::string& error);
    void stop();
    void set_active_threads(unsigned threads);
    bool running() const { return running_.load(); }
    int exit_code() const { return exit_code_.load(); }
    SessionStats& stats() { return stats_; }

private:
    MinerController() = default;
    ~MinerController();

    std::mutex lifecycle_mutex_;
    std::thread thread_;
    std::atomic<bool> stop_{false};
    std::atomic<bool> running_{false};
    std::atomic<unsigned> active_threads_{1};
    std::atomic<int> exit_code_{0};
    SessionStats stats_;
};

}
