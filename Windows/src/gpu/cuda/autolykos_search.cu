#include <cuda_runtime.h>

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <cstring>
#include <stdexcept>
#include <string>

#include "crypto/autolykos.hpp"
#include "cuda_blake.cuh"
#include "pow_cuda.hpp"
#include "gpu/search_validation.hpp"
#include "util/cancellation.hpp"

namespace floppa {
namespace {

using cuda_detail::blake2b256_init;
using cuda_detail::blake2b_compress;
using cuda_detail::bswap64;

constexpr int kBlockSize = 256;
constexpr uint32_t kTableChunk = 1u << 20;
constexpr uint64_t kVramReserveBytes = 256ull << 20;
constexpr uint32_t kCanary = 0x5AFEC0DEu;

struct AutolykosCudaResults {
    uint64_t nonces[kPowCudaMaxResults];
    uint32_t count;
    uint32_t canary;
};

void check(cudaError_t err, const char* what) {
    if (err != cudaSuccess) throw std::runtime_error(std::string(what) + " failed: " + cudaGetErrorString(err));
}

__device__ void autolykos_element_device(uint32_t index, uint32_t height, uint64_t limbs[4]) {
    uint64_t h[8];
    uint64_t m[16];
    blake2b256_init(h);
    m[0] = bswap64((static_cast<uint64_t>(index) << 32) | static_cast<uint64_t>(height));
    for (unsigned w = 1u; w < 16u; ++w) m[w] = bswap64(static_cast<uint64_t>(w - 1u));
    blake2b_compress(h, m, 128ULL, false);
    for (unsigned k = 1u; k < 64u; ++k) {
        const uint64_t first = static_cast<uint64_t>(16u * k - 1u);
        for (unsigned w = 0u; w < 16u; ++w) m[w] = bswap64(first + w);
        blake2b_compress(h, m, 128ULL * (k + 1u), false);
    }
    m[0] = bswap64(1023ULL);
    for (unsigned w = 1u; w < 16u; ++w) m[w] = 0ULL;
    blake2b_compress(h, m, 8200ULL, true);
    limbs[0] = bswap64(h[3]);
    limbs[1] = bswap64(h[2]);
    limbs[2] = bswap64(h[1]);
    limbs[3] = bswap64(h[0]) & 0x00ffffffffffffffULL;
}

__global__ void __launch_bounds__(kBlockSize)
    autolykos_table_cuda(uint64_t* __restrict__ table, uint32_t start, uint32_t height, uint32_t count) {
    const uint32_t gid = blockIdx.x * blockDim.x + threadIdx.x;
    if (gid >= count) return;
    const uint32_t index = start + gid;
    uint64_t limbs[4];
    autolykos_element_device(index, height, limbs);
    const uint64_t base = static_cast<uint64_t>(index) * 4ULL;
    for (unsigned i = 0u; i < 4u; ++i) table[base + i] = limbs[i];
}

__global__ void __launch_bounds__(kBlockSize)
    autolykos_search_cuda(AutolykosCudaResults* __restrict__ out, const uint64_t* __restrict__ params,
                          const uint64_t* __restrict__ table, uint64_t base_nonce, uint32_t n, uint32_t count) {
    const uint32_t gid = blockIdx.x * blockDim.x + threadIdx.x;
    if (gid >= count) return;
    const uint64_t nonce = base_nonce + gid;

    uint64_t h[8];
    uint64_t m[16];
    blake2b256_init(h);
    for (unsigned w = 0u; w < 4u; ++w) m[w] = params[w];
    m[4] = bswap64(nonce);
    for (unsigned w = 5u; w < 16u; ++w) m[w] = 0ULL;
    blake2b_compress(h, m, 40ULL, true);
    const uint32_t first = static_cast<uint32_t>(bswap64(h[3]) % n);

    uint8_t seed[128];
    const uint64_t fb = static_cast<uint64_t>(first) * 4ULL;
    for (unsigned k = 1u; k < 32u; ++k) seed[k - 1u] = static_cast<uint8_t>(table[fb + 3u - k / 8u] >> (56u - 8u * (k % 8u)));
    for (unsigned k = 0u; k < 32u; ++k) seed[31u + k] = static_cast<uint8_t>(params[k / 8u] >> (8u * (k % 8u)));
    for (unsigned k = 0u; k < 8u; ++k) seed[63u + k] = static_cast<uint8_t>(nonce >> (56u - 8u * k));
    for (unsigned k = 71u; k < 128u; ++k) seed[k] = 0;
    for (unsigned w = 0u; w < 16u; ++w) {
        uint64_t word = 0ULL;
        for (int b = 7; b >= 0; --b) word = (word << 8) | seed[w * 8u + static_cast<unsigned>(b)];
        m[w] = word;
    }
    blake2b256_init(h);
    blake2b_compress(h, m, 71ULL, true);

    uint8_t hb[35];
    for (unsigned k = 0u; k < 32u; ++k) hb[k] = static_cast<uint8_t>(h[k / 8u] >> (8u * (k % 8u)));
    hb[32] = hb[0];
    hb[33] = hb[1];
    hb[34] = hb[2];

    uint64_t s0 = 0ULL, s1 = 0ULL, s2 = 0ULL, s3 = 0ULL;
    for (unsigned k = 0u; k < 32u; ++k) {
        const uint32_t idx = ((static_cast<uint32_t>(hb[k]) << 24) | (static_cast<uint32_t>(hb[k + 1u]) << 16) |
                              (static_cast<uint32_t>(hb[k + 2u]) << 8) | static_cast<uint32_t>(hb[k + 3u])) %
                             n;
        const uint64_t b = static_cast<uint64_t>(idx) * 4ULL;
        const uint64_t a0 = table[b], a1 = table[b + 1u], a2 = table[b + 2u], a3 = table[b + 3u];
        uint64_t t0 = s0 + a0;
        uint64_t c = t0 < a0 ? 1ULL : 0ULL;
        s0 = t0;
        uint64_t t1 = s1 + a1;
        uint64_t c1 = t1 < a1 ? 1ULL : 0ULL;
        t1 += c;
        c1 += t1 < c ? 1ULL : 0ULL;
        s1 = t1;
        uint64_t t2 = s2 + a2;
        uint64_t c2 = t2 < a2 ? 1ULL : 0ULL;
        t2 += c1;
        c2 += t2 < c1 ? 1ULL : 0ULL;
        s2 = t2;
        s3 = s3 + a3 + c2;
    }

    blake2b256_init(h);
    m[0] = bswap64(s3);
    m[1] = bswap64(s2);
    m[2] = bswap64(s1);
    m[3] = bswap64(s0);
    for (unsigned w = 4u; w < 16u; ++w) m[w] = 0ULL;
    blake2b_compress(h, m, 32ULL, true);

    const uint64_t h3 = bswap64(h[0]), h2 = bswap64(h[1]), h1 = bswap64(h[2]), h0 = bswap64(h[3]);
    const uint64_t t3 = params[7], t2 = params[6], t1 = params[5], t0 = params[4];
    const bool below = h3 < t3 || (h3 == t3 && (h2 < t2 || (h2 == t2 && (h1 < t1 || (h1 == t1 && h0 < t0)))));
    if (below) {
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

struct AutolykosCudaSearcher::Impl {
    int device = 0;
    std::string name;
    DeviceBuffer table;
    DeviceBuffer params;
    DeviceBuffer results;
    uint64_t table_bytes = 0;
    uint32_t height = 0;
    uint32_t n = 0;
    bool ready = false;
    double seconds = 0.0;
};

AutolykosCudaSearcher::AutolykosCudaSearcher(const GpuDeviceInfo& info) : impl_(new Impl()) {
    if (info.backend != GpuBackend::Cuda) throw std::runtime_error("AutolykosCudaSearcher needs a CUDA device");
    impl_->device = info.device_index;
    impl_->name = info.device_name;
    check(cudaSetDevice(impl_->device), "cudaSetDevice (Autolykos)");
    if (cudaSetDeviceFlags(cudaDeviceScheduleBlockingSync) != cudaSuccess) cudaGetLastError();
    check(cudaMalloc(&impl_->params.ptr, 8 * sizeof(uint64_t)), "cudaMalloc (Autolykos params)");
    check(cudaMalloc(&impl_->results.ptr, sizeof(AutolykosCudaResults)), "cudaMalloc (Autolykos results)");
}

AutolykosCudaSearcher::~AutolykosCudaSearcher() {
    if (impl_) cudaSetDevice(impl_->device);
}

const std::string& AutolykosCudaSearcher::device_name() const { return impl_->name; }
uint32_t AutolykosCudaSearcher::prepared_height() const { return impl_->ready ? impl_->height : 0; }
double AutolykosCudaSearcher::last_table_build_seconds() const { return impl_->seconds; }

bool AutolykosCudaSearcher::prepare(uint32_t height, const std::atomic<bool>& stop) {
    Impl& d = *impl_;
    if (d.ready && d.height == height) return true;
    if (height < kAutolykosV2Height) throw std::runtime_error("Autolykos v2 starts at height 417792");
    check(cudaSetDevice(d.device), "cudaSetDevice (Autolykos prepare)");
    const uint32_t n = autolykos_n(height);
    const uint64_t bytes = static_cast<uint64_t>(n) * 32ULL;
    d.ready = false;
    if (d.table_bytes != bytes) {
        if (d.table.ptr) cudaFree(d.table.ptr);
        d.table.ptr = nullptr;
        d.table_bytes = 0;
        size_t free_bytes = 0, total_bytes = 0;
        check(cudaMemGetInfo(&free_bytes, &total_bytes), "cudaMemGetInfo (Autolykos)");
        if (bytes + kVramReserveBytes > free_bytes)
            throw std::runtime_error("Autolykos table (" + std::to_string(bytes >> 20) + " MiB) does not fit in " +
                                     std::to_string(free_bytes >> 20) + " MiB of free VRAM");
        check(cudaMalloc(&d.table.ptr, static_cast<size_t>(bytes)), "cudaMalloc (Autolykos table)");
        d.table_bytes = bytes;
    }
    const auto started = std::chrono::steady_clock::now();
    for (uint32_t start = 0; start < n;) {
        if (stop.load(std::memory_order_relaxed) || cancellation_requested()) return false;
        const uint32_t count = (std::min)(kTableChunk, n - start);
        const int blocks = static_cast<int>(gpu_search_block_count(count, kBlockSize));
        autolykos_table_cuda<<<blocks, kBlockSize>>>(static_cast<uint64_t*>(d.table.ptr), start, height, count);
        check(cudaGetLastError(), "autolykos_table_cuda launch");
        check(cudaDeviceSynchronize(), "cudaDeviceSynchronize (autolykos_table_cuda)");
        start += count;
    }
    d.seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - started).count();
    d.height = height;
    d.n = n;
    d.ready = true;
    return true;
}

uint32_t AutolykosCudaSearcher::search(const uint8_t msg[32], uint64_t base_nonce, uint32_t count, const U256Be& target,
                                       std::vector<uint64_t>& candidates) {
    Impl& d = *impl_;
    if (!d.ready) throw std::runtime_error("Autolykos CUDA: search before the table was built");
    if (count == 0) return 0;
    validate_gpu_search_range(base_nonce, count);
    check(cudaSetDevice(d.device), "cudaSetDevice (Autolykos search)");
    uint64_t params[8];
    for (int i = 0; i < 4; ++i) {
        uint64_t v = 0;
        for (int b = 7; b >= 0; --b) v = (v << 8) | msg[8 * i + b];
        params[i] = v;
    }
    for (int limb = 0; limb < 4; ++limb) {
        uint64_t v = 0;
        for (int b = 0; b < 8; ++b) v = (v << 8) | target[static_cast<size_t>(24 - 8 * limb + b)];
        params[4 + limb] = v;
    }
    AutolykosCudaResults results{};
    results.canary = kCanary;
    check(cudaMemcpy(d.params.ptr, params, sizeof(params), cudaMemcpyHostToDevice), "cudaMemcpy (Autolykos params)");
    check(cudaMemcpy(d.results.ptr, &results, sizeof(results), cudaMemcpyHostToDevice), "cudaMemcpy (Autolykos results)");
    const int blocks = static_cast<int>(gpu_search_block_count(count, kBlockSize));
    autolykos_search_cuda<<<blocks, kBlockSize>>>(static_cast<AutolykosCudaResults*>(d.results.ptr),
                                                   static_cast<const uint64_t*>(d.params.ptr),
                                                   static_cast<const uint64_t*>(d.table.ptr), base_nonce, d.n, count);
    check(cudaGetLastError(), "autolykos_search_cuda launch");
    check(cudaDeviceSynchronize(), "cudaDeviceSynchronize (autolykos_search_cuda)");
    check(cudaMemcpy(&results, d.results.ptr, sizeof(results), cudaMemcpyDeviceToHost), "cudaMemcpy (Autolykos results back)");
    if (results.canary != kCanary) throw std::runtime_error("Autolykos CUDA: results canary overwritten");
    const uint32_t kept = (std::min)(results.count, kPowCudaMaxResults);
    for (uint32_t i = 0; i < kept; ++i) candidates.push_back(results.nonces[i]);
    return results.count;
}

void AutolykosCudaSearcher::read_element(uint32_t index, uint8_t out[32]) {
    Impl& d = *impl_;
    if (!d.ready || index >= d.n) throw std::runtime_error("Autolykos CUDA: element index out of range");
    check(cudaSetDevice(d.device), "cudaSetDevice (Autolykos read)");
    uint64_t limbs[4];
    check(cudaMemcpy(limbs, static_cast<const uint64_t*>(d.table.ptr) + static_cast<uint64_t>(index) * 4ULL, sizeof(limbs),
                     cudaMemcpyDeviceToHost),
          "cudaMemcpy (Autolykos element)");
    for (int limb = 0; limb < 4; ++limb)
        for (int b = 0; b < 8; ++b) out[24 - 8 * limb + b] = static_cast<uint8_t>(limbs[limb] >> (56 - 8 * b));
}

}
