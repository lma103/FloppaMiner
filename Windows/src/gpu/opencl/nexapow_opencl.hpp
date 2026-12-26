#pragma once

#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

#include "gpu/gpu_types.hpp"

namespace floppa {

class NexaPowOpenclSearcher {
public:
    explicit NexaPowOpenclSearcher(const GpuDeviceInfo& device);
    ~NexaPowOpenclSearcher();
    NexaPowOpenclSearcher(const NexaPowOpenclSearcher&) = delete;
    NexaPowOpenclSearcher& operator=(const NexaPowOpenclSearcher&) = delete;

    const std::string& device_name() const;
    void* native_device_handle() const;
    double table_build_seconds() const;

    uint32_t search(const uint8_t commitment[32], const uint8_t* prefix, size_t prefix_len, size_t nonce_size, uint64_t base,
                    uint32_t count, const uint8_t target_le[32], std::vector<uint64_t>& candidates);

    enum class DebugOp : uint32_t { FieldMul = 0, FieldInv = 1, FieldIsQuad = 2, ScalarMul = 3, MulG = 4, FullHash = 5,
                                    ScalarAdd = 6, Rfc6979 = 7, MiningHash = 8, Sha256Of32 = 9, SchnorrSign = 10,
                                    HmacOf32 = 11 };
    void debug(DebugOp op, std::vector<uint64_t>& io, const uint8_t commitment[32] = nullptr, const uint8_t* prefix = nullptr,
               size_t prefix_len = 0, size_t nonce_size = 8);

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

}
