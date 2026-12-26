#include <cuda_runtime.h>

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <cstring>
#include <stdexcept>
#include <string>

#include "crypto/blake3.hpp"
#include "cuda_blake.cuh"
#include "cuda_keccak.cuh"
#include "pow_cuda.hpp"
#include "gpu/search_validation.hpp"
#include "util/cancellation.hpp"

namespace floppa {
namespace {

using cuda_detail::blake3_compress;
using cuda_detail::bswap32;
using cuda_detail::fnv1_word;
using cuda_detail::keccak512_inplace;
using cuda_detail::kBlake3Iv;

constexpr int kBlockSize = 256;
constexpr uint32_t kDatasetChunk = 1u << 17;
constexpr uint64_t kVramReserveBytes = 256ull << 20;
constexpr uint32_t kCanary = 0x5AFEC0DEu;

struct FishHashCudaResults {
    uint64_t nonces[kPowCudaMaxResults];
    uint32_t count;
    uint32_t canary;
};

void check(cudaError_t err, const char* what) {
    if (err != cudaSuccess) throw std::runtime_error(std::string(what) + " failed: " + cudaGetErrorString(err));
}

inline __device__ void fishhash_item_part(const uint32_t* cache, uint32_t seed, uint32_t out[16]) {
    const uint64_t base = static_cast<uint64_t>(seed % kFishHashLightCacheItems) * 16ULL;
    for (unsigned w = 0u; w < 16u; ++w) out[w] = cache[base + w];
    out[0] ^= seed;
    keccak512_inplace(out);
    for (uint32_t round = 0u; round < kFishHashItemParents; ++round) {
        const uint32_t t = fnv1_word(seed ^ round, out[round % 16u]);
        const uint64_t parent = static_cast<uint64_t>(t % kFishHashLightCacheItems) * 16ULL;
        for (unsigned w = 0u; w < 16u; ++w) out[w] = fnv1_word(out[w], cache[parent + w]);
    }
    keccak512_inplace(out);
}

__global__ void __launch_bounds__(kBlockSize)
    fishhash_dataset_cuda(uint32_t* __restrict__ dataset, const uint32_t* __restrict__ cache, uint32_t start,
                          uint32_t count) {
    const uint32_t gid = blockIdx.x * blockDim.x + threadIdx.x;
    if (gid >= count) return;
    const uint32_t index = start + gid;
    uint32_t part[16];
    const uint64_t base = static_cast<uint64_t>(index) * 32ULL;
    fishhash_item_part(cache, index * 2u, part);
    for (unsigned w = 0u; w < 16u; ++w) dataset[base + w] = part[w];
    fishhash_item_part(cache, index * 2u + 1u, part);
    for (unsigned w = 0u; w < 16u; ++w) dataset[base + 16u + w] = part[w];
}

__device__ __forceinline__ uint64_t bswap64_from_words(uint32_t lo, uint32_t hi) {
    return (static_cast<uint64_t>(bswap32(lo)) << 32) | static_cast<uint64_t>(bswap32(hi));
}

__global__ void __launch_bounds__(kBlockSize)
    fishhash_search_cuda(FishHashCudaResults* __restrict__ out, const uint32_t* __restrict__ params,
                         const uint32_t* __restrict__ dataset, uint64_t base_nonce, uint32_t count) {
    const uint32_t gid = blockIdx.x * blockDim.x + threadIdx.x;
    if (gid >= count) return;
    const uint64_t nonce = base_nonce + gid;

    uint32_t cv[8];
    uint32_t block[16];
    for (unsigned i = 0u; i < 8u; ++i) cv[i] = params[i];
    for (unsigned i = 0u; i < 16u; ++i) block[i] = params[8u + i];
    block[11] = bswap32(static_cast<uint32_t>(nonce >> 32));
    block[12] = bswap32(static_cast<uint32_t>(nonce));
    uint32_t seed[16];
    blake3_compress(cv, block, 52u, 2u | 8u, seed);

    uint32_t cv2[8];
    {
        uint32_t iv[8];
        for (unsigned i = 0u; i < 8u; ++i) iv[i] = kBlake3Iv[i];
        uint32_t first_out[16];
        blake3_compress(iv, seed, 64u, 1u, first_out);
        for (unsigned i = 0u; i < 8u; ++i) cv2[i] = first_out[i];
    }

    uint32_t mix[32];
    for (unsigned i = 0u; i < 16u; ++i) {
        mix[i] = seed[i];
        mix[16u + i] = seed[i];
    }
    const uint4* __restrict__ items = reinterpret_cast<const uint4*>(dataset);
    for (unsigned r = 0u; r < kFishHashDatasetAccesses; ++r) {
        const uint64_t b0 = static_cast<uint64_t>(mix[0] % kFishHashDatasetItems) * 8ULL;
        const uint64_t b1 = static_cast<uint64_t>(mix[4] % kFishHashDatasetItems) * 8ULL;
        const uint64_t b2 = static_cast<uint64_t>(mix[8] % kFishHashDatasetItems) * 8ULL;
        uint4 d0[8], d1[8], d2[8];
#pragma unroll
        for (unsigned c = 0u; c < 8u; ++c) {
            d1[c] = items[b1 + c];
            d2[c] = items[b2 + c];
            d0[c] = items[b0 + c];
        }
#pragma unroll
        for (unsigned c = 0u; c < 8u; ++c) {
            const uint32_t m0 = mix[4u * c], m1 = mix[4u * c + 1u], m2 = mix[4u * c + 2u], m3 = mix[4u * c + 3u];
            const uint64_t lo = (static_cast<uint64_t>(d0[c].x) | (static_cast<uint64_t>(d0[c].y) << 32)) *
                                    (static_cast<uint64_t>(fnv1_word(m0, d1[c].x)) |
                                     (static_cast<uint64_t>(fnv1_word(m1, d1[c].y)) << 32)) +
                                (static_cast<uint64_t>(m0 ^ d2[c].x) | (static_cast<uint64_t>(m1 ^ d2[c].y) << 32));
            const uint64_t hi = (static_cast<uint64_t>(d0[c].z) | (static_cast<uint64_t>(d0[c].w) << 32)) *
                                    (static_cast<uint64_t>(fnv1_word(m2, d1[c].z)) |
                                     (static_cast<uint64_t>(fnv1_word(m3, d1[c].w)) << 32)) +
                                (static_cast<uint64_t>(m2 ^ d2[c].z) | (static_cast<uint64_t>(m3 ^ d2[c].w) << 32));
            mix[4u * c] = static_cast<uint32_t>(lo);
            mix[4u * c + 1u] = static_cast<uint32_t>(lo >> 32);
            mix[4u * c + 2u] = static_cast<uint32_t>(hi);
            mix[4u * c + 3u] = static_cast<uint32_t>(hi >> 32);
        }
    }
    uint32_t final_block[16];
    for (unsigned i = 0u; i < 32u; i += 4u)
        final_block[i / 4u] = fnv1_word(fnv1_word(fnv1_word(mix[i], mix[i + 1u]), mix[i + 2u]), mix[i + 3u]);
    for (unsigned i = 8u; i < 16u; ++i) final_block[i] = 0u;

    uint32_t hash[16];
    blake3_compress(cv2, final_block, 32u, 2u | 8u, hash);

    const uint64_t h3 = bswap64_from_words(hash[0], hash[1]);
    const uint64_t h2 = bswap64_from_words(hash[2], hash[3]);
    const uint64_t h1 = bswap64_from_words(hash[4], hash[5]);
    const uint64_t h0 = bswap64_from_words(hash[6], hash[7]);
    const uint64_t t0 = static_cast<uint64_t>(params[24]) | (static_cast<uint64_t>(params[25]) << 32);
    const uint64_t t1 = static_cast<uint64_t>(params[26]) | (static_cast<uint64_t>(params[27]) << 32);
    const uint64_t t2 = static_cast<uint64_t>(params[28]) | (static_cast<uint64_t>(params[29]) << 32);
    const uint64_t t3 = static_cast<uint64_t>(params[30]) | (static_cast<uint64_t>(params[31]) << 32);
    const bool meets = h3 < t3 || (h3 == t3 && (h2 < t2 || (h2 == t2 && (h1 < t1 || (h1 == t1 && h0 <= t0)))));
    if (meets) {
        const uint32_t slot = atomicAdd(&out->count, 1u);
        if (slot < kPowCudaMaxResults) out->nonces[slot] = nonce;
    }
}

struct DeviceBuffer {
    void* ptr = nullptr;
    ~DeviceBuffer() {
        if (ptr) cudaFree(ptr);
    }
};

}

struct FishHashCudaSearcher::Impl {
    int device = 0;
    std::string name;
    DeviceBuffer dataset;
    DeviceBuffer params;
    DeviceBuffer results;
    bool ready = false;
    double seconds = 0.0;
};

FishHashCudaSearcher::FishHashCudaSearcher(const GpuDeviceInfo& info) : impl_(new Impl()) {
    if (info.backend != GpuBackend::Cuda) throw std::runtime_error("FishHashCudaSearcher needs a CUDA device");
    impl_->device = info.device_index;
    impl_->name = info.device_name;
    check(cudaSetDevice(impl_->device), "cudaSetDevice (FishHash)");
    if (cudaSetDeviceFlags(cudaDeviceScheduleBlockingSync) != cudaSuccess) cudaGetLastError();
    check(cudaMalloc(&impl_->params.ptr, 32 * sizeof(uint32_t)), "cudaMalloc (FishHash params)");
    check(cudaMalloc(&impl_->results.ptr, sizeof(FishHashCudaResults)), "cudaMalloc (FishHash results)");
}

FishHashCudaSearcher::~FishHashCudaSearcher() {
    if (impl_) cudaSetDevice(impl_->device);
}

const std::string& FishHashCudaSearcher::device_name() const { return impl_->name; }
bool FishHashCudaSearcher::ready() const { return impl_->ready; }
double FishHashCudaSearcher::last_dataset_build_seconds() const { return impl_->seconds; }

bool FishHashCudaSearcher::prepare(const FishHashContext& light, const std::atomic<bool>& stop) {
    Impl& d = *impl_;
    if (d.ready) return true;
    check(cudaSetDevice(d.device), "cudaSetDevice (FishHash prepare)");
    const uint64_t cache_bytes = static_cast<uint64_t>(kFishHashLightCacheItems) * 64ULL;
    const uint64_t bytes = static_cast<uint64_t>(kFishHashDatasetItems) * 128ULL;
    if (!d.dataset.ptr) {
        size_t free_bytes = 0, total_bytes = 0;
        check(cudaMemGetInfo(&free_bytes, &total_bytes), "cudaMemGetInfo (FishHash)");
        if (bytes + cache_bytes + kVramReserveBytes > free_bytes)
            throw std::runtime_error("FishHash dataset (" + std::to_string(bytes >> 20) + " MiB) does not fit in " +
                                     std::to_string(free_bytes >> 20) + " MiB of free VRAM");
        check(cudaMalloc(&d.dataset.ptr, static_cast<size_t>(bytes)), "cudaMalloc (FishHash dataset)");
    }
    DeviceBuffer cache;
    check(cudaMalloc(&cache.ptr, static_cast<size_t>(cache_bytes)), "cudaMalloc (FishHash light cache)");
    check(cudaMemcpy(cache.ptr, light.light_cache(), static_cast<size_t>(cache_bytes), cudaMemcpyHostToDevice),
          "cudaMemcpy (FishHash light cache)");
    const auto started = std::chrono::steady_clock::now();
    for (uint32_t start = 0; start < kFishHashDatasetItems;) {
        if (stop.load(std::memory_order_relaxed) || cancellation_requested()) return false;
        const uint32_t count = (std::min)(kDatasetChunk, kFishHashDatasetItems - start);
        const int blocks = static_cast<int>(gpu_search_block_count(count, kBlockSize));
        fishhash_dataset_cuda<<<blocks, kBlockSize>>>(static_cast<uint32_t*>(d.dataset.ptr),
                                                       static_cast<const uint32_t*>(cache.ptr), start, count);
        check(cudaGetLastError(), "fishhash_dataset_cuda launch");
        check(cudaDeviceSynchronize(), "cudaDeviceSynchronize (fishhash_dataset_cuda)");
        start += count;
    }
    d.seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - started).count();
    d.ready = true;
    return true;
}

uint32_t FishHashCudaSearcher::search(const uint8_t header[kIronFishHeaderSize], uint64_t base_nonce, uint32_t count,
                                      const U256Be& target, std::vector<uint64_t>& candidates) {
    Impl& d = *impl_;
    if (!d.ready) throw std::runtime_error("FishHash CUDA: search before the dataset was built");
    if (count == 0) return 0;
    validate_gpu_search_range(base_nonce, count);
    check(cudaSetDevice(d.device), "cudaSetDevice (FishHash search)");
    constexpr uint32_t kIv[8] = {0x6A09E667, 0xBB67AE85, 0x3C6EF372, 0xA54FF53A,
                                 0x510E527F, 0x9B05688C, 0x1F83D9AB, 0x5BE0CD19};
    uint32_t state[16];
    blake3_compress(kIv, header, 64, 0, 1, state);
    uint32_t cv[8];
    std::memcpy(cv, state, sizeof(cv));
    blake3_compress(cv, header + 64, 64, 0, 0, state);
    std::memcpy(cv, state, sizeof(cv));
    uint32_t params[32] = {};
    for (int i = 0; i < 8; ++i) params[i] = cv[i];
    uint8_t block[64] = {};
    std::memcpy(block, header + 128, kIronFishHeaderSize - 128);
    for (int i = 0; i < 16; ++i)
        params[8 + i] = static_cast<uint32_t>(block[4 * i]) | static_cast<uint32_t>(block[4 * i + 1]) << 8 |
                        static_cast<uint32_t>(block[4 * i + 2]) << 16 | static_cast<uint32_t>(block[4 * i + 3]) << 24;
    for (int limb = 0; limb < 4; ++limb) {
        uint64_t v = 0;
        for (int b = 0; b < 8; ++b) v = (v << 8) | target[static_cast<size_t>(24 - 8 * limb + b)];
        params[24 + 2 * limb] = static_cast<uint32_t>(v);
        params[25 + 2 * limb] = static_cast<uint32_t>(v >> 32);
    }
    FishHashCudaResults results{};
    results.canary = kCanary;
    check(cudaMemcpy(d.params.ptr, params, sizeof(params), cudaMemcpyHostToDevice), "cudaMemcpy (FishHash params)");
    check(cudaMemcpy(d.results.ptr, &results, sizeof(results), cudaMemcpyHostToDevice), "cudaMemcpy (FishHash results)");
    const int blocks = static_cast<int>(gpu_search_block_count(count, kBlockSize));
    fishhash_search_cuda<<<blocks, kBlockSize>>>(static_cast<FishHashCudaResults*>(d.results.ptr),
                                                  static_cast<const uint32_t*>(d.params.ptr),
                                                  static_cast<const uint32_t*>(d.dataset.ptr), base_nonce, count);
    check(cudaGetLastError(), "fishhash_search_cuda launch");
    check(cudaDeviceSynchronize(), "cudaDeviceSynchronize (fishhash_search_cuda)");
    check(cudaMemcpy(&results, d.results.ptr, sizeof(results), cudaMemcpyDeviceToHost), "cudaMemcpy (FishHash results back)");
    if (results.canary != kCanary) throw std::runtime_error("FishHash CUDA: results canary overwritten");
    const uint32_t kept = (std::min)(results.count, kPowCudaMaxResults);
    for (uint32_t i = 0; i < kept; ++i) candidates.push_back(results.nonces[i]);
    return results.count;
}

void FishHashCudaSearcher::read_item(uint32_t index, Hash1024& out) {
    Impl& d = *impl_;
    if (!d.ready || index >= kFishHashDatasetItems) throw std::runtime_error("FishHash CUDA: item index out of range");
    check(cudaSetDevice(d.device), "cudaSetDevice (FishHash read)");
    check(cudaMemcpy(out.bytes, static_cast<const uint8_t*>(d.dataset.ptr) + static_cast<uint64_t>(index) * 128ULL, 128,
                     cudaMemcpyDeviceToHost),
          "cudaMemcpy (FishHash item)");
}

}
