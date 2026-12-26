#pragma once

#include <atomic>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

#include "crypto/uint256_be.hpp"
#include "gpu/gpu_types.hpp"

namespace floppa {

class AutolykosOpenclSearcher {
public:
    explicit AutolykosOpenclSearcher(const GpuDeviceInfo& device);
    ~AutolykosOpenclSearcher();
    AutolykosOpenclSearcher(const AutolykosOpenclSearcher&) = delete;
    AutolykosOpenclSearcher& operator=(const AutolykosOpenclSearcher&) = delete;

    const std::string& device_name() const;
    uint64_t global_memory_bytes() const;
    uint64_t max_allocation_bytes() const;
    void* native_device_handle() const;

    static uint64_t table_bytes_for_height(uint32_t height);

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

}
