#include "mining/verus_session.hpp"

#include <algorithm>
#include <array>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <mutex>
#include <random>
#include <stdexcept>
#include <string>
#include <thread>

#include "crypto/verushash.hpp"
#include "mining/benchmark.hpp"
#include "mining/hashrate_meter.hpp"
#include "mining/randomx_session.hpp"
#include "mining/worker_group.hpp"
#include "net/verus_client.hpp"
#include "net/verus_protocol.hpp"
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

uint64_t total_of(const std::vector<HashCounter>& counters) {
    uint64_t total = 0;
    for (const auto& counter : counters) total += counter.hashes.load(std::memory_order_relaxed);
    return total;
}

uint32_t random_salt() {
    std::random_device device;
    return (static_cast<uint32_t>(device()) << 16) ^ static_cast<uint32_t>(device());
}

int64_t steady_ms() {
    return std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now().time_since_epoch()).count();
}

}

int run_verus_pool_session(const VerusSessionConfig& config, const std::atomic<bool>& stop) {
    auto& console = ConsoleOutput::instance();
    SessionStats dummy_stats;
    SessionStats& stats = config.stats != nullptr ? *config.stats : dummy_stats;
    const std::string tag = "[" + config.label + " verushash] ";
    const auto fail = [&](const std::string& text) {
        console.log_error(std::string(kAnsiRed) + tag + text + kAnsiReset);
        stats.set_error(text);
        stats.set_phase(SessionPhase::Failed);
        return 1;
    };
    if (config.threads == 0 || config.threads > kVerusMaxThreads || config.endpoints.empty())
        return fail("no mining threads (1-256) or no pool endpoints configured");
    const auto active_cap = [&]() -> unsigned {
        if (config.active_threads == nullptr) return config.threads;
        return std::clamp(config.active_threads->load(std::memory_order_relaxed), 1u, config.threads);
    };
    stats.threads_configured.store(config.threads);

    stats.set_phase(SessionPhase::SelfTest);
    std::string detail;
    if (!verushash_self_test(detail)) return fail("Unsupported CPU: " + detail);
    {
        VerusHasherV2_2 probe;
        stats.set_engine(std::string("VerusHash 2.2, ") + probe.implementation_name());
        console.log_line(std::string(kAnsiGreen) + tag + detail + ", " + probe.implementation_name() + ", " +
                         std::to_string(config.threads) + " thread(s)" + kAnsiReset);
    }

    VerusStratumClient client;
    stats.set_phase(SessionPhase::Connecting);
    VerusJob first;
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
                if ((got_job = client.wait_for_first_job(first, std::chrono::milliseconds(200)))) break;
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
    std::atomic<bool> worker_failed{false};
    std::atomic<unsigned> reference_mismatches{0};
    std::mutex worker_error_mutex;
    std::string worker_error;
    const uint32_t salt = random_salt();
    HashrateMeter meter;
    {
        std::atomic<bool> halt{false};
        JoiningWorkers workers([&] { halt.store(true); });
        workers.reserve(config.threads);
        for (unsigned t = 0; t < config.threads; ++t) {
            workers.emplace_back([&, t] {
                try {
                    if (config.background_priority) lower_current_thread_priority();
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
                        if (t >= active_cap() || !pool_up.load(std::memory_order_relaxed)) {
                            interruptible_sleep(std::chrono::milliseconds(250), [&] {
                                return stop.load(std::memory_order_relaxed) || halt.load(std::memory_order_relaxed) ||
                                       (t < active_cap() && pool_up.load(std::memory_order_relaxed));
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
                            console.log_error(std::string(kAnsiRed) + tag + "thread " + std::to_string(t) +
                                              ": fast-path hash disagrees with the reference; share not sent" + kAnsiReset);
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
                    {
                        std::lock_guard<std::mutex> lock(worker_error_mutex);
                        if (worker_error.empty()) worker_error = e.what();
                    }
                    worker_failed.store(true);
                    console.log_error(std::string(kAnsiRed) + tag + "thread " + std::to_string(t) + " stopped: " + e.what() +
                                      kAnsiReset);
                }
            });
        }
        stats.set_phase(SessionPhase::Mining);
        meter.start(Clock::now(), 0);
        stats.mining_since_ms.store(steady_ms());
        auto last_log = Clock::now();
        while (!stop.load(std::memory_order_relaxed)) {
            interruptible_sleep(std::chrono::milliseconds(1000), [&] { return stop.load(std::memory_order_relaxed); });
            if (worker_failed.load()) break;
            const auto now = Clock::now();
            const VerusJob latest = client.current_job();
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
            stats.difficulty.store(verus_hashes_per_share(latest.target));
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
        stats.set_phase(SessionPhase::Stopping);
    }
    console.log_line(tag + "stopping");
    client.disconnect();
    stats.connected.store(false);
    stats.hashrate_10s.store(0.0);
    if (worker_failed.load()) {
        std::lock_guard<std::mutex> lock(worker_error_mutex);
        return fail(worker_error.empty() ? std::string("a mining thread failed; see the log")
                                         : "a mining thread failed: " + worker_error);
    }
    stats.set_phase(SessionPhase::Stopped);
    return 0;
}

}
