#pragma once

#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

#include "crypto/kheavyhash.hpp"
#include "gpu/gpu_types.hpp"

namespace floppa {

class KHeavyHashOpenclSearcher {
public:
    explicit KHeavyHashOpenclSearcher(const GpuDeviceInfo& device);
    ~KHeavyHashOpenclSearcher();
    KHeavyHashOpenclSearcher(const KHeavyHashOpenclSearcher&) = delete;
    KHeavyHashOpenclSearcher& operator=(const KHeavyHashOpenclSearcher&) = delete;

    const std::string& device_name() const;
    void* native_device_handle() const;

    uint32_t search(const uint8_t blob[kKHeavyHashBlobSize], uint64_t base, uint32_t count, const uint8_t target_be[32],
                    std::vector<uint64_t>& candidates);

    void hashes(const uint8_t blob[kKHeavyHashBlobSize], uint64_t base, uint32_t count, std::vector<uint8_t>& out);

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

}
