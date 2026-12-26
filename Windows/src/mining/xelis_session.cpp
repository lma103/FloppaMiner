#include "mining/xelis_session.hpp"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <random>
#include <stdexcept>
#include <thread>

#include "cpu/cpu_info.hpp"
#include "crypto/xelishash.hpp"
#include "mining/benchmark.hpp"
#include "mining/worker_group.hpp"
#include "net/xelis_client.hpp"
#include "net/xelis_protocol.hpp"
#include "util/cancellation.hpp"
#include "util/console_color.hpp"
#include "util/console_output.hpp"
#include "util/interruptible_sleep.hpp"
#include "util/sanitize.hpp"

namespace floppa {
namespace {

using Clock = std::chrono::steady_clock;

constexpr uint64_t kCounterMask = (1ull << 56) - 1;
constexpr uint32_t kJobCheckInterval = 8;

struct alignas(64) HashCounter {
    std::atomic<uint64_t> hashes{0};
    unsigned char padding[56]{};
};

double seconds_since(Clock::time_point start) { return std::chrono::duration<double>(Clock::now() - start).count(); }

uint64_t total_of(const std::vector<HashCounter>& counters) {
    uint64_t total = 0;
    for (const auto& counter : counters) total += counter.hashes.load(std::memory_order_relaxed);
    return total;
}

uint64_t random_counter() {
    std::random_device device;
    return ((static_cast<uint64_t>(device()) << 32) ^ device()) & kCounterMask;
}

bool hash_meets_target(const uint8_t hash[32], const U256Be& target) { return std::memcmp(hash, target.data(), 32) <= 0; }

double measure_xelis_rate(unsigned threads, const std::vector<unsigned>& plan, int seconds, const std::atomic<bool>& stop) {
    std::vector<HashCounter> counters(threads);
    std::atomic<bool> go{false}, halt{false}, failed{false};
    std::atomic<unsigned> ready{0};
    Clock::time_point start;
    {
        JoiningWorkers workers([&] {
            halt.store(true);
            go.store(true);
        });
        workers.reserve(threads);
        for (unsigned t = 0; t < threads; ++t) {
            workers.emplace_back([&, t] {
                bool counted = false;
                try {
                    if (t < plan.size()) pin_current_thread_to_logical(plan[t]);
                    std::vector<uint64_t> scratch(kXelisV3Words);
                    uint8_t input[kXelisInputSize] = {};
                    uint8_t hash[32];
                    uint64_t counter = 0;
                    ready.fetch_add(1);
                    counted = true;
                    while (!go.load()) std::this_thread::yield();
                    while (!halt.load(std::memory_order_relaxed) && !stop.load(std::memory_order_relaxed)) {
                        for (int b = 0; b < 8; ++b) input[kXelisNonceOffset + static_cast<size_t>(b)] = static_cast<uint8_t>(counter >> (56 - 8 * b));
                        input[0] = static_cast<uint8_t>(t);
                        ++counter;
                        xelis_hash_v3(input, scratch.data(), hash);
                        counters[t].hashes.fetch_add(1, std::memory_order_relaxed);
                    }
                } catch (...) {
                    failed.store(true);
                    if (!counted) ready.fetch_add(1);
                }
            });
        }
        while (ready.load() < threads) std::this_thread::yield();
        start = Clock::now();
        go.store(true);
        while (!failed.load() && !stop.load() && Clock::now() - start < std::chrono::seconds(seconds))
            std::this_thread::sleep_for(std::chrono::milliseconds(20));
        halt.store(true);
    }
    if (failed.load()) throw std::runtime_error("XelisHash measurement worker failed");
    return static_cast<double>(total_of(counters)) / seconds_since(start);
}

}

bool xelishash_self_test(std::string& detail) {
    static const uint8_t kZeroHash[32] = {105, 172, 103, 40,  94,  253, 92,  162, 42,  252, 5,   196, 236, 238, 91, 218,
                                          22,  157, 228, 233, 239, 8,   250, 57,  212, 166, 121, 132, 148, 205, 103, 163};
    std::vector<uint64_t> scratch(kXelisV3Words);
    uint8_t input[kXelisInputSize] = {};
    uint8_t hash[32];
    xelis_hash_v3(input, scratch.data(), hash);
    if (std::memcmp(hash, kZeroHash, 32) != 0) {
        detail = "XelisHash v3 self-test FAILED (reference vector for 112 zero bytes)";
        return false;
    }
    detail = "XelisHash v3 self-test passed (reference vector for 112 zero bytes)";
    return true;
}

int run_xelis_pool_session(const XelisSessionConfig& config, const std::atomic<bool>& stop) {
    auto& console = ConsoleOutput::instance();
    const std::string tag = "[" + config.label + " xelishash] ";
    const auto error = [&](const std::string& text) { console.log_error(std::string(kAnsiRed) + tag + text + kAnsiReset); };
    if (config.threads == 0 || config.threads > kXelisMaxThreads || config.endpoints.empty()) {
        error("no mining threads (1-256) or no pool endpoints configured");
        return 1;
    }
    std::string detail;
    if (!xelishash_self_test(detail)) {
        error(detail);
        return 1;
    }
    console.log_line(tag + detail + ", " + std::to_string(config.threads) + " thread(s), 531 KiB scratchpad each");
    const std::vector<unsigned> affinity_plan = plan_cpu_affinity(detect_cpu(), config.threads, config.affinity);
    if (config.affinity != CpuAffinity::None && affinity_plan.empty())
        error(std::string("--cpu-affinity ") + cpu_affinity_name(config.affinity) +
              ": CPU topology unavailable, threads are left to the OS scheduler");

    XelisStratumClient client;
    try {
        client.connect_and_login(config.endpoints, config.login, config.password);
    } catch (const OperationCancelled&) {
        return 0;
    } catch (const std::exception& e) {
        error(std::string("pool login failed: ") + e.what());
        return 1;
    }
    PowJob first;
    const auto waiting_since = Clock::now();
    while (!client.wait_for_first_job(first, std::chrono::milliseconds(200))) {
        if (stop.load(std::memory_order_relaxed)) {
            client.disconnect();
            return 0;
        }
        if (Clock::now() - waiting_since > std::chrono::seconds(60)) {
            error("no usable job from the pool within 60 s");
            client.disconnect();
            return 1;
        }
    }

    std::vector<HashCounter> counters(config.threads);
    std::atomic<uint64_t> submitted{0};
    std::atomic<bool> worker_failed{false};
    const auto session_start = Clock::now();
    {
        std::atomic<bool> halt{false};
        JoiningWorkers workers([&] { halt.store(true); });
        workers.reserve(config.threads);
        for (unsigned t = 0; t < config.threads; ++t) {
            workers.emplace_back([&, t] {
                try {
                    if (config.lower_thread_priority) lower_current_thread_priority();
                    if (!affinity_plan.empty() && !pin_current_thread_to_logical(affinity_plan[t]))
                        error("thread " + std::to_string(t) + " could not be pinned to logical CPU " + std::to_string(affinity_plan[t]));
                    std::vector<uint64_t> scratch(kXelisV3Words);
                    PowJob local = client.current_job();
                    uint64_t counter = random_counter();
                    uint32_t until_check = 0;
                    uint8_t work[kXelisWorkSize];
                    uint8_t hash[32];
                    while (!stop.load(std::memory_order_relaxed) && !halt.load(std::memory_order_relaxed)) {
                        if (until_check == 0) {
                            until_check = kJobCheckInterval;
                            if (!client.pool_link_up()) {
                                interruptible_sleep(std::chrono::milliseconds(250), [&] {
                                    return stop.load(std::memory_order_relaxed) || halt.load(std::memory_order_relaxed) ||
                                           client.pool_link_up();
                                });
                                until_check = 0;
                                continue;
                            }
                            if (client.job_sequence() != local.sequence) local = client.current_job();
                            if (local.sequence == 0 || local.paused || local.blob.size() != kXelisWorkSize) {
                                interruptible_sleep(std::chrono::milliseconds(100), [&] { return stop.load(std::memory_order_relaxed); });
                                until_check = 0;
                                continue;
                            }
                        }
                        --until_check;
                        const uint64_t nonce = (static_cast<uint64_t>(t) << 56) | (counter & kCounterMask);
                        counter = (counter + 1) & kCounterMask;
                        xelis_write_nonce(local, nonce, work);
                        xelis_hash_v3(work, scratch.data(), hash);
                        counters[t].hashes.fetch_add(1, std::memory_order_relaxed);
                        if (!hash_meets_target(hash, local.target)) continue;
                        if (client.submit(local, nonce, t)) {
                            submitted.fetch_add(1, std::memory_order_relaxed);
                            char text[160];
                            std::snprintf(text, sizeof(text), "thread %u: share submitted for job %s, nonce %016llx", t,
                                          sanitize_for_console(local.job_id.substr(0, 32)).c_str(),
                                          static_cast<unsigned long long>(nonce));
                            console.log_line(tag + text);
                        }
                    }
                } catch (const OperationCancelled&) {
                } catch (const std::exception& e) {
                    worker_failed.store(true);
                    error("thread " + std::to_string(t) + " stopped: " + e.what());
                }
            });
        }

        uint64_t last_total = total_of(counters);
        auto last_report = Clock::now();
        bool last_link = true;
        while (!stop.load(std::memory_order_relaxed)) {
            interruptible_sleep(std::chrono::milliseconds(200), [&] { return stop.load(std::memory_order_relaxed); });
            if (worker_failed.load()) break;
            const bool link = client.pool_link_up();
            if (link != last_link) {
                last_link = link;
                console.log_line(tag + (link ? "pool link is back: mining resumes" : "no pool for 5 s: mining paused until it reconnects"));
            }
            const auto now = Clock::now();
            if (now - last_report < std::chrono::seconds(10)) continue;
            const PowJob latest = client.current_job();
            const uint64_t total = total_of(counters);
            const double instant = static_cast<double>(total - last_total) / std::chrono::duration<double>(now - last_report).count();
            const double average = static_cast<double>(total) / seconds_since(session_start);
            const double per_share = 1.157920892373162e77 / (u256_be_to_double(latest.target) + 1.0);
            const double pool = static_cast<double>(client.shares_accepted()) * per_share / seconds_since(session_start);
            char line[400];
            std::snprintf(line, sizeof(line),
                          "[status %s xelishash]\n%s: %s (10s)  %s (avg)  %s (pool)\n%llu submitted / %llu accepted / %llu "
                          "rejected, job %s, %.3g hashes per share\n",
                          config.label.c_str(), config.label.c_str(), format_hashrate(instant).c_str(),
                          format_hashrate(average).c_str(), format_hashrate(pool).c_str(),
                          static_cast<unsigned long long>(submitted.load()),
                          static_cast<unsigned long long>(client.shares_accepted()),
                          static_cast<unsigned long long>(client.shares_rejected()),
                          sanitize_for_console(latest.job_id).c_str(), per_share);
            console.set_status(line);
            last_total = total;
            last_report = now;
        }
    }

    console.log_line(tag + "stopping");
    client.disconnect();
    return worker_failed.load() ? 1 : 0;
}

int run_xelis_benchmark(const XelisBenchmarkConfig& config, const std::atomic<bool>& stop) {
    auto& console = ConsoleOutput::instance();
    const unsigned threads = std::clamp<unsigned>(config.threads, 1, kXelisMaxThreads);
    std::string detail;
    if (!xelishash_self_test(detail)) {
        console.log_error(std::string(kAnsiRed) + detail + kAnsiReset);
        return 1;
    }
    std::printf("XelisHash v3 benchmark: threads=%u, 531 KiB scratchpad per thread\n%s\n", threads, detail.c_str());
    const std::vector<unsigned> plan = plan_cpu_affinity(detect_cpu(), threads, config.affinity);
    try {
        if (config.warmup_seconds > 0) {
            std::printf("Warming up for %d s...\n", config.warmup_seconds);
            measure_xelis_rate(threads, plan, config.warmup_seconds, stop);
        }
        std::vector<double> samples;
        for (int run = 0; run < config.runs && !stop.load(); ++run) {
            const double rate = measure_xelis_rate(threads, plan, config.seconds, stop);
            samples.push_back(rate);
            std::printf("  run %d/%d: %s\n", run + 1, config.runs, format_hashrate(rate).c_str());
        }
        if (samples.empty()) return 0;
        const BenchmarkSummary summary = summarize_benchmark(samples);
        std::printf("XelisHash median: %s; mean: %.1f H/s; variance: %.1f (H/s)^2; runs: %zu; per thread: %s\n",
                    format_hashrate(summary.median).c_str(), summary.mean, summary.variance, summary.samples,
                    format_hashrate(summary.median / threads).c_str());
    } catch (const std::exception& e) {
        console.log_error(std::string(kAnsiRed) + e.what() + kAnsiReset);
        return 1;
    }
    return 0;
}

}
