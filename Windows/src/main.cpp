#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <deque>
#include <fstream>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#if defined(_WIN32)
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#else
#include <csignal>
#include <unistd.h>
#endif

#include "cli/cli_options.hpp"
#include "cli/config_file.hpp"
#include "cpu/cpu_info.hpp"
#include "cpu/cpu_thermal.hpp"
#include "cpu/cpu_miner.hpp"
#include "mining/benchmark.hpp"
#include "mining/duty_cycle.hpp"
#include "mining/share_target.hpp"
#include "mining/worker_group.hpp"
#if defined(FLOPPA_HAVE_RANDOMX)
#include "mining/randomx_session.hpp"
#endif
#include "mining/verus_session.hpp"
#include "mining/btc_cpu_session.hpp"
#include "mining/xelis_session.hpp"
#if defined(FLOPPA_HAVE_POW_GPU)
#include "mining/pow_session.hpp"
#endif
#include "crypto/verushash.hpp"
#include "crypto/ethash_cache.hpp"
#include "crypto/etchash.hpp"
#include "crypto/hex.hpp"
#include "crypto/keccak.hpp"
#include "crypto/progpow.hpp"
#include "crypto/sha256d_scan.hpp"
#include "gpu/cuda/cuda_dag.hpp"
#include "gpu/gpu_batch_policy.hpp"
#include "gpu/gpu_device_selection.hpp"
#include "gpu/gpu_errors.hpp"
#include "gpu/gpu_fleet_state.hpp"
#include "gpu/gpu_miner_interface.hpp"
#include "gpu/gpu_recovery.hpp"
#include "gpu/gpu_stall_watchdog.hpp"
#include "gpu/gpu_types.hpp"
#ifdef FLOPPA_HAVE_OPENCL
#include "gpu/opencl/gpu_miner.hpp"
#include "gpu/opencl/opencl_backend.hpp"
#endif
#include "hw/amd_adl.hpp"
#include "hw/thermal_policy.hpp"
#include "net/job_epoch_resolution.hpp"
#include "net/nonce_partition.hpp"
#include "net/socket.hpp"
#include "net/eth_solo_client.hpp"
#include "net/stratum_client.hpp"
#include "net/work_source.hpp"
#include "util/cancellation.hpp"
#include "util/console_color.hpp"
#include "util/secure_wipe.hpp"
#include "util/console_output.hpp"
#include "util/interruptible_sleep.hpp"
#include "util/sanitize.hpp"

using namespace floppa;

namespace {

std::atomic<bool> g_stop_requested{false};

int64_t steady_now_ms() {
    return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch())
        .count();
}

constexpr auto kThermalPollInterval = std::chrono::seconds(3);

#if defined(_WIN32)
constexpr DWORD kConsoleCloseGraceMs = 4500;
HANDLE g_shutdown_done = nullptr;

BOOL WINAPI console_ctrl_handler(DWORD ctrl_type) {
    if (ctrl_type == CTRL_C_EVENT || ctrl_type == CTRL_BREAK_EVENT) {
        g_stop_requested.store(true, std::memory_order_relaxed);
        return TRUE;
    }
    if (ctrl_type == CTRL_CLOSE_EVENT || ctrl_type == CTRL_LOGOFF_EVENT || ctrl_type == CTRL_SHUTDOWN_EVENT) {
        g_stop_requested.store(true, std::memory_order_relaxed);
        if (g_shutdown_done) WaitForSingleObject(g_shutdown_done, kConsoleCloseGraceMs);
        return TRUE;
    }
    return FALSE;
}
#else
void posix_signal_handler(int) { g_stop_requested.store(true, std::memory_order_relaxed); }
#endif

void install_stop_handler() {
#if defined(_WIN32)
    SetConsoleCtrlHandler(nullptr, FALSE);
    SetConsoleCtrlHandler(console_ctrl_handler, TRUE);
#else
    std::signal(SIGINT, posix_signal_handler);
    std::signal(SIGTERM, posix_signal_handler);
    struct sigaction hangup_action{};
    if (sigaction(SIGHUP, nullptr, &hangup_action) == 0 && hangup_action.sa_handler != SIG_IGN)
        std::signal(SIGHUP, posix_signal_handler);
#endif
}

void error_ping(const CliOptions& opts) {
#if defined(_WIN32)
    if (opts.errorping) MessageBeep(MB_ICONHAND);
#else
    (void)opts;
#endif
}

const char* device_name(Device d) {
    switch (d) {
        case Device::Gpu: return "gpu";
        case Device::Cpu: return "cpu";
        case Device::Both: return "both";
    }
    return "?";
}

bool running_elevated() {
#if defined(_WIN32)
    HANDLE token = nullptr;
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token)) return false;
    TOKEN_ELEVATION elevation{};
    DWORD size = 0;
    const bool ok = GetTokenInformation(token, TokenElevation, &elevation, sizeof(elevation), &size) != 0;
    CloseHandle(token);
    return ok && elevation.TokenIsElevated != 0;
#else
    return geteuid() == 0;
#endif
}

void print_config(const CliOptions& opts) {
    std::printf("Algorithm  : %s\n", algo_name(opts.algo));
    if (!opts.solo_url.empty()) {
        std::printf("Mode       : SOLO (your own node, no pool)\n");
        std::printf("Node       : %s\n", redact_node_url(opts.solo_url).c_str());
        std::printf("Payout     : whichever address your node is configured to mine to\n");
        {
            NodeEndpoint endpoint;
            std::string parse_error;
            if (parse_node_url(opts.solo_url, endpoint, parse_error) &&
                node_credentials_travel_in_clear(endpoint)) {
                std::printf("%sWarning: %s is plain http:// and carries credentials -- the node's RPC "
                            "user/password\n"
                            "travel in clear text to %s (HTTP Basic is base64, not encryption). That "
                            "credential\n"
                            "authorizes the node's mining and wallet RPCs. Use https://, or reach the node over "
                            "an\nSSH tunnel / loopback.%s\n",
                            kAnsiRed, redact_node_url(opts.solo_url).c_str(), endpoint.host.c_str(), kAnsiReset);
            }
        }
        std::printf("Device     : %s\n", device_name(opts.device));
        std::printf("GPU devices: %s\n", opts.gpu_devices.c_str());
        std::printf("Intensity  : %d%%\n", opts.intensity);
        std::printf("\n");
        return;
    }

    if (opts.pools.empty()) {
        std::printf("Pool       : (none -- benchmark-only)\n");
    } else {
        std::printf("Pool       : %s\n", opts.pools[0].url.c_str());
        for (size_t i = 1; i < opts.pools.size(); ++i)
            std::printf("Backup #%zu  : %s\n", i, opts.pools[i].url.c_str());
    }
    std::printf("Wallet     : %s\n", opts.wallet.c_str());
    std::printf("Password   : %s\n", opts.password.empty() ? "" : "********");
    if (!opts.tls_client_cert.empty())
        std::printf("TLS client : cert=%s key=%s\n", opts.tls_client_cert.c_str(), opts.tls_client_key.c_str());
    std::printf("Device     : %s\n", device_name(opts.device));
    std::printf("GPU devices: %s\n", opts.gpu_devices.c_str());
    std::printf("Intensity  : %d%%\n", opts.intensity);
    const char* tls_state = "n/a";
    if (!opts.pools.empty()) {
        size_t encrypted = 0;
        for (const auto& pool : opts.pools)
            if (pool.use_tls) ++encrypted;
        tls_state = encrypted == 0 ? "no" : encrypted == opts.pools.size() ? "yes" : "mixed";
    }
    std::printf("TLS        : %s\n", tls_state);
    for (const auto& pool : opts.pools) {
        if (!pool.use_tls) {
            std::printf("%sWarning: %s is unencrypted (stratum+tcp://) -- wallet and job data travel in clear "
                        "text on this connection.%s\n",
                        kAnsiRed, pool.url.c_str(), kAnsiReset);
        }
    }
    if (opts.cpu_session) {
        const CpuSessionOptions& cpu = *opts.cpu_session;
        std::printf("CPU session: %s, with its own pools, wallet and statistics, in parallel with the GPU session\n",
                    algo_name(cpu.algo));
        std::printf("CPU pool   : %s\n", cpu.pools[0].url.c_str());
        for (size_t i = 1; i < cpu.pools.size(); ++i) std::printf("CPU backup #%zu: %s\n", i, cpu.pools[i].url.c_str());
        std::printf("CPU wallet : %s\n", cpu.wallet.c_str());
        for (const auto& pool : cpu.pools) {
            if (!pool.use_tls) {
                std::printf("%sWarning: %s is unencrypted (stratum+tcp://) -- wallet and job data travel in clear "
                            "text on this connection.%s\n",
                            kAnsiRed, pool.url.c_str(), kAnsiReset);
            }
        }
    }
    std::printf("\n");
}

unsigned cpu_threads_for_options(const CliOptions& opts) {
    static const CpuInfo cpu = detect_cpu();
    return choose_cpu_threads(cpu.logical_cores, static_cast<unsigned>(opts.cpu_threads),
                              static_cast<unsigned>(opts.cpu_reserve_threads), opts.intensity);
}

int effective_cpu_temp_limit(const CliOptions& opts) {
    if (opts.cpu_temp_limit_c >= 0) return opts.cpu_temp_limit_c;
    static const CpuInfo cpu = detect_cpu();
    return default_cpu_temp_limit_c(cpu);
}

void print_cpu_thermal_status(const CliOptions& opts) {
    const int limit = effective_cpu_temp_limit(opts);
    const CpuTemperature now = read_cpu_temperature();
    if (limit > 0 && now.available && opts.benchmark_only) {
        std::printf("CPU temperature: %s reads %d C; --cpu-temp-limit %d C is not enforced while benchmarking.\n", now.sensor.c_str(),
                    now.celsius, limit);
    } else if (limit > 0 && now.available) {
        std::printf("CPU thermal protection: %s reads %d C; mining stops at %d C (--cpu-temp-limit).\n", now.sensor.c_str(),
                    now.celsius, limit);
    } else if (limit > 0) {
        std::printf("%sWarning: --cpu-temp-limit %d C is active but no CPU temperature sensor is readable on this system, so "
                    "it cannot be enforced.%s\n",
                    kAnsiRed, limit, kAnsiReset);
    } else if (now.available) {
        std::printf("CPU temperature: %s reads %d C; automatic CPU thermal protection is off (--cpu-temp-limit).\n",
                    now.sensor.c_str(), now.celsius);
    } else {
        std::printf("CPU temperature/power telemetry unavailable; no automatic CPU thermal protection.\n");
    }
}

bool run_uses_cpu(const CliOptions& opts) {
    const AlgoFamily family = algorithm_for(opts.algo).metadata.family;
    if (family == AlgoFamily::Verus || family == AlgoFamily::Xelis || family == AlgoFamily::BtcCpu ||
        family == AlgoFamily::RandomX)
        return true;
    return opts.device != Device::Gpu || opts.cpu_session.has_value();
}

int cpu_memory_limit_for_auto_mode(int limit_mib) {
    const uint64_t ceiling = auto_memory_ceiling_mib(detect_system_memory());
    if (ceiling == 0 || ceiling >= static_cast<uint64_t>(limit_mib)) return limit_mib;
    return static_cast<int>((std::max<uint64_t>)(ceiling, 1));
}

GpuBackendPreference backend_preference(const CliOptions& opts) {
    if (opts.backend == Backend::Cuda) return GpuBackendPreference::Cuda;
    if (opts.backend == Backend::OpenCl) return GpuBackendPreference::OpenCl;
    return GpuBackendPreference::Auto;
}

void print_gpu_runtime_notes(const CliOptions& opts) {
    for (const auto& note : gpu_runtime_notes(backend_preference(opts))) std::printf("Note: %s\n", note.c_str());
}

std::optional<AmdGpuTelemetry> query_gpu_telemetry(IGpuMiner& miner) {
#ifdef FLOPPA_HAVE_OPENCL
    if (auto* opencl = dynamic_cast<GpuMiner*>(&miner)) return query_amd_gpu_telemetry(opencl->device_handle());
#else
    (void)miner;
#endif
    return std::nullopt;
}

EthashCpuMiner make_cpu_miner(const CliOptions& opts, const EpochContext& context) {
    EthashCpuMiner miner(opts.algo, context, opts.cpu_mode == CpuMode::Full,
                         cpu_threads_for_options(opts), static_cast<uint64_t>(opts.cpu_memory_limit_mib) * 1048576,
                         [](uint64_t done, uint64_t total) {
                             ConsoleOutput::instance().log_line("Building shared CPU dataset: " +
                                 std::to_string(done * 100 / total) + "%");
                         });
    if (miner.full_mode()) {
        const Hash256 header{};
        for (uint64_t nonce : {uint64_t{0}, uint64_t{0x100000000}, ~uint64_t{0}}) {
            const auto got = miner.hash(0, header, nonce);
            const auto reference = algorithm_for(opts.algo).reference_hash(context, 0, header, nonce);
            if (!(got.final_hash == reference.final_hash) || !(got.mix_hash == reference.mix_hash))
                throw std::runtime_error("shared CPU dataset failed independent light-hash verification");
        }
        ConsoleOutput::instance().log_line("Shared CPU dataset verified against light reference (3 nonces).");
    }
    return miner;
}

std::string format_mhs(double hashes_per_sec) {
    char buf[32];
    std::snprintf(buf, sizeof(buf), "%.2f", hashes_per_sec / 1'000'000.0);
    std::string s(buf);
    for (char& c : s) {
        if (c == '.') c = ',';
    }
    return s;
}

double expected_hashes_per_share(const Hash256& boundary) {
    int start = 0;
    while (start < 32 && boundary.bytes[start] == 0) ++start;
    if (start >= 32) return 0.0;

    uint64_t leading = 0;
    int bytes_read = 0;
    for (; bytes_read < 8 && start + bytes_read < 32; ++bytes_read)
        leading = (leading << 8) | boundary.bytes[start + bytes_read];
    leading <<= 8 * (8 - bytes_read);

    return std::ldexp(1.0, 64 + 8 * start) / static_cast<double>(leading);
}

std::string format_share_expectation(const Hash256& boundary, double hashes_per_sec) {
    const double hashes_per_share = expected_hashes_per_share(boundary);
    if (!(hashes_per_share > 0.0) || !(hashes_per_sec > 0.0)) return std::string();

    const double seconds = hashes_per_share / hashes_per_sec;
    char buf[160];
    if (seconds < 90.0) {
        std::snprintf(buf, sizeof(buf), "target: 1 share per ~%.0fs at this rate\n", seconds);
    } else if (seconds < 5400.0) {
        std::snprintf(buf, sizeof(buf), "target: 1 share per ~%.1f min at this rate\n", seconds / 60.0);
    } else if (seconds < 172800.0) {
        std::snprintf(buf, sizeof(buf), "target: 1 share per ~%.1f h at this rate\n", seconds / 3600.0);
    } else {
        std::snprintf(buf, sizeof(buf),
                      "target: 1 share per ~%.0f DAYS at this rate -- that is not a normal pool difficulty; check "
                      "the pool's port/difficulty settings\n",
                      seconds / 86400.0);
    }
    return buf;
}

std::string format_hashrate_block(const char* device_label, double instant_hps, double avg_hps, double pool_hps) {
    char buf[256];
    std::snprintf(buf, sizeof(buf), "%s%s: %s MH/s\navg: %s MH/s\npool: %s MH/s%s\n", kAnsiGreen, device_label,
                  format_mhs(instant_hps).c_str(), format_mhs(avg_hps).c_str(), format_mhs(pool_hps).c_str(),
                  kAnsiReset);
    return buf;
}

std::string format_timestamp() {
    const std::time_t now = std::time(nullptr);
    std::tm tm_buf{};
#if defined(_WIN32)
    localtime_s(&tm_buf, &now);
#else
    localtime_r(&now, &tm_buf);
#endif
    char buf[32];
    std::strftime(buf, sizeof(buf), "[%Y-%m-%d %H:%M:%S]", &tm_buf);
    return buf;
}

std::string format_hw_telemetry_line(int gpu_index, const AmdGpuTelemetry& t, const std::string& prog_cfg) {
    const std::string timestamp = format_timestamp();

    char header[256];
    std::snprintf(header, sizeof(header), "%s %-4s%-8s%-4s%-8s%-7s%-7s%-6s%-5s%-5s%-8s%-7s%-8s%-7s%s\n",
                  timestamp.c_str(), "GPU", "PCIe", "CUs", "CoreMHz", "SocMHz", "MemMHz", "TEdge", "TJct", "TMem",
                  "FanPct", "FanRpm", "VDDC", "Power", "Prog Cfg");

    char temp_edge_buf[8], temp_hotspot_buf[8], temp_mem_buf[8], fan_pct_buf[16], vddc_buf[16], power_buf[16];
    std::snprintf(temp_edge_buf, sizeof(temp_edge_buf), "%dC", t.temp_edge_c);
    std::snprintf(temp_hotspot_buf, sizeof(temp_hotspot_buf), "%dC", t.temp_hotspot_c);
    std::snprintf(temp_mem_buf, sizeof(temp_mem_buf), "%dC", t.temp_mem_c);
    std::snprintf(fan_pct_buf, sizeof(fan_pct_buf), "%.2f%%", t.fan_pct);
    std::snprintf(vddc_buf, sizeof(vddc_buf), "%d mV", t.vddc_mv);
    std::snprintf(power_buf, sizeof(power_buf), "%d W", t.power_w);

    char data[256];
    std::snprintf(data, sizeof(data), "%s %-4d%-8s%-4d%-8d%-7d%-7d%-6s%-5s%-5s%-8s%-7d%-8s%-7s%s\n", timestamp.c_str(),
                  gpu_index, t.pcie.c_str(), t.cus, t.core_mhz, t.soc_mhz, t.mem_mhz, temp_edge_buf, temp_hotspot_buf,
                  temp_mem_buf, fan_pct_buf, t.fan_rpm, vddc_buf, power_buf, prog_cfg.c_str());

    return std::string(header) + data;
}

bool run_self_test(const EpochContext& context) {
    std::printf("Running self-test against the official KawPow reference vector for block 0...\n");
    const Hash256 header{};
    const ProgpowResult r = progpow_hash(context, 0, header, 0);
    const std::string got_mix = to_hex(r.mix_hash.bytes, 32);
    const std::string got_final = to_hex(r.final_hash.bytes, 32);
    const std::string want_mix = "6e97b47b134fda0c7888802988e1a373affeb28bcd813b6e9a0fc669c935d03a";
    const std::string want_final = "e601a7257a70dc48fccc97a7330d704d776047623b92883d77111fb36870f3d1";

    if (got_mix != want_mix || got_final != want_final) {
        std::fprintf(stderr,
                      "%sSelf-test FAILED.%s\n"
                      "  mix_hash:   got  %s\n"
                      "              want %s\n"
                      "  final_hash: got  %s\n"
                      "              want %s\n",
                      kAnsiRed, kAnsiReset, got_mix.c_str(), want_mix.c_str(), got_final.c_str(), want_final.c_str());
        return false;
    }
    std::printf("%sSelf-test PASSED.%s\n\n", kAnsiGreen, kAnsiReset);
    return true;
}

bool uses_progpow_kernel(Algo algo) { return algo == Algo::KawPow || algo == Algo::FiroPow || algo == Algo::EvrProgPow; }

uint64_t progpow_period_for(Algo algo, int height) {
    const int length = algorithm_for(algo).metadata.period_length;
    return height > 0 && length > 0 ? static_cast<uint64_t>(height) / static_cast<uint64_t>(length) : 0;
}

bool run_firopow_self_test(const EpochContext& context) {
    std::printf("Running self-test against a FiroPoW reference vector for block 1...\n");
    Hash256 header{};
    const char* header_hex = "2d794e900dcad779e658de9078d9a88eee87d75f7b09a8fdd270d3a8e76650c7";
    for (int i = 0; i < 32; ++i) {
        const char byte[3] = {header_hex[2 * i], header_hex[2 * i + 1], 0};
        header.bytes[i] = static_cast<uint8_t>(std::strtoul(byte, nullptr, 16));
    }
    const ProgpowResult r = firopow_hash(context, 1, header, 0x85f22c9b3cd2f123ull);
    const std::string got_mix = to_hex(r.mix_hash.bytes, 32);
    const std::string got_final = to_hex(r.final_hash.bytes, 32);
    const std::string want_mix = "cfab3766331d6c4e6913e6688a71e4c26b7f36c1581cdbec0f5b19db8956eb50";
    const std::string want_final = "00017c7de1fa499314f9e3dd3537546982073624f7d478592cf28a6d13929f2d";
    if (got_mix != want_mix || got_final != want_final) {
        std::fprintf(stderr, "%sFiroPoW self-test FAILED.%s\n  mix_hash:   got  %s\n              want %s\n"
                             "  final_hash: got  %s\n              want %s\n",
                     kAnsiRed, kAnsiReset, got_mix.c_str(), want_mix.c_str(), got_final.c_str(), want_final.c_str());
        return false;
    }
    std::printf("%sSelf-test PASSED.%s\n\n", kAnsiGreen, kAnsiReset);
    return true;
}

ProgpowResult mining_hash(Algo algo, const EpochContext& context, int block_number, const Hash256& header_hash,
                           uint64_t nonce) {
    return algorithm_for(algo).reference_hash(context, block_number, header_hash, nonce);
}

StratumFlavor flavor_for_algo(Algo algo) {
    if (algo == Algo::KawPow || algo == Algo::FiroPow || algo == Algo::EvrProgPow) return StratumFlavor::KawPow;
    if (algo == Algo::Etchash || algo == Algo::Ethash) return StratumFlavor::EthereumFamily;
    throw std::logic_error(std::string(algo_name(algo)) + " does not use Ethereum-family Stratum");
}

IGpuMiner::Algo gpu_algo_for(Algo algo) {
    if (algo == Algo::KawPow) return IGpuMiner::Algo::KawPow;
    if (algo == Algo::FiroPow) return IGpuMiner::Algo::FiroPow;
    if (algo == Algo::EvrProgPow) return IGpuMiner::Algo::EvrProgPow;
    if (algo == Algo::Etchash || algo == Algo::Ethash) return IGpuMiner::Algo::Etchash;
    throw std::logic_error(std::string(algo_name(algo)) + " has no GPU kernel");
}

bool cuda_serves_algo(Algo algo) {
    const bool ethash_family = algo == Algo::KawPow || algo == Algo::FiroPow || algo == Algo::EvrProgPow || algo == Algo::Etchash ||
                               algo == Algo::Ethash;
    return !ethash_family || gpu_backend_has_kernel(GpuBackend::Cuda, gpu_algo_for(algo));
}

std::vector<GpuDeviceInfo> enumerate_devices_for(const CliOptions& opts) {
    return enumerate_gpu_devices(backend_preference(opts), cuda_serves_algo(opts.algo));
}

std::vector<StratumEndpoint> stratum_endpoints_from_pools(const std::vector<PoolEndpoint>& pools) {
    std::vector<StratumEndpoint> endpoints;
    endpoints.reserve(pools.size());
    for (const auto& pool : pools) endpoints.push_back({pool.host, pool.port, pool.use_tls});
    return endpoints;
}

NonceRange agent_nonce_range(IWorkSource& client, unsigned gpu_count, unsigned cpu_count, unsigned agent_index) {
    const ExtranonceState extranonce = client.extranonce_state();
    return nonce_range_for_agent(extranonce.prefix, extranonce.bits, gpu_count, cpu_count, agent_index);
}

void warn_nonce_range_exhausted(const char* agent_label, uint64_t job_sequence, uint64_t& last_warned_sequence) {
    if (job_sequence == last_warned_sequence) return;
    last_warned_sequence = job_sequence;
    ConsoleOutput::instance().log_error(
        std::string(kAnsiRed) + "nonce space exhausted for this job on " + agent_label +
        " -- waiting for new work; no nonces will be repeated." + kAnsiReset);
}

bool job_starts_new_search_space(const StratumJob& previous, const StratumJob& latest) {
    return std::memcmp(previous.header_hash.bytes, latest.header_hash.bytes, sizeof(latest.header_hash.bytes)) != 0;
}

std::unique_ptr<IWorkSource> connect_work_source(const CliOptions& opts) {
    if (!opts.solo_url.empty()) {
        NodeEndpoint endpoint;
        std::string error;
        if (!parse_node_url(opts.solo_url, endpoint, error)) {
            std::fprintf(stderr, "%s--solo: %s%s\n", kAnsiRed, error.c_str(), kAnsiReset);
            return nullptr;
        }
        std::printf("Solo mining against the node at %s:%u ...\n", endpoint.host.c_str(), endpoint.port);
        auto client = std::make_unique<EthSoloClient>();
        try {
            client->connect(endpoint);
        } catch (const std::exception& e) {
            std::fprintf(stderr, "%sFailed to reach the node: %s%s\n", kAnsiRed, e.what(), kAnsiReset);
            return nullptr;
        }
        return client;
    }

    std::printf("Connecting to %s:%u", opts.pools[0].host.c_str(), opts.pools[0].port);
    if (opts.pools.size() > 1) std::printf(" (+%zu backup pool(s))", opts.pools.size() - 1);
    std::printf(" ...\n");
    auto client = std::make_unique<StratumClient>();
    try {
        client->connect_and_login(stratum_endpoints_from_pools(opts.pools), opts.wallet, opts.password,
                                   flavor_for_algo(opts.algo));
    } catch (const std::exception& e) {
        std::fprintf(stderr, "%sFailed to connect/login: %s%s\n", kAnsiRed, e.what(), kAnsiReset);
        return nullptr;
    }
    return client;
}

int run_local_benchmark(const CliOptions& opts, const EpochContext& context) {
    const auto miner = make_cpu_miner(opts, context);
    const unsigned thread_count = cpu_threads_for_options(opts);
    const Hash256 header{};
    std::printf("CPU benchmark: %s, mode=%s, threads=%u, reserve=%d, memory=%llu MiB\n",
                algo_name(opts.algo), miner.full_mode() ? "full" : "light", thread_count, opts.cpu_reserve_threads,
                static_cast<unsigned long long>(miner.memory_bytes() / 1048576));
    const auto measure = [&](int seconds) {
        std::atomic<bool> stop{false}, start_workers{false}, failed{false};
        std::atomic<unsigned> ready{0};
        struct alignas(64) Counter { uint64_t hashes = 0; unsigned char padding[56]{}; };
        std::vector<Counter> counts(thread_count);
        std::vector<std::thread> workers;
        workers.reserve(thread_count);
        const auto join = [&] { stop.store(true); start_workers.store(true); for (auto& w : workers) if (w.joinable()) w.join(); };
        try {
            for (unsigned t = 0; t < thread_count; ++t) workers.emplace_back([&, t] {
                ready.fetch_add(1);
                while (!start_workers.load()) std::this_thread::yield();
                try {
                    uint64_t nonce = static_cast<uint64_t>(t) << 48;
                    while (!stop.load(std::memory_order_relaxed) && !g_stop_requested.load(std::memory_order_relaxed)) {
                        miner.hash(0, header, nonce++);
                        ++counts[t].hashes;
                    }
                } catch (...) { failed.store(true); stop.store(true); }
            });
            while (ready.load() != thread_count) std::this_thread::yield();
            const auto start = std::chrono::steady_clock::now();
            start_workers.store(true);
            while (!failed.load() && !g_stop_requested.load() &&
                   std::chrono::steady_clock::now() - start < std::chrono::seconds(seconds))
                std::this_thread::sleep_for(std::chrono::milliseconds(20));
            join();
            const double elapsed = std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
            if (failed.load()) throw std::runtime_error("CPU benchmark worker failed");
            uint64_t total = 0;
            for (const auto& counter : counts) total += counter.hashes;
            return static_cast<double>(total) / elapsed;
        } catch (...) { join(); throw; }
    };
    std::printf("Warming up CPU for %d s...\n", opts.benchmark_warmup);
    if (opts.benchmark_warmup) measure(opts.benchmark_warmup);
    std::vector<double> samples;
    for (int run = 0; run < opts.benchmark_runs && !g_stop_requested.load(); ++run) {
        std::printf("Measuring CPU run %d/%d (%d s)...\n", run + 1, opts.benchmark_runs, opts.benchmark_seconds);
        const double rate = measure(opts.benchmark_seconds);
        samples.push_back(rate);
        std::printf("  %s\n", format_hashrate(rate).c_str());
    }
    if (samples.empty()) return 0;
    const auto summary = summarize_benchmark(samples);
    std::printf("CPU median: %s; mean: %.3f H/s; variance: %.3f (H/s)^2; runs: %zu\n",
                format_hashrate(summary.median).c_str(), summary.mean, summary.variance, samples.size());
    std::printf("Power/efficiency/temperature: unavailable; thermal stability not established.\n");
    return 0;
}

int run_pool_mining(const CliOptions& opts) {
    std::unique_ptr<IWorkSource> work_source = connect_work_source(opts);
    if (!work_source) return 1;
    IWorkSource& client = *work_source;

    std::printf("Waiting for the first job from the pool...\n");
    StratumJob job;
    if (!client.wait_for_first_job(job, std::chrono::seconds(30))) {
        std::fprintf(stderr, "%sTimed out waiting for a job from the pool.%s\n", kAnsiRed, kAnsiReset);
        client.disconnect();
        return 1;
    }

    install_stop_handler();

    const unsigned threads = cpu_threads_for_options(opts);
    std::printf("Mining with %u thread(s) (--intensity %d%%). Press Ctrl+C to stop.\n", threads,
                opts.intensity);
    std::printf("CPU mode: %s. Share frequency depends on the pool difficulty.\n",
                opts.cpu_mode == CpuMode::Full ? "full (shared dataset)" : "light (reference hashing)");
    std::printf("The first CPU rate includes epoch preparation; later readings use completed work.\n\n");

    std::atomic<bool> cpu_failed{false};
    std::atomic<uint64_t> total_hashes{0};
    std::atomic<uint64_t> shares_found{0};
    const auto mining_start = std::chrono::steady_clock::now();
    JobEpochWatchdog epoch_watchdog;
    SharedEpochResolutionCache epoch_resolution_cache;

    while (!g_stop_requested.load(std::memory_order_relaxed)) {
        int epoch = -1;
        if (!wait_for_resolvable_job(client, opts.algo, job, epoch, epoch_watchdog, g_stop_requested)) break;
        ConsoleOutput::instance().log_line("Building epoch " + std::to_string(epoch) + " context (job height " +
                                            std::to_string(job.height) + ")...");
        EpochContext context;
        try {
            context = build_mining_context(opts.algo, epoch);
        } catch (const OperationCancelled&) {
            client.disconnect();
            return cpu_failed.load(std::memory_order_relaxed) ? 1 : 0;
        } catch (const std::exception& e) {
            ConsoleOutput::instance().log_error(std::string(kAnsiRed) + "Epoch build error: " + e.what() + kAnsiReset);
            client.disconnect();
            return 1;
        }

        const auto cpu_miner = make_cpu_miner(opts, context);
        std::atomic<bool> epoch_changed{false};
        std::atomic<unsigned> active_workers{threads};
        JoiningWorkers workers([&] { epoch_changed.store(true); });
        workers.reserve(threads);

        for (unsigned t = 0; t < threads; ++t) {
            workers.emplace_back([&, t]() {
                struct Completion { std::atomic<unsigned>& active; ~Completion() { active.fetch_sub(1); } } completion{active_workers};
                try {
                    StratumJob local_job = job;
                    NonceRange range = agent_nonce_range(client, 0, threads, t);
                    uint64_t nonce = range.base;
                    uint64_t last_exhaustion_warning = 0;
                    uint64_t last_clean_signal = client.clean_job_signal();

                    while (!g_stop_requested.load(std::memory_order_relaxed) &&
                           !epoch_changed.load(std::memory_order_relaxed)) {
                        if (!client.pool_link_up()) {
                            interruptible_sleep(std::chrono::milliseconds(250), [&] {
                                return g_stop_requested.load(std::memory_order_relaxed) ||
                                       epoch_changed.load(std::memory_order_relaxed) || client.pool_link_up();
                            });
                            continue;
                        }
                        const uint64_t current_clean_signal = client.clean_job_signal();
                        if (opts.cpu_mode == CpuMode::Light || (nonce & 0xFF) == 0 ||
                            nonce - range.base >= range.size || current_clean_signal != last_clean_signal) {
                            last_clean_signal = current_clean_signal;
                            const StratumJob latest = client.current_job();
                            if (latest.sequence != local_job.sequence) {
                                if (epoch_resolution_cache.resolve(opts.algo, latest) != epoch) {
                                    epoch_changed.store(true, std::memory_order_relaxed);
                                    break;
                                }
                                const bool fresh = job_starts_new_search_space(local_job, latest);
                                const NonceRange previous_range = range;
                                local_job = latest;
                                range = agent_nonce_range(client, 0, threads, t);
                                if (fresh || range.base != previous_range.base || range.size != previous_range.size) nonce = range.base;
                            }
                        }

                        if (next_nonce_dispatch(nonce, range, 1, 1).exhausted) {
                            warn_nonce_range_exhausted(("cpu thread " + std::to_string(t)).c_str(), local_job.sequence,
                                                      last_exhaustion_warning);
                            std::this_thread::sleep_for(std::chrono::milliseconds(50));
                            continue;
                        }

                        const ProgpowResult r =
                            cpu_miner.hash(local_job.height, local_job.header_hash, nonce);
                        total_hashes.fetch_add(1, std::memory_order_relaxed);

                        if (ethash_hash_meets_boundary(r.final_hash, local_job.boundary)) {
                            if (client.submit_share(local_job, nonce, r.mix_hash, t))
                                shares_found.fetch_add(1, std::memory_order_relaxed);
                        }

                        ++nonce;
                    }
                } catch (const OperationCancelled&) {
                } catch (const std::exception& e) {
                    cpu_failed.store(true);
                    ConsoleOutput::instance().log_error(std::string(kAnsiRed) + "CPU worker thread " +
                                                        std::to_string(t) + " crashed: " + e.what() +
                                                        " -- this thread stopped, others keep running" + kAnsiReset);
                    error_ping(opts);
                } catch (...) {
                    cpu_failed.store(true);
                    ConsoleOutput::instance().log_error(
                        std::string(kAnsiRed) + "CPU worker thread " + std::to_string(t) +
                        " crashed with an unknown exception -- this thread stopped, others keep running" + kAnsiReset);
                    error_ping(opts);
                }
            });
        }

        uint64_t last_total = total_hashes.load(std::memory_order_relaxed);
        auto last_report = std::chrono::steady_clock::now();
        bool last_link = true;

        while (!g_stop_requested.load(std::memory_order_relaxed) && !epoch_changed.load(std::memory_order_relaxed)) {
            if (active_workers.load() == 0 && !epoch_changed.load()) {
                ConsoleOutput::instance().log_error("All CPU workers stopped; ending failed session.");
                client.disconnect();
                return 1;
            }
            std::this_thread::sleep_for(std::chrono::seconds(1));
            const bool link = client.pool_link_up();
            if (link != last_link) {
                last_link = link;
                ConsoleOutput::instance().log_line(link ? "Pool link is back: mining resumes."
                                                        : "No pool for 5 s: mining paused until it reconnects.");
            }
            const auto now = std::chrono::steady_clock::now();
            if (now - last_report >= std::chrono::seconds(10)) {
                const uint64_t now_total = total_hashes.load(std::memory_order_relaxed);
                const uint64_t now_shares = shares_found.load(std::memory_order_relaxed);
                const double instant_hps =
                    static_cast<double>(now_total - last_total) /
                    std::chrono::duration<double>(now - last_report).count();
                const double avg_hps =
                    static_cast<double>(now_total) / std::chrono::duration<double>(now - mining_start).count();
                const StratumJob status_job = client.current_job();
                const double pool_hps = static_cast<double>(client.shares_accepted()) *
                                         expected_hashes_per_share(status_job.boundary) /
                                         std::chrono::duration<double>(now - mining_start).count();
                char shares_line[320];
                std::snprintf(shares_line, sizeof(shares_line),
                              "%llu submitted / %llu accepted / %llu rejected, job %s height %d\n",
                              static_cast<unsigned long long>(now_shares),
                              static_cast<unsigned long long>(client.shares_accepted()),
                              static_cast<unsigned long long>(client.shares_rejected()),
                              sanitize_for_console(status_job.job_id).c_str(), status_job.height);
                ConsoleOutput::instance().set_status(
                    "[status]\n" + format_hashrate_block("cpu", instant_hps, avg_hps, pool_hps) +
                    format_share_expectation(status_job.boundary, instant_hps) + shares_line);
                last_total = now_total;
                last_report = now;
            }
        }

        for (auto& w : workers) w.join();

        if (g_stop_requested.load(std::memory_order_relaxed)) break;
        job = client.current_job();
    }

    ConsoleOutput::instance().log_line("Stopping...");
    client.disconnect();
    return cpu_failed.load() ? 1 : 0;
}

constexpr uint64_t kFallbackBatch = 1u << 14;
#if !defined(FLOPPA_GPU_MAX_BATCH_LOG2)
#define FLOPPA_GPU_MAX_BATCH_LOG2 20
#endif
#if FLOPPA_GPU_MAX_BATCH_LOG2 < 16 || FLOPPA_GPU_MAX_BATCH_LOG2 > 22
#error "FLOPPA_GPU_MAX_BATCH_LOG2 must be between 16 and 22"
#endif
constexpr uint64_t kMaxBatch = uint64_t{1} << FLOPPA_GPU_MAX_BATCH_LOG2;

uint64_t round_batch_to_group(double raw_batch) {
    const uint64_t r = static_cast<uint64_t>((std::max)(raw_batch, 0.0));
    const uint64_t rounded = (r / kProgpowGroupSize) * kProgpowGroupSize;
    return (std::max)(rounded, static_cast<uint64_t>(kProgpowGroupSize));
}

double gpu_batch_ceiling_for_intensity(int intensity) {
    const double t = (std::max)(1, (std::min)(100, intensity)) / 100.0;
    return static_cast<double>(kFallbackBatch) *
           std::pow(static_cast<double>(kMaxBatch) / static_cast<double>(kFallbackBatch), t);
}

double gpu_target_busy_seconds(int intensity) {
    constexpr double kMinBurstSeconds = 0.001;
    constexpr double kMaxBurstSeconds = 0.010;
    const double t = (std::max)(1, (std::min)(100, intensity)) / 100.0;
    return kMinBurstSeconds * std::pow(kMaxBurstSeconds / kMinBurstSeconds, t);
}

class BatchOverheadModel {
public:
    void add_sample(double batch, double seconds) {
        samples_.push_back({batch, seconds});
        if (samples_.size() > kWindowSize) samples_.pop_front();
    }

    double natural_floor(double fallback) const {
        if (samples_.size() < kMinSamples) return fallback;

        double min_batch = samples_.front().batch;
        double max_batch = samples_.front().batch;
        double mean_batch = 0.0;
        double mean_seconds = 0.0;
        for (const auto& s : samples_) {
            min_batch = (std::min)(min_batch, s.batch);
            max_batch = (std::max)(max_batch, s.batch);
            mean_batch += s.batch;
            mean_seconds += s.seconds;
        }
        if (max_batch < min_batch * kMinSpreadRatio) return fallback;

        mean_batch /= static_cast<double>(samples_.size());
        mean_seconds /= static_cast<double>(samples_.size());

        double numerator = 0.0;
        double denominator = 0.0;
        for (const auto& s : samples_) {
            numerator += (s.batch - mean_batch) * (s.seconds - mean_seconds);
            denominator += (s.batch - mean_batch) * (s.batch - mean_batch);
        }
        if (denominator <= 0.0) return fallback;

        const double slope = numerator / denominator;
        const double intercept = mean_seconds - slope * mean_batch;
        if (slope <= 0.0 || intercept <= 0.0) return fallback;

        return intercept / slope;
    }

private:
    struct Sample {
        double batch;
        double seconds;
    };
    static constexpr size_t kWindowSize = 16;
    static constexpr size_t kMinSamples = 4;
    static constexpr double kMinSpreadRatio = 1.5;
    std::deque<Sample> samples_;
};

uint64_t gpu_adaptive_throttle_step(int intensity, uint64_t dispatched_batch, double busy_seconds,
                                     BatchOverheadModel& model, DutyCycleIdle& idle) {
    if (busy_seconds <= 0.0) return dispatched_batch;

    model.add_sample(static_cast<double>(dispatched_batch), busy_seconds);

    const double ceiling = gpu_batch_ceiling_for_intensity(intensity);
    const double floor = (std::min)(model.natural_floor(static_cast<double>(kFallbackBatch)), ceiling);
    const double target_busy = gpu_target_busy_seconds(intensity);
    const double next_batch =
        (std::max)(floor, (std::min)(ceiling, static_cast<double>(dispatched_batch) * (target_busy / busy_seconds)));

    idle.owe_and_pay(busy_seconds * (100.0 - intensity) / intensity);

    return round_batch_to_group(next_batch);
}

constexpr uint64_t kGpuSelfTestNonces[] = {
    0,
    1,
    15,
    16,
    17,
    31,
    32,
    47,
    48,
};

std::vector<std::pair<uint64_t, Hash256>> progpow_self_test_references(Algo algo, const EpochContext& epoch0) {
    const Hash256 header{};
    std::vector<std::pair<uint64_t, Hash256>> out;
    auto add = [&](uint64_t nonce) {
        for (const auto& e : out)
            if (e.first == nonce) return;
        out.emplace_back(nonce, mining_hash(algo, epoch0, 0, header, nonce).mix_hash);
    };
    for (uint64_t nonce : kGpuSelfTestNonces) {
        if (nonce < kProgpowGroupSize) add(nonce);
    }
    add(kProgpowGroupSize - 1);
    return out;
}

bool run_gpu_self_test(IGpuMiner& miner, Algo algo, const EpochContext& epoch0,
                        const std::vector<std::pair<uint64_t, Hash256>>& expected) {
    const bool kawpow = algo == Algo::KawPow;
    std::printf(kawpow ? "Running GPU self-test against the official KawPow reference vector for block 0...\n"
                       : algo == Algo::EvrProgPow
                             ? "Running GPU self-test against the CPU EvrProgPoW reference (no independent vector exists)...\n"
                             : "Running GPU self-test against the vector-checked CPU FiroPoW reference...\n");
    miner.set_epoch(epoch0);
    miner.set_period(0);

    const Hash256 header{};
    Hash256 loose_boundary;
    std::memset(loose_boundary.bytes, 0xFF, sizeof(loose_boundary.bytes));

    const auto results = miner.search(header, loose_boundary, 0, kProgpowGroupSize);
    auto digest_for = [&results](uint64_t nonce) -> const Hash256* {
        const auto it = std::find_if(results.begin(), results.end(),
                                      [nonce](const GpuSearchResult& r) { return r.nonce == nonce; });
        return it == results.end() ? nullptr : &it->mix_hash;
    };

    const std::string want_mix = "6e97b47b134fda0c7888802988e1a373affeb28bcd813b6e9a0fc669c935d03a";
    const Hash256* nonce0 = digest_for(0);
    const std::string got_mix = nonce0 == nullptr ? std::string("<no result>") : to_hex(nonce0->bytes, 32);
    if (kawpow && got_mix != want_mix) {
        std::fprintf(stderr, "%sGPU self-test FAILED.%s\n  mix_hash: got  %s\n            want %s\n", kAnsiRed,
                     kAnsiReset, got_mix.c_str(), want_mix.c_str());
        return false;
    }

    for (const auto& entry : expected) {
        const uint64_t nonce = entry.first;
        if (kawpow && nonce == 0) continue;
        const Hash256* got = digest_for(nonce);
        if (got != nullptr && std::memcmp(got->bytes, entry.second.bytes, sizeof(got->bytes)) == 0) continue;
        std::fprintf(stderr,
                      "%sGPU self-test FAILED at nonce %llu.%s\n"
                      "  mix_hash: got  %s\n"
                      "            want %s\n"
                      "  Nonce 0 was correct, so this is not a wholesale kernel failure -- it is a\n"
                      "  disagreement confined to part of the thread block, which is what this\n"
                      "  check exists to catch.\n",
                      kAnsiRed, static_cast<unsigned long long>(nonce), kAnsiReset,
                      got == nullptr ? "<no result>" : to_hex(got->bytes, 32).c_str(),
                      to_hex(entry.second.bytes, 32).c_str());
        return false;
    }

    std::printf("%sGPU self-test PASSED%s (%zu nonces across %u-thread blocks).\n\n", kAnsiGreen, kAnsiReset,
                expected.size(), kProgpowGroupSize);
    return true;
}

bool run_gpu_self_tests(std::vector<std::unique_ptr<IGpuMiner>>& miners, Algo algo) {
    try {
        const EpochContext epoch0 = build_mining_context(algo, 0);
        if (algo == Algo::FiroPow && !run_firopow_self_test(epoch0)) return false;
        const auto expected = progpow_self_test_references(algo, epoch0);
        for (auto& m : miners) {
            if (!run_gpu_self_test(*m, algo, epoch0, expected)) return false;
        }
    } catch (const std::exception& e) {
        std::fprintf(stderr, "%sGPU self-test error: %s%s\n", kAnsiRed, e.what(), kAnsiReset);
        return false;
    }
    return true;
}



BenchmarkSummary measure_gpu_hashrate(const CliOptions& opts, IGpuMiner& miner, size_t gpu_index,
                                      const EpochContext& epoch0) {
    miner.set_epoch(epoch0);
    if (uses_progpow_kernel(opts.algo)) miner.set_period(0);
    const Hash256 header{}, boundary{};
    uint64_t batch = opts.intensity >= 100 ? kMaxBatch : round_batch_to_group(gpu_batch_ceiling_for_intensity(opts.intensity));
    BatchOverheadModel overhead_model;
    DutyCycleIdle idle;
    uint64_t nonce = 0;
    auto last_thermal = std::chrono::steady_clock::now() - kThermalPollInterval;
    const auto dispatch = [&] {
        const auto now = std::chrono::steady_clock::now();
        if (now - last_thermal >= kThermalPollInterval) {
            last_thermal = now;
            if (const auto telemetry = query_gpu_telemetry(miner)) {
                const ThermalLimits limits{opts.temp_limit_edge_c, opts.temp_limit_hotspot_c,
                                           opts.temp_limit_mem_c, opts.temp_shutdown_margin_c};
                if (evaluate_thermal({telemetry->temp_edge_c, telemetry->temp_hotspot_c, telemetry->temp_mem_c},
                                     limits, false).action != ThermalAction::Continue)
                    throw std::runtime_error("GPU temperature limit reached during benchmark");
            }
        }
        const uint64_t dispatched = batch;
        const auto start = std::chrono::steady_clock::now();
        miner.search(header, boundary, nonce, dispatched);
        const double busy = std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
        nonce += dispatched;
        batch = opts.intensity < 100
                    ? gpu_adaptive_throttle_step(opts.intensity, dispatched, busy, overhead_model, idle)
                    : full_intensity_gpu_batch(dispatched, busy, kMaxBatch, kProgpowGroupSize);
        return dispatched;
    };
    const auto warmup = std::chrono::steady_clock::now();
    do { dispatch(); } while (!g_stop_requested.load() && std::chrono::steady_clock::now() - warmup < std::chrono::seconds(opts.benchmark_warmup));
    std::vector<double> samples;
    for (int run = 0; run < opts.benchmark_runs && !g_stop_requested.load(); ++run) {
        uint64_t total = 0;
        const auto start = std::chrono::steady_clock::now();
        do { total += dispatch(); }
        while (!g_stop_requested.load() && std::chrono::steady_clock::now() - start < std::chrono::seconds(opts.benchmark_seconds));
        const double elapsed = std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
        samples.push_back(static_cast<double>(total) / elapsed);
        std::printf("  gpu%zu (%s) run %d/%d: %s\n", gpu_index, miner.device_name(), run + 1, opts.benchmark_runs,
                    format_hashrate(samples.back()).c_str());
    }
    return samples.empty() ? BenchmarkSummary{} : summarize_benchmark(samples);
}

int run_multi_gpu_benchmark(const CliOptions& opts, const std::vector<GpuDeviceInfo>& devices,
                             const std::vector<std::unique_ptr<IGpuMiner>>& miners) {
    std::printf("Benchmarking GPU hashing (--intensity %d%%, ~%llds, %zu GPU(s)).\n", opts.intensity,
                static_cast<long long>(opts.benchmark_runs * opts.benchmark_seconds + opts.benchmark_warmup), miners.size());
    std::printf("Note: no pool connection, no wallet needed -- this measures raw search() throughput only.\n\n");

    const EpochContext epoch0 = build_mining_context(opts.algo, 0);

    std::vector<BenchmarkSummary> hashrates(miners.size());
    std::vector<std::string> errors(miners.size());
    JoiningWorkers threads([] {});
    threads.reserve(miners.size());
    for (size_t gi = 0; gi < miners.size(); ++gi) {
        threads.emplace_back([&, gi]() {
            try {
                hashrates[gi] = measure_gpu_hashrate(opts, *miners[gi], gi, epoch0);
            } catch (const std::exception& e) {
                errors[gi] = e.what();
            }
        });
    }
    for (auto& t : threads) t.join();

    double total = 0.0;
    bool any_failed = false;
    for (size_t gi = 0; gi < miners.size(); ++gi) {
        if (!errors[gi].empty()) {
            std::fprintf(stderr, "%sgpu%zu (%s): benchmark error: %s%s\n", kAnsiRed, gi,
                         devices[gi].device_name.c_str(), errors[gi].c_str(), kAnsiReset);
            error_ping(opts);
            any_failed = true;
            continue;
        }
        if (!hashrates[gi].samples) {
            std::printf("gpu%zu (%s): benchmark cancelled before a measurement was completed.\n",
                        gi, devices[gi].device_name.c_str());
            continue;
        }
        std::printf("gpu%zu (%s): median %s; mean %.3f H/s; variance %.3f (H/s)^2; runs=%zu; intensity=%d\n",
                    gi, devices[gi].device_name.c_str(), format_hashrate(hashrates[gi].median).c_str(),
                    hashrates[gi].mean, hashrates[gi].variance, hashrates[gi].samples, opts.intensity);
        total += hashrates[gi].median;
    }
    if (miners.size() > 1)
        std::printf("Combined: %.2f MH/s (--intensity %d%%)\n", total / 1'000'000.0, opts.intensity);
    std::printf("Power/efficiency: unavailable; thermal stability not established; no tuning gain claimed.\n");
    return any_failed ? 1 : 0;
}

constexpr int kMaxGpuRecoveryAttempts = 4;
constexpr auto kGpuRecoveryDelay = std::chrono::seconds(7);

bool report_gpu_failure(GpuFailureTracker& failures, size_t index, const std::string& device_label) {
    const GpuFailureReport report = failures.mark_failed(index);
    if (!report.newly_failed) return report.outcome != GpuFailureOutcome::OthersStillMining;

    switch (report.outcome) {
        case GpuFailureOutcome::LastGpuGoneStopSession:
            ConsoleOutput::instance().log_error(std::string(kAnsiRed) + "gpu" + std::to_string(index) + " (" +
                                                 device_label + ") failed -- no GPUs left, stopping." + kAnsiReset);
            g_stop_requested.store(true, std::memory_order_relaxed);
            return true;
        case GpuFailureOutcome::LastGpuGoneCpuContinues:
            ConsoleOutput::instance().log_error(
                std::string(kAnsiRed) + "gpu" + std::to_string(index) + " (" + device_label +
                ") failed -- no GPUs left. Mining continues on the CPU alone, which is orders of magnitude slower "
                "(see the --device cpu warning); stop and restart with working GPUs to recover the hashrate." +
                kAnsiReset);
            return true;
        case GpuFailureOutcome::LastGpuGoneEndGpuSession:
            ConsoleOutput::instance().log_error(std::string(kAnsiRed) + "gpu" + std::to_string(index) + " (" +
                                                 device_label +
                                                 ") failed -- no GPUs left; the GPU session ends and the CPU session "
                                                 "keeps running." +
                                                 kAnsiReset);
            return true;
        case GpuFailureOutcome::OthersStillMining:
            ConsoleOutput::instance().log_error(std::string(kAnsiRed) + "gpu" + std::to_string(index) + " (" +
                                                 device_label + ") failed and has been taken out of service -- " +
                                                 std::to_string(report.still_mining) + " GPU(s) still mining." +
                                                 kAnsiReset);
            return false;
    }
    return false;
}

bool try_recover_gpu(std::unique_ptr<IGpuMiner>& miner, const CliOptions& opts, GpuOwnershipTable& ownership,
                     size_t gpu_index, const EpochContext& cpu_verify_context, int epoch, uint64_t period,
                     std::atomic<int64_t>* heartbeat_ms = nullptr) {
    const GpuDeviceInfo original_device = ownership.device_for(gpu_index);
    if (heartbeat_ms) heartbeat_ms->store(steady_now_ms(), std::memory_order_relaxed);
    miner.reset();
    for (int attempt = 1; attempt <= kMaxGpuRecoveryAttempts; ++attempt) {
        if (heartbeat_ms) heartbeat_ms->store(steady_now_ms(), std::memory_order_relaxed);
        if (g_stop_requested.load(std::memory_order_relaxed)) return false;
        ConsoleOutput::instance().log_error(
            std::string(kAnsiRed) + "Attempting GPU recovery (" + std::to_string(attempt) + "/" +
            std::to_string(kMaxGpuRecoveryAttempts) + "), waiting " +
            std::to_string(static_cast<long long>(kGpuRecoveryDelay.count())) + "s..." + kAnsiReset);
        interruptible_sleep(kGpuRecoveryDelay, [] { return g_stop_requested.load(std::memory_order_relaxed); });
        if (g_stop_requested.load(std::memory_order_relaxed)) return false;
        try {
            const auto devices = enumerate_devices_for(opts);
            if (devices.empty()) throw std::runtime_error("no GPU devices found during recovery");

            const auto match_index = select_recovery_device(devices, original_device, ownership.others(gpu_index));
            if (!match_index) {
                throw std::runtime_error("no free GPU matching " + original_device.device_name +
                                          " found in the post-reset device list");
            }
            const GpuDeviceInfo& chosen = devices[*match_index];

            if (!ownership.try_claim(gpu_index, chosen))
                throw std::runtime_error("matching GPU was claimed by another recovering worker");

            auto recovered = create_gpu_miner(chosen);
            recovered->set_algo(gpu_algo_for(opts.algo));
            if (cpu_verify_context.epoch_number != epoch) {
                throw std::runtime_error("internal error: epoch context mismatch during GPU recovery");
            }
            recovered->set_epoch(cpu_verify_context);
            if (uses_progpow_kernel(opts.algo)) recovered->set_period(period);
            miner = std::move(recovered);
            if (heartbeat_ms) heartbeat_ms->store(steady_now_ms(), std::memory_order_relaxed);
            ConsoleOutput::instance().log_line(std::string(kAnsiGreen) + "GPU recovered successfully, resuming mining." +
                                                kAnsiReset);
            return true;
        } catch (const std::exception& e) {
            ConsoleOutput::instance().log_error(std::string(kAnsiRed) + "GPU recovery attempt " +
                                                std::to_string(attempt) + "/" +
                                                std::to_string(kMaxGpuRecoveryAttempts) + " failed: " + e.what() +
                                                kAnsiReset);
        }
    }
    return false;
}

void warn_if_thermal_protection_unavailable(const std::vector<GpuDeviceInfo>& devices,
                                             const std::vector<std::unique_ptr<IGpuMiner>>& miners) {
    std::vector<size_t> unprotected;
    for (size_t gi = 0; gi < miners.size(); ++gi) {
        if (query_gpu_telemetry(*miners[gi])) continue;
        unprotected.push_back(gi);
    }
    if (unprotected.empty()) return;

    std::string list;
    for (size_t i = 0; i < unprotected.size(); ++i) {
        if (i > 0) list += ", ";
        list += "gpu" + std::to_string(unprotected[i]) + " (" + devices[unprotected[i]].device_name + ")";
    }
    std::printf(
        "%sWarning: no temperature sensors are readable for %s -- automatic thermal\n"
        "throttling and shutdown cannot protect %s card(s). Hardware telemetry here\n"
        "comes from AMD's ADL, which is Windows + AMD only. Use your driver's or the\n"
        "operating system's own fan/temperature limits on %s hardware.%s\n\n",
        kAnsiRed, list.c_str(), unprotected.size() == 1 ? "this" : "these",
        unprotected.size() == 1 ? "that" : "those", kAnsiReset);
}

void build_epoch_on_all_gpus(std::vector<std::unique_ptr<IGpuMiner>>& miners,
                              const std::vector<GpuDeviceInfo>& devices, GpuFailureTracker& failures,
                              const EpochContext& context, int epoch, const CliOptions& opts,
                              std::atomic<bool>& fatal_error, std::vector<std::atomic<int64_t>>& heartbeat_ms) {
    std::vector<char> cancelled(miners.size(), 0);
    std::vector<std::string> errors(miners.size());

    JoiningWorkers builders([] {});
    builders.reserve(miners.size());
    for (size_t gi = 0; gi < miners.size(); ++gi) {
        if (failures.is_failed(gi)) continue;
        builders.emplace_back([&miners, &context, &cancelled, &errors, &heartbeat_ms, gi]() {
            heartbeat_ms[gi].store(steady_now_ms(), std::memory_order_relaxed);
            {
                ScopedCancellationHeartbeat progress(&heartbeat_ms[gi]);
                try {
                    miners[gi]->set_epoch(context);
                } catch (const OperationCancelled&) {
                    cancelled[gi] = 1;
                } catch (const std::exception& e) {
                    errors[gi] = e.what();
                } catch (...) {
                    errors[gi] = "unknown exception";
                }
            }
            heartbeat_ms[gi].store(0, std::memory_order_relaxed);
        });
    }
    for (auto& t : builders) t.join();

    for (size_t gi = 0; gi < miners.size(); ++gi) {
        if (errors[gi].empty()) continue;
        ConsoleOutput::instance().log_error(std::string(kAnsiRed) + "GPU " +
                                            std::to_string(devices[gi].device_index) +
                                            " failed to build the epoch " + std::to_string(epoch) + " DAG: " +
                                            errors[gi] + kAnsiReset);
        error_ping(opts);
        if (report_gpu_failure(failures, gi, devices[gi].device_name))
            fatal_error.store(true, std::memory_order_relaxed);
    }

    for (size_t gi = 0; gi < miners.size(); ++gi) {
        if (cancelled[gi]) throw OperationCancelled("cancelled during GPU DAG build");
    }
}

struct GpuDispatchContext {
    const CliOptions& opts;
    IWorkSource& client;
    const std::vector<GpuDeviceInfo>& devices;
    std::vector<std::unique_ptr<IGpuMiner>>& miners;
    GpuOwnershipTable& ownership;
    GpuFailureTracker& failures;
    SharedEpochResolutionCache& epoch_resolution_cache;
    const EpochContext& context;
    int epoch;
    const StratumJob& initial_job;
    std::atomic<bool>& epoch_changed;
    unsigned cpu_agent_count;
    std::vector<std::atomic<uint64_t>>& total_hashes;
    std::vector<std::atomic<uint64_t>>& shares_found;
    std::vector<std::string>& status_lines;
    std::mutex& status_mutex;
    std::vector<std::atomic<int64_t>>& heartbeat_ms;
    std::chrono::steady_clock::time_point mining_start;
};

constexpr auto kThrottleLogInterval = std::chrono::seconds(60);

bool thermal_check_ok(const GpuDispatchContext& ctx, size_t gi, bool& throttling, int& effective_intensity,
                       std::chrono::steady_clock::time_point& last_throttle_log) {
    const auto telemetry = query_gpu_telemetry(*ctx.miners[gi]);
    if (!telemetry) return true;

    const ThermalLimits limits{ctx.opts.temp_limit_edge_c, ctx.opts.temp_limit_hotspot_c,
                                ctx.opts.temp_limit_mem_c, ctx.opts.temp_shutdown_margin_c};
    const ThermalReadings readings{telemetry->temp_edge_c, telemetry->temp_hotspot_c, telemetry->temp_mem_c};
    const ThermalVerdict verdict = evaluate_thermal(readings, limits, throttling);

    switch (verdict.action) {
        case ThermalAction::Shutdown:
            ConsoleOutput::instance().log_error(
                std::string(kAnsiRed) + "gpu" + std::to_string(gi) + " (" + ctx.devices[gi].device_name + "): " +
                verdict.sensor + " temperature " + std::to_string(verdict.value_c) + "C is " +
                std::to_string(verdict.value_c - verdict.limit_c) + "C past its " +
                std::to_string(verdict.limit_c) + "C limit -- taking this card out of service to protect it." +
                kAnsiReset);
            error_ping(ctx.opts);
            return false;
        case ThermalAction::Throttle: {
            const int reduced = throttled_intensity(ctx.opts.intensity, verdict);
            const auto now = std::chrono::steady_clock::now();
            const bool entering = !throttling;
            if (entering || (reduced != effective_intensity && now - last_throttle_log >= kThrottleLogInterval)) {
                last_throttle_log = now;
                ConsoleOutput::instance().log_error(
                    std::string(kAnsiRed) + "gpu" + std::to_string(gi) + " (" + ctx.devices[gi].device_name + "): " +
                    verdict.sensor + " temperature " + std::to_string(verdict.value_c) + "C at/over its " +
                    std::to_string(verdict.limit_c) + "C limit -- reducing intensity to " + std::to_string(reduced) +
                    "%." + kAnsiReset);
            }
            throttling = true;
            effective_intensity = reduced;
            return true;
        }
        case ThermalAction::Continue:
            if (throttling) {
                ConsoleOutput::instance().log_line(std::string(kAnsiGreen) + "gpu" + std::to_string(gi) +
                                                    ": temperatures back within limits -- restoring intensity " +
                                                    std::to_string(ctx.opts.intensity) + "%." + kAnsiReset);
            }
            throttling = false;
            effective_intensity = ctx.opts.intensity;
            return true;
    }
    return true;
}

void run_gpu_dispatcher(GpuDispatchContext& ctx, size_t gi) {
    const CliOptions& opts = ctx.opts;
    IWorkSource& client = ctx.client;
    const std::vector<GpuDeviceInfo>& devices = ctx.devices;
    const unsigned gpu_count = static_cast<unsigned>(devices.size());

    const auto beat = [&ctx, gi]() { ctx.heartbeat_ms[gi].store(steady_now_ms(), std::memory_order_relaxed); };
    beat();
    ScopedCancellationHeartbeat progress(&ctx.heartbeat_ms[gi]);

    try {
        StratumJob local_job = ctx.initial_job;
        uint64_t local_period = ~0ull;
        NonceRange range =
            agent_nonce_range(client, gpu_count, ctx.cpu_agent_count, static_cast<unsigned>(gi));
        uint64_t nonce = range.base;
        uint64_t last_exhaustion_warning = 0;
        const uint64_t batch_granularity = uses_progpow_kernel(opts.algo) ? kProgpowGroupSize : 1;

        int effective_intensity = opts.intensity;
        bool thermal_throttling = false;
        auto last_thermal_check = std::chrono::steady_clock::now() - kThermalPollInterval;
        auto last_throttle_log = std::chrono::steady_clock::now() - kThrottleLogInterval;

        uint64_t current_batch =
            effective_intensity >= 100 ? kMaxBatch
                                        : round_batch_to_group(gpu_batch_ceiling_for_intensity(effective_intensity));
        BatchOverheadModel overhead_model;
        DutyCycleIdle idle;
        uint64_t last_total = ctx.total_hashes[gi].load(std::memory_order_relaxed);
        auto last_report = std::chrono::steady_clock::now();

        bool paused_for_pool = false;
        while (!g_stop_requested.load(std::memory_order_relaxed) &&
               !ctx.epoch_changed.load(std::memory_order_relaxed)) {
            if (!client.pool_link_up()) {
                beat();
                if (!paused_for_pool) {
                    paused_for_pool = true;
                    std::lock_guard<std::mutex> lock(ctx.status_mutex);
                    ctx.status_lines[gi] = "gpu" + std::to_string(gi) + ": paused, no pool\n";
                }
                interruptible_sleep(std::chrono::milliseconds(200), [&] {
                    return g_stop_requested.load(std::memory_order_relaxed) ||
                           ctx.epoch_changed.load(std::memory_order_relaxed) || client.pool_link_up();
                });
                continue;
            }
            if (paused_for_pool) {
                paused_for_pool = false;
                last_total = ctx.total_hashes[gi].load(std::memory_order_relaxed);
                last_report = std::chrono::steady_clock::now();
            }
            const StratumJob latest = client.current_job();
            if (latest.sequence != local_job.sequence) {
                if (ctx.epoch_resolution_cache.resolve(opts.algo, latest) != ctx.epoch) {
                    ctx.epoch_changed.store(true, std::memory_order_relaxed);
                    break;
                }
                const bool fresh = job_starts_new_search_space(local_job, latest);
                const NonceRange previous_range = range;
                local_job = latest;
                range = agent_nonce_range(client, gpu_count, ctx.cpu_agent_count, static_cast<unsigned>(gi));
                if (fresh || range.base != previous_range.base || range.size != previous_range.size) nonce = range.base;
            }

            const uint64_t period =
                uses_progpow_kernel(opts.algo) ? progpow_period_for(opts.algo, local_job.height) : 0;
            try {
                if (uses_progpow_kernel(opts.algo) && period != local_period) {
                    beat();
                    ctx.miners[gi]->set_period(period);
                    local_period = period;
                    ctx.miners[gi]->precompile_period(period + 1);
                    beat();
                }
            } catch (const GpuAllocationLimitError& e) {
                ConsoleOutput::instance().log_error(std::string(kAnsiRed) + "gpu" + std::to_string(gi) +
                                                     " error: " + e.what() + kAnsiReset);
                error_ping(opts);
                report_gpu_failure(ctx.failures, gi, devices[gi].device_name);
                return;
            } catch (const CudaAllocationLimitError& e) {
                ConsoleOutput::instance().log_error(std::string(kAnsiRed) + "gpu" + std::to_string(gi) +
                                                     " error: " + e.what() + kAnsiReset);
                error_ping(opts);
                report_gpu_failure(ctx.failures, gi, devices[gi].device_name);
                return;
            } catch (const std::exception& e) {
                ConsoleOutput::instance().log_error(std::string(kAnsiRed) + "gpu" + std::to_string(gi) +
                                                     " error: " + e.what() + kAnsiReset);
                error_ping(opts);
                if (try_recover_gpu(ctx.miners[gi], opts, ctx.ownership, gi, ctx.context, ctx.epoch, period,
                                     &ctx.heartbeat_ms[gi])) {
                    local_period = period;
                    if (uses_progpow_kernel(opts.algo)) ctx.miners[gi]->precompile_period(period + 1);
                    beat();
                    continue;
                }
                if (g_stop_requested.load(std::memory_order_relaxed)) return;
                report_gpu_failure(ctx.failures, gi, devices[gi].device_name);
                return;
            }

            const NonceDispatch dispatch = next_nonce_dispatch(nonce, range, current_batch, batch_granularity);
            if (dispatch.exhausted) {
                warn_nonce_range_exhausted(("gpu" + std::to_string(gi)).c_str(), local_job.sequence,
                                          last_exhaustion_warning);
                beat();
                std::this_thread::sleep_for(std::chrono::milliseconds(50));
                continue;
            }

            std::vector<GpuSearchResult> candidates;
            const uint64_t dispatched_batch = dispatch.batch;
            const auto batch_start = std::chrono::steady_clock::now();
            try {
                candidates = ctx.miners[gi]->search(local_job.header_hash, local_job.boundary, dispatch.start,
                                                     dispatched_batch);
            } catch (const GpuAllocationLimitError& e) {
                ConsoleOutput::instance().log_error(std::string(kAnsiRed) + "gpu" + std::to_string(gi) +
                                                     " search error: " + e.what() + kAnsiReset);
                error_ping(opts);
                report_gpu_failure(ctx.failures, gi, devices[gi].device_name);
                return;
            } catch (const CudaAllocationLimitError& e) {
                ConsoleOutput::instance().log_error(std::string(kAnsiRed) + "gpu" + std::to_string(gi) +
                                                     " search error: " + e.what() + kAnsiReset);
                error_ping(opts);
                report_gpu_failure(ctx.failures, gi, devices[gi].device_name);
                return;
            } catch (const std::exception& e) {
                ConsoleOutput::instance().log_error(std::string(kAnsiRed) + "gpu" + std::to_string(gi) +
                                                     " search error: " + e.what() + kAnsiReset);
                error_ping(opts);
                if (try_recover_gpu(ctx.miners[gi], opts, ctx.ownership, gi, ctx.context, ctx.epoch, period,
                                     &ctx.heartbeat_ms[gi])) {
                    beat();
                    continue;
                }
                if (g_stop_requested.load(std::memory_order_relaxed)) return;
                report_gpu_failure(ctx.failures, gi, devices[gi].device_name);
                return;
            }
            const auto batch_end = std::chrono::steady_clock::now();
            const double busy_seconds = std::chrono::duration<double>(batch_end - batch_start).count();
            beat();

            current_batch = effective_intensity >= 100
                                 ? full_intensity_gpu_batch(dispatched_batch, busy_seconds, kMaxBatch, kProgpowGroupSize)
                                 : gpu_adaptive_throttle_step(effective_intensity, dispatched_batch, busy_seconds,
                                                               overhead_model, idle);

            ctx.total_hashes[gi].fetch_add(dispatched_batch, std::memory_order_relaxed);
            nonce = dispatch.start + dispatched_batch;

            for (const auto& candidate : candidates) {
                const ProgpowResult verified =
                    mining_hash(opts.algo, ctx.context, local_job.height, local_job.header_hash, candidate.nonce);
                if (ethash_hash_meets_boundary(verified.final_hash, local_job.boundary)) {
                    if (client.submit_share(local_job, candidate.nonce, verified.mix_hash, static_cast<unsigned>(gi)))
                        ctx.shares_found[gi].fetch_add(1, std::memory_order_relaxed);
                }
            }
            beat();

            const auto now = std::chrono::steady_clock::now();
            if (now - last_thermal_check >= kThermalPollInterval) {
                last_thermal_check = now;
                if (!thermal_check_ok(ctx, gi, thermal_throttling, effective_intensity, last_throttle_log)) {
                    report_gpu_failure(ctx.failures, gi, devices[gi].device_name);
                    return;
                }
                beat();
            }

            if (now - last_report >= std::chrono::seconds(10)) {
                const uint64_t now_total = ctx.total_hashes[gi].load(std::memory_order_relaxed);
                const double instant_hps = static_cast<double>(now_total - last_total) /
                                            std::chrono::duration<double>(now - last_report).count();
                const double avg_hps = static_cast<double>(now_total) /
                                        std::chrono::duration<double>(now - ctx.mining_start).count();
                const double pool_hps =
                    static_cast<double>(client.shares_accepted_for_agent(static_cast<unsigned>(gi))) *
                    expected_hashes_per_share(client.current_job().boundary) /
                    std::chrono::duration<double>(now - ctx.mining_start).count();

                std::string block;
                if (opts.hwinfo) {
                    if (const auto telemetry = query_gpu_telemetry(*ctx.miners[gi])) {
                        {
                            const std::string prog_cfg = uses_progpow_kernel(opts.algo)
                                                              ? "p" + std::to_string(local_period)
                                                              : "e" + std::to_string(ctx.epoch);
                            block += format_hw_telemetry_line(ctx.ownership.device_for(gi).device_index, *telemetry,
                                                               prog_cfg);
                        }
                    }
                }
                block += format_hashrate_block(("gpu" + std::to_string(gi)).c_str(), instant_hps, avg_hps, pool_hps);
                if (thermal_throttling) {
                    block += std::string(kAnsiRed) + "  thermal throttle active: intensity " +
                             std::to_string(effective_intensity) + "% (configured " +
                             std::to_string(opts.intensity) + "%)" + kAnsiReset + "\n";
                }
                if (effective_intensity < 100) {
                    char batch_line[256];
                    std::snprintf(batch_line, sizeof(batch_line),
                                  "batch=%llu (%.2fms) floor=%.0f ceiling=%.0f target_burst=%.2fms\n",
                                  static_cast<unsigned long long>(dispatched_batch), busy_seconds * 1000.0,
                                  overhead_model.natural_floor(static_cast<double>(kFallbackBatch)),
                                  gpu_batch_ceiling_for_intensity(effective_intensity),
                                  gpu_target_busy_seconds(effective_intensity) * 1000.0);
                    block += batch_line;
                }
                {
                    std::lock_guard<std::mutex> lock(ctx.status_mutex);
                    ctx.status_lines[gi] = block;
                }
                last_total = now_total;
                last_report = now;
            }
        }
    } catch (const OperationCancelled&) {
    } catch (const std::exception& e) {
        ConsoleOutput::instance().log_error(std::string(kAnsiRed) + "gpu" + std::to_string(gi) +
                                             " dispatcher thread crashed: " + e.what() + kAnsiReset);
        error_ping(ctx.opts);
        report_gpu_failure(ctx.failures, gi, ctx.devices[gi].device_name);
    } catch (...) {
        ConsoleOutput::instance().log_error(std::string(kAnsiRed) + "gpu" + std::to_string(gi) +
                                             " dispatcher thread crashed with an unknown exception" + kAnsiReset);
        error_ping(ctx.opts);
        report_gpu_failure(ctx.failures, gi, ctx.devices[gi].device_name);
    }
}

void check_gpu_stalls(const std::vector<GpuDeviceInfo>& devices, GpuFailureTracker& failures,
                       const std::vector<std::atomic<int64_t>>& heartbeat_ms, std::vector<bool>& warned, int64_t now_ms) {
    check_gpu_heartbeats(
        heartbeat_ms, now_ms, [&](size_t gi) { return failures.is_failed(gi); },
        [&](size_t gi) { return devices[gi].device_name; }, warned);
}

int run_gpu_path(const CliOptions& opts) {
    const auto all_devices = enumerate_devices_for(opts);
    const auto selection = select_gpu_devices(all_devices, opts.gpu_devices);
    if (!selection.error.empty()) {
        print_gpu_runtime_notes(opts);
        std::fprintf(stderr, "%s%s%s\n", kAnsiRed, selection.error.c_str(), kAnsiReset);
        return 1;
    }
    const std::vector<GpuDeviceInfo>& devices = selection.devices;
    for (const auto& d : devices) std::printf("Using GPU: %s / %s\n", d.platform_name.c_str(), d.device_name.c_str());
    std::printf("\n");

    std::vector<std::unique_ptr<IGpuMiner>> miners;
    miners.reserve(devices.size());
    try {
        for (const auto& d : devices) {
            auto m = create_gpu_miner(d);
            m->set_algo(gpu_algo_for(opts.algo));
            miners.push_back(std::move(m));
        }
    } catch (const std::exception& e) {
        std::fprintf(stderr, "%sFailed to initialize GPU: %s%s\n", kAnsiRed, e.what(), kAnsiReset);
        error_ping(opts);
        return 1;
    }

    if (opts.hwinfo) {
        for (auto& m : miners) {
            query_gpu_telemetry(*m);
        }
    }

    if (uses_progpow_kernel(opts.algo)) {
        if (!run_gpu_self_tests(miners, opts.algo)) return 1;
    } else {
        std::printf(
            "Note: correctness for %s is verified by the %s_test/\n"
            "opencl_etchash_test ctest targets, not by a startup self-test here.\n\n",
            algo_name(opts.algo), algo_name(opts.algo));
    }

    if (opts.benchmark_only) {
        try {
            return run_multi_gpu_benchmark(opts, devices, miners);
        } catch (const std::exception& e) {
            std::fprintf(stderr, "%sGPU benchmark error: %s%s\n", kAnsiRed, e.what(), kAnsiReset);
            error_ping(opts);
            return 1;
        }
    }

    std::unique_ptr<IWorkSource> work_source = connect_work_source(opts);
    if (!work_source) return 1;
    IWorkSource& client = *work_source;

    std::printf("Waiting for the first job from the pool...\n");
    StratumJob job;
    if (!client.wait_for_first_job(job, std::chrono::seconds(30))) {
        std::fprintf(stderr, "%sTimed out waiting for a job from the pool.%s\n", kAnsiRed, kAnsiReset);
        client.disconnect();
        return 1;
    }

    install_stop_handler();
    warn_if_thermal_protection_unavailable(devices, miners);

    std::printf("Mining on %zu GPU(s) (--intensity %d%%). Press Ctrl+C to stop.\n", devices.size(), opts.intensity);
    if (uses_progpow_kernel(opts.algo)) {
        std::printf(
            "Note: the search kernel uses a 16-lane cooperative work-group design with an\n"
            "L1-cache preload, same approach as production miners. Further per-hardware\n"
            "tuning (work-group size, etc.) is still possible headroom.\n");
    } else {
        std::printf("Note: the %s search kernel is one hash per work-item (no lane cooperation needed).\n",
                    algo_name(opts.algo));
    }
    std::printf(
        "Note: below --intensity 100, batch size self-tunes toward short, frequent GPU\n"
        "bursts instead of one big burst + a long sleep, so a game running alongside\n"
        "shouldn't stutter -- see \"batch=\" in the status lines below.\n"
        "Note: the first \"gpu0:\" reading below includes DAG build/kernel compile time,\n"
        "so it can look very low -- wait for the 3rd-4th reading of each for a stable\n"
        "MH/s number.\n\n");

    JobEpochWatchdog epoch_watchdog;
    SharedEpochResolutionCache epoch_resolution_cache;

    GpuOwnershipTable ownership(devices);
    GpuFailureTracker failures(devices.size(),
                               opts.parallel_cpu_session ? GpuLossPolicy::EndGpuSession : GpuLossPolicy::StopSession);

    std::vector<std::atomic<uint64_t>> gpu_total_hashes(devices.size());
    std::vector<std::atomic<uint64_t>> gpu_shares_found(devices.size());
    std::vector<std::string> gpu_status_lines(devices.size());
    std::mutex status_lines_mutex;
    std::vector<std::atomic<int64_t>> gpu_heartbeat_ms(devices.size());
    std::vector<bool> gpu_stall_warned(devices.size(), false);
    std::atomic<bool> fatal_error{false};
    const auto mining_start = std::chrono::steady_clock::now();

    const auto session_exit_code = [&]() {
        return (fatal_error.load(std::memory_order_relaxed) || failures.any_failed()) ? 1 : 0;
    };
    GpuStallMonitor stall_monitor(gpu_heartbeat_ms, steady_now_ms, std::chrono::milliseconds(200), [&](int64_t now_ms) {
        check_gpu_stalls(devices, failures, gpu_heartbeat_ms, gpu_stall_warned, now_ms);
    });

    while (!g_stop_requested.load(std::memory_order_relaxed)) {
        int epoch = -1;
        if (!wait_for_resolvable_job(client, opts.algo, job, epoch, epoch_watchdog, g_stop_requested)) {
            client.disconnect();
            return session_exit_code();
        }
        ConsoleOutput::instance().log_line("Building epoch " + std::to_string(epoch) + " context + GPU DAG(s) (job height " +
                                            std::to_string(job.height) + ")...");
        EpochContext context;
        try {
            context = build_mining_context(opts.algo, epoch);
            build_epoch_on_all_gpus(miners, devices, failures, context, epoch, opts, fatal_error, gpu_heartbeat_ms);
        } catch (const OperationCancelled&) {
            client.disconnect();
            return session_exit_code();
        } catch (const std::exception& e) {
            ConsoleOutput::instance().log_error(std::string(kAnsiRed) + "epoch build failed: " + e.what() + kAnsiReset);
            error_ping(opts);
            fatal_error.store(true, std::memory_order_relaxed);
            client.disconnect();
            return session_exit_code();
        }

        std::atomic<bool> epoch_changed{false};

        GpuDispatchContext dispatch_ctx{opts,
                                        client,
                                        devices,
                                        miners,
                                        ownership,
                                        failures,
                                        epoch_resolution_cache,
                                        context,
                                        epoch,
                                        job,
                                        epoch_changed,
                                        0u,
                                        gpu_total_hashes,
                                        gpu_shares_found,
                                        gpu_status_lines,
                                        status_lines_mutex,
                                        gpu_heartbeat_ms,
                                        mining_start};
        JoiningWorkers gpu_threads([&] { epoch_changed.store(true); });
        gpu_threads.reserve(devices.size());
        for (size_t gi = 0; gi < devices.size(); ++gi) {
            if (failures.is_failed(gi)) continue;
            gpu_heartbeat_ms[gi].store(steady_now_ms(), std::memory_order_relaxed);
            gpu_threads.emplace_back([&dispatch_ctx, gi]() { run_gpu_dispatcher(dispatch_ctx, gi); });
        }

        uint64_t last_combined_total = 0;
        for (const auto& counter : gpu_total_hashes)
            last_combined_total += counter.load(std::memory_order_relaxed);
        auto last_report = std::chrono::steady_clock::now();
        bool last_link = true;
        while (!g_stop_requested.load(std::memory_order_relaxed) && !epoch_changed.load(std::memory_order_relaxed) &&
               !failures.all_failed()) {
            interruptible_sleep(std::chrono::milliseconds(200), [&] {
                return g_stop_requested.load(std::memory_order_relaxed) || epoch_changed.load(std::memory_order_relaxed);
            });
            const bool link = client.pool_link_up();
            if (link != last_link) {
                last_link = link;
                ConsoleOutput::instance().log_line(link ? "Pool link is back: mining resumes."
                                                        : "No pool for 5 s: mining paused until it reconnects.");
            }

            const auto now = std::chrono::steady_clock::now();
            if (now - last_report < std::chrono::seconds(10)) continue;

            const StratumJob status_job = client.current_job();

            uint64_t combined_total = 0;
            uint64_t combined_shares = 0;
            for (size_t gi = 0; gi < devices.size(); ++gi) {
                combined_total += gpu_total_hashes[gi].load(std::memory_order_relaxed);
                combined_shares += gpu_shares_found[gi].load(std::memory_order_relaxed);
            }

            const std::vector<bool> failed_now = failures.failed_snapshot();
            std::string block = "[status]\n";
            {
                std::lock_guard<std::mutex> lock(status_lines_mutex);
                for (size_t gi = 0; gi < gpu_status_lines.size(); ++gi) {
                    if (gi < failed_now.size() && failed_now[gi]) {
                        block += std::string(kAnsiRed) + "gpu" + std::to_string(gi) + ": FAILED (out of service)" +
                                 kAnsiReset + "\n";
                    } else {
                        block += gpu_status_lines[gi];
                    }
                }
            }
            if (devices.size() > 1) {
                const double instant_hps = static_cast<double>(combined_total - last_combined_total) /
                                            std::chrono::duration<double>(now - last_report).count();
                const double avg_hps =
                    static_cast<double>(combined_total) / std::chrono::duration<double>(now - mining_start).count();
                const double pool_hps = static_cast<double>(client.shares_accepted()) *
                                         expected_hashes_per_share(status_job.boundary) /
                                         std::chrono::duration<double>(now - mining_start).count();
                block += format_hashrate_block("total", instant_hps, avg_hps, pool_hps);
            }
            char shares_line[320];
            std::snprintf(shares_line, sizeof(shares_line),
                          "%llu submitted / %llu accepted / %llu rejected, job %s height %d\n",
                          static_cast<unsigned long long>(combined_shares),
                          static_cast<unsigned long long>(client.shares_accepted()),
                          static_cast<unsigned long long>(client.shares_rejected()),
                          sanitize_for_console(status_job.job_id).c_str(), status_job.height);
            block += format_share_expectation(status_job.boundary,
                                              static_cast<double>(combined_total - last_combined_total) /
                                                  std::chrono::duration<double>(now - last_report).count());
            block += shares_line;
            ConsoleOutput::instance().set_status(block);
            last_combined_total = combined_total;
            last_report = now;
        }

        for (auto& t : gpu_threads) t.join();
        for (auto& heartbeat : gpu_heartbeat_ms) heartbeat.store(0, std::memory_order_relaxed);

        if (g_stop_requested.load(std::memory_order_relaxed) || failures.all_failed()) break;
        job = client.current_job();
    }

    ConsoleOutput::instance().log_line("Stopping...");
    client.disconnect();
    return session_exit_code();
}

int run_both_path(const CliOptions& opts) {
    const auto all_devices = enumerate_devices_for(opts);
    const auto selection = select_gpu_devices(all_devices, opts.gpu_devices);
    if (!selection.error.empty()) {
        print_gpu_runtime_notes(opts);
        std::fprintf(stderr, "%s%s%s\n", kAnsiRed, selection.error.c_str(), kAnsiReset);
        return 1;
    }
    const std::vector<GpuDeviceInfo>& devices = selection.devices;
    for (const auto& d : devices) std::printf("Using GPU: %s / %s\n", d.platform_name.c_str(), d.device_name.c_str());
    std::printf("\n");

    std::vector<std::unique_ptr<IGpuMiner>> miners;
    miners.reserve(devices.size());
    try {
        for (const auto& d : devices) {
            auto m = create_gpu_miner(d);
            m->set_algo(gpu_algo_for(opts.algo));
            miners.push_back(std::move(m));
        }
    } catch (const std::exception& e) {
        std::fprintf(stderr, "%sFailed to initialize GPU: %s%s\n", kAnsiRed, e.what(), kAnsiReset);
        error_ping(opts);
        return 1;
    }

    if (opts.hwinfo) {
        for (auto& m : miners) {
            query_gpu_telemetry(*m);
        }
    }

    if (uses_progpow_kernel(opts.algo)) {
        if (!run_gpu_self_tests(miners, opts.algo)) return 1;
    } else {
        std::printf(
            "Note: correctness for %s is verified by the %s_test/\n"
            "opencl_etchash_test ctest targets, not by a startup self-test here.\n\n",
            algo_name(opts.algo), algo_name(opts.algo));
    }

    if (opts.benchmark_only) {
        try {
            return run_multi_gpu_benchmark(opts, devices, miners);
        } catch (const std::exception& e) {
            std::fprintf(stderr, "%sGPU benchmark error: %s%s\n", kAnsiRed, e.what(), kAnsiReset);
            error_ping(opts);
            return 1;
        }
    }

    std::unique_ptr<IWorkSource> work_source = connect_work_source(opts);
    if (!work_source) return 1;
    IWorkSource& client = *work_source;

    std::printf("Waiting for the first job from the pool...\n");
    StratumJob job;
    if (!client.wait_for_first_job(job, std::chrono::seconds(30))) {
        std::fprintf(stderr, "%sTimed out waiting for a job from the pool.%s\n", kAnsiRed, kAnsiReset);
        client.disconnect();
        return 1;
    }

    install_stop_handler();
    warn_if_thermal_protection_unavailable(devices, miners);

    const unsigned cpu_threads = cpu_threads_for_options(opts);
    std::printf("Mining on %zu GPU(s) + CPU (%u CPU thread(s), --intensity %d%%). Press Ctrl+C to stop.\n",
                devices.size(), cpu_threads, opts.intensity);
    std::printf(
        "Note: below --intensity 100, GPU batch size self-tunes toward short,\n"
        "frequent bursts instead of one big burst + a long sleep, so a game running\n"
        "alongside shouldn't stutter -- see \"batch=\" in the status lines below.\n"
        "Note: the first \"cpu:\"/\"gpu0:\" readings below include epoch/DAG build time,\n"
        "so they can look very low -- wait for the 3rd-4th reading of each for a\n"
        "stable MH/s number.\n\n");

    std::atomic<uint64_t> cpu_total_hashes{0};
    std::atomic<uint64_t> cpu_shares_found{0};
    std::vector<std::atomic<uint64_t>> gpu_total_hashes(devices.size());
    std::vector<std::atomic<uint64_t>> gpu_shares_found(devices.size());
    std::vector<std::string> gpu_status_lines(devices.size());
    std::mutex status_lines_mutex;
    std::vector<std::atomic<int64_t>> gpu_heartbeat_ms(devices.size());
    std::vector<bool> gpu_stall_warned(devices.size(), false);
    const auto mining_start = std::chrono::steady_clock::now();
    std::atomic<bool> fatal_error{false};
    JobEpochWatchdog epoch_watchdog;
    SharedEpochResolutionCache epoch_resolution_cache;

    GpuOwnershipTable ownership(devices);
    GpuFailureTracker failures(devices.size(), GpuLossPolicy::CpuContinues);

    const auto session_exit_code = [&]() {
        return (fatal_error.load(std::memory_order_relaxed) || failures.any_failed()) ? 1 : 0;
    };
    GpuStallMonitor stall_monitor(gpu_heartbeat_ms, steady_now_ms, std::chrono::milliseconds(200), [&](int64_t now_ms) {
        check_gpu_stalls(devices, failures, gpu_heartbeat_ms, gpu_stall_warned, now_ms);
    });

    while (!g_stop_requested.load(std::memory_order_relaxed)) {
        int epoch = -1;
        if (!wait_for_resolvable_job(client, opts.algo, job, epoch, epoch_watchdog, g_stop_requested)) {
            client.disconnect();
            return session_exit_code();
        }
        ConsoleOutput::instance().log_line("Building epoch " + std::to_string(epoch) + " context + GPU DAG(s) (job height " +
                                            std::to_string(job.height) + ")...");
        EpochContext context;
        try {
            context = build_mining_context(opts.algo, epoch);
            build_epoch_on_all_gpus(miners, devices, failures, context, epoch, opts, fatal_error, gpu_heartbeat_ms);
        } catch (const OperationCancelled&) {
            client.disconnect();
            return session_exit_code();
        } catch (const std::exception& e) {
            ConsoleOutput::instance().log_error(std::string(kAnsiRed) + "epoch build failed: " + e.what() + kAnsiReset);
            error_ping(opts);
            fatal_error.store(true, std::memory_order_relaxed);
            client.disconnect();
            return session_exit_code();
        }

        const auto cpu_miner = make_cpu_miner(opts, context);
        std::atomic<bool> epoch_changed{false};
        std::atomic<unsigned> active_cpu_workers{cpu_threads};
        JoiningWorkers workers([&] { epoch_changed.store(true); });
        workers.reserve(cpu_threads);

        for (unsigned t = 0; t < cpu_threads; ++t) {
            workers.emplace_back([&, t]() {
                struct Completion { std::atomic<unsigned>& active; ~Completion() { active.fetch_sub(1); } } completion{active_cpu_workers};
                try {
                    StratumJob local_job = job;
                    NonceRange range = agent_nonce_range(client, static_cast<unsigned>(devices.size()), cpu_threads,
                                                          static_cast<unsigned>(t + devices.size()));
                    uint64_t nonce = range.base;
                    uint64_t last_exhaustion_warning = 0;
                    uint64_t last_clean_signal = client.clean_job_signal();

                    while (!g_stop_requested.load(std::memory_order_relaxed) &&
                           !epoch_changed.load(std::memory_order_relaxed)) {
                        if (!client.pool_link_up()) {
                            interruptible_sleep(std::chrono::milliseconds(250), [&] {
                                return g_stop_requested.load(std::memory_order_relaxed) ||
                                       epoch_changed.load(std::memory_order_relaxed) || client.pool_link_up();
                            });
                            continue;
                        }
                        const uint64_t current_clean_signal = client.clean_job_signal();
                        if (opts.cpu_mode == CpuMode::Light || (nonce & 0xFF) == 0 ||
                            nonce - range.base >= range.size || current_clean_signal != last_clean_signal) {
                            last_clean_signal = current_clean_signal;
                            const StratumJob latest = client.current_job();
                            if (latest.sequence != local_job.sequence) {
                                if (epoch_resolution_cache.resolve(opts.algo, latest) != epoch) {
                                    epoch_changed.store(true, std::memory_order_relaxed);
                                    break;
                                }
                                const bool fresh = job_starts_new_search_space(local_job, latest);
                                const NonceRange previous_range = range;
                                local_job = latest;
                                range = agent_nonce_range(client, static_cast<unsigned>(devices.size()), cpu_threads,
                                                           static_cast<unsigned>(t + devices.size()));
                                if (fresh || range.base != previous_range.base || range.size != previous_range.size) nonce = range.base;
                            }
                        }

                        if (next_nonce_dispatch(nonce, range, 1, 1).exhausted) {
                            warn_nonce_range_exhausted(("cpu thread " + std::to_string(t)).c_str(), local_job.sequence,
                                                      last_exhaustion_warning);
                            std::this_thread::sleep_for(std::chrono::milliseconds(50));
                            continue;
                        }

                        const ProgpowResult r =
                            cpu_miner.hash(local_job.height, local_job.header_hash, nonce);
                        cpu_total_hashes.fetch_add(1, std::memory_order_relaxed);

                        if (ethash_hash_meets_boundary(r.final_hash, local_job.boundary)) {
                            if (client.submit_share(local_job, nonce, r.mix_hash, static_cast<unsigned>(t + devices.size())))
                                cpu_shares_found.fetch_add(1, std::memory_order_relaxed);
                        }

                        ++nonce;
                    }
                } catch (const OperationCancelled&) {
                } catch (const std::exception& e) {
                    fatal_error.store(true);
                    ConsoleOutput::instance().log_error(std::string(kAnsiRed) + "CPU worker thread " +
                                                        std::to_string(t) + " crashed: " + e.what() +
                                                        " -- this thread stopped, others keep running" + kAnsiReset);
                    error_ping(opts);
                } catch (...) {
                    fatal_error.store(true);
                    ConsoleOutput::instance().log_error(
                        std::string(kAnsiRed) + "CPU worker thread " + std::to_string(t) +
                        " crashed with an unknown exception -- this thread stopped, others keep running" + kAnsiReset);
                    error_ping(opts);
                }
            });
        }

        GpuDispatchContext dispatch_ctx{opts,
                                        client,
                                        devices,
                                        miners,
                                        ownership,
                                        failures,
                                        epoch_resolution_cache,
                                        context,
                                        epoch,
                                        job,
                                        epoch_changed,
                                        cpu_threads,
                                        gpu_total_hashes,
                                        gpu_shares_found,
                                        gpu_status_lines,
                                        status_lines_mutex,
                                        gpu_heartbeat_ms,
                                        mining_start};
        JoiningWorkers gpu_threads([&] { epoch_changed.store(true); });
        gpu_threads.reserve(devices.size());
        for (size_t gi = 0; gi < devices.size(); ++gi) {
            if (failures.is_failed(gi)) continue;
            gpu_heartbeat_ms[gi].store(steady_now_ms(), std::memory_order_relaxed);
            gpu_threads.emplace_back([&dispatch_ctx, gi]() { run_gpu_dispatcher(dispatch_ctx, gi); });
        }

        uint64_t last_cpu_total = cpu_total_hashes.load(std::memory_order_relaxed);
        uint64_t last_combined_gpu_total = 0;
        for (const auto& counter : gpu_total_hashes)
            last_combined_gpu_total += counter.load(std::memory_order_relaxed);
        auto last_report = std::chrono::steady_clock::now();
        bool last_link = true;
        while (!g_stop_requested.load(std::memory_order_relaxed) && !epoch_changed.load(std::memory_order_relaxed)) {
            interruptible_sleep(std::chrono::milliseconds(200), [&] {
                return g_stop_requested.load(std::memory_order_relaxed) || epoch_changed.load(std::memory_order_relaxed);
            });
            const bool link = client.pool_link_up();
            if (link != last_link) {
                last_link = link;
                ConsoleOutput::instance().log_line(link ? "Pool link is back: mining resumes."
                                                        : "No pool for 5 s: mining paused until it reconnects.");
            }
            if (active_cpu_workers.load() == 0 && !epoch_changed.load() && !g_stop_requested.load()) {
                const auto dead = failures.failed_snapshot();
                if (std::all_of(dead.begin(), dead.end(), [](bool failed) { return failed; })) {
                    ConsoleOutput::instance().log_error("All CPU and GPU workers stopped; ending failed session.");
                    fatal_error.store(true);
                    g_stop_requested.store(true);
                    break;
                }
            }

            const auto now = std::chrono::steady_clock::now();
            if (now - last_report < std::chrono::seconds(10)) continue;

            const StratumJob status_job = client.current_job();

            const uint64_t now_cpu_total = cpu_total_hashes.load(std::memory_order_relaxed);
            const uint64_t now_cpu_shares = cpu_shares_found.load(std::memory_order_relaxed);
            uint64_t combined_gpu_total = 0;
            uint64_t combined_gpu_shares = 0;
            uint64_t combined_gpu_accepted = 0;
            for (size_t gi = 0; gi < devices.size(); ++gi) {
                combined_gpu_total += gpu_total_hashes[gi].load(std::memory_order_relaxed);
                combined_gpu_shares += gpu_shares_found[gi].load(std::memory_order_relaxed);
                combined_gpu_accepted += client.shares_accepted_for_agent(static_cast<unsigned>(gi));
            }
            const uint64_t now_cpu_accepted =
                client.shares_accepted() >= combined_gpu_accepted ? client.shares_accepted() - combined_gpu_accepted : 0;

            const double cpu_instant_hps = static_cast<double>(now_cpu_total - last_cpu_total) /
                                            std::chrono::duration<double>(now - last_report).count();
            const double cpu_avg_hps =
                static_cast<double>(now_cpu_total) / std::chrono::duration<double>(now - mining_start).count();
            const double cpu_pool_hps = static_cast<double>(now_cpu_accepted) *
                                         expected_hashes_per_share(status_job.boundary) /
                                         std::chrono::duration<double>(now - mining_start).count();

            const std::vector<bool> failed_now = failures.failed_snapshot();
            std::string block = "[status]\n";
            block += format_hashrate_block("cpu", cpu_instant_hps, cpu_avg_hps, cpu_pool_hps);
            {
                std::lock_guard<std::mutex> lock(status_lines_mutex);
                for (size_t gi = 0; gi < gpu_status_lines.size(); ++gi) {
                    if (gi < failed_now.size() && failed_now[gi]) {
                        block += std::string(kAnsiRed) + "gpu" + std::to_string(gi) + ": FAILED (out of service)" +
                                 kAnsiReset + "\n";
                    } else {
                        block += gpu_status_lines[gi];
                    }
                }
            }
            if (devices.size() > 1) {
                const double gpu_instant_hps = static_cast<double>(combined_gpu_total - last_combined_gpu_total) /
                                                std::chrono::duration<double>(now - last_report).count();
                const double gpu_avg_hps = static_cast<double>(combined_gpu_total) /
                                            std::chrono::duration<double>(now - mining_start).count();
                const double gpu_pool_hps = static_cast<double>(combined_gpu_accepted) *
                                             expected_hashes_per_share(status_job.boundary) /
                                             std::chrono::duration<double>(now - mining_start).count();
                block += format_hashrate_block("gpu_total", gpu_instant_hps, gpu_avg_hps, gpu_pool_hps);
            }
            char shares_line[320];
            std::snprintf(shares_line, sizeof(shares_line),
                          "%llu submitted (cpu+gpu) / %llu accepted / %llu rejected, job %s height %d\n",
                          static_cast<unsigned long long>(now_cpu_shares + combined_gpu_shares),
                          static_cast<unsigned long long>(client.shares_accepted()),
                          static_cast<unsigned long long>(client.shares_rejected()),
                          sanitize_for_console(status_job.job_id).c_str(), status_job.height);
            block += format_share_expectation(
                status_job.boundary,
                static_cast<double>((now_cpu_total - last_cpu_total) + (combined_gpu_total - last_combined_gpu_total)) /
                    std::chrono::duration<double>(now - last_report).count());
            block += shares_line;
            ConsoleOutput::instance().set_status(block);

            last_cpu_total = now_cpu_total;
            last_combined_gpu_total = combined_gpu_total;
            last_report = now;
        }

        for (auto& w : workers) w.join();
        for (auto& t : gpu_threads) t.join();
        for (auto& heartbeat : gpu_heartbeat_ms) heartbeat.store(0, std::memory_order_relaxed);

        if (g_stop_requested.load(std::memory_order_relaxed)) break;
        job = client.current_job();
    }

    ConsoleOutput::instance().log_line("Stopping...");
    client.disconnect();
    return session_exit_code();
}

#if defined(FLOPPA_HAVE_RANDOMX)
int run_randomx_path(const CliOptions& opts) {
    std::printf("%s", cpu_description(detect_cpu()).c_str());
    unsigned threads = cpu_threads_for_options(opts);
    CpuAffinity affinity = opts.cpu_affinity;
    const bool full = opts.cpu_mode == CpuMode::Full;
    const uint64_t budget = static_cast<uint64_t>(opts.cpu_memory_limit_mib) * 1048576;
    if (opts.cpu_tune != CpuTuneMode::Off) {
        const CpuInfo cpu = detect_cpu();
        const std::string cache_path = default_cpu_tune_cache_path();
        const std::string key = cpu_tune_cache_key(cpu, "randomx", full, opts.cpu_tune);
        CpuTuneCandidate cached;
        if (!opts.benchmark_only && load_cpu_tune(cache_path, key, cached)) {
            threads = cpu.logical_cores ? (std::min)(cached.threads, cpu.logical_cores) : cached.threads;
            affinity = cached.affinity;
            std::printf("CPU tuning (%s): stored result -- %u thread(s), affinity %s (%s).\n",
                        cpu_tune_mode_name(opts.cpu_tune), threads, cpu_affinity_name(affinity), cache_path.c_str());
        } else if (opts.allow_cpu_tune_measurement) {
            RandomxBenchmarkConfig tune;
            tune.full_dataset = full;
            tune.memory_budget_bytes = budget;
            tune.seconds = opts.benchmark_only ? opts.benchmark_seconds : 6;
            tune.warmup_seconds = opts.benchmark_only ? opts.benchmark_warmup : 2;
            const RandomxTuneResult result =
                tune_randomx_cpu(tune, opts.cpu_tune, static_cast<unsigned>(opts.cpu_reserve_threads),
                                 cpu_threads_for_options(opts), g_stop_requested);
            if (g_stop_requested.load()) return 0;
            if (!result.completed) return 1;
            threads = result.measurements[result.best].candidate.threads;
            affinity = result.measurements[result.best].candidate.affinity;
            if (store_cpu_tune(cache_path, key, result.measurements, result.best))
                std::printf("CPU tuning result stored in %s\n", cache_path.c_str());
            else
                std::printf("%sCPU tuning result could not be stored; it will be measured again next time.%s\n", kAnsiRed,
                            kAnsiReset);
        } else {
            std::printf("%sCPU tuning (%s): no stored result for this CPU and miner version. The CPU session of a "
                        "dual-mining process does not measure while the GPU session starts; run once "
                        "\"floppaminer --benchmark randomx --device cpu --cpu-tune %s\". Using automatic threads.%s\n",
                        kAnsiRed, cpu_tune_mode_name(opts.cpu_tune), cpu_tune_mode_name(opts.cpu_tune), kAnsiReset);
        }
    }
    std::printf("RandomX: %s, %u worker thread(s) below normal priority, %d logical CPU(s) reserved, memory limit %d MiB.\n",
                full ? "full memory (2336 MiB dataset + cache)" : "light memory (256 MiB cache)", threads,
                opts.cpu_reserve_threads, opts.cpu_memory_limit_mib);
    if (!full)
        std::printf("%sLight mode is much slower than full mode; full needs --cpu-memory-limit 2336 or more.%s\n", kAnsiRed,
                    kAnsiReset);
    print_cpu_thermal_status(opts);
    if (opts.benchmark_only) {
        RandomxBenchmarkConfig config;
        config.full_dataset = full;
        config.threads = threads;
        config.memory_budget_bytes = budget;
        config.runs = opts.benchmark_runs;
        config.seconds = opts.benchmark_seconds;
        config.warmup_seconds = opts.benchmark_warmup;
        config.affinity = affinity;
        return run_randomx_benchmark(config, g_stop_requested);
    }
    install_stop_handler();
    RandomxSessionConfig config;
    config.label = "cpu";
    config.endpoints = stratum_endpoints_from_pools(opts.pools);
    config.login = opts.wallet;
    config.password = opts.password;
    config.full_dataset = full;
    config.threads = threads;
    config.memory_budget_bytes = budget;
    config.affinity = affinity;
    return run_randomx_pool_session(config, g_stop_requested);
}
#endif

#if defined(FLOPPA_HAVE_POW_GPU)
int run_pow_gpu_path(const CliOptions& opts) {
    const AlgoFamily family = algorithm_for(opts.algo).metadata.family;
    const PowAlgorithm algorithm = family == AlgoFamily::Autolykos ? PowAlgorithm::Autolykos2
                                   : family == AlgoFamily::FishHash ? PowAlgorithm::FishHash
                                   : family == AlgoFamily::KHeavyHash ? PowAlgorithm::KHeavyHash
                                   : family == AlgoFamily::Alephium ? PowAlgorithm::Alephium
                                   : family == AlgoFamily::Sha256d ? PowAlgorithm::Sha256d
                                                                      : PowAlgorithm::NexaPow;
    const auto all_devices = enumerate_devices_for(opts);
    const auto selection = select_gpu_devices(all_devices, opts.gpu_devices);
    if (!selection.error.empty()) {
        print_gpu_runtime_notes(opts);
        std::fprintf(stderr, "%s%s%s\n", kAnsiRed, selection.error.c_str(), kAnsiReset);
        return 1;
    }
    for (const auto& d : selection.devices) std::printf("Using GPU: %s / %s\n", d.platform_name.c_str(), d.device_name.c_str());
    std::printf("\n");
    if (opts.benchmark_only) {
        PowGpuBenchmarkConfig config;
        config.algorithm = algorithm;
        config.devices = selection.devices;
        config.runs = opts.benchmark_runs;
        config.seconds = opts.benchmark_seconds;
        config.warmup_seconds = opts.benchmark_warmup;
        config.intensity = opts.intensity;
        config.hwinfo = opts.hwinfo;
        config.temp_limit_edge_c = opts.temp_limit_edge_c;
        config.temp_limit_hotspot_c = opts.temp_limit_hotspot_c;
        config.temp_limit_mem_c = opts.temp_limit_mem_c;
        config.temp_shutdown_margin_c = opts.temp_shutdown_margin_c;
        return run_pow_gpu_benchmark(config, g_stop_requested);
    }
    install_stop_handler();
    PowGpuSessionConfig config;
    config.algorithm = algorithm;
    config.label = "gpu";
    config.devices = selection.devices;
    config.endpoints = stratum_endpoints_from_pools(opts.pools);
    config.login = opts.wallet;
    config.password = opts.password;
    config.intensity = opts.intensity;
    config.hwinfo = opts.hwinfo;
    config.temp_limit_edge_c = opts.temp_limit_edge_c;
    config.temp_limit_hotspot_c = opts.temp_limit_hotspot_c;
    config.temp_limit_mem_c = opts.temp_limit_mem_c;
    config.temp_shutdown_margin_c = opts.temp_shutdown_margin_c;
    return run_pow_gpu_pool_session(config, g_stop_requested);
}
#endif

int run_verus_path(const CliOptions& opts) {
    std::printf("%s", cpu_description(detect_cpu()).c_str());
    const unsigned threads = cpu_threads_for_options(opts);
    std::printf("VerusHash 2.2: %u worker thread(s) below normal priority, %d logical CPU(s) reserved; %s "
                "implementation, no dataset.\n",
                threads, opts.cpu_reserve_threads, VerusHasherV2_2().implementation_name());
    print_cpu_thermal_status(opts);
    if (opts.benchmark_only) {
        VerusBenchmarkConfig config;
        config.threads = threads;
        config.runs = opts.benchmark_runs;
        config.seconds = opts.benchmark_seconds;
        config.warmup_seconds = opts.benchmark_warmup;
        config.affinity = opts.cpu_affinity;
        return run_verus_benchmark(config, g_stop_requested);
    }
    install_stop_handler();
    VerusSessionConfig config;
    config.label = "cpu";
    config.endpoints = stratum_endpoints_from_pools(opts.pools);
    config.login = opts.wallet;
    config.password = opts.password;
    config.threads = threads;
    config.affinity = opts.cpu_affinity;
    return run_verus_pool_session(config, g_stop_requested);
}

int run_xelis_path(const CliOptions& opts) {
    std::printf("%s", cpu_description(detect_cpu()).c_str());
    const unsigned threads = cpu_threads_for_options(opts);
    std::printf("XelisHash v3: %u worker thread(s) below normal priority, %d logical CPU(s) reserved; 531 KiB scratchpad per "
                "thread, portable implementation.\n",
                threads, opts.cpu_reserve_threads);
    print_cpu_thermal_status(opts);
    if (opts.benchmark_only) {
        XelisBenchmarkConfig config;
        config.threads = threads;
        config.runs = opts.benchmark_runs;
        config.seconds = opts.benchmark_seconds;
        config.warmup_seconds = opts.benchmark_warmup;
        config.affinity = opts.cpu_affinity;
        return run_xelis_benchmark(config, g_stop_requested);
    }
    install_stop_handler();
    XelisSessionConfig config;
    config.label = "cpu";
    config.endpoints = stratum_endpoints_from_pools(opts.pools);
    config.login = opts.wallet;
    config.password = opts.password;
    config.threads = threads;
    config.affinity = opts.cpu_affinity;
    return run_xelis_pool_session(config, g_stop_requested);
}

int run_btc_cpu_path(const CliOptions& opts) {
    BtcCpuAlgorithm algorithm = BtcCpuAlgorithm::Yespower;
    switch (opts.algo) {
        case Algo::YespowerR16: algorithm = BtcCpuAlgorithm::YespowerR16; break;
        case Algo::YespowerR8: algorithm = BtcCpuAlgorithm::YespowerR8; break;
        case Algo::Yescrypt: algorithm = BtcCpuAlgorithm::Yescrypt; break;
        case Algo::YescryptR8: algorithm = BtcCpuAlgorithm::YescryptR8; break;
        case Algo::YescryptR16: algorithm = BtcCpuAlgorithm::YescryptR16; break;
        case Algo::YescryptR32: algorithm = BtcCpuAlgorithm::YescryptR32; break;
        case Algo::YespowerSugar: algorithm = BtcCpuAlgorithm::YespowerSugar; break;
        case Algo::YespowerUrx: algorithm = BtcCpuAlgorithm::YespowerUrx; break;
        case Algo::Scrypt: algorithm = BtcCpuAlgorithm::Scrypt; break;
        case Algo::Sha256d: algorithm = BtcCpuAlgorithm::Sha256d; break;
        case Algo::Sha512256d: algorithm = BtcCpuAlgorithm::Sha512256d; break;
        case Algo::Power2b: algorithm = BtcCpuAlgorithm::Power2b; break;
        case Algo::Argon2d500: algorithm = BtcCpuAlgorithm::Argon2d500; break;
        case Algo::Argon2d1000: algorithm = BtcCpuAlgorithm::Argon2d1000; break;
        case Algo::Argon2d4096: algorithm = BtcCpuAlgorithm::Argon2d4096; break;
        case Algo::Argon2d16000: algorithm = BtcCpuAlgorithm::Argon2d16000; break;
        default: break;
    }
    std::printf("%s", cpu_description(detect_cpu()).c_str());
    const unsigned threads = cpu_threads_for_options(opts);
    std::printf("%s: %u worker thread(s) below normal priority, %d logical CPU(s) reserved; Bitcoin-style Stratum, %s "
                "implementation.\n",
                btc_cpu_algorithm_name(algorithm), threads, opts.cpu_reserve_threads,
                algorithm == BtcCpuAlgorithm::Sha256d ? sha256d_scan_implementation() : "portable");
    print_cpu_thermal_status(opts);
    if (opts.benchmark_only) {
        BtcCpuBenchmarkConfig config;
        config.algorithm = algorithm;
        config.threads = threads;
        config.runs = opts.benchmark_runs;
        config.seconds = opts.benchmark_seconds;
        config.warmup_seconds = opts.benchmark_warmup;
        config.affinity = opts.cpu_affinity;
        return run_btc_cpu_benchmark(config, g_stop_requested);
    }
    install_stop_handler();
    BtcCpuSessionConfig config;
    config.algorithm = algorithm;
    config.label = "cpu";
    config.endpoints = stratum_endpoints_from_pools(opts.pools);
    config.login = opts.wallet;
    config.password = opts.password;
    config.threads = threads;
    config.min_zero_prefix_bytes = static_cast<unsigned>(opts.min_share_zero_bytes);
    config.affinity = opts.cpu_affinity;
    return run_btc_cpu_pool_session(config, g_stop_requested);
}

int run_sha256d_path(const CliOptions& opts) {
    if (opts.device == Device::Cpu) return run_btc_cpu_path(opts);
#if defined(FLOPPA_HAVE_POW_GPU)
    if (opts.device == Device::Gpu) return run_pow_gpu_path(opts);
    if (opts.benchmark_only) {
        std::printf("Benchmarking CPU then GPU separately to report each backend's throughput.\n");
        int result = run_btc_cpu_path(opts);
        if (!g_stop_requested.load()) result |= run_pow_gpu_path(opts);
        return result;
    }
    std::atomic<int> cpu_result{0};
    std::thread cpu_thread([&] {
        try {
            cpu_result.store(run_btc_cpu_path(opts));
        } catch (const std::exception& e) {
            ConsoleOutput::instance().log_error(std::string(kAnsiRed) + "CPU session error: " + e.what() + kAnsiReset);
            cpu_result.store(1);
        } catch (...) {
            cpu_result.store(1);
        }
        if (!g_stop_requested.load())
            ConsoleOutput::instance().log_error(std::string(kAnsiRed) + "CPU session ended (exit code " +
                                                std::to_string(cpu_result.load()) + "); the GPU session keeps running." + kAnsiReset);
    });
    int gpu_result = 1;
    try {
        gpu_result = run_pow_gpu_path(opts);
    } catch (const std::exception& e) {
        ConsoleOutput::instance().log_error(std::string(kAnsiRed) + "GPU session error: " + e.what() + kAnsiReset);
    } catch (...) {
        ConsoleOutput::instance().log_error(std::string(kAnsiRed) + "GPU session error: unknown exception" + kAnsiReset);
    }
    if (!g_stop_requested.load())
        ConsoleOutput::instance().log_error(std::string(kAnsiRed) + "GPU session ended (exit code " + std::to_string(gpu_result) +
                                            "); the CPU session keeps running until Ctrl+C." + kAnsiReset);
    cpu_thread.join();
    return gpu_result | cpu_result.load();
#else
    std::fprintf(stderr, "%sError: this build has no GPU backend for sha256; use --device cpu.%s\n", kAnsiRed, kAnsiReset);
    return 1;
#endif
}

int run_cpu_path(const CliOptions& opts) {
    std::printf("%s", cpu_description(detect_cpu()).c_str());
    std::printf("CPU mode: %s; %u worker(s), %d system thread(s) reserved.\n",
                opts.cpu_mode == CpuMode::Full ? "full shared dataset" : "light reference", cpu_threads_for_options(opts),
                opts.cpu_reserve_threads);
    if (opts.cpu_mode == CpuMode::Light) std::printf("Light mode recomputes DAG items; intended for validation. Use --cpu-mode=full for a shared DAG.\n");
    print_cpu_thermal_status(opts);

    std::printf("Building epoch context for block 0 (one-time per epoch)...\n");
    EpochContext self_test_context;
    try {
        self_test_context = build_mining_context(opts.algo, 0);
    } catch (const std::exception& e) {
        std::fprintf(stderr, "%sFailed to build epoch context: %s%s\n", kAnsiRed, e.what(), kAnsiReset);
        return 1;
    }
    if (opts.algo == Algo::KawPow) {
        if (!run_self_test(self_test_context)) return 1;
    } else if (opts.algo == Algo::FiroPow) {
        if (!run_firopow_self_test(self_test_context)) return 1;
    } else {
        std::printf(
            "Note: correctness for %s is verified by the %s_test ctest\n"
            "target (against the official Ethash reference vector), not by a startup\n"
            "self-test here.\n\n",
            algo_name(opts.algo), algo_name(opts.algo));
    }

    if (opts.benchmark_only) return run_local_benchmark(opts, self_test_context);
    return run_pool_mining(opts);
}

}

int main(int argc, char** argv) {
    enable_ansi_colors();

#if defined(_WIN32)
    SetDllDirectoryW(L"");
    SetDefaultDllDirectories(LOAD_LIBRARY_SEARCH_DEFAULT_DIRS);
    g_shutdown_done = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    std::atexit([] {
        if (g_shutdown_done) SetEvent(g_shutdown_done);
    });
#endif

    set_cancellation_source(&g_stop_requested);
    install_stop_handler();

    std::setvbuf(stdout, nullptr, _IONBF, 0);
    std::setvbuf(stderr, nullptr, _IONBF, 0);

    const auto config_override = find_config_path_override(argc, argv);
    const auto config_path = config_override ? std::filesystem::path(*config_override) : default_config_path(argv[0]);
    {
        std::ifstream config_probe(config_path);
        std::printf(config_probe.is_open() ? "Config file: %s\n" : "Config file: none (%s not found)\n",
                    config_path.u8string().c_str());
    }
    ParseResult parsed = parse_cli(argc, argv, load_config_defaults(config_path, config_override.has_value()));

    if (parsed.options && parsed.options->help) {
        std::printf("%s", usage_text().c_str());
        return 0;
    }

    if (!parsed.options) {
        std::fprintf(stderr, "%sError: %s%s\n\n", kAnsiRed, parsed.error.c_str(), kAnsiReset);
        std::fprintf(stderr, "%s", usage_text().c_str());
        return 1;
    }

    const CliOptions& opts = *parsed.options;

    if (opts.list_algorithms) {
        for (const auto& entry : algorithm_registry()) {
            const std::string gpu = (entry.metadata.gpu && entry.metadata.gpu_backends) ? std::string("yes (") +
                                                             (entry.metadata.gpu_backends ? entry.metadata.gpu_backends : "GPU") +
                                                             ", depends on build and device)"
                                                       : std::string("no");
            std::printf("%s | %s | %s | CPU: %s | GPU: %s\n", entry.metadata.id, entry.metadata.version,
                        entry.metadata.protocol, entry.metadata.cpu ? "yes" : "no", gpu.c_str());
        }
        return 0;
    }
    if (opts.list_devices) {
        try {
            std::printf("%s", cpu_description(detect_cpu()).c_str());
            print_gpu_runtime_notes(opts);
            const auto devices = enumerate_devices_for(opts);
            for (size_t i = 0; i < devices.size(); ++i)
                std::printf("GPU %zu: %s | %s\n", i, devices[i].device_name.c_str(), devices[i].platform_name.c_str());
            if (devices.empty()) std::printf("No GPU available through the selected backend.\n");
            return 0;
        } catch (const std::exception& e) { std::fprintf(stderr, "Device enumeration: %s\n", e.what()); return 1; }
    }

    struct PasswordWiper {
        std::string* password;
        std::string* cpu_session_password;
        ~PasswordWiper() {
            if (password) secure_wipe(*password);
            if (cpu_session_password) secure_wipe(*cpu_session_password);
        }
    } password_wiper{&parsed.options->password,
                     parsed.options->cpu_session ? &parsed.options->cpu_session->password : nullptr};

    if (!opts.solo_url.empty()) {
        NodeEndpoint probe;
        std::string url_error;
        if (!parse_node_url(opts.solo_url, probe, url_error)) {
            std::fprintf(stderr, "%sError: --solo: %s%s\n", kAnsiRed, url_error.c_str(), kAnsiReset);
            return 1;
        }
    }


    for (const std::vector<PoolEndpoint>* pools : {&opts.pools, opts.cpu_session ? &opts.cpu_session->pools : nullptr}) {
        if (!pools) continue;
        const TlsReach reach = tls_reach(*pools, tls_support_built());
        if (reach == TlsReach::AllNeedTls) {
            std::fprintf(stderr,
                         "%sError: every pool of this session needs TLS (stratum+ssl:// or --tls), but this build has no "
                         "TLS support. Use a build with TLS or a stratum+tcp:// pool.%s\n",
                         kAnsiRed, kAnsiReset);
            return 1;
        }
        if (reach == TlsReach::SomeNeedTls)
            std::printf("%sWarning: this build has no TLS support; the stratum+ssl:// pools of this session will fail to "
                        "connect and failover will skip them.%s\n",
                        kAnsiRed, kAnsiReset);
    }

    if (opts.validate_config) {
        std::printf("Configuration valid (no hardware, network, or mining started).\n");
        return 0;
    }
    if (!opts.tls_client_cert.empty()) set_tls_client_identity(opts.tls_client_cert, opts.tls_client_key);
    print_config(opts);

    if (running_elevated()) {
        std::printf("%sWarning: running elevated (administrator/root). Mining needs no special privileges;\n"
                    "any defect in the miner, a driver, or a hostile pool inherits them all. Prefer a\n"
                    "standard user account.%s\n",
                    kAnsiRed, kAnsiReset);
    }

    try {
        const auto run_selected = [](const CliOptions& requested) {
            CliOptions selected = requested;
            selected.cpu_mode = resolve_cpu_mode(requested.cpu_mode, requested.algo,
                                                 cpu_memory_limit_for_auto_mode(requested.cpu_memory_limit_mib));
            if (requested.cpu_mode == CpuMode::Auto && selected.cpu_mode == CpuMode::Light &&
                resolve_cpu_mode(CpuMode::Auto, requested.algo, requested.cpu_memory_limit_mib) == CpuMode::Full)
                std::printf("Note: --cpu-mode auto chose light because this system has too little free memory for the "
                            "full dataset (%llu MiB usable after the safety margin); pass --cpu-mode full to override.\n",
                            static_cast<unsigned long long>(auto_memory_ceiling_mib(detect_system_memory())));
            std::unique_ptr<CpuThermalGuard> thermal_guard;
            const int thermal_limit = effective_cpu_temp_limit(selected);
            if (thermal_limit > 0 && run_uses_cpu(selected) && !selected.benchmark_only) {
                thermal_guard = std::make_unique<CpuThermalGuard>(
                    thermal_limit, std::chrono::seconds(5), [] { return read_cpu_temperature(); },
                    [thermal_limit](const CpuTemperature& reading) {
                        std::printf("%sCPU temperature %d C (%s) reached --cpu-temp-limit %d C; stopping the miner.%s\n",
                                    kAnsiRed, reading.celsius, reading.sensor.c_str(), thermal_limit, kAnsiReset);
                        g_stop_requested.store(true, std::memory_order_relaxed);
                    });
            }
            if (algorithm_for(selected.algo).metadata.family == AlgoFamily::Verus) return run_verus_path(selected);
            if (algorithm_for(selected.algo).metadata.family == AlgoFamily::Xelis) return run_xelis_path(selected);
            if (algorithm_for(selected.algo).metadata.family == AlgoFamily::BtcCpu) return run_btc_cpu_path(selected);
            if (algorithm_for(selected.algo).metadata.family == AlgoFamily::Sha256d) return run_sha256d_path(selected);
            if (algorithm_for(selected.algo).metadata.family == AlgoFamily::Autolykos ||
                algorithm_for(selected.algo).metadata.family == AlgoFamily::FishHash ||
                algorithm_for(selected.algo).metadata.family == AlgoFamily::NexaPow ||
                algorithm_for(selected.algo).metadata.family == AlgoFamily::KHeavyHash ||
                algorithm_for(selected.algo).metadata.family == AlgoFamily::Alephium) {
#if defined(FLOPPA_HAVE_POW_GPU)
                return run_pow_gpu_path(selected);
#else
                return 1;
#endif
            }
            if (algorithm_for(selected.algo).metadata.family == AlgoFamily::RandomX) {
#if defined(FLOPPA_HAVE_RANDOMX)
                return run_randomx_path(selected);
#else
                return 1;
#endif
            }
            if (selected.benchmark_only && selected.device == Device::Both) {
                std::printf("Benchmarking CPU then GPU separately to report each backend's throughput.\n");
                int result = run_cpu_path(selected);
                if (!g_stop_requested.load()) result |= run_gpu_path(selected);
                return result;
            }
            switch (selected.device) {
                case Device::Cpu: return run_cpu_path(selected);
                case Device::Gpu: return run_gpu_path(selected);
                case Device::Both: return run_both_path(selected);
            }
            return 1;
        };
        if (opts.benchmark_all) {
            int result = 0;
            for (const auto& algorithm : algorithm_registry()) {
                if (g_stop_requested.load()) break;
                CliOptions current = opts;
                current.algo = algorithm.metadata.legacy_id;
                current.benchmark_all = false;
                if (!algorithm.metadata.gpu) {
                    if (current.device == Device::Gpu) {
                        std::printf("\nSkipping %s: CPU-only, not part of a --device gpu benchmark.\n", algorithm.metadata.id);
                        continue;
                    }
                    current.device = Device::Cpu;
                }
                std::printf("\nBenchmarking algorithm: %s\n", algo_name(current.algo));
                result |= run_selected(current);
            }
            return result;
        }
        if (opts.cpu_session) {
            const CpuSessionOptions& session = *opts.cpu_session;
            CliOptions cpu_opts = opts;
            cpu_opts.cpu_session.reset();
            cpu_opts.algo = session.algo;
            cpu_opts.pools = session.pools;
            cpu_opts.wallet = session.wallet;
            cpu_opts.password = session.password;
            cpu_opts.device = Device::Cpu;
            cpu_opts.allow_cpu_tune_measurement = false;
            CliOptions gpu_opts = opts;
            gpu_opts.cpu_session.reset();
            gpu_opts.parallel_cpu_session = true;

            std::atomic<int> cpu_result{0};
            std::thread cpu_thread([&] {
                try {
                    cpu_result.store(run_selected(cpu_opts));
                } catch (const std::exception& e) {
                    ConsoleOutput::instance().log_error(std::string(kAnsiRed) + "CPU session error: " + e.what() + kAnsiReset);
                    cpu_result.store(1);
                } catch (...) {
                    cpu_result.store(1);
                }
                if (!g_stop_requested.load())
                    ConsoleOutput::instance().log_error(std::string(kAnsiRed) + "CPU session ended (exit code " +
                                                        std::to_string(cpu_result.load()) +
                                                        "); the GPU session keeps running." + kAnsiReset);
            });
            int gpu_result = 1;
            try {
                gpu_result = run_selected(gpu_opts);
            } catch (const std::exception& e) {
                ConsoleOutput::instance().log_error(std::string(kAnsiRed) + "GPU session error: " + e.what() + kAnsiReset);
            } catch (...) {
                ConsoleOutput::instance().log_error(std::string(kAnsiRed) + "GPU session error: unknown exception" + kAnsiReset);
            }
            if (!g_stop_requested.load())
                ConsoleOutput::instance().log_error(std::string(kAnsiRed) + "GPU session ended (exit code " +
                                                    std::to_string(gpu_result) +
                                                    "); the CPU session keeps running until Ctrl+C." + kAnsiReset);
            cpu_thread.join();
            secure_wipe(cpu_opts.password);
            secure_wipe(gpu_opts.password);
            return gpu_result | cpu_result.load();
        }
        return run_selected(opts);
    } catch (const std::exception& e) {
        std::fprintf(stderr, "%sFatal error: %s%s\n", kAnsiRed, e.what(), kAnsiReset);
        return 1;
    }
    return 1;
}
