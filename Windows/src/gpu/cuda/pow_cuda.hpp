#pragma once

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

#include "crypto/fishhash.hpp"
#include "crypto/sha256d_scan.hpp"
#include "crypto/uint256_be.hpp"
#include "gpu/gpu_types.hpp"

namespace floppa {

inline constexpr unsigned kPowCudaMaxResults = 64;

class AutolykosCudaSearcher {
public:
    explicit AutolykosCudaSearcher(const GpuDeviceInfo& device);
    ~AutolykosCudaSearcher();
    AutolykosCudaSearcher(const AutolykosCudaSearcher&) = delete;
    AutolykosCudaSearcher& operator=(const AutolykosCudaSearcher&) = delete;

    const std::string& device_name() const;
    bool prepare(uint32_t height, const std::atomic<bool>& stop);
    uint32_t prepared_height() const;
    double last_table_build_seconds() const;
    uint32_t search(const uint8_t msg[32], uint64_t base_nonce, uint32_t count, const U256Be& target,
                    std::vector<uint64_t>& candidates);
    void read_element(uint32_t index, uint8_t out[32]);

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

class FishHashCudaSearcher {
public:
    explicit FishHashCudaSearcher(const GpuDeviceInfo& device);
    ~FishHashCudaSearcher();
    FishHashCudaSearcher(const FishHashCudaSearcher&) = delete;
    FishHashCudaSearcher& operator=(const FishHashCudaSearcher&) = delete;

    const std::string& device_name() const;
    bool prepare(const FishHashContext& light, const std::atomic<bool>& stop);
    bool ready() const;
    double last_dataset_build_seconds() const;
    uint32_t search(const uint8_t header[kIronFishHeaderSize], uint64_t base_nonce, uint32_t count, const U256Be& target,
                    std::vector<uint64_t>& candidates);
    void read_item(uint32_t index, Hash1024& out);

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

class NexaPowCudaSearcher {
public:
    explicit NexaPowCudaSearcher(const GpuDeviceInfo& device);
    ~NexaPowCudaSearcher();
    NexaPowCudaSearcher(const NexaPowCudaSearcher&) = delete;
    NexaPowCudaSearcher& operator=(const NexaPowCudaSearcher&) = delete;

    const std::string& device_name() const;
    uint32_t search(const uint8_t commitment[32], const uint8_t* prefix, size_t prefix_len, size_t nonce_size, uint64_t base,
                    uint32_t count, const uint8_t target_le[32], std::vector<uint64_t>& counters);
    void hash(const uint8_t commitment[32], const uint8_t* prefix, size_t prefix_len, size_t nonce_size,
              std::vector<uint64_t>& io);

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

class Sha256dCudaSearcher {
public:
    explicit Sha256dCudaSearcher(const GpuDeviceInfo& device);
    ~Sha256dCudaSearcher();
    Sha256dCudaSearcher(const Sha256dCudaSearcher&) = delete;
    Sha256dCudaSearcher& operator=(const Sha256dCudaSearcher&) = delete;

    const std::string& device_name() const;
    void* native_device_handle() const { return nullptr; }
    uint32_t search(const Sha256dJob& job, const uint8_t target_be[32], uint32_t first, uint32_t count, std::vector<uint32_t>& nonces);
    void hashes(const Sha256dJob& job, uint32_t first, uint32_t count, std::vector<uint8_t>& out);

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

}
