#include "mining/btc_cpu_session.hpp"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <memory>
#include <stdexcept>
#include <thread>

#include "cpu/cpu_info.hpp"
#include "crypto/argon2d.hpp"
#include "crypto/hex.hpp"
#include "crypto/scrypt.hpp"
#include "crypto/sha256.hpp"
#include "crypto/sha256d_scan.hpp"
#include "crypto/sha512.hpp"
#include "crypto/yespower.hpp"
#include "mining/benchmark.hpp"
#include "mining/btc_nonce_walk.hpp"
#include "mining/worker_group.hpp"
#include "net/btc_stratum_client.hpp"
#include "util/cancellation.hpp"
#include "util/console_color.hpp"
#include "util/console_output.hpp"
#include "util/interruptible_sleep.hpp"
#include "util/sanitize.hpp"

namespace floppa {
namespace {

using Clock = std::chrono::steady_clock;

constexpr uint32_t kJobCheckInterval = 16;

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

enum class HashKind { Yespower, Scrypt, Sha256d, Sha512256d, Argon2d };

struct SelfTest {
    YespowerVersion version;
    unsigned n;
    unsigned r;
    const char* pers;
    bool pers_is_input;
    const char* hash;
    bool blake2b = false;
};

struct AlgorithmSpec {
    const char* name;
    YespowerVersion version;
    unsigned n;
    unsigned r;
    const char* pers;
    bool pers_is_input;
    SelfTest self_test;
    HashKind kind = HashKind::Yespower;
    unsigned diff1_extra_bits = 16;
    bool blake2b = false;
    unsigned iterations = 0;
    unsigned argon_version = kArgon2Version13;
};

const AlgorithmSpec& spec_of(BtcCpuAlgorithm algorithm) {
    constexpr YespowerVersion v05 = YespowerVersion::V0_5;
    constexpr YespowerVersion v10 = YespowerVersion::V1_0;
    constexpr const char* kPower2bKey = "Now I am become Death, the destroyer of worlds";
    constexpr const char* kSugarKey = "Satoshi Nakamoto 31/Oct/2008 Proof-of-work is essentially one-CPU-one-vote";
    constexpr SelfTest kPersonality{v10, 1024, 32, "personality test", false, "1f0269acf565c49adc0ef9b8f26ab3808cdc38394a254fddeedcc3aacff6ad9d"};
    static const AlgorithmSpec kSpecs[] = {
        {"yespower", v10, 2048, 32, nullptr, false, {v10, 2048, 32, nullptr, false, "d5efb813cd263e9b34540130233cbbc6a921fbff3431e5ec1a1abde2aea6ff4d"}},
        {"yespowerr16", v10, 4096, 16, nullptr, false, {v10, 4096, 16, nullptr, false, "33fb8f063824a4a020f63dca535f5ca66ab5576468c75d1ccaac7542f76495ac"}},
        {"yespowerr8", v10, 2048, 8, nullptr, false, {v10, 2048, 8, nullptr, false, "69e0e895b3df7aeeb837d71fe199e9d34f7ec46ecbca7a2c4308e51857ae9b46"}},
        {"yescrypt", v05, 2048, 8, nullptr, true, {v05, 2048, 8, nullptr, true, "5ea2b2956a9eace30a3237ff1d441edee1dc25aab8f0ea15c12165f83a7bc265"}},
        {"yescryptr8", v05, 2048, 8, "Client Key", false, {v05, 2048, 8, "Client Key", false, "a59fec4c4fdda16e3b1405adda66d525b68e7cadfcfe6ac066c7ad118cd80590"}},
        {"yescryptr16", v05, 4096, 16, "Client Key", false, {v05, 4096, 16, "Client Key", false, "927e72d0ded3d80475473f40f1743c67289d453d5242d4f55af4e325e06699c5"}},
        {"yescryptr32", v05, 4096, 32, "WaviBanana", false, {v05, 4096, 32, "WaviBanana", false, "3ae05abb3c5cf6f75415a92554c98d50e38ec9552cfa78373616f480b24e559f"}},
        {"yespowersugar", v10, 2048, 32, kSugarKey, false, kPersonality},
        {"yespowerurx", v10, 2048, 32, "UraniumX", false, kPersonality},
        {"scrypt", v10, 1024, 1, nullptr, false, {v10, 1024, 1, nullptr, false, "345a235bb0c3bddfe163a9719576aa5303966a8810bbdbbdd80263a253150784"}, HashKind::Scrypt},
        {"sha256", v10, 0, 0, nullptr, false, {v10, 0, 0, nullptr, false, "b26ab2a5bb5b411b16cb0c3d20f2e2b7df05a3e5e14a7cc415c3da3a5ee6adce"}, HashKind::Sha256d, 0},
        {"sha512256d", v10, 0, 0, nullptr, false, {v10, 0, 0, nullptr, false, "68bf7f121a805effb33bba87754353251793e2dbbecc17451bea4b46e1ef6855"}, HashKind::Sha512256d, 0},
        {"power2b", v10, 2048, 32, kPower2bKey, false, {v10, 2048, 32, kPower2bKey, false, "e5516eea8387ad39eeb4fb5cc4d3e858bc7dfa4a9ec941b255c6eb5e8c470e3a", true}, HashKind::Yespower, 16, true},
        {"argon2d500", v10, 500, 8, nullptr, false, {v10, 0, 0, nullptr, false, "c46470352d67716c075abb0b1ff685fd6788a28f09b51262f3b88614bc5e636d"}, HashKind::Argon2d, 16, false, 2, 0x10},
        {"argon2d1000", v10, 1000, 8, nullptr, false, {v10, 0, 0, nullptr, false, "411079944bbb3a3e9303f1cd3c71310698d0cb0e0fccfc60f2d3a0b6b10b96b4"}, HashKind::Argon2d, 16, false, 2, 0x10},
        {"argon2d4096", v10, 4096, 1, nullptr, false, {v10, 0, 0, nullptr, false, "ecd4119472972ad798ef6217d6e20b2a7ed919c0c07481740193e178acbbf67e"}, HashKind::Argon2d, 16, false, 1, 0x13},
        {"argon2d16000", v10, 16000, 1, nullptr, false, {v10, 0, 0, nullptr, false, "5144f47400bf00687b4bb9210080e6dd37acb2eef583631b13103338cf84ad54"}, HashKind::Argon2d, 16, false, 1, 0x10},
    };
    return kSpecs[static_cast<size_t>(algorithm)];
}

YespowerParams yespower_params_of(YespowerVersion version, unsigned n, unsigned r, const char* pers, bool blake2b = false) {
    YespowerParams params;
    params.blake2b = blake2b;
    params.version = version;
    params.n = n;
    params.r = r;
    params.pers = reinterpret_cast<const uint8_t*>(pers);
    params.pers_size = pers ? std::strlen(pers) : 0;
    return params;
}

YespowerParams yespower_params_of(BtcCpuAlgorithm algorithm) {
    const AlgorithmSpec& spec = spec_of(algorithm);
    return yespower_params_of(spec.version, spec.n, spec.r, spec.pers, spec.blake2b);
}

bool pers_is_input(BtcCpuAlgorithm algorithm) { return spec_of(algorithm).pers_is_input; }

HashKind kind_of(BtcCpuAlgorithm algorithm) { return spec_of(algorithm).kind; }

Argon2dParams argon2d_params_of(BtcCpuAlgorithm algorithm) {
    const AlgorithmSpec& spec = spec_of(algorithm);
    Argon2dParams params;
    params.iterations = spec.iterations;
    params.memory_kib = spec.n;
    params.lanes = spec.r;
    params.version = spec.argon_version;
    return params;
}

class HeaderHasher {
public:
    explicit HeaderHasher(BtcCpuAlgorithm algorithm)
        : params_(yespower_params_of(algorithm)), input_is_pers_(pers_is_input(algorithm)), kind_(kind_of(algorithm)),
          argon_params_(argon2d_params_of(algorithm)) {}

    void hash(const uint8_t header[kBtcHeaderSize], uint8_t out[32]) {
        if (kind_ == HashKind::Sha256d) {
            sha256d(header, kBtcHeaderSize, out);
            return;
        }
        if (kind_ == HashKind::Sha512256d) {
            sha512_256d(header, kBtcHeaderSize, out);
            return;
        }
        if (kind_ == HashKind::Argon2d) {
            if (!argon_hasher_.hash(header, kBtcHeaderSize, header, kBtcHeaderSize, argon_params_, out, 32))
                throw std::runtime_error("argon2d rejected its parameters");
            return;
        }
        if (kind_ == HashKind::Scrypt) {
            if (!scrypt_hasher_.hash(header, kBtcHeaderSize, header, kBtcHeaderSize, params_.n, params_.r, 1, out, 32))
                throw std::runtime_error("scrypt rejected its parameters");
            return;
        }
        if (input_is_pers_) {
            params_.pers = header;
            params_.pers_size = kBtcHeaderSize;
        }
        if (!hasher_.hash(header, kBtcHeaderSize, params_, out)) throw std::runtime_error("yespower rejected its parameters");
    }

private:
    YespowerHasher hasher_;
    ScryptHasher scrypt_hasher_;
    Argon2dHasher argon_hasher_;
    YespowerParams params_;
    bool input_is_pers_;
    HashKind kind_;
    Argon2dParams argon_params_;
};

bool hash_meets_target(const uint8_t hash[32], const U256Be& target) {
    for (int i = 0; i < 32; ++i) {
        const uint8_t value = hash[31 - i];
        if (value != target[static_cast<size_t>(i)]) return value < target[static_cast<size_t>(i)];
    }
    return true;
}

constexpr uint32_t kSha256dChunk = 1u << 18;

void sha256d_session_worker(unsigned thread, unsigned threads, BtcStratumClient& client, const std::atomic<bool>& stop,
                            const std::atomic<bool>& halt, HashCounter& counter, std::atomic<uint64_t>& submitted,
                            const std::string& tag) {
    auto& console = ConsoleOutput::instance();
    PowJob local = client.current_job();
    Sha256dJob prepared{};
    bool have_prepared = false;
    BtcNonceWalk walk(thread, threads);
    uint32_t top_limit = 0;
    std::vector<uint32_t> hits;
    uint8_t header[kBtcHeaderSize];
    auto idle = [&](std::chrono::milliseconds pause) {
        interruptible_sleep(pause, [&] { return stop.load(std::memory_order_relaxed) || halt.load(std::memory_order_relaxed); });
    };
    while (!stop.load(std::memory_order_relaxed) && !halt.load(std::memory_order_relaxed)) {
        if (!client.pool_link_up()) {
            interruptible_sleep(std::chrono::milliseconds(250), [&] {
                return stop.load(std::memory_order_relaxed) || halt.load(std::memory_order_relaxed) || client.pool_link_up();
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
                walk.restart();
                have_prepared = false;
            }
        }
        if (local.sequence == 0 || local.paused || local.blob.size() != kBtcHeaderSize) {
            idle(std::chrono::milliseconds(100));
            continue;
        }
        if (!have_prepared) {
            if (walk.exhausted(local.extra_hex.size() / 2)) {
                idle(std::chrono::milliseconds(200));
                continue;
            }
            if (local.header_source) {
                local.header_source->build(walk.extranonce2(), header);
            } else {
                std::memcpy(header, local.blob.data(), kBtcHeaderSize);
            }
            sha256d_prepare(header, prepared);
            top_limit = sha256d_target_top_word(local.target.data());
            have_prepared = true;
        }
        const uint32_t count = static_cast<uint32_t>(std::min<uint64_t>(kSha256dChunk, walk.remaining()));
        hits.clear();
        sha256d_scan(prepared, walk.nonce(), count, top_limit, hits);
        counter.hashes.fetch_add(count, std::memory_order_relaxed);
        for (const uint32_t nonce : hits) {
            uint8_t hash[32];
            sha256d_hash(prepared, nonce, hash);
            if (!hash_meets_target(hash, local.target)) continue;
            const uint64_t full_nonce = (walk.extranonce2() << 32) | nonce;
            if (client.submit(local, full_nonce, thread)) {
                submitted.fetch_add(1, std::memory_order_relaxed);
                char text[200];
                std::snprintf(text, sizeof(text), "thread %u: share submitted for job %s, extranonce2 %llx, nonce %08x", thread,
                              sanitize_for_console(local.job_id.substr(0, 32)).c_str(),
                              static_cast<unsigned long long>(walk.extranonce2()), nonce);
                console.log_line(tag + text);
            }
        }
        if (walk.advance(count)) have_prepared = false;
    }
}

void rolling_session_worker(unsigned thread, unsigned threads, BtcCpuAlgorithm algorithm, BtcStratumClient& client,
                            const std::atomic<bool>& stop, const std::atomic<bool>& halt, HashCounter& counter,
                            std::atomic<uint64_t>& submitted, const std::string& tag) {
    auto& console = ConsoleOutput::instance();
    HeaderHasher hasher(algorithm);
    PowJob local = client.current_job();
    BtcNonceWalk walk(thread, threads);
    bool have_header = false;
    uint32_t until_check = 0;
    uint8_t header[kBtcHeaderSize];
    uint8_t hash[32];
    auto idle = [&](std::chrono::milliseconds pause) {
        interruptible_sleep(pause, [&] { return stop.load(std::memory_order_relaxed) || halt.load(std::memory_order_relaxed); });
        until_check = 0;
    };
    while (!stop.load(std::memory_order_relaxed) && !halt.load(std::memory_order_relaxed)) {
        if (until_check == 0) {
            until_check = kJobCheckInterval;
            if (!client.pool_link_up()) {
                interruptible_sleep(std::chrono::milliseconds(250), [&] {
                    return stop.load(std::memory_order_relaxed) || halt.load(std::memory_order_relaxed) || client.pool_link_up();
                });
                until_check = 0;
                continue;
            }
            if (client.job_sequence() != local.sequence) {
                PowJob latest = client.current_job();
                const bool same_space = local.sequence != 0 && pow_same_nonce_space(local, latest);
                local = std::move(latest);
                if (!same_space) {
                    walk.restart();
                    have_header = false;
                }
            }
            if (local.sequence == 0 || local.paused || local.blob.size() != kBtcHeaderSize || !local.header_source) {
                idle(std::chrono::milliseconds(100));
                continue;
            }
        }
        if (!have_header) {
            if (walk.exhausted(local.extra_hex.size() / 2)) {
                idle(std::chrono::milliseconds(200));
                continue;
            }
            local.header_source->build(walk.extranonce2(), header);
            have_header = true;
        }
        --until_check;
        const uint32_t nonce = walk.nonce();
        for (int b = 0; b < 4; ++b) header[kBtcNonceOffset + static_cast<size_t>(b)] = static_cast<uint8_t>(nonce >> (8 * b));
        hasher.hash(header, hash);
        counter.hashes.fetch_add(1, std::memory_order_relaxed);
        const uint64_t extranonce2 = walk.extranonce2();
        if (walk.advance(1)) have_header = false;
        if (!hash_meets_target(hash, local.target)) continue;
        if (client.submit(local, (extranonce2 << 32) | nonce, thread)) {
            submitted.fetch_add(1, std::memory_order_relaxed);
            char text[200];
            std::snprintf(text, sizeof(text), "thread %u: share submitted for job %s, extranonce2 %llx, nonce %08x", thread,
                          sanitize_for_console(local.job_id.substr(0, 32)).c_str(), static_cast<unsigned long long>(extranonce2), nonce);
            console.log_line(tag + text);
        }
    }
}

double measure_rate(BtcCpuAlgorithm algorithm, unsigned threads, const std::vector<unsigned>& plan, int seconds,
                    const std::atomic<bool>& stop) {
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
                    HeaderHasher hasher(algorithm);
                    uint8_t header[kBtcHeaderSize] = {};
                    header[0] = static_cast<uint8_t>(t);
                    uint8_t out[32];
                    uint32_t nonce = 0;
                    ready.fetch_add(1);
                    counted = true;
                    while (!go.load()) std::this_thread::yield();
                    if (kind_of(algorithm) == HashKind::Sha256d) {
                        Sha256dJob scan_job;
                        sha256d_prepare(header, scan_job);
                        std::vector<uint32_t> sink;
                        uint32_t first = 0;
                        while (!halt.load(std::memory_order_relaxed) && !stop.load(std::memory_order_relaxed)) {
                            sink.clear();
                            sha256d_scan(scan_job, first, kSha256dChunk, 0, sink);
                            first += kSha256dChunk;
                            counters[t].hashes.fetch_add(kSha256dChunk, std::memory_order_relaxed);
                        }
                    }
                    while (kind_of(algorithm) != HashKind::Sha256d && !halt.load(std::memory_order_relaxed) &&
                           !stop.load(std::memory_order_relaxed)) {
                        for (int b = 0; b < 4; ++b) header[kBtcNonceOffset + static_cast<size_t>(b)] = static_cast<uint8_t>(nonce >> (8 * b));
                        ++nonce;
                        hasher.hash(header, out);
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
    if (failed.load()) throw std::runtime_error("measurement worker failed");
    return static_cast<double>(total_of(counters)) / seconds_since(start);
}

}

const char* btc_cpu_algorithm_name(BtcCpuAlgorithm algorithm) {
    return spec_of(algorithm).name;
}

unsigned btc_cpu_target_bits(BtcCpuAlgorithm algorithm) { return spec_of(algorithm).diff1_extra_bits; }

bool btc_cpu_self_test(BtcCpuAlgorithm algorithm, std::string& detail) {
    uint8_t src[kBtcHeaderSize];
    for (size_t i = 0; i < sizeof(src); ++i) src[i] = static_cast<uint8_t>(i * 3);
    const SelfTest& vector = spec_of(algorithm).self_test;
    YespowerParams params = yespower_params_of(vector.version, vector.n, vector.r, vector.pers, vector.blake2b);
    if (vector.pers_is_input) {
        params.pers = src;
        params.pers_size = sizeof(src);
    }
    YespowerHasher hasher;
    ScryptHasher scrypt_hasher;
    uint8_t out[32];
    bool computed = false;
    switch (kind_of(algorithm)) {
        case HashKind::Sha256d: {
            sha256d(src, sizeof(src), out);
            Sha256dJob prepared;
            sha256d_prepare(src, prepared);
            uint8_t via_midstate[32];
            sha256d_hash(prepared, static_cast<uint32_t>(src[76]) | static_cast<uint32_t>(src[77]) << 8 | static_cast<uint32_t>(src[78]) << 16 |
                                       static_cast<uint32_t>(src[79]) << 24,
                         via_midstate);
            std::vector<uint32_t> expected, scanned;
            uint32_t tops[64];
            for (uint32_t n = 0; n < 64; ++n) tops[n] = sha256d_top_word(prepared, n);
            uint32_t sorted[64];
            std::memcpy(sorted, tops, sizeof(sorted));
            std::sort(sorted, sorted + 64);
            for (uint32_t n = 0; n < 64; ++n)
                if (tops[n] <= sorted[31]) expected.push_back(n);
            sha256d_scan(prepared, 0, 64, sorted[31], scanned);
            computed = std::memcmp(out, via_midstate, 32) == 0 && scanned == expected;
            break;
        }
        case HashKind::Sha512256d:
            sha512_256d(src, sizeof(src), out);
            computed = true;
            break;
        case HashKind::Argon2d: {
            Argon2dHasher argon_hasher;
            computed = argon_hasher.hash(src, sizeof(src), src, sizeof(src), argon2d_params_of(algorithm), out, 32);
            break;
        }
        case HashKind::Scrypt:
            computed = scrypt_hasher.hash(src, sizeof(src), src, sizeof(src), vector.n, vector.r, 1, out, 32);
            break;
        default:
            computed = hasher.hash(src, sizeof(src), params, out);
            break;
    }
    if (!computed || to_hex(out, 32) != vector.hash) {
        detail = std::string(btc_cpu_algorithm_name(algorithm)) + " self-test FAILED (reference vector)";
        return false;
    }
    detail = std::string(btc_cpu_algorithm_name(algorithm)) + " self-test passed (reference vector)";
    return true;
}

int run_btc_cpu_pool_session(const BtcCpuSessionConfig& config, const std::atomic<bool>& stop) {
    auto& console = ConsoleOutput::instance();
    const std::string name = btc_cpu_algorithm_name(config.algorithm);
    const std::string tag = "[" + config.label + " " + name + "] ";
    const auto error = [&](const std::string& text) { console.log_error(std::string(kAnsiRed) + tag + text + kAnsiReset); };
    if (config.threads == 0 || config.threads > kBtcCpuMaxThreads || config.endpoints.empty()) {
        error("no mining threads (1-256) or no pool endpoints configured");
        return 1;
    }
    std::string detail;
    if (!btc_cpu_self_test(config.algorithm, detail)) {
        error(detail);
        return 1;
    }
    console.log_line(tag + detail + ", " + std::to_string(config.threads) + " thread(s)");
    const std::vector<unsigned> affinity_plan = plan_cpu_affinity(detect_cpu(), config.threads, config.affinity);
    if (config.affinity != CpuAffinity::None && affinity_plan.empty())
        error(std::string("--cpu-affinity ") + cpu_affinity_name(config.affinity) +
              ": CPU topology unavailable, threads are left to the OS scheduler");

    BtcStratumClient client(btc_cpu_target_bits(config.algorithm), name, config.min_zero_prefix_bytes);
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
                    if (kind_of(config.algorithm) == HashKind::Sha256d) {
                        sha256d_session_worker(t, config.threads, client, stop, halt, counters[t], submitted, tag);
                        return;
                    }
                    if (kind_of(config.algorithm) == HashKind::Sha512256d) {
                        rolling_session_worker(t, config.threads, config.algorithm, client, stop, halt, counters[t], submitted, tag);
                        return;
                    }
                    HeaderHasher hasher(config.algorithm);
                    PowJob local = client.current_job();
                    uint32_t nonce = static_cast<uint32_t>((static_cast<uint64_t>(t) << 32) / config.threads);
                    uint32_t until_check = 0;
                    uint8_t header[kBtcHeaderSize];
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
                            if (local.sequence == 0 || local.paused || local.blob.size() != kBtcHeaderSize) {
                                interruptible_sleep(std::chrono::milliseconds(100), [&] { return stop.load(std::memory_order_relaxed); });
                                until_check = 0;
                                continue;
                            }
                        }
                        --until_check;
                        std::memcpy(header, local.blob.data(), kBtcHeaderSize);
                        for (int b = 0; b < 4; ++b) header[kBtcNonceOffset + static_cast<size_t>(b)] = static_cast<uint8_t>(nonce >> (8 * b));
                        const uint32_t tried = nonce++;
                        hasher.hash(header, hash);
                        counters[t].hashes.fetch_add(1, std::memory_order_relaxed);
                        if (!hash_meets_target(hash, local.target)) continue;
                        if (client.submit(local, tried, t)) {
                            submitted.fetch_add(1, std::memory_order_relaxed);
                            char text[160];
                            std::snprintf(text, sizeof(text), "thread %u: share submitted for job %s, nonce %08x", t,
                                          sanitize_for_console(local.job_id.substr(0, 32)).c_str(), tried);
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
                          "[status %s %s]\n%s: %s (10s)  %s (avg)  %s (pool)\n%llu submitted / %llu accepted / %llu "
                          "rejected, job %s, %.3g hashes per share\n",
                          config.label.c_str(), name.c_str(), config.label.c_str(), format_hashrate(instant).c_str(),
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

int run_btc_cpu_benchmark(const BtcCpuBenchmarkConfig& config, const std::atomic<bool>& stop) {
    auto& console = ConsoleOutput::instance();
    const unsigned threads = std::clamp<unsigned>(config.threads, 1, kBtcCpuMaxThreads);
    std::string detail;
    if (!btc_cpu_self_test(config.algorithm, detail)) {
        console.log_error(std::string(kAnsiRed) + detail + kAnsiReset);
        return 1;
    }
    std::printf("%s benchmark: threads=%u\n%s\n", btc_cpu_algorithm_name(config.algorithm), threads, detail.c_str());
    const std::vector<unsigned> plan = plan_cpu_affinity(detect_cpu(), threads, config.affinity);
    try {
        if (config.warmup_seconds > 0) {
            std::printf("Warming up for %d s...\n", config.warmup_seconds);
            measure_rate(config.algorithm, threads, plan, config.warmup_seconds, stop);
        }
        std::vector<double> samples;
        for (int run = 0; run < config.runs && !stop.load(); ++run) {
            const double rate = measure_rate(config.algorithm, threads, plan, config.seconds, stop);
            samples.push_back(rate);
            std::printf("  run %d/%d: %s\n", run + 1, config.runs, format_hashrate(rate).c_str());
        }
        if (samples.empty()) return 0;
        const BenchmarkSummary summary = summarize_benchmark(samples);
        std::printf("%s median: %s; mean: %.1f H/s; variance: %.1f (H/s)^2; runs: %zu; per thread: %s\n",
                    btc_cpu_algorithm_name(config.algorithm), format_hashrate(summary.median).c_str(), summary.mean,
                    summary.variance, summary.samples, format_hashrate(summary.median / threads).c_str());
    } catch (const std::exception& e) {
        console.log_error(std::string(kAnsiRed) + e.what() + kAnsiReset);
        return 1;
    }
    return 0;
}

}
