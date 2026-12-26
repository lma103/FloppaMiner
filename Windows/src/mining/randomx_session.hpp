#pragma once

#include <atomic>
#include <cstdint>
#include <string>
#include <vector>

#include "mining/cpu_policy.hpp"
#include "mining/cpu_tuning.hpp"
#include "net/stratum_client.hpp"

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

struct RandomxSessionConfig {
    std::string label = "cpu";
    std::vector<StratumEndpoint> endpoints;
    std::string login;
    std::string password;
    bool full_dataset = true;
    unsigned threads = 1;
    uint64_t memory_budget_bytes = 0;
    bool lower_thread_priority = true;
    CpuAffinity affinity = CpuAffinity::None;
};

int run_randomx_pool_session(const RandomxSessionConfig& config, const std::atomic<bool>& stop);

struct RandomxBenchmarkConfig {
    bool full_dataset = true;
    unsigned threads = 1;
    uint64_t memory_budget_bytes = 0;
    int runs = 3;
    int seconds = 5;
    int warmup_seconds = 2;
    CpuAffinity affinity = CpuAffinity::None;
};

int run_randomx_benchmark(const RandomxBenchmarkConfig& config, const std::atomic<bool>& stop);

struct RandomxTuneResult {
    std::vector<CpuTuneMeasurement> measurements;
    size_t best = 0;
    bool completed = false;
};

RandomxTuneResult tune_randomx_cpu(const RandomxBenchmarkConfig& config, CpuTuneMode mode, unsigned reserve,
                                   unsigned default_threads, const std::atomic<bool>& stop);

}
