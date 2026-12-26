#include "mining/btc_session.hpp"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <mutex>
#include <stdexcept>
#include <string>
#include <thread>

#include "crypto/hex.hpp"
#include "crypto/sha256d_scan.hpp"
#include "mining/benchmark.hpp"
#include "mining/hashrate_meter.hpp"
#include "mining/randomx_session.hpp"
#include "mining/worker_group.hpp"
#include "net/btc_client.hpp"
#include "net/login_refusal.hpp"
#include "util/cancellation.hpp"
#include "util/console_color.hpp"
#include "util/console_output.hpp"
#include "util/interruptible_sleep.hpp"
#include "util/sanitize.hpp"

namespace floppa {
namespace {

using Clock = std::chrono::steady_clock;

constexpr uint32_t kChunk = 1u << 18;
constexpr uint64_t kNonceSpace = uint64_t{1} << 32;
constexpr unsigned kMaxHardwareDisagreements = 3;
constexpr const char* kGenesisHeader =
    "0100000000000000000000000000000000000000000000000000000000000000000000003ba3edfd7a7b12b27ac72c3e67768f617fc81bc3888a51323a9f"
    "b8aa4b1e5e4a29ab5f49ffff001d1dac2b7c";
constexpr const char* kGenesisHash = "000000000019d6689c085ae165831e934ff763ae46a2a6c172b3f1b60a8ce26f";
constexpr uint32_t kGenesisNonce = 0x7c2bac1du;

struct alignas(64) HashCounter {
    std::atomic<uint64_t> hashes{0};
    unsigned char padding[56]{};
};

uint64_t total_of(const std::vector<HashCounter>& counters) {
    uint64_t total = 0;
    for (const auto& counter : counters) total += counter.hashes.load(std::memory_order_relaxed);
    return total;
}

int64_t steady_ms() {
    return std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now().time_since_epoch()).count();
}

bool meets_target(const uint8_t hash[32], const U256Be& target) {
    for (int i = 0; i < 32; ++i) {
        const uint8_t value = hash[31 - i];
        if (value != target[static_cast<size_t>(i)]) return value < target[static_cast<size_t>(i)];
    }
    return true;
}

double hashes_per_share(const U256Be& target) { return 1.157920892373162e77 / (u256_be_to_double(target) + 1.0); }

}

bool btc_sha256d_self_test(std::string& detail) {
    uint8_t header[kSha256dHeaderSize];
    if (!hex_to_bytes(kGenesisHeader, header, sizeof(header))) {
        detail = "SHA-256d self-test: internal vector is not hex";
        return false;
    }
    Sha256dJob job;
    sha256d_prepare(header, job);
    uint8_t hash[32];
    sha256d_hash(job, kGenesisNonce, hash);
    uint8_t shown[32];
    for (int i = 0; i < 32; ++i) shown[i] = hash[31 - i];
    if (to_hex(shown, 32) != kGenesisHash) {
        detail = "SHA-256d self-test FAILED (Bitcoin genesis block hash)";
        return false;
    }
    std::string note;
    if (sha256d_hardware_available()) {
        std::vector<uint32_t> reference;
        std::vector<uint32_t> accelerated;
        sha256d_scan_scalar(job, kGenesisNonce - 4096, 8192, 0x0fffffffu, reference);
        sha256d_scan_hardware(job, kGenesisNonce - 4096, 8192, 0x0fffffffu, accelerated);
        if (accelerated != reference) {
            sha256d_set_hardware_allowed(false);
            note = "; the hardware path disagreed with the portable code and is disabled";
        }
    }
    std::vector<uint32_t> found;
    sha256d_scan_scalar(job, kGenesisNonce - 1000, 2000, 0, found);
    if (found.size() != 1 || found[0] != kGenesisNonce) {
        detail = "SHA-256d self-test FAILED (genesis nonce not found by the scan)";
        return false;
    }
    detail = "SHA-256d self-test passed (Bitcoin genesis block)" + note;
    return true;
}

int run_btc_pool_session(const BtcSessionConfig& config, const std::atomic<bool>& stop) {
    auto& console = ConsoleOutput::instance();
    SessionStats dummy_stats;
    SessionStats& stats = config.stats != nullptr ? *config.stats : dummy_stats;
    const std::string tag = "[" + config.label + " sha256] ";
    const auto fail = [&](const std::string& text) {
        console.log_error(std::string(kAnsiRed) + tag + text + kAnsiReset);
        stats.set_error(text);
        stats.set_phase(SessionPhase::Failed);
        return 1;
    };
    if (config.threads == 0 || config.threads > kBtcMaxThreads || config.endpoints.empty())
        return fail("no mining threads (1-256) or no pool endpoints configured");
    const auto active_cap = [&]() -> unsigned {
        if (config.active_threads == nullptr) return config.threads;
        return std::clamp(config.active_threads->load(std::memory_order_relaxed), 1u, config.threads);
    };
    stats.threads_configured.store(config.threads);

    stats.set_phase(SessionPhase::SelfTest);
    sha256d_set_hardware_allowed(config.allow_hardware);
    std::string detail;
    if (!btc_sha256d_self_test(detail)) return fail("Unsupported CPU: " + detail);
    stats.set_engine(std::string("SHA-256d, ") + sha256d_scan_implementation());
    console.log_line(std::string(kAnsiGreen) + tag + detail + ", " + sha256d_scan_implementation() + ", " +
                     std::to_string(config.threads) + " thread(s)" + kAnsiReset);

    BtcStratumClient client;
    stats.set_phase(SessionPhase::Connecting);
    PowJob first;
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
    std::atomic<unsigned> disagreements{0};
    HashrateMeter meter;
    {
        std::atomic<bool> halt{false};
        JoiningWorkers workers([&] { halt.store(true); });
        workers.reserve(config.threads);
        for (unsigned t = 0; t < config.threads; ++t) {
            workers.emplace_back([&, t] {
                try {
                    if (config.background_priority) lower_current_thread_priority();
                    PowJob local = client.current_job();
                    Sha256dJob prepared{};
                    bool have_prepared = false;
                    uint64_t extranonce2 = t;
                    uint64_t consumed = 0;
                    uint64_t extranonce2_limit = ~uint64_t{0};
                    uint32_t top_limit = 0;
                    std::vector<uint32_t> hits;
                    uint8_t header[kSha256dHeaderSize];
                    const auto pause = [&](std::chrono::milliseconds length) {
                        interruptible_sleep(length, [&] { return stop.load(std::memory_order_relaxed) || halt.load(std::memory_order_relaxed); });
                    };
                    while (!stop.load(std::memory_order_relaxed) && !halt.load(std::memory_order_relaxed)) {
                        if (t >= active_cap() || !pool_up.load(std::memory_order_relaxed)) {
                            interruptible_sleep(std::chrono::milliseconds(250), [&] {
                                return stop.load(std::memory_order_relaxed) || halt.load(std::memory_order_relaxed) ||
                                       (t < active_cap() && pool_up.load(std::memory_order_relaxed));
                            });
                            continue;
                        }
                        if (client.job_sequence() != local.sequence) {
                            PowJob latest = client.current_job();
                            const bool same_space = local.sequence != 0 && pow_same_nonce_space(local, latest);
                            local = std::move(latest);
                            if (same_space) {
                                top_limit = sha256d_target_top_word(local.target.data());
                            } else {
                                extranonce2 = t;
                                consumed = 0;
                                have_prepared = false;
                            }
                        }
                        if (local.sequence == 0 || local.blob.size() != kSha256dHeaderSize) {
                            pause(std::chrono::milliseconds(100));
                            continue;
                        }
                        if (!have_prepared) {
                            const size_t extranonce2_bytes = local.extra_hex.size() / 2;
                            extranonce2_limit = extranonce2_bytes >= 8 ? ~uint64_t{0} : (uint64_t{1} << (8 * extranonce2_bytes)) - 1;
                            if (extranonce2 > extranonce2_limit) {
                                pause(std::chrono::milliseconds(200));
                                continue;
                            }
                            if (local.header_source)
                                local.header_source->build(extranonce2, header);
                            else
                                std::memcpy(header, local.blob.data(), kSha256dHeaderSize);
                            sha256d_prepare(header, prepared);
                            top_limit = sha256d_target_top_word(local.target.data());
                            have_prepared = true;
                        }
                        const uint32_t count = static_cast<uint32_t>(std::min<uint64_t>(kChunk, kNonceSpace - consumed));
                        hits.clear();
                        sha256d_scan(prepared, static_cast<uint32_t>(consumed), count, top_limit, hits);
                        counters[t].hashes.fetch_add(count, std::memory_order_relaxed);
                        for (const uint32_t nonce : hits) {
                            if (sha256d_top_word(prepared, nonce) > top_limit) {
                                console.log_error(std::string(kAnsiRed) + tag + "thread " + std::to_string(t) +
                                                  ": accelerated scan disagrees with the portable code; share not sent" + kAnsiReset);
                                if (disagreements.fetch_add(1) + 1 == kMaxHardwareDisagreements) {
                                    sha256d_set_hardware_allowed(false);
                                    console.log_error(std::string(kAnsiRed) + tag +
                                                      "hardware path disabled after repeated disagreements; continuing with the portable code" +
                                                      kAnsiReset);
                                }
                                continue;
                            }
                            uint8_t hash[32];
                            sha256d_hash(prepared, nonce, hash);
                            if (!meets_target(hash, local.target)) continue;
                            if (client.submit(local, (extranonce2 << 32) | nonce, t)) submitted.fetch_add(1, std::memory_order_relaxed);
                        }
                        consumed += count;
                        if (consumed >= kNonceSpace) {
                            extranonce2 += config.threads;
                            consumed = 0;
                            have_prepared = false;
                        }
                    }
                } catch (const OperationCancelled&) {
                } catch (const std::exception& e) {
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
            const auto now = Clock::now();
            const PowJob latest = client.current_job();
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
            stats.difficulty.store(latest.sequence != 0 ? hashes_per_share(latest.target) : 0.0);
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
    stats.set_phase(SessionPhase::Stopped);
    return 0;
}

}
