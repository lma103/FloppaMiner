#include "core/tester.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>

#include <nlohmann/json.hpp>

#include "core/catalog.hpp"
#include "core/process.hpp"
#include "core/stats.hpp"
#include "core/text.hpp"

namespace floppa::gui {
namespace {

using nlohmann::json;

constexpr size_t kMaxOutputBytes = 256 * 1024;
constexpr size_t kMaxMarketBytes = 512 * 1024;

bool number_of(const json& value, double& out) {
    if (value.is_number()) {
        out = value.get<double>();
        return std::isfinite(out);
    }
    if (value.is_string()) {
        std::string text = value.get<std::string>();
        std::replace(text.begin(), text.end(), ',', '.');
        char* end = nullptr;
        out = std::strtod(text.c_str(), &end);
        return end != text.c_str() && *end == '\0' && std::isfinite(out);
    }
    return false;
}

double unit_factor(const std::string& unit) {
    if (unit == "H/s") return 1.0;
    if (unit == "kH/s") return 1e3;
    if (unit == "MH/s") return 1e6;
    if (unit == "GH/s") return 1e9;
    if (unit == "TH/s") return 1e12;
    return 0.0;
}

bool hashrate_after_median(const std::string& line, double& out) {
    const size_t at = line.find("median");
    if (at == std::string::npos) return false;
    size_t pos = at + 6;
    while (pos < line.size() && !std::isdigit(static_cast<unsigned char>(line[pos]))) {
        if (line[pos] == ';') return false;
        ++pos;
    }
    size_t end = pos;
    while (end < line.size() && (std::isdigit(static_cast<unsigned char>(line[end])) || line[end] == '.' || line[end] == ',')) ++end;
    if (end == pos) return false;
    std::string number = line.substr(pos, end - pos);
    std::replace(number.begin(), number.end(), ',', '.');
    while (end < line.size() && line[end] == ' ') ++end;
    size_t unit_end = end;
    while (unit_end < line.size() && (std::isalpha(static_cast<unsigned char>(line[unit_end])) || line[unit_end] == '/')) ++unit_end;
    const double factor = unit_factor(line.substr(end, unit_end - end));
    if (factor <= 0.0) return false;
    char* parsed_end = nullptr;
    const double value = std::strtod(number.c_str(), &parsed_end);
    if (parsed_end == number.c_str() || !std::isfinite(value) || value < 0.0) return false;
    out = value * factor;
    return true;
}

std::string group_digits(const std::string& digits) {
    std::string out;
    const size_t first = digits.size() % 3;
    for (size_t i = 0; i < digits.size(); ++i) {
        if (i != 0 && (i + 3 - first) % 3 == 0) out.push_back(',');
        out.push_back(digits[i]);
    }
    return out;
}

bool wants_device(const CoinInfo& coin, BenchDevice device) { return device == BenchDevice::Gpu ? coin.gpu : coin.cpu_primary; }

}

BenchSettings quick_bench_settings() { return BenchSettings{3, 2, 8}; }

BenchSettings thorough_bench_settings() { return BenchSettings{5, 3, 20}; }

std::string bench_device_name(BenchDevice device) { return device == BenchDevice::Gpu ? "GPU" : "CPU"; }

bool parse_bench_scope(const std::string& text, BenchScope& out) {
    if (text == "both") out = BenchScope::Both;
    else if (text == "gpu") out = BenchScope::Gpu;
    else if (text == "cpu") out = BenchScope::Cpu;
    else return false;
    return true;
}

std::string bench_scope_name(BenchScope scope) { return scope == BenchScope::Gpu ? "gpu" : scope == BenchScope::Cpu ? "cpu" : "both"; }

std::vector<BenchJob> plan_bench_jobs(const EngineInfo& info, BenchScope scope) {
    std::vector<BenchJob> gpu_jobs;
    std::vector<BenchJob> cpu_jobs;
    if (!info.algorithms_ok) return gpu_jobs;
    const bool has_gpu = info.devices_ok && !info.gpus.empty();
    for (const auto& algo : info.algorithms) {
        const std::string id = normalize_algo_id(algo.id);
        bool gpu_coin = false;
        bool cpu_coin = false;
        for (const CoinInfo* coin : coins_for_algo(id)) {
            gpu_coin = gpu_coin || coin->gpu;
            cpu_coin = cpu_coin || coin->cpu_primary;
        }
        if (scope != BenchScope::Cpu && has_gpu && algo.gpu && gpu_coin) gpu_jobs.push_back({BenchDevice::Gpu, id});
        if (scope != BenchScope::Gpu && algo.cpu && cpu_coin) cpu_jobs.push_back({BenchDevice::Cpu, id});
    }
    gpu_jobs.insert(gpu_jobs.end(), cpu_jobs.begin(), cpu_jobs.end());
    return gpu_jobs;
}

BenchSafety bench_safety_from(const MinerConfig& config) {
    BenchSafety safety;
    safety.gpu_devices = config.gpu_devices;
    safety.temp_limit = config.temp_limit;
    safety.temp_limit_hotspot = config.temp_limit_hotspot;
    safety.temp_limit_mem = config.temp_limit_mem;
    safety.temp_shutdown_margin = config.temp_shutdown_margin;
    safety.cpu_reserve_threads = config.cpu_reserve_threads;
    safety.cpu_memory_limit = config.cpu_memory_limit;
    return safety;
}

std::vector<std::string> bench_arguments(const BenchJob& job, const BenchSettings& settings, const std::string& backend, const std::string& config_path,
                                         const BenchSafety& safety) {
    std::vector<std::string> args;
    if (!config_path.empty()) args.push_back("--config=" + config_path);
    args.push_back("--benchmark=" + job.algo);
    args.push_back(std::string("--device=") + (job.device == BenchDevice::Gpu ? "gpu" : "cpu"));
    if (job.device == BenchDevice::Gpu) {
        args.push_back("--backend=" + backend);
        args.push_back("--intensity=100");
        if (!safety.gpu_devices.empty() && safety.gpu_devices != "all") args.push_back("--gpu-devices=" + safety.gpu_devices);
        if (safety.temp_limit != 85) args.push_back("--temp-limit=" + std::to_string(safety.temp_limit));
        if (safety.temp_limit_hotspot != 100) args.push_back("--temp-limit-hotspot=" + std::to_string(safety.temp_limit_hotspot));
        if (safety.temp_limit_mem != 105) args.push_back("--temp-limit-mem=" + std::to_string(safety.temp_limit_mem));
        if (safety.temp_shutdown_margin != 8) args.push_back("--temp-shutdown-margin=" + std::to_string(safety.temp_shutdown_margin));
    } else {
        if (safety.cpu_reserve_threads != 2) args.push_back("--cpu-reserve-threads=" + std::to_string(safety.cpu_reserve_threads));
        if (safety.cpu_memory_limit > 0 && safety.cpu_memory_limit != 4096) args.push_back("--cpu-memory-limit=" + std::to_string(safety.cpu_memory_limit));
    }
    args.push_back("--benchmark-runs=" + std::to_string(settings.runs));
    args.push_back("--benchmark-seconds=" + std::to_string(settings.seconds));
    args.push_back("--benchmark-warmup=" + std::to_string(settings.warmup_seconds));
    return args;
}

bool parse_bench_hashrate(const std::string& output, double& hashrate) {
    double gpu_total = 0.0;
    double cpu_value = 0.0;
    bool gpu_found = false;
    bool cpu_found = false;
    for (const std::string& raw : split(output, '\n')) {
        const std::string line = strip_ansi(raw);
        double value = 0.0;
        if (!hashrate_after_median(line, value)) continue;
        if (line.find("gpu") != std::string::npos) {
            gpu_total += value;
            gpu_found = true;
        } else {
            cpu_value = value;
            cpu_found = true;
        }
    }
    const double result = gpu_found ? gpu_total : cpu_value;
    if (!(gpu_found || cpu_found) || result <= 0.0) return false;
    hashrate = result;
    return true;
}

std::string bench_failure_reason(const std::string& output) {
    std::vector<std::string> lines;
    for (const std::string& raw : split(output, '\n')) {
        const std::string line = trim(strip_ansi(raw));
        if (!line.empty()) lines.push_back(line);
    }
    for (auto it = lines.rbegin(); it != lines.rend(); ++it)
        if (contains_ci(*it, "error") || contains_ci(*it, "failed") || contains_ci(*it, "cannot") || contains_ci(*it, "unsupported") ||
            contains_ci(*it, "not available"))
            return sanitize_line(*it, 160);
    if (!lines.empty()) return sanitize_line(lines.back(), 160);
    return "The test produced no result.";
}

double default_overhead_seconds(const BenchJob& job) {
    if (job.device == BenchDevice::Gpu) return 25.0;
    return job.algo == "randomx" ? 25.0 : 5.0;
}

double estimated_job_seconds(const BenchJob&, const BenchSettings& settings, double overhead_seconds) {
    return settings.warmup_seconds + static_cast<double>(settings.runs) * settings.seconds + std::max(0.0, overhead_seconds);
}

double estimated_total_seconds(const std::vector<BenchJob>& jobs, const BenchSettings& settings) {
    double total = 0.0;
    for (const auto& job : jobs) total += estimated_job_seconds(job, settings, default_overhead_seconds(job));
    return total;
}

std::string format_eta(double seconds) {
    if (!std::isfinite(seconds) || seconds < 0.0) return "calculating...";
    if (seconds < 45.0) return "less than a minute";
    const long long minutes = static_cast<long long>(std::ceil(seconds / 60.0));
    if (minutes < 60) return "about " + std::to_string(minutes) + (minutes == 1 ? " minute" : " minutes");
    const long long hours = minutes / 60;
    const long long rest = minutes % 60;
    return "about " + std::to_string(hours) + " h " + std::to_string(rest) + " min";
}

bool parse_market_json(const std::string& text, std::vector<MarketCoin>& out, std::string& error) {
    out.clear();
    if (text.size() > kMaxMarketBytes) {
        error = "The market data is too large.";
        return false;
    }
    const json root = json::parse(text, nullptr, false);
    if (root.is_discarded() || !root.is_object() || !root.contains("coins") || !root["coins"].is_object()) {
        error = "The market data has an unexpected format.";
        return false;
    }
    for (auto it = root["coins"].begin(); it != root["coins"].end() && out.size() < 500; ++it) {
        const json& entry = it.value();
        if (!entry.is_object() || !entry.contains("tag") || !entry["tag"].is_string()) continue;
        if (entry.contains("lagging") && entry["lagging"].is_boolean() && entry["lagging"].get<bool>()) continue;
        if (!entry.contains("exchange_rate_curr") || !entry["exchange_rate_curr"].is_string() || entry["exchange_rate_curr"].get<std::string>() != "BTC") continue;
        MarketCoin coin;
        coin.tag = entry["tag"].get<std::string>();
        if (coin.tag.empty() || coin.tag.size() > 16) continue;
        if (!entry.contains("block_time") || !number_of(entry["block_time"], coin.block_time)) continue;
        if (!entry.contains("block_reward") || !number_of(entry["block_reward"], coin.block_reward)) continue;
        if (!entry.contains("nethash") || !number_of(entry["nethash"], coin.nethash)) continue;
        if (!entry.contains("exchange_rate") || !number_of(entry["exchange_rate"], coin.btc_per_coin)) continue;
        if (coin.block_time <= 0.0 || coin.block_reward <= 0.0 || coin.nethash <= 0.0 || coin.btc_per_coin <= 0.0) continue;
        out.push_back(coin);
    }
    if (out.empty()) {
        error = "The market data contains no usable coin.";
        return false;
    }
    return true;
}

bool parse_spot_prices(const std::string& text, SpotPrices& out, std::string& error) {
    out = SpotPrices{};
    if (text.size() > kMaxMarketBytes) {
        error = "The price data is too large.";
        return false;
    }
    const json root = json::parse(text, nullptr, false);
    double usd = 0.0;
    if (root.is_discarded() || !root.is_object() || !root.contains("bitcoin") || !root["bitcoin"].is_object() || !root["bitcoin"].contains("usd") ||
        !number_of(root["bitcoin"]["usd"], usd) || usd <= 0.0) {
        error = "The price data has an unexpected format.";
        return false;
    }
    out.btc_usd = usd;
    double xmr = 0.0;
    if (root.contains("monero") && root["monero"].is_object() && root["monero"].contains("btc") && number_of(root["monero"]["btc"], xmr) && xmr > 0.0) out.xmr_btc = xmr;
    return true;
}

bool parse_monero_stats(const std::string& text, double xmr_btc, MarketCoin& out, std::string& error) {
    if (!(xmr_btc > 0.0)) {
        error = "There is no Monero price.";
        return false;
    }
    if (text.size() > kMaxMarketBytes) {
        error = "The Monero network data is too large.";
        return false;
    }
    const json root = json::parse(text, nullptr, false);
    double difficulty = 0.0;
    double reward = 0.0;
    if (root.is_discarded() || !root.is_object() || !root.contains("difficulty") || !number_of(root["difficulty"], difficulty) || difficulty <= 0.0 ||
        !root.contains("last_reward") || !number_of(root["last_reward"], reward) || reward <= 0.0) {
        error = "The Monero network data has an unexpected format.";
        return false;
    }
    out = MarketCoin{};
    out.tag = "XMR";
    out.block_time = 120.0;
    out.block_reward = reward / 1e12;
    out.nethash = difficulty / out.block_time;
    out.btc_per_coin = xmr_btc;
    return true;
}

double sats_per_day(double hashrate, const MarketCoin& coin) {
    if (!(hashrate > 0.0) || coin.block_time <= 0.0 || coin.block_reward <= 0.0 || coin.nethash <= 0.0 || coin.btc_per_coin <= 0.0) return -1.0;
    const double coins_per_day = hashrate / coin.nethash * coin.block_reward * 86400.0 / coin.block_time;
    return coins_per_day * coin.btc_per_coin * 1e8;
}

std::vector<RankedResult> rank_outcomes(const std::vector<BenchOutcome>& outcomes, const std::vector<MarketCoin>& market, double btc_usd) {
    std::vector<RankedResult> priced;
    std::vector<RankedResult> unpriced;
    std::vector<RankedResult> failed;
    for (const auto& outcome : outcomes) {
        RankedResult result;
        result.outcome = outcome;
        if (!outcome.ok) {
            failed.push_back(result);
            continue;
        }
        for (const CoinInfo* coin : coins_for_algo(outcome.job.algo)) {
            if (!wants_device(*coin, outcome.job.device)) continue;
            for (const auto& entry : market) {
                if (entry.tag != coin->symbol) continue;
                const double sats = sats_per_day(outcome.hashrate, entry);
                if (sats > result.sats_per_day) {
                    result.sats_per_day = sats;
                    result.coin = coin->symbol;
                }
            }
        }
        if (result.sats_per_day >= 0.0 && btc_usd > 0.0) result.usd_per_day = result.sats_per_day / 1e8 * btc_usd;
        if (result.sats_per_day >= 0.0) priced.push_back(result);
        else unpriced.push_back(result);
    }
    std::stable_sort(priced.begin(), priced.end(), [](const RankedResult& a, const RankedResult& b) { return a.sats_per_day > b.sats_per_day; });
    priced.insert(priced.end(), unpriced.begin(), unpriced.end());
    priced.insert(priced.end(), failed.begin(), failed.end());
    return priced;
}

const RankedResult* best_for_device(const std::vector<RankedResult>& ranked, BenchDevice device) {
    for (const auto& item : ranked)
        if (item.outcome.job.device == device && item.outcome.ok && item.sats_per_day >= 0.0) return &item;
    return nullptr;
}

std::string format_sats(double sats) {
    if (!std::isfinite(sats) || sats < 0.0) return "N/A";
    if (sats < 1.0) return "under 1 sat";
    char text[48];
    std::snprintf(text, sizeof(text), "%.0f", sats);
    return group_digits(text) + " sat";
}

std::string format_usd(double usd) {
    if (!std::isfinite(usd) || usd < 0.0) return "N/A";
    if (usd < 0.01) return "under $0.01";
    char text[48];
    if (usd >= 100.0) {
        std::snprintf(text, sizeof(text), "%.0f", usd);
        return "$" + group_digits(text);
    }
    std::snprintf(text, sizeof(text), "%.2f", usd);
    return std::string("$") + text;
}

BenchRunner::BenchRunner() = default;

BenchRunner::~BenchRunner() {
    cancel();
    if (thread_.joinable()) thread_.join();
}

bool BenchRunner::start(const std::filesystem::path& miner, std::vector<BenchJob> jobs, const BenchSettings& settings, const std::string& backend,
                        const std::string& config_path, std::string& error, const BenchSafety& safety) {
    if (active_.load()) {
        error = "A test is already running.";
        return false;
    }
    if (jobs.empty()) {
        error = "There is nothing to test on this computer.";
        return false;
    }
    if (thread_.joinable()) thread_.join();
    {
        std::lock_guard<std::mutex> lock(mutex_);
        progress_ = BenchProgress{};
        progress_.running = true;
        progress_.total = jobs.size();
        progress_.eta_seconds = estimated_total_seconds(jobs, settings);
    }
    cancel_.store(false);
    active_.store(true);
    thread_ = std::thread([this, miner, jobs = std::move(jobs), settings, backend, config_path, safety]() mutable {
        run(miner, std::move(jobs), settings, backend, config_path, safety);
    });
    return true;
}

void BenchRunner::cancel() { cancel_.store(true); }

bool BenchRunner::wait(int timeout_ms) {
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeout_ms);
    while (active_.load()) {
        if (std::chrono::steady_clock::now() >= deadline) return false;
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    return true;
}

BenchProgress BenchRunner::progress() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return progress_;
}

void BenchRunner::run(std::filesystem::path miner, std::vector<BenchJob> jobs, BenchSettings settings, std::string backend, std::string config_path,
                      BenchSafety safety) {
    double overhead_sum[2] = {0.0, 0.0};
    int overhead_count[2] = {0, 0};
    const auto overhead_for = [&](const BenchJob& job) {
        const size_t slot = job.device == BenchDevice::Gpu ? 0 : 1;
        return overhead_count[slot] > 0 ? overhead_sum[slot] / overhead_count[slot] : default_overhead_seconds(job);
    };
    const auto eta_from = [&](size_t index, double elapsed) {
        double eta = std::max(2.0, estimated_job_seconds(jobs[index], settings, overhead_for(jobs[index])) - elapsed);
        for (size_t j = index + 1; j < jobs.size(); ++j) eta += estimated_job_seconds(jobs[j], settings, overhead_for(jobs[j]));
        return eta;
    };

    for (size_t i = 0; i < jobs.size() && !cancel_.load(); ++i) {
        const BenchJob& job = jobs[i];
        {
            std::lock_guard<std::mutex> lock(mutex_);
            progress_.index = i;
            progress_.current = bench_device_name(job.device) + " - " + algo_display_name(job.algo);
            progress_.job_elapsed = 0.0;
            progress_.eta_seconds = eta_from(i, 0.0);
        }
        BenchOutcome outcome;
        outcome.job = job;

        ProcessSpec spec;
        spec.executable = miner;
        spec.args = bench_arguments(job, settings, backend, config_path, safety);
        spec.working_dir = miner.parent_path();
        std::mutex output_mutex;
        std::string output;
        ChildProcess child;
        std::string error;
        const auto began = std::chrono::steady_clock::now();
        const auto elapsed_now = [&] { return std::chrono::duration<double>(std::chrono::steady_clock::now() - began).count(); };
        if (!child.start(spec, [&](bool, const char* data, size_t size) {
                std::lock_guard<std::mutex> lock(output_mutex);
                if (output.size() < kMaxOutputBytes) output.append(data, size);
            }, error)) {
            outcome.message = "The miner could not be started: " + error;
        } else {
            int code = -1;
            bool exited = false;
            bool timed_out = false;
            const double limit = estimated_job_seconds(job, settings, 0.0) * 4.0 + 300.0;
            while (!exited) {
                exited = child.wait_exit(200, code);
                const double elapsed = elapsed_now();
                {
                    std::lock_guard<std::mutex> lock(mutex_);
                    progress_.job_elapsed = elapsed;
                    progress_.eta_seconds = eta_from(i, elapsed);
                }
                if (exited) break;
                if (cancel_.load()) break;
                if (elapsed > limit) {
                    timed_out = true;
                    break;
                }
            }
            if (!exited) {
                child.request_stop();
                if (!child.wait_exit(5000, code)) {
                    child.kill();
                    child.wait_exit(3000, code);
                }
            }
            child.join_readers(2000);
            outcome.seconds = elapsed_now();
            std::string text;
            {
                std::lock_guard<std::mutex> lock(output_mutex);
                text = output;
            }
            if (!exited && cancel_.load() && !timed_out) {
                outcome.cancelled = true;
                outcome.message = "Cancelled.";
            } else if (timed_out) {
                outcome.message = "The test took too long and was stopped.";
            } else {
                double hashrate = 0.0;
                if (code == 0 && parse_bench_hashrate(text, hashrate)) {
                    outcome.ok = true;
                    outcome.hashrate = hashrate;
                    const size_t slot = job.device == BenchDevice::Gpu ? 0 : 1;
                    const double planned = estimated_job_seconds(job, settings, 0.0);
                    overhead_sum[slot] += std::max(0.0, outcome.seconds - planned);
                    ++overhead_count[slot];
                } else {
                    outcome.message = bench_failure_reason(text);
                }
            }
        }
        {
            std::lock_guard<std::mutex> lock(mutex_);
            if (!outcome.cancelled) progress_.done.push_back(outcome);
            if (i + 1 < jobs.size()) progress_.eta_seconds = eta_from(i + 1, 0.0);
            else progress_.eta_seconds = 0.0;
        }
    }
    {
        std::lock_guard<std::mutex> lock(mutex_);
        progress_.running = false;
        progress_.finished = true;
        progress_.cancelled = cancel_.load();
        progress_.eta_seconds = 0.0;
    }
    active_.store(false);
}

}
