#pragma once

#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

#include "gpu/gpu_types.hpp"

namespace floppa {

class AlephiumOpenclSearcher {
public:
    explicit AlephiumOpenclSearcher(const GpuDeviceInfo& device);
    ~AlephiumOpenclSearcher();
    AlephiumOpenclSearcher(const AlephiumOpenclSearcher&) = delete;
    AlephiumOpenclSearcher& operator=(const AlephiumOpenclSearcher&) = delete;

    const std::string& device_name() const;
    void* native_device_handle() const;

    uint32_t search(const uint8_t* header_blob, size_t blob_size, unsigned chain, const uint8_t target_be[32], uint64_t base,
                    uint32_t count, std::vector<uint64_t>& candidates);

    void hashes(const uint8_t* header_blob, size_t blob_size, uint64_t base, uint32_t count, std::vector<uint8_t>& out);

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

}
