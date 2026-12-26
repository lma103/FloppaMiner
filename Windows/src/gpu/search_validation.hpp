#pragma once

#include <cstddef>
#include <cstdint>
#include <limits>
#include <stdexcept>

namespace floppa {

inline uint32_t gpu_search_block_count(uint32_t count, uint32_t block_size) {
    if (block_size == 0) throw std::invalid_argument("GPU block size must be positive");
    return count / block_size + (count % block_size != 0 ? 1u : 0u);
}

inline void validate_gpu_search_range(uint64_t start_nonce, uint64_t batch_size) {
    if (batch_size == 0 || batch_size > (std::numeric_limits<uint32_t>::max)())
        throw std::invalid_argument("GPU search batch must contain 1..UINT32_MAX nonces");
    if (batch_size - 1 > (std::numeric_limits<uint64_t>::max)() - start_nonce)
        throw std::invalid_argument("GPU search range wraps the nonce space");
    if (batch_size > (std::numeric_limits<size_t>::max)())
        throw std::invalid_argument("GPU search batch exceeds the host address range");
}

inline void validate_gpu_read_range(uint64_t size_bytes, uint64_t word_offset, size_t count) {
    const uint64_t words = size_bytes / sizeof(uint32_t);
    if (word_offset > words || count > words - word_offset ||
        word_offset > (std::numeric_limits<size_t>::max)() / sizeof(uint32_t) ||
        count > (std::numeric_limits<size_t>::max)() / sizeof(uint32_t))
        throw std::out_of_range("GPU DAG read exceeds the allocated buffer");
}

}
