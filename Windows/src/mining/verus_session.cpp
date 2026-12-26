#include "mining/verus_session.hpp"

#include <algorithm>
#include <array>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <random>
#include <stdexcept>
#include <thread>

#include "cpu/cpu_info.hpp"
#include "crypto/verushash.hpp"
#include "mining/benchmark.hpp"
#include "mining/worker_group.hpp"
#include "net/verus_client.hpp"
#include "net/verus_protocol.hpp"
#include "util/cancellation.hpp"
#include "util/console_color.hpp"
#include "util/console_output.hpp"
#include "util/interruptible_sleep.hpp"
#include "util/sanitize.hpp"

namespace floppa {
namespace {

using Clock = std::chrono::steady_clock;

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

uint32_t random_salt() {
    std::random_device device;
    return (static_cast<uint32_t>(device()) << 16) ^ static_cast<uint32_t>(device());
}

std::vector<unsigned> affinity_plan_for(const std::string& tag, unsigned threads, CpuAffinity affinity) {
    auto& console = ConsoleOutput::instance();
    const std::vector<unsigned> plan = plan_cpu_affinity(detect_cpu(), threads, affinity);
    if (affinity != CpuAffinity::None) {
        if (plan.empty()) {
            console.log_error(std::string(kAnsiRed) + tag + "--cpu-affinity " + cpu_affinity_name(affinity) +
                              ": CPU topology unavailable, threads are left to the OS scheduler" + kAnsiReset);
        } else {
            std::string cpus;
            for (unsigned logical : plan) cpus += (cpus.empty() ? "" : ",") + std::to_string(logical);
            console.log_line(tag + "affinity " + cpu_affinity_name(affinity) + ": logical CPUs " + cpus);
        }
    }
    return plan;
}

double measure_verus_rate(unsigned threads, const std::vector<unsigned>& plan, int seconds, const std::atomic<bool>& stop) {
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
                    VerusHasherV2_2 hasher;
                    std::array<uint8_t, kVerusHashedSize> work = verushash_reference_block();
                    verus_clear_non_canonical(work.data(), work.size());
                    hasher.prepare(work.data(), kVerusHashedSize - kVerusNonceSpaceSize);
                    uint8_t tail[kVerusNonceSpaceSize];
                    std::memcpy(tail, work.data() + kVerusHashedSize - kVerusNonceSpaceSize, sizeof(tail));
                    tail[7] = static_cast<uint8_t>(t);
                    uint64_t counter = 0;
                    ready.fetch_add(1);
                    counted = true;
                    while (!go.load()) std::this_thread::yield();
                    while (!halt.load(std::memory_order_relaxed) && !stop.load(std::memory_order_relaxed)) {
                        for (size_t i = 0; i < 7; ++i) tail[8 + i] = static_cast<uint8_t>(counter >> (8 * i));
                        ++counter;
                        (void)hasher.hash_tail(tail, sizeof(tail));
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
    if (failed.load()) throw std::runtime_error("VerusHash measurement worker failed");
    return static_cast<double>(total_of(counters)) / seconds_since(start);
}

}

int run_verus_pool_session(const VerusSessionConfig& config, const std::atomic<bool>& stop) {
    auto& console = ConsoleOutput::instance();
    const std::string tag = "[" + config.label + " verushash] ";
    const auto error = [&](const std::string& text) { console.log_error(std::string(kAnsiRed) + tag + text + kAnsiReset); };
    if (config.threads == 0 || config.threads > kVerusMaxThreads || config.endpoints.empty()) {
        error("no mining threads (1-256) or no pool endpoints configured");
        return 1;
    }
    std::string detail;
    if (!verushash_self_test(detail)) {
        error(detail);
        return 1;
    }
    console.log_line(tag + detail + ", " + std::to_string(config.threads) + " thread(s)");
    const std::vector<unsigned> affinity_plan = affinity_plan_for(tag, config.threads, config.affinity);

    VerusStratumClient client;
    try {
        client.connect_and_login(config.endpoints, config.login, config.password);
    } catch (const OperationCancelled&) {
        return 0;
    } catch (const std::exception& e) {
        error(std::string("pool login failed: ") + e.what());
        return 1;
    }

    VerusJob first;
    const auto waiting_since = Clock::now();
    while (!client.wait_for_first_job(first, std::chrono::milliseconds(200))) {
        if (stop.load(std::memory_order_relaxed)) {
            client.disconnect();
            return 0;
        }
        if (Clock::now() - waiting_since > std::chrono::seconds(30)) {
            error("no usable job from the pool within 30 s");
            client.disconnect();
            return 1;
        }
    }

    std::vector<HashCounter> counters(config.threads);
    std::atomic<uint64_t> submitted{0};
    std::atomic<bool> worker_failed{false};
    std::atomic<unsigned> reference_mismatches{0};
    const uint32_t salt = random_salt();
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
                        error("thread " + std::to_string(t) + " could not be pinned to logical CPU " +
                              std::to_string(affinity_plan[t]));
                    VerusHasherV2_2 hasher;
                    VerusHasherV2_2 verifier(VerusImplementation::Portable);
                    const uint8_t agent = static_cast<uint8_t>(t);
                    VerusJob local = client.current_job();
                    std::array<uint8_t, kVerusHashedSize> work{};
                    uint8_t nonce_space[kVerusNonceSpaceSize];
                    uint64_t counter = 0;
                    const auto rebuild = [&] {
                        verus_write_nonce_space(local, salt, agent, 0, nonce_space);
                        verus_build_work(local, nonce_space, work.data());
                        hasher.prepare(work.data(), kVerusHashedSize - kVerusNonceSpaceSize);
                        counter = 0;
                    };
                    rebuild();
                    while (!stop.load(std::memory_order_relaxed) && !halt.load(std::memory_order_relaxed)) {
                        if ((counter & 63) == 0 && !client.pool_link_up()) {
                            interruptible_sleep(std::chrono::milliseconds(250), [&] {
                                return stop.load(std::memory_order_relaxed) || halt.load(std::memory_order_relaxed) ||
                                       client.pool_link_up();
                            });
                            continue;
                        }
                        if ((counter & 63) == 0 && client.job_sequence() != local.sequence) {
                            VerusJob latest = client.current_job();
                            const bool new_search_space = !verus_same_nonce_space(latest, local);
                            local = std::move(latest);
                            if (new_search_space) rebuild();
                        }
                        verus_write_nonce_space(local, salt, agent, counter++, nonce_space);
                        const std::array<uint8_t, 32> hash = hasher.hash_tail(nonce_space, kVerusNonceSpaceSize);
                        counters[t].hashes.fetch_add(1, std::memory_order_relaxed);
                        if (!verus_hash_meets_target(hash, local.target)) continue;
                        std::array<uint8_t, kVerusHashedSize> check{};
                        verus_build_work(local, nonce_space, check.data());
                        if (verifier.hash(check.data(), check.size()) != hash) {
                            error("thread " + std::to_string(t) + ": fast-path hash disagrees with the portable reference; share not sent");
                            if (reference_mismatches.fetch_add(1) + 1 >= 3)
                                throw std::runtime_error(
                                    "VerusHash fast path disagreed with the portable reference 3 times; stopping instead "
                                    "of losing every share");
                            continue;
                        }
                        if (client.submit(local, nonce_space, t)) submitted.fetch_add(1, std::memory_order_relaxed);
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
                console.log_line(tag + (link ? "pool link is back: mining resumes"
                                            : "no pool for 5 s: mining paused until it reconnects"));
            }
            const auto now = Clock::now();
            if (now - last_report < std::chrono::seconds(10)) continue;
            const VerusJob latest = client.current_job();
            const uint64_t total = total_of(counters);
            const double instant = static_cast<double>(total - last_total) / std::chrono::duration<double>(now - last_report).count();
            const double average = static_cast<double>(total) / seconds_since(session_start);
            const double per_share = verus_hashes_per_share(latest.target);
            const double pool = static_cast<double>(client.shares_accepted()) * per_share / seconds_since(session_start);
            char line[400];
            std::snprintf(line, sizeof(line),
                          "[status %s verushash]\n%s: %s (10s)  %s (avg)  %s (pool)\n%llu submitted / %llu accepted / %llu "
                          "rejected, job %s, diff %.0f\n",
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

int run_verus_benchmark(const VerusBenchmarkConfig& config, const std::atomic<bool>& stop) {
    auto& console = ConsoleOutput::instance();
    const unsigned threads = std::clamp<unsigned>(config.threads, 1, static_cast<unsigned>(kVerusMaxThreads));
    std::string detail;
    if (!verushash_self_test(detail)) {
        console.log_error(std::string(kAnsiRed) + detail + kAnsiReset);
        return 1;
    }
    std::printf("VerusHash benchmark: %s implementation, threads=%u\n%s\n", VerusHasherV2_2().implementation_name(), threads,
                detail.c_str());
    const std::vector<unsigned> plan = plan_cpu_affinity(detect_cpu(), threads, config.affinity);
    std::printf("Affinity: %s%s\n", cpu_affinity_name(config.affinity),
                config.affinity != CpuAffinity::None && plan.empty() ? " (topology unavailable, not applied)" : "");
    try {
        if (config.warmup_seconds > 0) {
            std::printf("Warming up for %d s...\n", config.warmup_seconds);
            measure_verus_rate(threads, plan, config.warmup_seconds, stop);
        }
        std::vector<double> samples;
        for (int run = 0; run < config.runs && !stop.load(); ++run) {
            const double rate = measure_verus_rate(threads, plan, config.seconds, stop);
            samples.push_back(rate);
            std::printf("  run %d/%d: %s\n", run + 1, config.runs, format_hashrate(rate).c_str());
        }
        if (samples.empty()) return 0;
        const BenchmarkSummary summary = summarize_benchmark(samples);
        std::printf("VerusHash median: %s; mean: %.1f H/s; variance: %.1f (H/s)^2; runs: %zu; per thread: %s\n",
                    format_hashrate(summary.median).c_str(), summary.mean, summary.variance, summary.samples,
                    format_hashrate(summary.median / threads).c_str());
        std::printf("Power/efficiency/temperature: unavailable; thermal stability not established.\n");
    } catch (const std::exception& e) {
        console.log_error(std::string(kAnsiRed) + e.what() + kAnsiReset);
        return 1;
    }
    return 0;
}

}
