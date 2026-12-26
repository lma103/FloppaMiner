#pragma once

#include <atomic>
#include <cstdint>
#include <string>
#include <vector>

#include "mining/session_stats.hpp"
#include "net/stratum_endpoint.hpp"

namespace floppa {

class RandomxNonceCursor {
public:
    bool next(uint32_t first, uint64_t count, uint32_t& nonce) {
        if (position_ >= count) return false;
        nonce = first + static_cast<uint32_t>(position_++);
        return true;
    }
    uint64_t position() const { return position_; }
    void reset() { position_ = 0; }
private:
    uint64_t position_ = 0;
};

enum class DatasetPolicy {
    Auto,
    Full,
    Light,
};

struct RandomxSessionConfig {
    std::string label = "cpu";
    std::vector<StratumEndpoint> endpoints;
    std::string login;
    std::string password;
    DatasetPolicy dataset = DatasetPolicy::Auto;
    unsigned threads = 1;
    const std::atomic<unsigned>* active_threads = nullptr;
    uint64_t memory_budget_bytes = 0;
    bool allow_jit = true;
    bool allow_hardware_aes = true;
    bool background_priority = true;
    SessionStats* stats = nullptr;
};

int run_randomx_pool_session(const RandomxSessionConfig& config, const std::atomic<bool>& stop);

void lower_current_thread_priority();

}
