#include "mining/randomx_session.hpp"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <memory>
#include <mutex>
#include <stdexcept>
#include <string>
#include <thread>

#if defined(__linux__)
#include <sys/resource.h>
#include <sys/syscall.h>
#include <unistd.h>
#endif

#include "cpu/cpu_info.hpp"
#include "cpu/randomx_engine.hpp"

#include <randomx.h>
#include "mining/benchmark.hpp"
#include "mining/hashrate_meter.hpp"
#include "mining/worker_group.hpp"
#include "net/cryptonote_client.hpp"
#include "net/cryptonote_protocol.hpp"
#include "net/login_refusal.hpp"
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

int64_t steady_ms() {
    return std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now().time_since_epoch()).count();
}

RandomxRuntimeFlags session_flags(bool full_dataset, bool jit, bool hardware_aes, uint64_t budget, unsigned init_threads,
                                  RandomxOptions& options) {
    options.full_dataset = full_dataset;
    options.jit = jit;
    options.hardware_aes = hardware_aes;
    options.large_pages = false;
    options.memory_budget_bytes = budget;
    options.init_threads = std::max(1u, init_threads);
    const CpuInfo cpu = detect_cpu();
    return choose_randomx_flags(cpu.features, randomx_host_uses_x86_feature_gate(), options,
                                randomx_library_recommended_flags());
}

}

void lower_current_thread_priority() {
#if defined(__linux__)
    setpriority(PRIO_PROCESS, static_cast<id_t>(syscall(SYS_gettid)), 10);
#endif
}

int run_randomx_pool_session(const RandomxSessionConfig& config, const std::atomic<bool>& stop) {
    auto& console = ConsoleOutput::instance();
    SessionStats dummy_stats;
    SessionStats& stats = config.stats != nullptr ? *config.stats : dummy_stats;
    const std::string tag = "[" + config.label + " rx/0] ";
    const auto fail = [&](const std::string& text) {
        console.log_error(std::string(kAnsiRed) + tag + text + kAnsiReset);
        stats.set_error(text);
        stats.set_phase(SessionPhase::Failed);
        return 1;
    };
    if (config.threads == 0 || config.endpoints.empty()) return fail("no mining threads or no pool endpoints configured");
    const auto active_cap = [&]() -> unsigned {
        if (config.active_threads == nullptr) return config.threads;
        return std::clamp(config.active_threads->load(std::memory_order_relaxed), 1u, config.threads);
    };
    stats.threads_configured.store(config.threads);

    const uint64_t full_bytes = randomx_required_bytes(true);
    const uint64_t light_bytes = randomx_required_bytes(false);
    bool full = false;
    if (config.dataset == DatasetPolicy::Full) {
        if (config.memory_budget_bytes < full_bytes)
            return fail("Dataset allocation failed: the full dataset needs " + std::to_string(full_bytes >> 20) +
                        " MiB, only " + std::to_string(config.memory_budget_bytes >> 20) +
                        " MiB can be used safely on this device (choose Light or Auto)");
        full = true;
    } else if (config.dataset == DatasetPolicy::Auto) {
        full = config.memory_budget_bytes >= full_bytes;
    }
    if (!full && config.memory_budget_bytes < light_bytes)
        return fail("Dataset allocation failed: even the " + std::to_string(light_bytes >> 20) +
                    " MiB light cache does not fit the memory available");

    stats.set_phase(SessionPhase::SelfTest);
    RandomxOptions options;
    RandomxRuntimeFlags flags = session_flags(full, config.allow_jit, config.allow_hardware_aes, config.memory_budget_bytes,
                                              active_cap(), options);
    std::string detail;
    try {
        bool passed = randomx_self_test(flags, detail);
        if (!passed && flags.jit) {
            console.log_error(std::string(kAnsiRed) + tag + detail + " -- retrying without the JIT" + kAnsiReset);
            flags = session_flags(full, false, config.allow_hardware_aes, config.memory_budget_bytes, active_cap(), options);
            passed = randomx_self_test(flags, detail);
        }
        if (!passed) return fail("Unsupported CPU: " + detail);
    } catch (const OperationCancelled&) {
        stats.set_phase(SessionPhase::Stopped);
        return 0;
    }
    console.log_line(std::string(kAnsiGreen) + tag + detail + kAnsiReset);
    stats.set_engine("RandomX rx/0, " + flags.describe());
    console.log_line(tag + "engine: " + flags.describe() + ", " + std::to_string(config.threads) + " thread(s)");

    CryptoNoteClient client("rx/0");
    stats.set_phase(SessionPhase::Connecting);
    CryptoNoteJob job;
    std::chrono::seconds retry_delay(5);
    for (;;) {
        if (stop.load(std::memory_order_relaxed)) {
            stats.set_phase(SessionPhase::Stopped);
            return 0;
        }
        try {
            client.connect_and_login(config.endpoints, config.login, config.password);
            bool got_job = false;
            const auto waiting_since = Clock::now();
            while (!stop.load(std::memory_order_relaxed) && Clock::now() - waiting_since < std::chrono::seconds(30))
                if ((got_job = client.wait_for_first_job(job, std::chrono::milliseconds(200)))) break;
            if (got_job) break;
            if (stop.load(std::memory_order_relaxed)) {
                client.disconnect();
                stats.set_phase(SessionPhase::Stopped);
                return 0;
            }
            console.log_error(std::string(kAnsiRed) + tag + "no usable job from the pool within 30 s" + kAnsiReset);
            client.disconnect();
        } catch (const OperationCancelled&) {
            stats.set_phase(SessionPhase::Stopped);
            return 0;
        } catch (const std::exception& e) {
            if (is_pool_refusal(e.what()))
                return fail(std::string("Pool connection failed: the pool refused the login (check the wallet address): ") +
                            e.what());
            console.log_error(std::string(kAnsiRed) + tag + "Pool connection failed: " + e.what() + kAnsiReset);
            stats.set_error(std::string("Pool connection failed: ") + e.what());
        }
        console.log_line(tag + "retrying in " + std::to_string(retry_delay.count()) + " s");
        interruptible_sleep(retry_delay, [&] { return stop.load(std::memory_order_relaxed); });
        retry_delay = std::min(retry_delay * 2, std::chrono::seconds(60));
    }
    stats.set_error("");
    stats.connected.store(client.connected());
    std::atomic<bool> pool_up{true};
    unsigned connected_samples = 0;

    std::vector<HashCounter> counters(config.threads);
    std::atomic<uint64_t> submitted{0};
    HashrateMeter meter;
    bool session_failed = false;
    std::mutex worker_error_mutex;
    std::string worker_error;
    bool meter_started = false;
    while (!stop.load(std::memory_order_relaxed) && !session_failed) {
        const auto seed = job.seed_hash;
        stats.hashrate_10s.store(0.0);
        stats.threads_active.store(0);
        stats.set_phase(SessionPhase::Preparing);
        console.log_line(tag + "initializing " + (flags.full_dataset ? "dataset (2080 MiB)" : "light cache (256 MiB)") +
                         " for seed " + seed_prefix(seed));
        const auto build_start = Clock::now();
        options.init_threads = std::max(1u, active_cap());
        if (config.background_priority) lower_current_thread_priority();
        std::unique_ptr<RandomxContext> context;
        try {
            int last_percent = -1;
            const auto progress = [&](uint64_t done, uint64_t total) {
                const int percent = static_cast<int>(done * 100 / std::max<uint64_t>(1, total));
                if (percent / 25 != last_percent / 25) console.log_line(tag + "dataset " + std::to_string(percent) + "%");
                last_percent = percent;
                stats.connected.store(client.connected());
            };
            try {
                context = std::make_unique<RandomxContext>(seed.data(), seed.size(), flags, options, progress);
            } catch (const OperationCancelled&) {
                throw;
            } catch (const std::exception& e) {
                if (!flags.full_dataset || config.dataset == DatasetPolicy::Full) throw;
                console.log_error(std::string(kAnsiRed) + tag + "Dataset allocation failed (" + e.what() +
                                  ") -- switching to light mode" + kAnsiReset);
                flags = session_flags(false, flags.jit, flags.hardware_aes, config.memory_budget_bytes, active_cap(), options);
                context = std::make_unique<RandomxContext>(seed.data(), seed.size(), flags, options, progress);
            }
            if (context->full_dataset()) {
                RandomxVm full_vm(*context, flags);
                RandomxVm light_vm(*context, flags, true);
                if (full_vm.hash(job.blob.data(), job.blob.size()) != light_vm.hash(job.blob.data(), job.blob.size()))
                    throw std::runtime_error("full dataset hash disagrees with the light reference on the current job");
            }
        } catch (const OperationCancelled&) {
            break;
        } catch (const std::exception& e) {
            client.disconnect();
            return fail(std::string("Dataset allocation failed: ") + e.what());
        }
        stats.dataset.store(static_cast<int>(context->full_dataset() ? DatasetMode::Full : DatasetMode::Light));
        stats.set_engine("RandomX rx/0, " + flags.describe());
        char ready[256];
        std::snprintf(ready, sizeof(ready), "ready in %.1f s (%llu MiB)", seconds_since(build_start),
                      static_cast<unsigned long long>(context->memory_bytes() >> 20));
        console.log_line(tag + ready);

        std::atomic<bool> seed_changed{false};
        std::atomic<bool> worker_failed{false};
        std::atomic<unsigned> reference_mismatches{0};
        {
            JoiningWorkers workers([&] { seed_changed.store(true); });
            workers.reserve(config.threads);
            for (unsigned t = 0; t < config.threads; ++t) {
                workers.emplace_back([&, t] {
                    try {
                        if (config.background_priority) lower_current_thread_priority();
                        RandomxVm vm(*context, flags);
                        std::unique_ptr<RandomxVm> reference;
                        CryptoNoteJob local = client.current_job();
                        if (!same_key(*context, local.seed_hash)) {
                            seed_changed.store(true);
                            return;
                        }
                        CryptoNoteNonceRange range = cryptonote_nonce_range(local, config.threads, t);
                        std::vector<uint8_t> blob = local.blob;
                        RandomxNonceCursor cursor;
                        uint64_t warned_sequence = 0;
                        while (!stop.load(std::memory_order_relaxed) && !seed_changed.load(std::memory_order_relaxed)) {
                            if (t >= active_cap() || !pool_up.load(std::memory_order_relaxed)) {
                                interruptible_sleep(std::chrono::milliseconds(250), [&] {
                                    return stop.load(std::memory_order_relaxed) ||
                                           seed_changed.load(std::memory_order_relaxed) ||
                                           (t < active_cap() && pool_up.load(std::memory_order_relaxed));
                                });
                                continue;
                            }
                            if (client.job_sequence() != local.sequence) {
                                CryptoNoteJob latest = client.current_job();
                                if (!same_key(*context, latest.seed_hash)) {
                                    seed_changed.store(true);
                                    break;
                                }
                                const bool new_search_space = !cryptonote_same_nonce_space(latest, local);
                                local = std::move(latest);
                                range = cryptonote_nonce_range(local, config.threads, t);
                                if (new_search_space) {
                                    blob = local.blob;
                                    cursor.reset();
                                }
                            }
                            uint32_t nonce = 0;
                            if (!cursor.next(range.first, range.count, nonce)) {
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
                            const RandomxHash hash = vm.hash(blob.data(), blob.size());
                            counters[t].hashes.fetch_add(1, std::memory_order_relaxed);
                            if (!cryptonote_hash_meets_target(hash.data(), local.target)) continue;
                            if (!reference) {
                                RandomxRuntimeFlags interpreter = flags;
                                interpreter.jit = false;
                                interpreter.secure_jit = false;
                                interpreter.full_dataset = false;
                                interpreter.vm_flags =
                                    flags.vm_flags & ~(RANDOMX_FLAG_JIT | RANDOMX_FLAG_SECURE | RANDOMX_FLAG_FULL_MEM);
                                reference = std::make_unique<RandomxVm>(*context, interpreter, true);
                            }
                            if (reference->hash(blob.data(), blob.size()) != hash) {
                                console.log_error(std::string(kAnsiRed) + tag + "thread " + std::to_string(t) +
                                                  ": hash disagrees with the reference interpreter; share not sent" +
                                                  kAnsiReset);
                                if (reference_mismatches.fetch_add(1) + 1 >= 3)
                                    throw std::runtime_error(
                                        "RandomX disagreed with its reference interpreter 3 times; stopping instead of "
                                        "sending invalid shares");
                                continue;
                            }
                            if (client.submit(local, nonce, hash.data(), t))
                                submitted.fetch_add(1, std::memory_order_relaxed);
                        }
                    } catch (const OperationCancelled&) {
                    } catch (const std::exception& e) {
                        {
                            std::lock_guard<std::mutex> lock(worker_error_mutex);
                            if (worker_error.empty()) worker_error = e.what();
                        }
                        worker_failed.store(true);
                        console.log_error(std::string(kAnsiRed) + tag + "thread " + std::to_string(t) + " stopped: " +
                                          e.what() + kAnsiReset);
                    }
                });
            }
            stats.set_phase(SessionPhase::Mining);
            if (!meter_started) {
                meter.start(Clock::now(), total_of(counters));
                stats.mining_since_ms.store(steady_ms());
                meter_started = true;
            }
            auto last_log = Clock::now();
            while (!stop.load(std::memory_order_relaxed) && !seed_changed.load(std::memory_order_relaxed)) {
                interruptible_sleep(std::chrono::milliseconds(1000), [&] {
                    return stop.load(std::memory_order_relaxed) || seed_changed.load(std::memory_order_relaxed);
                });
                if (worker_failed.load()) {
                    session_failed = true;
                    seed_changed.store(true);
                    break;
                }
                const CryptoNoteJob latest = client.current_job();
                if (!same_key(*context, latest.seed_hash)) {
                    seed_changed.store(true);
                    break;
                }
                const auto now = Clock::now();
                const uint64_t total = total_of(counters);
                meter.sample(now, total);
                stats.total_hashes.store(total);
                stats.hashrate_10s.store(meter.windowed());
                stats.hashrate_avg.store(meter.average(now, total));
                stats.submitted.store(submitted.load());
                stats.accepted.store(client.shares_accepted());
                stats.rejected.store(client.shares_rejected());
                stats.stale.store(client.shares_stale());
                const bool link = client.connected();
                connected_samples = link ? connected_samples + 1 : 0;
                const bool up = link && (pool_up.load() || connected_samples >= 2);
                if (up != pool_up.load()) {
                    pool_up.store(up);
                    console.log_line(tag + (up ? "pool joined again: mining resumes"
                                               : "pool unreachable: mining paused until it reconnects"));
                }
                stats.connected.store(up);
                stats.threads_active.store(up ? active_cap() : 0u);
                stats.difficulty.store(cryptonote_hashes_per_share(latest.target));
                if (now - last_log >= std::chrono::seconds(30)) {
                    last_log = now;
                    char line[256];
                    std::snprintf(line, sizeof(line), "%s (10s) %s (avg), %u thread(s), %llu accepted / %llu rejected / %llu stale",
                                  format_hashrate(meter.windowed()).c_str(), format_hashrate(meter.average(now, total)).c_str(),
                                  active_cap(), static_cast<unsigned long long>(client.shares_accepted()),
                                  static_cast<unsigned long long>(client.shares_rejected()),
                                  static_cast<unsigned long long>(client.shares_stale()));
                    console.set_status(tag + line);
                }
            }
        }
        if (stop.load(std::memory_order_relaxed) || session_failed) break;
        job = client.current_job();
    }
    stats.set_phase(SessionPhase::Stopping);
    console.log_line(tag + "stopping");
    client.disconnect();
    stats.connected.store(false);
    stats.hashrate_10s.store(0.0);
    if (session_failed) {
        std::lock_guard<std::mutex> lock(worker_error_mutex);
        return fail(worker_error.empty() ? std::string("a mining thread failed; see the log")
                                         : "a mining thread failed: " + worker_error);
    }
    stats.set_phase(SessionPhase::Stopped);
    return 0;
}

}
