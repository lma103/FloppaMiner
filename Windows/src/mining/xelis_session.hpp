#pragma once

#include <atomic>
#include <string>
#include <vector>

#include "mining/cpu_policy.hpp"
#include "net/stratum_client.hpp"

namespace floppa {

constexpr unsigned kXelisMaxThreads = 256;

struct XelisSessionConfig {
    std::string label = "cpu";
    std::vector<StratumEndpoint> endpoints;
    std::string login;
    std::string password;
    unsigned threads = 1;
    bool lower_thread_priority = true;
    CpuAffinity affinity = CpuAffinity::None;
};

bool xelishash_self_test(std::string& detail);

int run_xelis_pool_session(const XelisSessionConfig& config, const std::atomic<bool>& stop);

struct XelisBenchmarkConfig {
    unsigned threads = 1;
    int runs = 3;
    int seconds = 5;
    int warmup_seconds = 2;
    CpuAffinity affinity = CpuAffinity::None;
};

int run_xelis_benchmark(const XelisBenchmarkConfig& config, const std::atomic<bool>& stop);

}
