#pragma once

#include <atomic>
#include <cstdint>
#include <string>
#include <vector>

#include "gpu/gpu_types.hpp"
#include "net/stratum_client.hpp"

namespace floppa {

enum class PowAlgorithm { Autolykos2, FishHash, NexaPow, KHeavyHash, Alephium, Sha256d };
const char* pow_algorithm_name(PowAlgorithm algorithm);

struct PowSelfCheckProbe {
    uint32_t count;
    uint8_t target_top_byte;
};

constexpr PowSelfCheckProbe pow_self_check_probe(PowAlgorithm algorithm) {
    return algorithm == PowAlgorithm::Autolykos2 ? PowSelfCheckProbe{256, 0x10}
           : algorithm == PowAlgorithm::FishHash ? PowSelfCheckProbe{128, 0x20}
           : algorithm == PowAlgorithm::KHeavyHash ? PowSelfCheckProbe{512, 0x10}
           : algorithm == PowAlgorithm::Alephium ? PowSelfCheckProbe{1024, 0x40}
           : algorithm == PowAlgorithm::Sha256d ? PowSelfCheckProbe{1024, 0x08}
                                                  : PowSelfCheckProbe{64, 0x40};
}

struct PowGpuSessionConfig {
    PowAlgorithm algorithm = PowAlgorithm::Autolykos2;
    std::string label = "gpu";
    std::vector<GpuDeviceInfo> devices;
    std::vector<StratumEndpoint> endpoints;
    std::string login;
    std::string password;
    int intensity = 100;
    bool hwinfo = true;
    int temp_limit_edge_c = 85;
    int temp_limit_hotspot_c = 100;
    int temp_limit_mem_c = 105;
    int temp_shutdown_margin_c = 8;
};

int run_pow_gpu_pool_session(const PowGpuSessionConfig& config, const std::atomic<bool>& stop);

struct PowGpuBenchmarkConfig {
    PowAlgorithm algorithm = PowAlgorithm::Autolykos2;
    std::vector<GpuDeviceInfo> devices;
    int runs = 3;
    int seconds = 5;
    int warmup_seconds = 2;
    int intensity = 100;
    uint32_t height = 0;
    bool hwinfo = true;
    int temp_limit_edge_c = 85;
    int temp_limit_hotspot_c = 100;
    int temp_limit_mem_c = 105;
    int temp_shutdown_margin_c = 8;
};

int run_pow_gpu_benchmark(const PowGpuBenchmarkConfig& config, const std::atomic<bool>& stop);

}
