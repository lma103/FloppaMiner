#include "mining/pow_session.hpp"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <memory>
#include <mutex>
#include <optional>
#include <random>
#include <stdexcept>
#include <thread>

#include "crypto/alephium.hpp"
#include "crypto/autolykos.hpp"
#include "crypto/fishhash.hpp"
#include "crypto/hex.hpp"
#include "crypto/kheavyhash.hpp"
#include "crypto/nexapow.hpp"
#include "crypto/sha256d_scan.hpp"
#include "gpu/gpu_stall_watchdog.hpp"
#include "hw/amd_adl.hpp"
#include "hw/thermal_policy.hpp"
#include "mining/benchmark.hpp"
#include "mining/duty_cycle.hpp"
#include "mining/worker_group.hpp"
#include "net/alephium_client.hpp"
#include "net/btc_stratum_client.hpp"
#include "net/ergo_client.hpp"
#include "net/ironfish_client.hpp"
#include "net/kaspa_client.hpp"
#include "net/nexa_client.hpp"
#include "util/cancellation.hpp"
#include "util/console_color.hpp"
#include "util/console_output.hpp"
#include "util/interruptible_sleep.hpp"
#include "util/sanitize.hpp"

#if defined(FLOPPA_HAVE_OPENCL)
#include "gpu/opencl/alephium_opencl.hpp"
#include "gpu/opencl/autolykos_opencl.hpp"
#include "gpu/opencl/fishhash_opencl.hpp"
#include "gpu/opencl/kheavyhash_opencl.hpp"
#include "gpu/opencl/nexapow_opencl.hpp"
#include "gpu/opencl/sha256d_opencl.hpp"
#endif
#if defined(FLOPPA_HAVE_CUDA)
#include "gpu/cuda/pow_cuda.hpp"
#endif

namespace floppa {
namespace {

using Clock = std::chrono::steady_clock;

constexpr auto kThermalPollInterval = std::chrono::seconds(3);
constexpr uint32_t kMinBatch = 1u << 12;
constexpr uint32_t kMaxBatch = 1u << 26;
constexpr uint32_t kInitialBatch = 1u << 18;
constexpr double kBatchTargetSeconds = 0.25;
constexpr unsigned kDeviceBits = 6;
constexpr size_t kMaxDevices = size_t{1} << kDeviceBits;
constexpr uint32_t kDefaultAutolykosBenchmarkHeight = 1873132;

double seconds_since(Clock::time_point start) { return std::chrono::duration<double>(Clock::now() - start).count(); }

double hashes_per_share(const U256Be& target) { return 1.157920892373162e77 / (u256_be_to_double(target) + 1.0); }

struct DeviceState {
    std::atomic<uint64_t> hashes{0};
    std::atomic<uint64_t> invalid{0};
    std::atomic<int> intensity{100};
    std::atomic<bool> retired{false};
    std::atomic<bool> preparing{false};
    std::atomic<bool> ready{false};
};

class PowDevice {
public:
    virtual ~PowDevice() = default;
    virtual const std::string& name() const = 0;
    virtual void* native_handle() const = 0;
    virtual bool prepare(const PowJob& job, const std::atomic<bool>& stop) = 0;
    virtual bool needs_prepare(const PowJob& job) const = 0;
    virtual uint32_t search(const PowJob& job, uint64_t base_nonce, uint32_t count, std::vector<uint64_t>& out) = 0;
};

void sha256d_job_header(const PowJob& job, uint64_t extranonce2, uint8_t header[kSha256dHeaderSize]) {
    if (job.header_source) job.header_source->build(extranonce2, header);
    else std::memcpy(header, job.blob.data(), kSha256dHeaderSize);
}

class Sha256dJobCache {
public:
    const Sha256dJob& get(const PowJob& job, uint64_t extranonce2) {
        if (!valid_ || extranonce2_ != extranonce2 || source_ != job.header_source || blob_ != job.blob) {
            uint8_t header[kSha256dHeaderSize];
            sha256d_job_header(job, extranonce2, header);
            sha256d_prepare(header, prepared_);
            extranonce2_ = extranonce2;
            source_ = job.header_source;
            blob_ = job.blob;
            valid_ = true;
        }
        return prepared_;
    }

private:
    bool valid_ = false;
    uint64_t extranonce2_ = 0;
    std::shared_ptr<const PowHeaderSource> source_;
    std::vector<uint8_t> blob_;
    Sha256dJob prepared_{};
};

template <typename Searcher>
class Sha256dDevice final : public PowDevice {
public:
    explicit Sha256dDevice(const GpuDeviceInfo& info) : searcher_(info) {}
    const std::string& name() const override { return searcher_.device_name(); }
    void* native_handle() const override { return searcher_.native_device_handle(); }
    bool needs_prepare(const PowJob&) const override { return !prepared_; }
    bool prepare(const PowJob&, const std::atomic<bool>&) override {
        prepared_ = true;
        return true;
    }
    uint32_t search(const PowJob& job, uint64_t base, uint32_t count, std::vector<uint64_t>& out) override {
        uint32_t raw = 0;
        uint64_t nonce = base;
        uint32_t left = count;
        while (left > 0) {
            const uint64_t extranonce2 = nonce >> 32;
            const uint32_t first = static_cast<uint32_t>(nonce);
            const uint32_t chunk = static_cast<uint32_t>((std::min<uint64_t>)(left, (uint64_t{1} << 32) - first));
            const Sha256dJob& prepared = cache_.get(job, extranonce2);
            hits_.clear();
            raw += searcher_.search(prepared, job.target.data(), first, chunk, hits_);
            for (uint32_t hit : hits_) out.push_back((extranonce2 << 32) | hit);
            nonce += chunk;
            left -= chunk;
        }
        return raw;
    }

private:
    Searcher searcher_;
    Sha256dJobCache cache_;
    bool prepared_ = false;
    std::vector<uint32_t> hits_;
};

#if defined(FLOPPA_HAVE_OPENCL)
class AutolykosOpenclDevice final : public PowDevice {
public:
    explicit AutolykosOpenclDevice(const GpuDeviceInfo& info) : searcher_(info) {}
    const std::string& name() const override { return searcher_.device_name(); }
    void* native_handle() const override { return searcher_.native_device_handle(); }
    bool needs_prepare(const PowJob& job) const override { return searcher_.prepared_height() != job.height; }
    bool prepare(const PowJob& job, const std::atomic<bool>& stop) override { return searcher_.prepare(job.height, stop); }
    uint32_t search(const PowJob& job, uint64_t base, uint32_t count, std::vector<uint64_t>& out) override {
        return searcher_.search(job.blob.data(), base, count, job.target, out);
    }

private:
    AutolykosOpenclSearcher searcher_;
};

class FishHashOpenclDevice final : public PowDevice {
public:
    FishHashOpenclDevice(const GpuDeviceInfo& info, std::shared_ptr<FishHashContext> light)
        : searcher_(info), light_(std::move(light)) {}
    const std::string& name() const override { return searcher_.device_name(); }
    void* native_handle() const override { return searcher_.native_device_handle(); }
    bool needs_prepare(const PowJob&) const override { return !searcher_.ready(); }
    bool prepare(const PowJob&, const std::atomic<bool>& stop) override { return searcher_.prepare(*light_, stop); }
    uint32_t search(const PowJob& job, uint64_t base, uint32_t count, std::vector<uint64_t>& out) override {
        return searcher_.search(job.blob.data(), base, count, job.target, out);
    }

private:
    FishHashOpenclSearcher searcher_;
    std::shared_ptr<FishHashContext> light_;
};

class NexaPowOpenclDevice final : public PowDevice {
public:
    explicit NexaPowOpenclDevice(const GpuDeviceInfo& info) : searcher_(info) {}
    const std::string& name() const override { return searcher_.device_name(); }
    void* native_handle() const override { return searcher_.native_device_handle(); }
    bool needs_prepare(const PowJob&) const override { return !prepared_; }
    bool prepare(const PowJob&, const std::atomic<bool>&) override {
        prepared_ = true;
        return true;
    }
    uint32_t search(const PowJob& job, uint64_t base, uint32_t count, std::vector<uint64_t>& out) override {
        uint8_t target_le[32];
        for (int i = 0; i < 32; ++i) target_le[i] = job.target[static_cast<size_t>(31 - i)];
        counters_.clear();
        const uint32_t raw = searcher_.search(job.blob.data(), job.nonce_prefix.data(), job.nonce_prefix.size(), job.nonce_size,
                                              base & pow_counter_mask(job), count, target_le, counters_);
        for (uint64_t counter : counters_) out.push_back(pow_nonce_from_counter(job, counter));
        return raw;
    }

private:
    NexaPowOpenclSearcher searcher_;
    bool prepared_ = false;
    std::vector<uint64_t> counters_;
};
#endif

#if defined(FLOPPA_HAVE_OPENCL)
class AlephiumOpenclDevice final : public PowDevice {
public:
    explicit AlephiumOpenclDevice(const GpuDeviceInfo& info) : searcher_(info) {}
    const std::string& name() const override { return searcher_.device_name(); }
    void* native_handle() const override { return searcher_.native_device_handle(); }
    bool needs_prepare(const PowJob&) const override { return !prepared_; }
    bool prepare(const PowJob&, const std::atomic<bool>&) override {
        prepared_ = true;
        return true;
    }
    uint32_t search(const PowJob& job, uint64_t base, uint32_t count, std::vector<uint64_t>& out) override {
        return searcher_.search(job.blob.data(), job.blob.size(),
                                static_cast<unsigned>(job.chain_from) * kAlephiumGroups + job.chain_to, job.target.data(), base,
                                count, out);
    }

private:
    AlephiumOpenclSearcher searcher_;
    bool prepared_ = false;
};

class KHeavyHashOpenclDevice final : public PowDevice {
public:
    explicit KHeavyHashOpenclDevice(const GpuDeviceInfo& info) : searcher_(info) {}
    const std::string& name() const override { return searcher_.device_name(); }
    void* native_handle() const override { return searcher_.native_device_handle(); }
    bool needs_prepare(const PowJob&) const override { return !prepared_; }
    bool prepare(const PowJob&, const std::atomic<bool>&) override {
        prepared_ = true;
        return true;
    }
    uint32_t search(const PowJob& job, uint64_t base, uint32_t count, std::vector<uint64_t>& out) override {
        return searcher_.search(job.blob.data(), base, count, job.target.data(), out);
    }

private:
    KHeavyHashOpenclSearcher searcher_;
    bool prepared_ = false;
};
#endif

#if defined(FLOPPA_HAVE_CUDA)
class AutolykosCudaDevice final : public PowDevice {
public:
    explicit AutolykosCudaDevice(const GpuDeviceInfo& info) : searcher_(info) {}
    const std::string& name() const override { return searcher_.device_name(); }
    void* native_handle() const override { return nullptr; }
    bool needs_prepare(const PowJob& job) const override { return searcher_.prepared_height() != job.height; }
    bool prepare(const PowJob& job, const std::atomic<bool>& stop) override { return searcher_.prepare(job.height, stop); }
    uint32_t search(const PowJob& job, uint64_t base, uint32_t count, std::vector<uint64_t>& out) override {
        return searcher_.search(job.blob.data(), base, count, job.target, out);
    }

private:
    AutolykosCudaSearcher searcher_;
};

class FishHashCudaDevice final : public PowDevice {
public:
    FishHashCudaDevice(const GpuDeviceInfo& info, std::shared_ptr<FishHashContext> light)
        : searcher_(info), light_(std::move(light)) {}
    const std::string& name() const override { return searcher_.device_name(); }
    void* native_handle() const override { return nullptr; }
    bool needs_prepare(const PowJob&) const override { return !searcher_.ready(); }
    bool prepare(const PowJob&, const std::atomic<bool>& stop) override { return searcher_.prepare(*light_, stop); }
    uint32_t search(const PowJob& job, uint64_t base, uint32_t count, std::vector<uint64_t>& out) override {
        return searcher_.search(job.blob.data(), base, count, job.target, out);
    }

private:
    FishHashCudaSearcher searcher_;
    std::shared_ptr<FishHashContext> light_;
};

class NexaPowCudaDevice final : public PowDevice {
public:
    explicit NexaPowCudaDevice(const GpuDeviceInfo& info) : searcher_(info) {}
    const std::string& name() const override { return searcher_.device_name(); }
    void* native_handle() const override { return nullptr; }
    bool needs_prepare(const PowJob&) const override { return !prepared_; }
    bool prepare(const PowJob&, const std::atomic<bool>&) override {
        prepared_ = true;
        return true;
    }
    uint32_t search(const PowJob& job, uint64_t base, uint32_t count, std::vector<uint64_t>& out) override {
        uint8_t target_le[32];
        for (int i = 0; i < 32; ++i) target_le[i] = job.target[static_cast<size_t>(31 - i)];
        counters_.clear();
        const uint32_t raw = searcher_.search(job.blob.data(), job.nonce_prefix.data(), job.nonce_prefix.size(), job.nonce_size,
                                              base & pow_counter_mask(job), count, target_le, counters_);
        for (uint64_t counter : counters_) out.push_back(pow_nonce_from_counter(job, counter));
        return raw;
    }

private:
    NexaPowCudaSearcher searcher_;
    bool prepared_ = false;
    std::vector<uint64_t> counters_;
};
#endif

std::unique_ptr<PowDevice> make_pow_device(PowAlgorithm algorithm, const GpuDeviceInfo& info,
                                           const std::shared_ptr<FishHashContext>& light) {
    if (info.backend == GpuBackend::OpenCL) {
#if defined(FLOPPA_HAVE_OPENCL)
        if (algorithm == PowAlgorithm::Autolykos2) return std::make_unique<AutolykosOpenclDevice>(info);
        if (algorithm == PowAlgorithm::FishHash) return std::make_unique<FishHashOpenclDevice>(info, light);
        if (algorithm == PowAlgorithm::KHeavyHash) return std::make_unique<KHeavyHashOpenclDevice>(info);
        if (algorithm == PowAlgorithm::Alephium) return std::make_unique<AlephiumOpenclDevice>(info);
        if (algorithm == PowAlgorithm::Sha256d) return std::make_unique<Sha256dDevice<Sha256dOpenclSearcher>>(info);
        return std::make_unique<NexaPowOpenclDevice>(info);
#endif
    }
    if (info.backend == GpuBackend::Cuda) {
#if defined(FLOPPA_HAVE_CUDA)
        if (algorithm == PowAlgorithm::KHeavyHash || algorithm == PowAlgorithm::Alephium)
            throw std::runtime_error(std::string(pow_algorithm_name(algorithm)) +
                                     " has no CUDA kernel; select an OpenCL device (--backend opencl)");
        if (algorithm == PowAlgorithm::Autolykos2) return std::make_unique<AutolykosCudaDevice>(info);
        if (algorithm == PowAlgorithm::FishHash) return std::make_unique<FishHashCudaDevice>(info, light);
        if (algorithm == PowAlgorithm::Sha256d) return std::make_unique<Sha256dDevice<Sha256dCudaSearcher>>(info);
        return std::make_unique<NexaPowCudaDevice>(info);
#endif
    }
    (void)light;
    throw std::runtime_error(std::string(pow_algorithm_name(algorithm)) + " has no kernel for the " +
                             (info.backend == GpuBackend::Cuda ? "CUDA" : "OpenCL") +
                             " backend in this build; select an OpenCL device (--backend opencl)");
}

bool job_is_valid_for(PowAlgorithm algorithm, const PowJob& job) {
    if (!pow_nonce_layout_valid(job) || pow_counter_bits(job) <= kDeviceBits) return false;
    if (algorithm == PowAlgorithm::Autolykos2)
        return job.nonce_size == 8 && job.blob.size() == 32 && job.height >= kAutolykosV2Height;
    if (algorithm == PowAlgorithm::FishHash) return job.nonce_size == 8 && job.blob.size() == kIronFishHeaderSize;
    if (algorithm == PowAlgorithm::KHeavyHash) return job.nonce_size == 8 && job.blob.size() == kKHeavyHashBlobSize;
    if (algorithm == PowAlgorithm::Sha256d) return job.nonce_size == 8 && job.blob.size() == kSha256dHeaderSize;
    if (algorithm == PowAlgorithm::Alephium)
        return job.nonce_size == 8 && alephium_header_blob_valid(job.blob.size()) && job.chain_from < kAlephiumGroups &&
               job.chain_to < kAlephiumGroups;
    return job.blob.size() == 32;
}

void kheavyhash_cpu_hash(const PowJob& job, uint64_t nonce, uint8_t pow_le[32]) {
    thread_local std::vector<uint8_t> cached_blob;
    thread_local KHeavyHashJob prepared;
    if (cached_blob != job.blob) {
        uint64_t timestamp = 0;
        for (int b = 7; b >= 0; --b) timestamp = (timestamp << 8) | job.blob[32 + static_cast<size_t>(b)];
        kheavyhash_prepare(job.blob.data(), timestamp, prepared);
        cached_blob = job.blob;
    }
    kheavyhash_pow(prepared, nonce, pow_le);
}

double target_over_hash(const U256Be& target, const uint8_t* hash_be) {
    U256Be hash{};
    std::memcpy(hash.data(), hash_be, 32);
    const double value = u256_be_to_double(hash);
    return value > 0.0 ? u256_be_to_double(target) / value : 0.0;
}

bool verify_candidate(PowAlgorithm algorithm, const PowJob& job, uint64_t nonce, const FishHashContext* light,
                      double* share_ratio = nullptr) {
    if (!job_is_valid_for(algorithm, job) || !pow_nonce_has_prefix(job, nonce)) return false;
    if (algorithm == PowAlgorithm::NexaPow) {
        uint8_t nonce_bytes[16];
        pow_nonce_bytes(job, nonce, nonce_bytes);
        uint8_t pow[32];
        if (!nexapow_hash(job.blob.data(), nonce_bytes, job.nonce_size, pow)) return false;
        uint8_t target_le[32];
        uint8_t pow_be[32];
        for (int i = 0; i < 32; ++i) {
            target_le[i] = job.target[static_cast<size_t>(31 - i)];
            pow_be[i] = pow[31 - i];
        }
        if (share_ratio) *share_ratio = target_over_hash(job.target, pow_be);
        return nexapow_meets_target_le(pow, target_le);
    }
    if (algorithm == PowAlgorithm::Autolykos2) {
        uint8_t nonce_be[8];
        uint8_t hit[32];
        autolykos_nonce_bytes(nonce, nonce_be);
        autolykos_hit(job.blob.data(), nonce_be, job.height, hit);
        if (share_ratio) *share_ratio = target_over_hash(job.target, hit);
        return compare_u256_be(hit, job.target.data()) < 0;
    }
    if (algorithm == PowAlgorithm::Alephium) {
        uint8_t nonce_bytes[kAlephiumNonceSize];
        uint8_t hash[32];
        alephium_nonce_from_number(nonce, nonce_bytes);
        alephium_hash(job.blob.data(), job.blob.size(), nonce_bytes, hash);
        if (share_ratio) *share_ratio = target_over_hash(job.target, hash);
        return alephium_chain_of_hash(hash) == static_cast<unsigned>(job.chain_from) * kAlephiumGroups + job.chain_to &&
               alephium_meets_target(hash, job.target.data());
    }
    if (algorithm == PowAlgorithm::KHeavyHash) {
        uint8_t pow[32];
        uint8_t pow_be[32];
        kheavyhash_cpu_hash(job, nonce, pow);
        for (int i = 0; i < 32; ++i) pow_be[i] = pow[31 - i];
        if (share_ratio) *share_ratio = target_over_hash(job.target, pow_be);
        return kheavyhash_meets_target(pow, job.target.data());
    }
    if (algorithm == PowAlgorithm::Sha256d) {
        uint8_t header[kSha256dHeaderSize];
        sha256d_job_header(job, nonce >> 32, header);
        Sha256dJob prepared;
        sha256d_prepare(header, prepared);
        uint8_t hash[32];
        uint8_t hash_be[32];
        sha256d_hash(prepared, static_cast<uint32_t>(nonce), hash);
        for (int i = 0; i < 32; ++i) hash_be[i] = hash[31 - i];
        if (share_ratio) *share_ratio = target_over_hash(job.target, hash_be);
        return compare_u256_be(hash_be, job.target.data()) <= 0;
    }
    if (!light) return false;
    uint8_t header[kIronFishHeaderSize];
    std::memcpy(header, job.blob.data(), sizeof(header));
    for (int b = 0; b < 8; ++b) header[kIronFishRandomnessOffset + b] = static_cast<uint8_t>(nonce >> (56 - 8 * b));
    uint8_t hash[32];
    fishhash_hash(*light, header, sizeof(header), hash);
    if (share_ratio) *share_ratio = target_over_hash(job.target, hash);
    return fishhash_meets_target(hash, job.target.data());
}

bool pow_cpu_self_test(PowAlgorithm algorithm, std::shared_ptr<FishHashContext>& light, std::string& detail) {
    if (algorithm == PowAlgorithm::Autolykos2) {
        uint8_t msg[32], expected[32], nonce[8], hit[32];
        hex_to_bytes("548c3e602a8f36f8f2738f5f643b02425038044d98543a51cabaa9785e7e864f", msg, 32);
        hex_to_bytes("0002fcb113fe65e5754959872dfdbffea0489bf830beb4961ddc0e9e66a1412a", expected, 32);
        hex_to_bytes("0000000000003105", nonce, 8);
        autolykos_hit(msg, nonce, 614400, hit);
        if (std::memcmp(hit, expected, 32) != 0 || autolykos_n(614400) != 70464240) {
            detail = "Autolykos v2 CPU reference self-test FAILED (Ergo node vector, height 614400)";
            return false;
        }
        detail = "Autolykos v2 CPU reference self-test passed (Ergo node vector, height 614400)";
        return true;
    }
    if (algorithm == PowAlgorithm::NexaPow) {
        uint8_t commitment[32], nonce[16], expected[32], pow[32];
        hex_to_bytes("0a4ac49b2d02e3c8d12c7093255ba7c49624f9c374d9f1c2f8e37c58705e74b0", commitment, 32);
        std::reverse(commitment, commitment + 32);
        hex_to_bytes("10000000000000001182dc5800000000", nonce, 16);
        hex_to_bytes("00000042cbc240375242e14641488a0e2dca7b54458a2cea23dc1d2c178bb188", expected, 32);
        std::reverse(expected, expected + 32);
        if (!nexapow_hash(commitment, nonce, 16, pow) || std::memcmp(pow, expected, 32) != 0) {
            detail = "NexaPoW CPU reference self-test FAILED (Echelon specification example)";
            return false;
        }
        detail = "NexaPoW CPU reference self-test passed (Echelon specification example)";
        return true;
    }
    if (algorithm == PowAlgorithm::Alephium) {
        uint8_t blob[40];
        for (size_t i = 0; i < sizeof(blob); ++i) blob[i] = static_cast<uint8_t>(i * 7 + 3);
        uint8_t nonce[kAlephiumNonceSize];
        alephium_nonce_from_number(0x0102030405060708ull, nonce);
        uint8_t hash[32];
        alephium_hash(blob, sizeof(blob), nonce, hash);
        if (to_hex(hash, 32) != "2784a0e0e229aa0317181ab1865f648171d719d2e88ca5628a533ae0adb95c2c" ||
            alephium_chain_of_hash(hash) != 12) {
            detail = "Alephium CPU reference self-test FAILED (double BLAKE3 vector)";
            return false;
        }
        detail = "Alephium CPU reference self-test passed (double BLAKE3 vector from an independent implementation)";
        return true;
    }
    if (algorithm == PowAlgorithm::Sha256d) {
        uint8_t header[kSha256dHeaderSize];
        hex_to_bytes("0100000000000000000000000000000000000000000000000000000000000000000000003ba3edfd7a7b12b27ac72c3e67768f617fc81bc3888a51323a9fb8aa4b1e5e4a29ab5f49ffff001d1dac2b7c",
                     header, sizeof(header));
        Sha256dJob prepared;
        sha256d_prepare(header, prepared);
        uint8_t hash[32];
        sha256d_hash(prepared, 0x7c2bac1du, hash);
        std::reverse(hash, hash + 32);
        if (to_hex(hash, 32) != "000000000019d6689c085ae165831e934ff763ae46a2a6c172b3f1b60a8ce26f") {
            detail = "SHA-256d CPU reference self-test FAILED (Bitcoin genesis block header)";
            return false;
        }
        detail = "SHA-256d CPU reference self-test passed (Bitcoin genesis block header)";
        return true;
    }
    if (algorithm == PowAlgorithm::KHeavyHash) {
        uint8_t seed[32];
        std::memset(seed, 42, sizeof(seed));
        KHeavyHashMatrix matrix;
        kheavyhash_generate_matrix(seed, matrix);
        uint32_t sum = 0;
        for (const auto& row : matrix.cells)
            for (uint16_t cell : row) sum += cell;
        constexpr uint16_t kFirstRow[16] = {4, 5, 4, 5, 4, 5, 4, 5, 4, 5, 4, 5, 4, 5, 4, 5};
        constexpr uint16_t kLastRow[16] = {10, 5, 11, 14, 12, 1, 12, 7, 12, 8, 10, 5, 6, 10, 0, 7};
        bool ok = sum == 30170 && kheavyhash_matrix_rank(matrix) == 64 &&
                  kheavyhash_pow_initial_state()[0] == 1242148031264380989ull &&
                  kheavyhash_heavy_initial_state()[4] == 16654558671554924250ull;
        for (size_t i = 0; i < 16; ++i) ok = ok && matrix.cells[0][i] == kFirstRow[i] && matrix.cells[63][i] == kLastRow[i];
        if (!ok) {
            detail = "kHeavyHash CPU reference self-test FAILED (rusty-kaspa matrix vector for seed [42; 32])";
            return false;
        }
        detail = "kHeavyHash CPU reference self-test passed (rusty-kaspa matrix vector and cSHAKE256 initial states)";
        return true;
    }
    const auto started = Clock::now();
    light = FishHashContext::create();
    const double build_seconds = seconds_since(started);
    uint8_t header[kIronFishHeaderSize];
    for (size_t i = 0; i < sizeof(header); ++i) header[i] = static_cast<uint8_t>(i % 10);
    std::memset(header + kIronFishRandomnessOffset, 0, 8);
    header[kIronFishHeaderSize - 1] = 45;
    constexpr uint8_t kExpected[32] = {59, 125, 43, 4,  254, 19,  32,  88, 203, 188, 220, 43, 193, 139, 194, 164,
                                       61, 99,  44, 90, 151, 122, 236, 65, 253, 171, 148, 82, 130, 54,  122, 195};
    uint8_t hash[32];
    fishhash_hash(*light, header, sizeof(header), hash);
    if (std::memcmp(hash, kExpected, 32) != 0) {
        detail = "FishHash CPU reference self-test FAILED (Iron Fish mining vector, randomness 45)";
        return false;
    }
    char text[200];
    std::snprintf(text, sizeof(text),
                  "FishHash CPU reference self-test passed (Iron Fish mining vector); light cache built in %.1f s",
                  build_seconds);
    detail = text;
    return true;
}

bool gpu_self_check(PowAlgorithm algorithm, PowDevice& device, const PowJob& job, const FishHashContext* light,
                    std::string& detail) {
    const PowSelfCheckProbe shape = pow_self_check_probe(algorithm);
    PowJob probe = job;
    probe.target = U256Be{};
    probe.target[0] = shape.target_top_byte;
    const uint32_t count = shape.count;
    const uint64_t base = pow_nonce_from_counter(probe, 0x5e1fc0de00ull);
    std::vector<uint64_t> found;
    device.search(probe, base, count, found);
    std::vector<uint64_t> expected;
    for (uint32_t offset = 0; offset < count; ++offset) {
        const uint64_t nonce = base + offset;
        if (verify_candidate(algorithm, probe, nonce, light)) expected.push_back(nonce);
    }
    std::sort(found.begin(), found.end());
    detail = std::to_string(count) + " nonces, CPU accepts " + std::to_string(expected.size()) + ", GPU returned " +
             std::to_string(found.size());
    return !expected.empty() && found == expected;
}

std::unique_ptr<LinePoolClient> make_client(PowAlgorithm algorithm) {
    if (algorithm == PowAlgorithm::Autolykos2) return std::make_unique<ErgoStratumClient>();
    if (algorithm == PowAlgorithm::FishHash) return std::make_unique<IronFishStratumClient>();
    if (algorithm == PowAlgorithm::KHeavyHash) return std::make_unique<KaspaStratumClient>();
    if (algorithm == PowAlgorithm::Alephium) return std::make_unique<AlephiumStratumClient>();
    if (algorithm == PowAlgorithm::Sha256d) return std::make_unique<BtcStratumClient>(0, "sha256", 2);
    return std::make_unique<NexaStratumClient>();
}

std::string prepare_description(PowAlgorithm algorithm, const PowJob& job) {
    char text[160];
    if (algorithm == PowAlgorithm::NexaPow) return "checking the NexaPoW kernel against the CPU reference";
    if (algorithm == PowAlgorithm::KHeavyHash) return "checking the kHeavyHash kernel against the CPU reference";
    if (algorithm == PowAlgorithm::Alephium) return "checking the Alephium Blake3 kernel against the CPU reference";
    if (algorithm == PowAlgorithm::Sha256d) return "checking the SHA-256d kernel against the CPU reference";
    if (algorithm == PowAlgorithm::Autolykos2) {
        const uint32_t n = autolykos_n(job.height);
        std::snprintf(text, sizeof(text), "building the Autolykos table for height %u (%u elements, %llu MiB)", job.height, n,
                      static_cast<unsigned long long>((static_cast<uint64_t>(n) * 32) >> 20));
    } else {
        std::snprintf(text, sizeof(text), "generating the FishHash dataset (%u items, %llu MiB, once per process)",
                      kFishHashDatasetItems,
                      static_cast<unsigned long long>((static_cast<uint64_t>(kFishHashDatasetItems) * 128) >> 20));
    }
    return text;
}

}

const char* pow_algorithm_name(PowAlgorithm algorithm) {
    switch (algorithm) {
        case PowAlgorithm::Autolykos2: return "autolykos2";
        case PowAlgorithm::FishHash: return "fishhash";
        case PowAlgorithm::NexaPow: return "nexapow";
        case PowAlgorithm::KHeavyHash: return "kheavyhash";
        case PowAlgorithm::Alephium: return "alephium";
        case PowAlgorithm::Sha256d: return "sha256";
    }
    return "?";
}

int run_pow_gpu_pool_session(const PowGpuSessionConfig& config, const std::atomic<bool>& stop) {
    auto& console = ConsoleOutput::instance();
    const std::string algo = pow_algorithm_name(config.algorithm);
    const std::string tag = "[" + config.label + " " + algo + "] ";
    const auto error = [&](const std::string& text) { console.log_error(std::string(kAnsiRed) + tag + text + kAnsiReset); };
    if (config.devices.empty() || config.devices.size() > kMaxDevices || config.endpoints.empty()) {
        error("no GPU device (1-64) or no pool endpoint configured");
        return 1;
    }
    const int intensity = std::clamp(config.intensity, 1, 100);

    std::shared_ptr<FishHashContext> light;
    std::string detail;
    try {
        if (!pow_cpu_self_test(config.algorithm, light, detail)) {
            error(detail);
            return 1;
        }
    } catch (const OperationCancelled&) {
        return 0;
    }
    console.log_line(tag + detail);

    auto client = make_client(config.algorithm);
    try {
        client->connect_and_login(config.endpoints, config.login, config.password);
    } catch (const OperationCancelled&) {
        return 0;
    } catch (const std::exception& e) {
        error(std::string("pool login failed: ") + e.what());
        return 1;
    }
    PowJob first;
    const auto waiting_since = Clock::now();
    while (!client->wait_for_first_job(first, std::chrono::milliseconds(200))) {
        if (stop.load(std::memory_order_relaxed)) {
            client->disconnect();
            return 0;
        }
        if (Clock::now() - waiting_since > std::chrono::seconds(60)) {
            error("no usable job from the pool within 60 s");
            client->disconnect();
            return 1;
        }
    }

    const size_t device_count = config.devices.size();
    unsigned device_bits = 0;
    while ((size_t{1} << device_bits) < device_count) ++device_bits;
    std::vector<DeviceState> states(device_count);
    for (auto& state : states) state.intensity.store(intensity);
    std::vector<std::string> names(device_count);
    std::vector<void*> handles(device_count, nullptr);
    std::mutex names_mutex;
    std::atomic<uint64_t> submitted{0};
    std::atomic<size_t> failed_devices{0};
    std::vector<std::atomic<int64_t>> heartbeats(device_count);
    std::vector<bool> stall_warned(device_count, false);
    const auto session_start = Clock::now();
    {
        GpuStallMonitor stall_monitor(heartbeats, gpu_heartbeat_now_ms, std::chrono::milliseconds(200), [&](int64_t now_ms) {
            check_gpu_heartbeats(
                heartbeats, now_ms, [&](size_t gi) { return states[gi].retired.load(); },
                [&](size_t gi) {
                    std::lock_guard<std::mutex> lock(names_mutex);
                    return names[gi];
                },
                stall_warned);
        });
        std::atomic<bool> halt{false};
        JoiningWorkers workers([&] { halt.store(true); });
        workers.reserve(device_count);
        for (size_t i = 0; i < device_count; ++i) {
            workers.emplace_back([&, i] {
                DeviceState& state = states[i];
                const std::string device_tag = "gpu" + std::to_string(i) + ": ";
                std::atomic<int64_t>& heartbeat = heartbeats[i];
                struct Unwatched {
                    std::atomic<int64_t>& heartbeat;
                    ~Unwatched() { heartbeat.store(0); }
                } unwatched{heartbeat};
                const auto beat = [&heartbeat] { heartbeat.store(gpu_heartbeat_now_ms()); };
                try {
                    std::unique_ptr<PowDevice> device = make_pow_device(config.algorithm, config.devices[i], light);
                    {
                        std::lock_guard<std::mutex> lock(names_mutex);
                        names[i] = device->name();
                        handles[i] = device->native_handle();
                    }
                    std::random_device entropy;
                    PowNonceCursor cursor(static_cast<unsigned>(i), device_bits,
                                          (static_cast<uint64_t>(entropy()) << 32) ^ entropy());
                    std::string exhausted_job;
                    uint32_t batch = kInitialBatch;
                    bool self_checked = false;
                    DutyCycleIdle idle;
                    std::vector<uint64_t> candidates;
                    PowJob local = client->current_job();
                    while (!stop.load(std::memory_order_relaxed) && !halt.load(std::memory_order_relaxed) &&
                           !state.retired.load(std::memory_order_relaxed)) {
                        beat();
                        if (!client->pool_link_up()) {
                            interruptible_sleep(std::chrono::milliseconds(200), [&] {
                                return stop.load(std::memory_order_relaxed) || halt.load(std::memory_order_relaxed) ||
                                       state.retired.load(std::memory_order_relaxed) || client->pool_link_up();
                            });
                            continue;
                        }
                        if (client->job_sequence() != local.sequence) local = client->current_job();
                        if (local.sequence == 0 || local.paused || !job_is_valid_for(config.algorithm, local)) {
                            interruptible_sleep(std::chrono::milliseconds(100), [&] { return stop.load(std::memory_order_relaxed); });
                            continue;
                        }
                        if (device->needs_prepare(local)) {
                            state.ready.store(false);
                            state.preparing.store(true);
                            console.log_line(tag + device_tag + prepare_description(config.algorithm, local));
                            const auto started = Clock::now();
                            beat();
                            bool prepared = false;
                            {
                                ScopedCancellationHeartbeat progress(&heartbeat);
                                prepared = device->prepare(local, stop);
                            }
                            beat();
                            state.preparing.store(false);
                            if (!prepared) break;
                            char text[80];
                            std::snprintf(text, sizeof(text), "ready in %.1f s", seconds_since(started));
                            console.log_line(tag + device_tag + text);
                            if (!self_checked) {
                                std::string check_detail;
                                if (!gpu_self_check(config.algorithm, *device, local, light.get(), check_detail)) {
                                    error(device_tag + "GPU self-check against the CPU reference FAILED (" + check_detail +
                                          "); this device will not mine");
                                    state.retired.store(true);
                                    failed_devices.fetch_add(1);
                                    return;
                                }
                                console.log_line(tag + device_tag + "GPU self-check passed (" + check_detail + ")");
                                self_checked = true;
                            }
                            state.ready.store(true);
                            continue;
                        }

                        uint64_t base = 0;
                        uint32_t count = 0;
                        if (!cursor.next(local, batch, base, count)) {
                            if (exhausted_job != local.job_id) {
                                exhausted_job = local.job_id;
                                console.log_line(tag + device_tag + "nonce space of job " +
                                                 sanitize_for_console(local.job_id.substr(0, 32)) +
                                                 " fully searched; waiting for new work from the pool");
                            }
                            interruptible_sleep(std::chrono::milliseconds(100), [&] { return stop.load(std::memory_order_relaxed); });
                            continue;
                        }

                        candidates.clear();
                        const auto burst_start = Clock::now();
                        device->search(local, base, count, candidates);
                        const double burst = seconds_since(burst_start);
                        state.hashes.fetch_add(count, std::memory_order_relaxed);

                        for (uint64_t nonce : candidates) {
                            double ratio = 0.0;
                            const auto verify_start = Clock::now();
                            const bool good = verify_candidate(config.algorithm, local, nonce, light.get(), &ratio);
                            const double verify_ms = seconds_since(verify_start) * 1000.0;
                            if (good) {
                                const auto submit_start = Clock::now();
                                const bool sent = client->submit(local, nonce, static_cast<unsigned>(i));
                                const double submit_ms = seconds_since(submit_start) * 1000.0;
                                if (sent) {
                                    submitted.fetch_add(1);
                                    char text[192];
                                    std::snprintf(text, sizeof(text),
                                                  "share submitted: job %s, nonce %s, %.3gx the share target "
                                                  "(CPU check %.1f ms, send %.1f ms)",
                                                  sanitize_for_console(local.job_id.substr(0, 32)).c_str(), to_hex(nonce).c_str(),
                                                  ratio, verify_ms, submit_ms);
                                    console.log_line(tag + device_tag + text);
                                }
                            } else {
                                state.invalid.fetch_add(1);
                                error(device_tag + "candidate " + to_hex(nonce) +
                                      " failed CPU verification and was not submitted");
                            }
                        }

                        double next = burst > 0.0 ? static_cast<double>(count) * kBatchTargetSeconds / burst : static_cast<double>(batch) * 2;
                        next = (std::min)(next, static_cast<double>(batch) * 2);
                        next = (std::min)(next, hashes_per_share(local.target) / 16.0);
                        next = std::clamp(next, static_cast<double>(kMinBatch), static_cast<double>(kMaxBatch));
                        batch = static_cast<uint32_t>(next) / 1024 * 1024;
                        const int current_intensity = state.intensity.load(std::memory_order_relaxed);
                        if (current_intensity < 100)
                            idle.owe_and_pay(burst * static_cast<double>(100 - current_intensity) / current_intensity,
                                            [&](double seconds) {
                                heartbeat.store(0);
                                interruptible_sleep(std::chrono::duration_cast<std::chrono::milliseconds>(
                                                        std::chrono::duration<double>(seconds)), [&] {
                                    return stop.load(std::memory_order_relaxed) || halt.load(std::memory_order_relaxed) ||
                                           state.retired.load(std::memory_order_relaxed);
                                });
                                beat();
                            });
                    }
                } catch (const OperationCancelled&) {
                } catch (const std::exception& e) {
                    error(device_tag + "stopped: " + e.what());
                    state.retired.store(true);
                    failed_devices.fetch_add(1);
                }
            });
        }

        const ThermalLimits limits{config.temp_limit_edge_c, config.temp_limit_hotspot_c, config.temp_limit_mem_c,
                                   config.temp_shutdown_margin_c};
        std::vector<bool> throttling(device_count, false);
        std::vector<std::optional<AmdGpuTelemetry>> telemetry(device_count);
        std::vector<uint64_t> last_hashes(device_count, 0);
        auto last_report = Clock::now();
        auto last_thermal = last_report - kThermalPollInterval;
        if (!config.hwinfo) error("--hwinfo is off: no GPU temperature protection for this session");
        bool last_link = true;
        while (!stop.load(std::memory_order_relaxed)) {
            interruptible_sleep(std::chrono::milliseconds(200), [&] { return stop.load(std::memory_order_relaxed); });
            size_t retired = 0;
            for (const auto& state : states) retired += state.retired.load() ? 1 : 0;
            if (retired == device_count) break;
            const bool link = client->pool_link_up();
            if (link != last_link) {
                last_link = link;
                console.log_line(tag + (link ? "pool link is back: mining resumes"
                                            : "no pool for 5 s: mining paused until it reconnects"));
            }
            const auto now = Clock::now();
            if (config.hwinfo && now - last_thermal >= kThermalPollInterval) {
                last_thermal = now;
                for (size_t i = 0; i < device_count; ++i) {
                    DeviceState& state = states[i];
                    void* handle = nullptr;
                    {
                        std::lock_guard<std::mutex> lock(names_mutex);
                        handle = handles[i];
                    }
                    telemetry[i].reset();
                    if (!handle || state.retired.load()) continue;
                    telemetry[i] = query_amd_gpu_telemetry(static_cast<cl_device_id>(handle));
                    if (!telemetry[i]) continue;
                    const ThermalVerdict verdict = evaluate_thermal(
                        {telemetry[i]->temp_edge_c, telemetry[i]->temp_hotspot_c, telemetry[i]->temp_mem_c}, limits, throttling[i]);
                    if (verdict.action == ThermalAction::Shutdown) {
                        error("gpu" + std::to_string(i) + ": " + verdict.sensor + " " + std::to_string(verdict.value_c) +
                              " C is past its " + std::to_string(verdict.limit_c) + " C limit plus margin; device stopped");
                        state.retired.store(true);
                        failed_devices.fetch_add(1);
                    } else if (verdict.action == ThermalAction::Throttle) {
                        const int reduced = throttled_intensity(intensity, verdict);
                        if (!throttling[i])
                            error("gpu" + std::to_string(i) + ": " + verdict.sensor + " " + std::to_string(verdict.value_c) +
                                  " C at its limit; intensity reduced to " + std::to_string(reduced) + "%");
                        state.intensity.store(reduced);
                        throttling[i] = true;
                    } else {
                        if (throttling[i]) console.log_line(tag + "gpu" + std::to_string(i) + ": temperature back within limits");
                        state.intensity.store(intensity);
                        throttling[i] = false;
                    }
                }
            }
            if (now - last_report < std::chrono::seconds(10)) continue;
            const double interval = std::chrono::duration<double>(now - last_report).count();
            const PowJob latest = client->current_job();
            const double per_share = hashes_per_share(latest.target);
            std::string text = "[status " + config.label + " " + algo + "]\n";
            double total_rate = 0.0;
            uint64_t invalid = 0;
            for (size_t i = 0; i < device_count; ++i) {
                DeviceState& state = states[i];
                const uint64_t hashes = state.hashes.load();
                const double rate = static_cast<double>(hashes - last_hashes[i]) / interval;
                last_hashes[i] = hashes;
                total_rate += rate;
                invalid += state.invalid.load();
                std::string name;
                {
                    std::lock_guard<std::mutex> lock(names_mutex);
                    name = names[i];
                }
                text += "gpu" + std::to_string(i) + " " + name + ": ";
                if (state.retired.load()) text += "stopped";
                else if (state.preparing.load()) text += "preparing";
                else text += format_hashrate(rate);
                if (telemetry[i] && !state.retired.load()) {
                    char temps[96];
                    std::snprintf(temps, sizeof(temps), "  edge %dC hotspot %dC mem %dC %dW", telemetry[i]->temp_edge_c,
                                  telemetry[i]->temp_hotspot_c, telemetry[i]->temp_mem_c, telemetry[i]->power_w);
                    text += temps;
                }
                text += "\n";
            }
            const double pool_rate = static_cast<double>(client->shares_accepted()) * per_share / seconds_since(session_start);
            char summary[400];
            std::snprintf(summary, sizeof(summary),
                          "total: %s  pool: %s\n%llu submitted / %llu accepted / %llu rejected / %llu invalid, job %s%s, "
                          "%.3g hashes per share\n",
                          format_hashrate(total_rate).c_str(), format_hashrate(pool_rate).c_str(),
                          static_cast<unsigned long long>(submitted.load()),
                          static_cast<unsigned long long>(client->shares_accepted()),
                          static_cast<unsigned long long>(client->shares_rejected()), static_cast<unsigned long long>(invalid),
                          sanitize_for_console(latest.job_id).c_str(),
                          latest.height ? (" height " + std::to_string(latest.height)).c_str() : "", per_share);
            text += summary;
            console.set_status(text);
            last_report = now;
        }
    }

    console.log_line(tag + "stopping");
    client->disconnect();
    if (stop.load()) return 0;
    return failed_devices.load() > 0 ? 1 : 0;
}

int run_pow_gpu_benchmark(const PowGpuBenchmarkConfig& config, const std::atomic<bool>& stop) {
    auto& console = ConsoleOutput::instance();
    const std::string algo = pow_algorithm_name(config.algorithm);
    if (config.devices.empty()) {
        console.log_error(std::string(kAnsiRed) + "no GPU device selected" + kAnsiReset);
        return 1;
    }
    std::shared_ptr<FishHashContext> light;
    std::string detail;
    try {
        if (!pow_cpu_self_test(config.algorithm, light, detail)) {
            console.log_error(std::string(kAnsiRed) + detail + kAnsiReset);
            return 1;
        }
    } catch (const OperationCancelled&) {
        return 0;
    }
    std::printf("%s\n", detail.c_str());

    PowJob job;
    job.job_id = "benchmark";
    job.sequence = 1;
    job.source_generation = 1;
    if (config.algorithm == PowAlgorithm::Autolykos2) {
        job.height = config.height ? config.height : kDefaultAutolykosBenchmarkHeight;
        job.blob.resize(32);
        hex_to_bytes("548c3e602a8f36f8f2738f5f643b02425038044d98543a51cabaa9785e7e864f", job.blob.data(), 32);
        std::printf("Autolykos v2 benchmark at height %u: N = %u, table %llu MiB (all-zero target: no candidates)\n",
                    job.height, autolykos_n(job.height),
                    static_cast<unsigned long long>((static_cast<uint64_t>(autolykos_n(job.height)) * 32) >> 20));
    } else if (config.algorithm == PowAlgorithm::FishHash) {
        job.blob.resize(kIronFishHeaderSize);
        for (size_t i = 0; i < job.blob.size(); ++i) job.blob[i] = static_cast<uint8_t>(i % 10);
        std::printf("FishHash benchmark: 180-byte header, dataset %llu MiB (all-zero target: no candidates)\n",
                    static_cast<unsigned long long>((static_cast<uint64_t>(kFishHashDatasetItems) * 128) >> 20));
    } else if (config.algorithm == PowAlgorithm::Alephium) {
        job.blob.resize(302);
        for (size_t i = 0; i < job.blob.size(); ++i) job.blob[i] = static_cast<uint8_t>(i * 11 + 5);
        job.chain_from = 1;
        job.chain_to = 2;
        job.nonce_prefix = {0x00, 0x01};
        job.nonce_size = 8;
        std::printf("Alephium benchmark: 302-byte header blob, chain 1 -> 2, 8-byte nonce numbers with a 2-byte prefix (all-zero target: no candidates)\n");
    } else if (config.algorithm == PowAlgorithm::Sha256d) {
        job.blob.resize(kSha256dHeaderSize);
        for (size_t i = 0; i < job.blob.size(); ++i) job.blob[i] = static_cast<uint8_t>(i * 13 + 7);
        std::printf("SHA-256d benchmark: 80-byte header, 2^32 nonces per extranonce2 (all-zero target: no candidates)\n");
    } else if (config.algorithm == PowAlgorithm::KHeavyHash) {
        job.blob.resize(kKHeavyHashBlobSize);
        for (size_t i = 0; i < job.blob.size(); ++i) job.blob[i] = static_cast<uint8_t>(i * 7 + 3);
        job.nonce_prefix = {0x00, 0x01};
        job.nonce_size = 8;
        std::printf("kHeavyHash benchmark: 40-byte job, 8-byte nonces with a 2-byte pool prefix (all-zero target: no candidates)\n");
    } else {
        job.blob.resize(32);
        hex_to_bytes("0a4ac49b2d02e3c8d12c7093255ba7c49624f9c374d9f1c2f8e37c58705e74b0", job.blob.data(), 32);
        std::reverse(job.blob.begin(), job.blob.end());
        job.nonce_prefix = {0x31, 0x57, 0x60, 0x48};
        job.nonce_size = 8;
        std::printf("NexaPoW benchmark: 8-byte nonces with a 4-byte pool prefix (all-zero target: no candidates)\n");
    }
    job.target = U256Be{};

    int result = 0;
    for (size_t i = 0; i < config.devices.size() && !stop.load(); ++i) {
        try {
            auto device = make_pow_device(config.algorithm, config.devices[i], light);
            std::printf("gpu%zu %s: %s\n", i, device->name().c_str(), prepare_description(config.algorithm, job).c_str());
            const auto started = Clock::now();
            if (!device->prepare(job, stop)) return 0;
            const double prepare_seconds = seconds_since(started);
            std::string check_detail;
            if (!gpu_self_check(config.algorithm, *device, job, light.get(), check_detail)) {
                console.log_error(std::string(kAnsiRed) + "gpu" + std::to_string(i) + ": GPU self-check FAILED (" +
                                  check_detail + ")" + kAnsiReset);
                result = 1;
                continue;
            }
            std::printf("gpu%zu: ready in %.1f s; GPU self-check passed (%s)\n", i, prepare_seconds, check_detail.c_str());
            std::vector<uint64_t> unused;
            uint32_t batch = kInitialBatch;
            uint64_t counter = 0;
            const int intensity = std::clamp(config.intensity, 1, 100);
            DutyCycleIdle idle;
            if (intensity < 100) std::printf("gpu%zu: intensity %d%% (idle time included in the rates)\n", i, intensity);
            const ThermalLimits limits{config.temp_limit_edge_c, config.temp_limit_hotspot_c, config.temp_limit_mem_c,
                                       config.temp_shutdown_margin_c};
            auto last_thermal = Clock::now() - kThermalPollInterval;
            const auto measure = [&](int seconds) {
                uint64_t hashes = 0;
                const auto start = Clock::now();
                while (!stop.load() && seconds_since(start) < seconds) {
                    const auto thermal_now = Clock::now();
                    if (config.hwinfo && thermal_now - last_thermal >= kThermalPollInterval) {
                        last_thermal = thermal_now;
                        if (void* handle = device->native_handle()) {
                            const auto telemetry = query_amd_gpu_telemetry(static_cast<cl_device_id>(handle));
                            if (telemetry &&
                                evaluate_thermal({telemetry->temp_edge_c, telemetry->temp_hotspot_c, telemetry->temp_mem_c},
                                                 limits, false).action != ThermalAction::Continue)
                                throw std::runtime_error("GPU temperature limit reached during benchmark");
                        }
                    }
                    const auto burst_start = Clock::now();
                    device->search(job, counter, batch, unused);
                    const double burst = seconds_since(burst_start);
                    counter += batch;
                    hashes += batch;
                    unused.clear();
                    if (intensity < 100) idle.owe_and_pay(burst * static_cast<double>(100 - intensity) / intensity);
                    double next = burst > 0.0 ? batch * kBatchTargetSeconds / burst : batch * 2.0;
                    next = std::clamp((std::min)(next, batch * 2.0), static_cast<double>(kMinBatch), static_cast<double>(kMaxBatch));
                    batch = static_cast<uint32_t>(next) / 1024 * 1024;
                }
                return static_cast<double>(hashes) / seconds_since(start);
            };
            if (config.warmup_seconds > 0) {
                std::printf("Warming up for %d s...\n", config.warmup_seconds);
                measure(config.warmup_seconds);
            }
            std::vector<double> samples;
            for (int run = 0; run < config.runs && !stop.load(); ++run) {
                const double rate = measure(config.seconds);
                samples.push_back(rate);
                std::printf("  gpu%zu run %d/%d: %s (batch %u)\n", i, run + 1, config.runs, format_hashrate(rate).c_str(), batch);
            }
            if (samples.empty()) continue;
            const BenchmarkSummary summary = summarize_benchmark(samples);
            std::printf("%s gpu%zu median: %s; mean: %.1f H/s; variance: %.3g (H/s)^2; runs: %zu; table/dataset %.1f s\n",
                        algo.c_str(), i, format_hashrate(summary.median).c_str(), summary.mean, summary.variance,
                        summary.samples, prepare_seconds);
        } catch (const OperationCancelled&) {
            return 0;
        } catch (const std::exception& e) {
            console.log_error(std::string(kAnsiRed) + "gpu" + std::to_string(i) + ": " + e.what() + kAnsiReset);
            result = 1;
        }
    }
    return result;
}

}
