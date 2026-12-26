#pragma once

#include <atomic>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

#include "crypto/fishhash.hpp"
#include "crypto/uint256_be.hpp"
#include "gpu/gpu_types.hpp"

namespace floppa {

class FishHashOpenclSearcher {
public:
    explicit FishHashOpenclSearcher(const GpuDeviceInfo& device);
    ~FishHashOpenclSearcher();
    FishHashOpenclSearcher(const FishHashOpenclSearcher&) = delete;
    FishHashOpenclSearcher& operator=(const FishHashOpenclSearcher&) = delete;

    const std::string& device_name() const;
    uint64_t global_memory_bytes() const;
    uint64_t max_allocation_bytes() const;
    void* native_device_handle() const;
    static uint64_t dataset_bytes() { return static_cast<uint64_t>(kFishHashDatasetItems) * 128ull; }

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

}
