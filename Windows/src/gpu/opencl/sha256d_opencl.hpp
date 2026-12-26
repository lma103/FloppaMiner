#pragma once

#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

#include "crypto/sha256d_scan.hpp"
#include "gpu/gpu_types.hpp"

namespace floppa {

class Sha256dOpenclSearcher {
public:
    explicit Sha256dOpenclSearcher(const GpuDeviceInfo& device);
    ~Sha256dOpenclSearcher();
    Sha256dOpenclSearcher(const Sha256dOpenclSearcher&) = delete;
    Sha256dOpenclSearcher& operator=(const Sha256dOpenclSearcher&) = delete;

    const std::string& device_name() const;
    void* native_device_handle() const;

    uint32_t search(const Sha256dJob& job, const uint8_t target_be[32], uint32_t first, uint32_t count, std::vector<uint32_t>& nonces);
    void hashes(const Sha256dJob& job, uint32_t first, uint32_t count, std::vector<uint8_t>& out);

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

}
