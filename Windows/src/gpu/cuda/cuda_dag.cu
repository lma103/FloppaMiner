#include "cuda_dag.hpp"

#include <cuda_runtime.h>

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <cstring>
#include <string>

#include "cuda_keccak.cuh"
#include "util/cancellation.hpp"
#include "gpu/search_validation.hpp"
#include "gpu/dag_validation.hpp"
#include "gpu/gpu_batch_policy.hpp"

namespace floppa {
namespace {

void check(cudaError_t err, const char* what) {
    if (err != cudaSuccess) throw std::runtime_error(std::string(what) + " failed: " + cudaGetErrorString(err));
}

using cuda_detail::fnv1_word;
using cuda_detail::keccak512_inplace;

template <uint32_t DATASET_PARENTS>
__global__ void generate_dag_item(uint32_t start_index, const uint32_t* __restrict__ light_cache,
                                   uint32_t light_cache_num_items, uint32_t* __restrict__ dag_out,
                                   uint32_t total_nodes) {
    const uint64_t node_index =
        static_cast<uint64_t>(start_index) + static_cast<uint64_t>(blockIdx.x) * blockDim.x + threadIdx.x;
    if (node_index >= total_nodes) return;
    const uint32_t seed = static_cast<uint32_t>(node_index);

    uint32_t mix[16];
    const uint32_t cache_base = static_cast<uint32_t>(node_index % light_cache_num_items) * 16u;
    for (uint32_t w = 0u; w < 16u; ++w) mix[w] = light_cache[cache_base + w];
    mix[0] ^= seed;

    keccak512_inplace(mix);

    for (uint32_t round = 0u; round < DATASET_PARENTS; ++round) {
        const uint32_t t = fnv1_word(seed ^ round, mix[round % 16u]);
        const uint32_t parent_base = (t % light_cache_num_items) * 16u;
        for (uint32_t w = 0u; w < 16u; ++w) mix[w] = fnv1_word(mix[w], light_cache[parent_base + w]);
    }

    keccak512_inplace(mix);

    const uint64_t out_base = node_index * 16u;
    for (uint32_t w = 0u; w < 16u; ++w) dag_out[out_base + w] = mix[w];
}

struct DeviceBufferGuard {
    void* ptr = nullptr;
    ~DeviceBufferGuard() {
        if (ptr) cudaFree(ptr);
    }
};

}

void free_dag_buffer(void* buffer, int device_index) {
    if (!buffer) return;
    int previous = -1;
    const bool saved = cudaGetDevice(&previous) == cudaSuccess;
    if (device_index >= 0) cudaSetDevice(device_index);
    cudaFree(buffer);
    if (saved && previous >= 0 && previous != device_index) cudaSetDevice(previous);
}

CudaDag::~CudaDag() { free_dag_buffer(buffer, device_index); }

CudaDag::CudaDag(CudaDag&& other) noexcept
    : buffer(other.buffer),
      num_items_2048(other.num_items_2048),
      full_dataset_num_items(other.full_dataset_num_items),
      size_bytes(other.size_bytes),
      device_index(other.device_index) {
    other.buffer = nullptr;
    other.device_index = -1;
}

CudaDag& CudaDag::operator=(CudaDag&& other) noexcept {
    if (this != &other) {
        free_dag_buffer(buffer, device_index);
        buffer = other.buffer;
        num_items_2048 = other.num_items_2048;
        full_dataset_num_items = other.full_dataset_num_items;
        size_bytes = other.size_bytes;
        device_index = other.device_index;
        other.buffer = nullptr;
        other.device_index = -1;
    }
    return *this;
}

CudaDag build_cuda_dag(int cuda_device_index, const EpochContext& epoch_context, int dataset_parents) {
    validate_gpu_dag_context(epoch_context, dataset_parents);
    check(cudaSetDevice(cuda_device_index), "cudaSetDevice");

    const uint32_t light_cache_num_items = static_cast<uint32_t>(epoch_context.light_cache.size());
    const uint64_t light_cache_bytes = epoch_context.light_cache.size() * sizeof(Hash512);

    const uint64_t dag_sub_items_512 = static_cast<uint64_t>(epoch_context.full_dataset_num_items) * 2;
    const uint64_t dag_bytes = dag_sub_items_512 * 16 * sizeof(uint32_t);

    if (dag_sub_items_512 > static_cast<uint64_t>(UINT32_MAX)) {
        throw std::runtime_error("build_cuda_dag: DAG has " + std::to_string(dag_sub_items_512) +
                                  " nodes, past the 32-bit node index the dispatch uses");
    }

    size_t free_bytes = 0, total_bytes = 0;
    check(cudaMemGetInfo(&free_bytes, &total_bytes), "cudaMemGetInfo");
    if (dag_bytes + light_cache_bytes > static_cast<uint64_t>(free_bytes)) {
        throw CudaAllocationLimitError(
            "DAG (" + std::to_string(dag_bytes / (1024 * 1024)) + " MiB) plus light cache (" +
            std::to_string(light_cache_bytes / (1024 * 1024)) + " MiB) does not fit in this device's " +
            std::to_string(free_bytes / (1024 * 1024)) + " MiB of free VRAM (" +
            std::to_string(total_bytes / (1024 * 1024)) + " MiB total).");
    }

    DeviceBufferGuard light_cache_guard;
    check(cudaMalloc(&light_cache_guard.ptr, static_cast<size_t>(light_cache_bytes)), "cudaMalloc(light_cache)");
    check(cudaMemcpy(light_cache_guard.ptr, epoch_context.light_cache.data(), static_cast<size_t>(light_cache_bytes),
                      cudaMemcpyHostToDevice),
          "cudaMemcpy(light_cache)");

    void* dag_buf = nullptr;
    check(cudaMalloc(&dag_buf, static_cast<size_t>(dag_bytes)), "cudaMalloc(dag)");

    const uint32_t total_nodes = static_cast<uint32_t>(dag_sub_items_512);
    try {
        uint64_t wanted = next_dag_dispatch_items(0, 0.0, kCudaDagChunkNodes);
        for (uint64_t start = 0; start < dag_sub_items_512;) {
            throw_if_cancelled("CUDA DAG build");
            const CudaDagChunk chunk = cuda_dag_chunk(start, wanted, dag_sub_items_512, kCudaDagBlockSize);
            const auto dispatched_at = std::chrono::steady_clock::now();
            if (dataset_parents == 512) {
                generate_dag_item<512><<<chunk.blocks, kCudaDagBlockSize>>>(
                    chunk.start_index, static_cast<const uint32_t*>(light_cache_guard.ptr), light_cache_num_items,
                    static_cast<uint32_t*>(dag_buf), total_nodes);
            } else if (dataset_parents == 256) {
                generate_dag_item<256><<<chunk.blocks, kCudaDagBlockSize>>>(
                    chunk.start_index, static_cast<const uint32_t*>(light_cache_guard.ptr), light_cache_num_items,
                    static_cast<uint32_t*>(dag_buf), total_nodes);
            } else {
                throw std::runtime_error("build_cuda_dag: unsupported dataset_parents (expected 512 or 256)");
            }
            check(cudaGetLastError(), "generate_dag_item launch");
            check(cudaDeviceSynchronize(), "cudaDeviceSynchronize (dag chunk)");
            const double seconds =
                std::chrono::duration<double>(std::chrono::steady_clock::now() - dispatched_at).count();
            wanted = next_dag_dispatch_items(chunk.count, seconds, kCudaDagChunkNodes);
            start += chunk.count;
        }
    } catch (...) {
        cudaFree(dag_buf);
        throw;
    }

    CudaDag result;
    result.buffer = dag_buf;
    result.num_items_2048 = static_cast<uint32_t>(epoch_context.full_dataset_num_items / 2);
    result.full_dataset_num_items = static_cast<uint32_t>(epoch_context.full_dataset_num_items);
    result.size_bytes = dag_bytes;
    result.device_index = cuda_device_index;
    return result;
}

std::vector<uint32_t> read_cuda_dag_words(const CudaDag& dag, uint64_t word_offset, size_t count) {
    if (!dag.buffer) throw std::runtime_error("read_cuda_dag_words called on an empty CudaDag");
    validate_gpu_read_range(dag.size_bytes, word_offset, count);
    if (count == 0) return {};
    check(cudaSetDevice(dag.device_index), "cudaSetDevice (read_cuda_dag_words)");
    std::vector<uint32_t> result(count);
    check(cudaMemcpy(result.data(), static_cast<const uint32_t*>(dag.buffer) + word_offset, count * sizeof(uint32_t),
                      cudaMemcpyDeviceToHost),
          "cudaMemcpy (read_cuda_dag_words)");
    return result;
}

}
