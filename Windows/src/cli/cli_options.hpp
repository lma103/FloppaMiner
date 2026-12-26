#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <vector>
#include "mining/algorithm.hpp"
#include "mining/cpu_policy.hpp"

namespace floppa {

enum class Device { Gpu, Cpu, Both };
enum class Backend { Auto, Cuda, OpenCl };
enum class CpuMode { Auto, Light, Full };

struct PoolEndpoint {
    std::string url;
    std::string host;
    uint16_t port = 0;
    bool use_tls = false;
};

struct CpuSessionOptions {
    Algo algo = Algo::RandomX;
    std::vector<PoolEndpoint> pools;
    std::string wallet;
    std::string password = "x";
};

struct CliOptions {
    Algo algo = Algo::KawPow;
    Backend backend = Backend::Auto;
    CpuMode cpu_mode = CpuMode::Auto;
    std::optional<CpuSessionOptions> cpu_session;
    int cpu_threads = 0;
    int cpu_reserve_threads = 2;
    int cpu_memory_limit_mib = 4096;
    int min_share_zero_bytes = 2;
    int cpu_temp_limit_c = -1;
    CpuAffinity cpu_affinity = CpuAffinity::None;
    CpuTuneMode cpu_tune = CpuTuneMode::Off;
    bool allow_cpu_tune_measurement = true;
    bool parallel_cpu_session = false;
    bool validate_config = false;
    bool list_algorithms = false;
    bool list_devices = false;
    bool benchmark_all = false;
    int benchmark_runs = 3;
    int benchmark_seconds = 5;
    int benchmark_warmup = 2;
    std::vector<PoolEndpoint> pools;
    bool use_tls = false;
    std::string wallet;
    std::string password = "x";
    std::string tls_client_cert;
    std::string tls_client_key;
    Device device = Device::Gpu;
    std::string gpu_devices = "all";
    int intensity = 80;
    bool benchmark_only = false;
    bool errorping = false;
    bool hwinfo = true;
    int temp_limit_edge_c = 85;
    int temp_limit_hotspot_c = 100;
    int temp_limit_mem_c = 105;
    int temp_shutdown_margin_c = 8;
    std::string solo_url;
    bool help = false;
    std::string config_error;
};

struct ParseResult {
    std::optional<CliOptions> options;
    std::string error;
};

ParseResult parse_cli(int argc, char** argv, CliOptions defaults = {});

enum class TlsReach { Usable, SomeNeedTls, AllNeedTls };
TlsReach tls_reach(const std::vector<PoolEndpoint>& pools, bool tls_built);

std::string usage_text();
bool cli_flag_takes_value(const std::string& flag);
CpuMode resolve_cpu_mode(CpuMode requested, Algo algo, int memory_limit_mib);

const char* algo_name(Algo algo);

}
