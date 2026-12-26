#include <cuda_runtime.h>

#include <cstdint>
#include <stdexcept>
#include <string>

#include "cuda_keccak.cuh"
#include "cuda_search_types.hpp"
#include "etchash_search.hpp"
#include "gpu/search_validation.hpp"

namespace floppa {
namespace {

using cuda_detail::bswap32;
using cuda_detail::fnv1_word;
using cuda_detail::keccak_f1600;

__device__ void etchash_seed(const uint32_t header[8], uint64_t nonce, uint32_t out_seed[16]) {
    uint64_t state[25];
    for (uint32_t i = 0u; i < 4u; ++i)
        state[i] = (static_cast<uint64_t>(header[2u * i + 1u]) << 32) | static_cast<uint64_t>(header[2u * i]);
    state[4] = nonce;
    state[5] = 0x1ULL;
    state[6] = 0ULL;
    state[7] = 0ULL;
    state[8] = 0x8000000000000000ULL;
    for (uint32_t i = 9u; i < 25u; ++i) state[i] = 0ULL;

    keccak_f1600(state);

    for (uint32_t i = 0u; i < 8u; ++i) {
        out_seed[2u * i] = static_cast<uint32_t>(state[i] & 0xFFFFFFFFULL);
        out_seed[2u * i + 1u] = static_cast<uint32_t>(state[i] >> 32);
    }
}

__device__ void etchash_final(const uint32_t seed[16], const uint32_t cmix[8], uint32_t out_hash[8]) {
    uint64_t state[25];
    for (uint32_t i = 0u; i < 8u; ++i)
        state[i] = (static_cast<uint64_t>(seed[2u * i + 1u]) << 32) | static_cast<uint64_t>(seed[2u * i]);
    for (uint32_t i = 0u; i < 4u; ++i)
        state[8u + i] = (static_cast<uint64_t>(cmix[2u * i + 1u]) << 32) | static_cast<uint64_t>(cmix[2u * i]);
    state[12] = 0x1ULL;
    state[13] = 0ULL;
    state[14] = 0ULL;
    state[15] = 0ULL;
    state[16] = 0x8000000000000000ULL;
    for (uint32_t i = 17u; i < 25u; ++i) state[i] = 0ULL;

    keccak_f1600(state);

    for (uint32_t i = 0u; i < 4u; ++i) {
        out_hash[2u * i] = static_cast<uint32_t>(state[i] & 0xFFFFFFFFULL);
        out_hash[2u * i + 1u] = static_cast<uint32_t>(state[i] >> 32);
    }
}

}

__global__ void __launch_bounds__(kEtchashBlockSize)
    etchash_search(CudaSearchResults* __restrict__ out, const uint32_t* __restrict__ header,
                   const uint32_t* __restrict__ dag, uint32_t dag_num_items_2048, uint64_t start_nonce,
                   uint64_t boundary_hi64, uint32_t full_dataset_num_items, uint64_t global_size) {
    (void)dag_num_items_2048;
    const uint32_t gid = blockIdx.x * blockDim.x + threadIdx.x;
    if (static_cast<uint64_t>(gid) >= global_size) return;
    const uint64_t nonce = start_nonce + gid;

    uint32_t hdr[8];
    for (int i = 0; i < 8; ++i) hdr[i] = header[i];

    uint32_t seed[16];
    etchash_seed(hdr, nonce, seed);

    uint32_t mix[32];
    for (uint32_t i = 0u; i < 16u; ++i) {
        mix[i] = seed[i];
        mix[16u + i] = seed[i];
    }

    const uint32_t num_items = full_dataset_num_items;
    const uint4* __restrict__ rows = reinterpret_cast<const uint4*>(dag);
    uint32_t mix_sel = mix[0];
    for (uint32_t i = 0u; i < 64u; ++i) {
        const uint32_t next_sel = (i + 1u) & 31u;
        const uint64_t base = static_cast<uint64_t>(fnv1_word(i ^ seed[0], mix_sel) % num_items) * 8ULL;

        uint4 row[8];
#pragma unroll
        for (uint32_t q = 0u; q < 8u; ++q) row[q] = rows[base + q];

#pragma unroll
        for (uint32_t q = 0u; q < 8u; ++q) {
            mix[4u * q] = fnv1_word(mix[4u * q], row[q].x);
            mix[4u * q + 1u] = fnv1_word(mix[4u * q + 1u], row[q].y);
            mix[4u * q + 2u] = fnv1_word(mix[4u * q + 2u], row[q].z);
            mix[4u * q + 3u] = fnv1_word(mix[4u * q + 3u], row[q].w);
        }
#pragma unroll
        for (uint32_t w = 0u; w < 32u; ++w)
            if (w == next_sel) mix_sel = mix[w];
    }

    uint32_t cmix[8];
    for (int i = 0; i < 8; ++i)
        cmix[i] = fnv1_word(fnv1_word(fnv1_word(mix[4 * i], mix[4 * i + 1]), mix[4 * i + 2]), mix[4 * i + 3]);

    uint32_t final_hash[8];
    etchash_final(seed, cmix, final_hash);

    const uint64_t final_hi64 =
        (static_cast<uint64_t>(bswap32(final_hash[0])) << 32) | static_cast<uint64_t>(bswap32(final_hash[1]));
    if (final_hi64 <= boundary_hi64) {
        const uint32_t slot = atomicAdd(&out->count, 1u);
        if (slot < kMaxSearchResults) {
            out->results[slot].gid = gid;
            for (int i = 0; i < 8; ++i) out->results[slot].mix[i] = cmix[i];
        }
    }
}

void launch_etchash_search(uint64_t global_size, CudaSearchResults* out, const uint32_t* header,
                            const uint32_t* dag, uint32_t dag_num_items_2048, uint64_t start_nonce,
                            uint64_t boundary_hi64, uint32_t full_dataset_num_items) {
    validate_gpu_search_range(start_nonce, global_size);
    const int blocks =
        static_cast<int>((global_size + static_cast<uint64_t>(kEtchashBlockSize) - 1) / kEtchashBlockSize);
    etchash_search<<<blocks, kEtchashBlockSize>>>(out, header, dag, dag_num_items_2048, start_nonce, boundary_hi64,
                                                   full_dataset_num_items, global_size);
    cudaError_t err = cudaGetLastError();
    if (err != cudaSuccess)
        throw std::runtime_error(std::string("etchash_search launch failed: ") + cudaGetErrorString(err));
    err = cudaDeviceSynchronize();
    if (err != cudaSuccess)
        throw std::runtime_error(std::string("cudaDeviceSynchronize (etchash_search) failed: ") +
                                  cudaGetErrorString(err));
}

}
