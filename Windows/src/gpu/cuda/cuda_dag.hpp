#pragma once

#include <algorithm>
#include <cstdint>
#include <stdexcept>
#include <string>
#include <limits>
#include <vector>

#include "crypto/ethash_cache.hpp"

namespace floppa {

struct CudaDag {
    void* buffer = nullptr;
    uint32_t num_items_2048 = 0;
    uint32_t full_dataset_num_items = 0;
    uint64_t size_bytes = 0;
    int device_index = -1;

    CudaDag() = default;
    ~CudaDag();
    CudaDag(const CudaDag&) = delete;
    CudaDag& operator=(const CudaDag&) = delete;
    CudaDag(CudaDag&& other) noexcept;
    CudaDag& operator=(CudaDag&& other) noexcept;
};

class CudaAllocationLimitError : public std::runtime_error {
public:
    using std::runtime_error::runtime_error;
};

constexpr uint64_t kCudaDagChunkNodes = 2'000'000;
constexpr int kCudaDagBlockSize = 256;

struct CudaDagChunk {
    uint32_t start_index;
    uint64_t count;
    int blocks;
};

inline CudaDagChunk cuda_dag_chunk(uint64_t start, uint64_t wanted, uint64_t total_nodes, int block_size) {
    if (wanted == 0 || block_size <= 0)
        throw std::invalid_argument("CUDA DAG chunk and block sizes must be positive");
    if (total_nodes > (std::numeric_limits<uint32_t>::max)())
        throw std::invalid_argument("CUDA DAG node count exceeds the 32-bit dispatch limit");
    if (start >= total_nodes) throw std::invalid_argument("CUDA DAG chunk starts past the last node");
    const uint64_t count = (std::min)(wanted, total_nodes - start);
    const auto block_size_u64 = static_cast<uint64_t>(block_size);
    const uint64_t blocks = count / block_size_u64 + (count % block_size_u64 != 0);
    if (blocks > static_cast<uint64_t>((std::numeric_limits<int>::max)()))
        throw std::invalid_argument("CUDA DAG launch has too many blocks");
    return CudaDagChunk{static_cast<uint32_t>(start), count, static_cast<int>(blocks)};
}

CudaDag build_cuda_dag(int cuda_device_index, const EpochContext& epoch_context, int dataset_parents = 512);

std::vector<uint32_t> read_cuda_dag_words(const CudaDag& dag, uint64_t word_offset, size_t count);

}
