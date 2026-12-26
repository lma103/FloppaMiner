#pragma once

#include <atomic>
#include <filesystem>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "core/hardware.hpp"

namespace floppa::gui {

enum class BenchDevice { Gpu, Cpu };
enum class BenchScope { Both, Gpu, Cpu };

struct BenchJob {
    BenchDevice device = BenchDevice::Gpu;
    std::string algo;
};

struct BenchSettings {
    int warmup_seconds = 3;
    int runs = 2;
    int seconds = 8;
};

struct BenchSafety {
    std::string gpu_devices = "all";
    int temp_limit = 85;
    int temp_limit_hotspot = 100;
    int temp_limit_mem = 105;
    int temp_shutdown_margin = 8;
    int cpu_reserve_threads = 2;
    int cpu_memory_limit = 0;
};

struct BenchOutcome {
    BenchJob job;
    bool ok = false;
    bool cancelled = false;
    double hashrate = -1.0;
    double seconds = 0.0;
    std::string message;
};

struct MarketCoin {
    std::string tag;
    double block_time = 0.0;
    double block_reward = 0.0;
    double nethash = 0.0;
    double btc_per_coin = 0.0;
};

struct SpotPrices {
    double btc_usd = 0.0;
    double xmr_btc = 0.0;
};

struct RankedResult {
    BenchOutcome outcome;
    std::string coin;
    double sats_per_day = -1.0;
    double usd_per_day = -1.0;
};

constexpr const char* kMarketDataUrl = "https://whattomine.com/coins.json";
constexpr const char* kSpotPriceUrl = "https://api.coingecko.com/api/v3/simple/price?ids=bitcoin,monero&vs_currencies=usd,btc";
constexpr const char* kMoneroStatsUrl = "https://moneroblocks.info/api/get_stats";

BenchSettings quick_bench_settings();
BenchSettings thorough_bench_settings();
std::string bench_device_name(BenchDevice device);

std::vector<BenchJob> plan_bench_jobs(const EngineInfo& info, BenchScope scope = BenchScope::Both);
bool parse_bench_scope(const std::string& text, BenchScope& out);
std::string bench_scope_name(BenchScope scope);
BenchSafety bench_safety_from(const MinerConfig& config);
std::vector<std::string> bench_arguments(const BenchJob& job, const BenchSettings& settings, const std::string& backend, const std::string& config_path,
                                         const BenchSafety& safety = BenchSafety{});
bool parse_bench_hashrate(const std::string& output, double& hashrate);
std::string bench_failure_reason(const std::string& output);

double default_overhead_seconds(const BenchJob& job);
double estimated_job_seconds(const BenchJob& job, const BenchSettings& settings, double overhead_seconds);
double estimated_total_seconds(const std::vector<BenchJob>& jobs, const BenchSettings& settings);
std::string format_eta(double seconds);

bool parse_market_json(const std::string& text, std::vector<MarketCoin>& out, std::string& error);
bool parse_spot_prices(const std::string& text, SpotPrices& out, std::string& error);
bool parse_monero_stats(const std::string& text, double xmr_btc, MarketCoin& out, std::string& error);
double sats_per_day(double hashrate, const MarketCoin& coin);
std::vector<RankedResult> rank_outcomes(const std::vector<BenchOutcome>& outcomes, const std::vector<MarketCoin>& market, double btc_usd = 0.0);
const RankedResult* best_for_device(const std::vector<RankedResult>& ranked, BenchDevice device);
std::string format_sats(double sats);
std::string format_usd(double usd);

struct BenchProgress {
    bool running = false;
    bool finished = false;
    bool cancelled = false;
    size_t total = 0;
    size_t index = 0;
    std::string current;
    double job_elapsed = 0.0;
    double eta_seconds = -1.0;
    std::vector<BenchOutcome> done;
};

class BenchRunner {
public:
    BenchRunner();
    ~BenchRunner();
    BenchRunner(const BenchRunner&) = delete;
    BenchRunner& operator=(const BenchRunner&) = delete;

    bool start(const std::filesystem::path& miner, std::vector<BenchJob> jobs, const BenchSettings& settings, const std::string& backend,
               const std::string& config_path, std::string& error, const BenchSafety& safety = BenchSafety{});
    void cancel();
    bool active() const { return active_.load(); }
    bool wait(int timeout_ms);
    BenchProgress progress() const;

private:
    void run(std::filesystem::path miner, std::vector<BenchJob> jobs, BenchSettings settings, std::string backend, std::string config_path, BenchSafety safety);

    mutable std::mutex mutex_;
    BenchProgress progress_;
    std::thread thread_;
    std::atomic<bool> active_{false};
    std::atomic<bool> cancel_{false};
};

}
