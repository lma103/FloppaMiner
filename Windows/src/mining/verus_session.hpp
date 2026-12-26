#pragma once

#include <atomic>
#include <string>
#include <vector>

#include "mining/cpu_policy.hpp"
#include "net/stratum_client.hpp"

namespace floppa {

struct VerusSessionConfig {
    std::string label = "cpu";
    std::vector<StratumEndpoint> endpoints;
    std::string login;
    std::string password;
    unsigned threads = 1;
    bool lower_thread_priority = true;
    CpuAffinity affinity = CpuAffinity::None;
};

int run_verus_pool_session(const VerusSessionConfig& config, const std::atomic<bool>& stop);

struct VerusBenchmarkConfig {
    unsigned threads = 1;
    int runs = 3;
    int seconds = 5;
    int warmup_seconds = 2;
    CpuAffinity affinity = CpuAffinity::None;
};

int run_verus_benchmark(const VerusBenchmarkConfig& config, const std::atomic<bool>& stop);

}
