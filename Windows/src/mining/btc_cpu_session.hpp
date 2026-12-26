#pragma once

#include <atomic>
#include <string>
#include <vector>

#include "mining/cpu_policy.hpp"
#include "net/stratum_client.hpp"

namespace floppa {

enum class BtcCpuAlgorithm { Yespower, YespowerR16, YespowerR8, Yescrypt, YescryptR8, YescryptR16, YescryptR32, YespowerSugar, YespowerUrx, Scrypt, Sha256d, Sha512256d, Power2b, Argon2d500, Argon2d1000, Argon2d4096, Argon2d16000 };

constexpr unsigned kBtcCpuMaxThreads = 256;

const char* btc_cpu_algorithm_name(BtcCpuAlgorithm algorithm);
unsigned btc_cpu_target_bits(BtcCpuAlgorithm algorithm);

struct BtcCpuSessionConfig {
    BtcCpuAlgorithm algorithm = BtcCpuAlgorithm::Yespower;
    std::string label = "cpu";
    std::vector<StratumEndpoint> endpoints;
    std::string login;
    std::string password;
    unsigned threads = 1;
    unsigned min_zero_prefix_bytes = 2;
    bool lower_thread_priority = true;
    CpuAffinity affinity = CpuAffinity::None;
};

bool btc_cpu_self_test(BtcCpuAlgorithm algorithm, std::string& detail);

int run_btc_cpu_pool_session(const BtcCpuSessionConfig& config, const std::atomic<bool>& stop);

struct BtcCpuBenchmarkConfig {
    BtcCpuAlgorithm algorithm = BtcCpuAlgorithm::Yespower;
    unsigned threads = 1;
    int runs = 3;
    int seconds = 5;
    int warmup_seconds = 2;
    CpuAffinity affinity = CpuAffinity::None;
};

int run_btc_cpu_benchmark(const BtcCpuBenchmarkConfig& config, const std::atomic<bool>& stop);

}
