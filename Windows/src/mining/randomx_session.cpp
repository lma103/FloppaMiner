#include "mining/randomx_session.hpp"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <memory>
#include <stdexcept>
#include <thread>

#include "cpu/cpu_info.hpp"
#include "cpu/randomx_engine.hpp"
#include "mining/benchmark.hpp"
#include "mining/worker_group.hpp"
#include "net/cryptonote_client.hpp"
#include "net/cryptonote_protocol.hpp"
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

std::string seed_prefix(const std::array<uint8_t, 32>& seed) {
    static const char digits[] = "0123456789abcdef";
    std::string out;
    for (size_t i = 0; i < 6; ++i) {
        out.push_back(digits[seed[i] >> 4]);
        out.push_back(digits[seed[i] & 15]);
    }
    return out + "...";
}

double seconds_since(Clock::time_point start) { return std::chrono::duration<double>(Clock::now() - start).count(); }

uint64_t total_of(const std::vector<HashCounter>& counters) {
    uint64_t total = 0;
    for (const auto& counter : counters) total += counter.hashes.load(std::memory_order_relaxed);
    return total;
}

bool same_key(const RandomxContext& context, const std::array<uint8_t, 32>& seed) {
    return context.key().size() == seed.size() && std::equal(seed.begin(), seed.end(), context.key().begin());
}

RandomxRuntimeFlags session_flags(bool full_dataset, uint64_t budget, unsigned init_threads, RandomxOptions& options) {
    options.full_dataset = full_dataset;
    options.memory_budget_bytes = budget;
    options.init_threads = std::max(1u, init_threads);
    const CpuInfo cpu = detect_cpu();
    return choose_randomx_flags(cpu.features, randomx_host_uses_x86_feature_gate(), options, randomx_library_recommended_flags());
}

constexpr int kRandomxSettleSeconds = 20;

const std::vector<uint8_t>& benchmark_blob() {
    static const std::vector<uint8_t> blob = {
        0x0b, 0x0b, 0x98, 0xbe, 0xa7, 0xe8, 0x05, 0xe0, 0x01, 0x0a, 0x21, 0x26, 0xd2, 0x87, 0xa2, 0xa0, 0xcc, 0x83, 0x3d,
        0x31, 0x2c, 0xb7, 0x86, 0x38, 0x5a, 0x7c, 0x2f, 0x9d, 0xe6, 0x9d, 0x25, 0x53, 0x7f, 0x58, 0x4a, 0x9b, 0xc9, 0x97,
        0x7b, 0x00, 0x00, 0x00, 0x00, 0x66, 0x6f, 0xd8, 0x75, 0x3b, 0xf6, 0x1a, 0x86, 0x31, 0xf1, 0x29, 0x84, 0xe3, 0xfd,
        0x44, 0xf4, 0x01, 0x4e, 0xca, 0x62, 0x92, 0x76, 0x81, 0x7b, 0x56, 0xf3, 0x2e, 0x9b, 0x68, 0xbd, 0x82, 0xf4, 0x16};
    return blob;
}

double measure_randomx_rate(const RandomxContext& context, const RandomxRuntimeFlags& flags, unsigned threads,
                            const std::vector<unsigned>& plan, int seconds, const std::atomic<bool>& stop) {
    std::vector<HashCounter> counters(threads);
    std::atomic<bool> go{false}, halt{false}, failed{false};
    std::atomic<unsigned> ready{0};
    Clock::time_point start;
    {
        JoiningWorkers workers([&] { halt.store(true); go.store(true); });
        workers.reserve(threads);
        for (unsigned t = 0; t < threads; ++t) {
            workers.emplace_back([&, t] {
                bool counted = false;
                try {
                    if (t < plan.size()) pin_current_thread_to_logical(plan[t]);
                    RandomxVm vm(context, flags);
                    std::vector<uint8_t> blob = benchmark_blob();
                    uint32_t nonce = t << 24;
                    bool primed = false;
                    ready.fetch_add(1);
                    counted = true;
                    while (!go.load()) std::this_thread::yield();
                    while (!halt.load(std::memory_order_relaxed) && !stop.load(std::memory_order_relaxed)) {
                        cryptonote_write_nonce(blob, 39, nonce++);
                        if (!primed) {
                            vm.begin(blob.data(), blob.size());
                            primed = true;
                            continue;
                        }
                        vm.next(blob.data(), blob.size());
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
    if (failed.load()) throw std::runtime_error("RandomX measurement worker failed");
    return static_cast<double>(total_of(counters)) / seconds_since(start);
}

}

int run_randomx_pool_session(const RandomxSessionConfig& config, const std::atomic<bool>& stop) {
    auto& console = ConsoleOutput::instance();
    const std::string tag = "[" + config.label + " rx/0] ";
    const auto error = [&](const std::string& text) { console.log_error(std::string(kAnsiRed) + tag + text + kAnsiReset); };
    if (config.threads == 0 || config.endpoints.empty()) {
        error("no mining threads or no pool endpoints configured");
        return 1;
    }

    RandomxOptions options;
    const RandomxRuntimeFlags flags = session_flags(config.full_dataset, config.memory_budget_bytes, config.threads, options);
    console.log_line(tag + "engine: " + flags.describe() + ", " + std::to_string(config.threads) + " thread(s)");
    std::string detail;
    try {
        if (!randomx_self_test(flags, detail)) {
            error(detail);
            return 1;
        }
    } catch (const OperationCancelled&) {
        return 0;
    }
    console.log_line(tag + detail);

    const std::vector<unsigned> affinity_plan = plan_cpu_affinity(detect_cpu(), config.threads, config.affinity);
    if (config.affinity != CpuAffinity::None) {
        if (affinity_plan.empty()) {
            error(std::string("--cpu-affinity ") + cpu_affinity_name(config.affinity) +
                  ": CPU topology unavailable, threads are left to the OS scheduler");
        } else {
            std::string cpus;
            for (unsigned logical : affinity_plan) cpus += (cpus.empty() ? "" : ",") + std::to_string(logical);
            console.log_line(tag + "affinity " + cpu_affinity_name(config.affinity) + ": logical CPUs " + cpus);
        }
    }

    CryptoNoteClient client("rx/0");
    try {
        client.connect_and_login(config.endpoints, config.login, config.password);
    } catch (const OperationCancelled&) {
        return 0;
    } catch (const std::exception& e) {
        error(std::string("pool login failed: ") + e.what());
        return 1;
    }

    CryptoNoteJob job;
    const auto waiting_since = Clock::now();
    while (!client.wait_for_first_job(job, std::chrono::milliseconds(200))) {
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
    const auto session_start = Clock::now();
    bool session_failed = false;

    while (!stop.load(std::memory_order_relaxed) && !session_failed) {
        const auto seed = job.seed_hash;
        console.set_status("[status " + config.label + " rx/0]\n" + config.label + ": not hashing, preparing the " +
                           (flags.full_dataset ? "dataset" : "light cache") + " for seed " + seed_prefix(seed) + "\n");
        console.log_line(tag + "initializing " + (flags.full_dataset ? "dataset" : "light cache") + " for seed " + seed_prefix(seed));
        const auto build_start = Clock::now();
        std::unique_ptr<RandomxContext> context;
        try {
            int last_percent = -1;
            context = std::make_unique<RandomxContext>(seed.data(), seed.size(), flags, options, [&](uint64_t done, uint64_t total) {
                const int percent = static_cast<int>(done * 100 / std::max<uint64_t>(1, total));
                if (percent / 25 != last_percent / 25) console.log_line(tag + "dataset " + std::to_string(percent) + "%");
                last_percent = percent;
            });
            if (context->full_dataset()) {
                RandomxVm full_vm(*context, flags);
                RandomxVm light_vm(*context, flags, true);
                if (full_vm.hash(job.blob.data(), job.blob.size()) != light_vm.hash(job.blob.data(), job.blob.size()))
                    throw std::runtime_error("full dataset hash disagrees with the light reference on the current job");
            }
        } catch (const OperationCancelled&) {
            break;
        } catch (const std::exception& e) {
            error(e.what());
            session_failed = true;
            break;
        }
        char ready[512];
        std::snprintf(ready, sizeof(ready), "ready in %.1f s (%llu MiB, large pages: %s)", seconds_since(build_start),
                      static_cast<unsigned long long>(context->memory_bytes() >> 20), context->large_pages_status().c_str());
        console.log_line(tag + ready);

        std::atomic<bool> seed_changed{false};
        std::atomic<bool> worker_failed{false};
        {
            JoiningWorkers workers([&] { seed_changed.store(true); });
            workers.reserve(config.threads);
            for (unsigned t = 0; t < config.threads; ++t) {
                workers.emplace_back([&, t] {
                    try {
                        if (config.lower_thread_priority) lower_current_thread_priority();
                        if (!affinity_plan.empty() && !pin_current_thread_to_logical(affinity_plan[t]))
                            error("thread " + std::to_string(t) + " could not be pinned to logical CPU " +
                                  std::to_string(affinity_plan[t]));
                        RandomxVm vm(*context, flags);
                        CryptoNoteJob local = client.current_job();
                        if (!same_key(*context, local.seed_hash)) {
                            seed_changed.store(true);
                            return;
                        }
                        CryptoNoteNonceRange range = cryptonote_nonce_range(local, config.threads, t);
                        std::vector<uint8_t> blob = local.blob;
                        RandomxNonceCursor cursor;
                        uint64_t warned_sequence = 0;
                        bool primed = false;
                        uint32_t primed_nonce = 0;
                        while (!stop.load(std::memory_order_relaxed) && !seed_changed.load(std::memory_order_relaxed)) {
                            if (!client.pool_link_up()) {
                                primed = false;
                                interruptible_sleep(std::chrono::milliseconds(250), [&] {
                                    return stop.load(std::memory_order_relaxed) || seed_changed.load(std::memory_order_relaxed) ||
                                           client.pool_link_up();
                                });
                                continue;
                            }
                            if (((cursor.position() & 31) == 0 || cursor.position() >= range.count) &&
                                client.job_sequence() != local.sequence) {
                                CryptoNoteJob latest = client.current_job();
                                if (!same_key(*context, latest.seed_hash)) {
                                    seed_changed.store(true);
                                    break;
                                }
                                const bool new_search_space = !cryptonote_same_nonce_space(latest, local);
                                local = std::move(latest);
                                primed = false;
                                range = cryptonote_nonce_range(local, config.threads, t);
                                if (new_search_space) {
                                    blob = local.blob;
                                    cursor.reset();
                                }
                            }
                            uint32_t nonce = 0;
                            if (!cursor.next(range.first, range.count, nonce)) {
                                primed = false;
                                if (warned_sequence != local.sequence) {
                                    warned_sequence = local.sequence;
                                    console.log_line(tag + "thread " + std::to_string(t) + " exhausted its nonce range for job " +
                                                     sanitize_for_console(local.job_id) + "; waiting for new work");
                                }
                                interruptible_sleep(std::chrono::milliseconds(100), [&] {
                                    return stop.load(std::memory_order_relaxed) || seed_changed.load(std::memory_order_relaxed);
                                });
                                continue;
                            }
                            cryptonote_write_nonce(blob, local.nonce_offset, nonce);
                            if (!primed) {
                                vm.begin(blob.data(), blob.size());
                                primed = true;
                                primed_nonce = nonce;
                                continue;
                            }
                            const RandomxHash hash = vm.next(blob.data(), blob.size());
                            counters[t].hashes.fetch_add(1, std::memory_order_relaxed);
                            const uint32_t hashed_nonce = primed_nonce;
                            primed_nonce = nonce;
                            if (cryptonote_hash_meets_target(hash.data(), local.target) &&
                                client.submit(local, hashed_nonce, hash.data(), t))
                                submitted.fetch_add(1, std::memory_order_relaxed);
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
            while (!stop.load(std::memory_order_relaxed) && !seed_changed.load(std::memory_order_relaxed)) {
                interruptible_sleep(std::chrono::milliseconds(200), [&] {
                    return stop.load(std::memory_order_relaxed) || seed_changed.load(std::memory_order_relaxed);
                });
                if (worker_failed.load()) {
                    session_failed = true;
                    seed_changed.store(true);
                    break;
                }
                const bool link = client.pool_link_up();
                if (link != last_link) {
                    last_link = link;
                    console.log_line(tag + (link ? "pool link is back: mining resumes"
                                                : "no pool for 5 s: mining paused until it reconnects"));
                }
                const CryptoNoteJob latest = client.current_job();
                if (!same_key(*context, latest.seed_hash)) {
                    seed_changed.store(true);
                    break;
                }
                const auto now = Clock::now();
                if (now - last_report < std::chrono::seconds(10)) continue;
                const uint64_t total = total_of(counters);
                const double instant = static_cast<double>(total - last_total) / std::chrono::duration<double>(now - last_report).count();
                const double average = static_cast<double>(total) / seconds_since(session_start);
                const double pool = static_cast<double>(client.shares_accepted()) * cryptonote_hashes_per_share(latest.target) /
                                    seconds_since(session_start);
                char line[400];
                std::snprintf(line, sizeof(line),
                              "[status %s rx/0]\n%s: %s (10s)  %s (avg)  %s (pool)\n%llu submitted / %llu accepted / %llu rejected, job %s%s, diff %.0f\n",
                              config.label.c_str(), config.label.c_str(), format_hashrate(instant).c_str(),
                              format_hashrate(average).c_str(), format_hashrate(pool).c_str(),
                              static_cast<unsigned long long>(submitted.load()),
                              static_cast<unsigned long long>(client.shares_accepted()),
                              static_cast<unsigned long long>(client.shares_rejected()), sanitize_for_console(latest.job_id).c_str(),
                              latest.has_height ? (" height " + std::to_string(latest.height)).c_str() : "",
                              cryptonote_hashes_per_share(latest.target));
                console.set_status(line);
                last_total = total;
                last_report = now;
            }
        }

        if (stop.load(std::memory_order_relaxed) || session_failed) break;
        job = client.current_job();
    }

    console.log_line(tag + "stopping");
    client.disconnect();
    return session_failed ? 1 : 0;
}

int run_randomx_benchmark(const RandomxBenchmarkConfig& config, const std::atomic<bool>& stop) {
    auto& console = ConsoleOutput::instance();
    RandomxOptions options;
    const unsigned threads = std::max(1u, config.threads);
    const RandomxRuntimeFlags flags = session_flags(config.full_dataset, config.memory_budget_bytes, threads, options);
    std::printf("RandomX benchmark: %s, threads=%u\n", flags.describe().c_str(), threads);
    std::string detail;
    if (!randomx_self_test(flags, detail)) {
        console.log_error(std::string(kAnsiRed) + detail + kAnsiReset);
        return 1;
    }
    std::printf("%s\n", detail.c_str());

    const std::array<uint8_t, 32> seed{};

    std::unique_ptr<RandomxContext> context;
    const auto build_start = Clock::now();
    try {
        context = std::make_unique<RandomxContext>(seed.data(), seed.size(), flags, options);
    } catch (const OperationCancelled&) {
        return 0;
    } catch (const std::exception& e) {
        console.log_error(std::string(kAnsiRed) + e.what() + kAnsiReset);
        return 1;
    }
    std::printf("Initialization: %.2f s, %llu MiB (cache%s), large pages: %s\n", seconds_since(build_start),
                static_cast<unsigned long long>(context->memory_bytes() >> 20), context->full_dataset() ? " + dataset" : " only",
                context->large_pages_status().c_str());

    const std::vector<unsigned> affinity_plan = plan_cpu_affinity(detect_cpu(), threads, config.affinity);
    std::printf("Affinity: %s%s\n", cpu_affinity_name(config.affinity),
                config.affinity != CpuAffinity::None && affinity_plan.empty() ? " (topology unavailable, not applied)" : "");

    const auto measure = [&](int seconds) {
        return measure_randomx_rate(*context, flags, threads, affinity_plan, seconds, stop);
    };

    try {
        const int warmup = (std::max)(config.warmup_seconds, kRandomxSettleSeconds);
        if (warmup > config.warmup_seconds)
            std::printf("Warming up for %d s (raised from %d s: RandomX needs time to settle after the dataset is built)...\n",
                        warmup, config.warmup_seconds);
        else
            std::printf("Warming up for %d s...\n", warmup);
        measure(warmup);
        std::vector<double> samples;
        for (int run = 0; run < config.runs && !stop.load(); ++run) {
            const double rate = measure(config.seconds);
            samples.push_back(rate);
            std::printf("  run %d/%d: %s\n", run + 1, config.runs, format_hashrate(rate).c_str());
        }
        if (samples.empty()) return 0;
        const BenchmarkSummary summary = summarize_benchmark(samples);
        std::printf("RandomX median: %s; mean: %.1f H/s; variance: %.1f (H/s)^2; runs: %zu; per thread: %s\n",
                    format_hashrate(summary.median).c_str(), summary.mean, summary.variance, summary.samples,
                    format_hashrate(summary.median / threads).c_str());
        std::printf("Power/efficiency/temperature: unavailable; thermal stability not established.\n");
    } catch (const std::exception& e) {
        console.log_error(std::string(kAnsiRed) + e.what() + kAnsiReset);
        return 1;
    }
    return 0;
}

RandomxTuneResult tune_randomx_cpu(const RandomxBenchmarkConfig& config, CpuTuneMode mode, unsigned reserve,
                                   unsigned default_threads, const std::atomic<bool>& stop) {
    auto& console = ConsoleOutput::instance();
    RandomxTuneResult result;
    const CpuInfo cpu = detect_cpu();
    RandomxOptions options;
    const RandomxRuntimeFlags flags = session_flags(config.full_dataset, config.memory_budget_bytes, cpu.logical_cores, options);
    std::string detail;
    try {
        if (!randomx_self_test(flags, detail)) {
            console.log_error(std::string(kAnsiRed) + detail + kAnsiReset);
            return result;
        }
    } catch (const OperationCancelled&) {
        return result;
    }

    const std::array<uint8_t, 32> seed{};
    std::unique_ptr<RandomxContext> context;
    try {
        context = std::make_unique<RandomxContext>(seed.data(), seed.size(), flags, options);
    } catch (const OperationCancelled&) {
        return result;
    } catch (const std::exception& e) {
        console.log_error(std::string(kAnsiRed) + e.what() + kAnsiReset);
        return result;
    }

    const std::vector<CpuTuneCandidate> candidates = cpu_tune_candidates(cpu, reserve, default_threads);
    std::printf("CPU tuning (%s, %s): %zu configurations, %d s warmup + %d s each; large pages: %s\n",
                cpu_tune_mode_name(mode), flags.describe().c_str(), candidates.size(), config.warmup_seconds, config.seconds,
                context->large_pages_status().c_str());
    try {
        const CpuTuneCandidate& largest = candidates.back();
        std::printf("Settling for %d s before the first measurement...\n", kRandomxSettleSeconds);
        measure_randomx_rate(*context, flags, largest.threads, plan_cpu_affinity(cpu, largest.threads, largest.affinity),
                             kRandomxSettleSeconds, stop);
        for (const auto& candidate : candidates) {
            if (stop.load()) return result;
            const std::vector<unsigned> plan = plan_cpu_affinity(cpu, candidate.threads, candidate.affinity);
            if (config.warmup_seconds > 0)
                measure_randomx_rate(*context, flags, candidate.threads, plan, config.warmup_seconds, stop);
            const double rate = measure_randomx_rate(*context, flags, candidate.threads, plan, config.seconds, stop);
            if (stop.load()) return result;
            result.measurements.push_back({candidate, rate});
            std::printf("  %2u thread(s), affinity %-8s %12s  (%s per thread)\n", candidate.threads,
                        cpu_affinity_name(candidate.affinity), format_hashrate(rate).c_str(),
                        format_hashrate(rate / candidate.threads).c_str());
        }
    } catch (const std::exception& e) {
        console.log_error(std::string(kAnsiRed) + "CPU tuning failed: " + e.what() + kAnsiReset);
        return result;
    }
    if (result.measurements.empty()) return result;
    result.best = choose_cpu_tune(result.measurements, mode);
    const CpuTuneMeasurement& best = result.measurements[result.best];
    std::printf("CPU tuning (%s) keeps %u thread(s), affinity %s: %s\n", cpu_tune_mode_name(mode), best.candidate.threads,
                cpu_affinity_name(best.candidate.affinity), format_hashrate(best.hashrate).c_str());
    result.completed = true;
    return result;
}

}
