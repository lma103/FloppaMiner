#include <cuda_runtime.h>

#include <algorithm>
#include <cstdint>
#include <cstring>
#include <stdexcept>
#include <string>
#include <vector>

#include "pow_cuda.hpp"
#include "gpu/search_validation.hpp"

namespace floppa {
namespace {

constexpr int kBlockSize = 256;
constexpr uint32_t kCanary = 0x5AFEC0DEu;

struct Sha256dCudaResults {
    uint32_t nonces[kPowCudaMaxResults];
    uint32_t count;
    uint32_t canary;
};

struct Sha256dCudaParams {
    uint32_t midstate[8];
    uint32_t tail[3];
    uint32_t target[8];
};

void check(cudaError_t err, const char* what) {
    if (err != cudaSuccess) throw std::runtime_error(std::string(what) + " failed: " + cudaGetErrorString(err));
}

static __constant__ uint32_t kSha256K[64] = {
    0x428a2f98u, 0x71374491u, 0xb5c0fbcfu, 0xe9b5dba5u, 0x3956c25bu, 0x59f111f1u, 0x923f82a4u, 0xab1c5ed5u,
    0xd807aa98u, 0x12835b01u, 0x243185beu, 0x550c7dc3u, 0x72be5d74u, 0x80deb1feu, 0x9bdc06a7u, 0xc19bf174u,
    0xe49b69c1u, 0xefbe4786u, 0x0fc19dc6u, 0x240ca1ccu, 0x2de92c6fu, 0x4a7484aau, 0x5cb0a9dcu, 0x76f988dau,
    0x983e5152u, 0xa831c66du, 0xb00327c8u, 0xbf597fc7u, 0xc6e00bf3u, 0xd5a79147u, 0x06ca6351u, 0x14292967u,
    0x27b70a85u, 0x2e1b2138u, 0x4d2c6dfcu, 0x53380d13u, 0x650a7354u, 0x766a0abbu, 0x81c2c92eu, 0x92722c85u,
    0xa2bfe8a1u, 0xa81a664bu, 0xc24b8b70u, 0xc76c51a3u, 0xd192e819u, 0xd6990624u, 0xf40e3585u, 0x106aa070u,
    0x19a4c116u, 0x1e376c08u, 0x2748774cu, 0x34b0bcb5u, 0x391c0cb3u, 0x4ed8aa4au, 0x5b9cca4fu, 0x682e6ff3u,
    0x748f82eeu, 0x78a5636fu, 0x84c87814u, 0x8cc70208u, 0x90befffau, 0xa4506cebu, 0xbef9a3f7u, 0xc67178f2u,
};

#define SHA256_IV_INIT {0x6a09e667u, 0xbb67ae85u, 0x3c6ef372u, 0xa54ff53au, 0x510e527fu, 0x9b05688cu, 0x1f83d9abu, 0x5be0cd19u}

static __device__ __forceinline__ uint32_t rotr32(uint32_t x, uint32_t n) { return __funnelshift_r(x, x, n); }
static __device__ __forceinline__ uint32_t bswap32(uint32_t x) { return __byte_perm(x, 0u, 0x0123u); }

template <unsigned Rounds>
static __device__ __forceinline__ void sha256_rounds(const uint32_t init[8], uint32_t w[16], uint32_t out[8]) {
    uint32_t a = init[0], b = init[1], c = init[2], d = init[3], e = init[4], f = init[5], g = init[6], h = init[7];
#pragma unroll
    for (unsigned i = 0u; i < Rounds; ++i) {
        uint32_t wi;
        if (i < 16u) {
            wi = w[i];
        } else {
            const uint32_t w15 = w[(i + 1u) & 15u];
            const uint32_t w2 = w[(i + 14u) & 15u];
            const uint32_t s0 = rotr32(w15, 7u) ^ rotr32(w15, 18u) ^ (w15 >> 3);
            const uint32_t s1 = rotr32(w2, 17u) ^ rotr32(w2, 19u) ^ (w2 >> 10);
            wi = w[i & 15u] + s0 + w[(i + 9u) & 15u] + s1;
            w[i & 15u] = wi;
        }
        const uint32_t t1 = h + (rotr32(e, 6u) ^ rotr32(e, 11u) ^ rotr32(e, 25u)) + ((e & f) ^ (~e & g)) + kSha256K[i] + wi;
        const uint32_t t2 = (rotr32(a, 2u) ^ rotr32(a, 13u) ^ rotr32(a, 22u)) + ((a & b) ^ (a & c) ^ (b & c));
        h = g;
        g = f;
        f = e;
        e = d + t1;
        d = c;
        c = b;
        b = a;
        a = t1 + t2;
    }
    out[0] = a;
    out[1] = b;
    out[2] = c;
    out[3] = d;
    out[4] = e;
    out[5] = f;
    out[6] = g;
    out[7] = h;
}

static __device__ __forceinline__ void sha256d_first(const Sha256dCudaParams& params, uint32_t nonce, uint32_t digest[8]) {
    uint32_t w[16];
    w[0] = params.tail[0];
    w[1] = params.tail[1];
    w[2] = params.tail[2];
    w[3] = bswap32(nonce);
    w[4] = 0x80000000u;
#pragma unroll
    for (int i = 5; i < 15; ++i) w[i] = 0u;
    w[15] = 640u;
    uint32_t r[8];
    sha256_rounds<64>(params.midstate, w, r);
#pragma unroll
    for (int i = 0; i < 8; ++i) digest[i] = params.midstate[i] + r[i];
}

template <unsigned Rounds>
static __device__ __forceinline__ void sha256d_second(const uint32_t digest[8], uint32_t r[8]) {
    uint32_t w[16];
#pragma unroll
    for (int i = 0; i < 8; ++i) w[i] = digest[i];
    w[8] = 0x80000000u;
#pragma unroll
    for (int i = 9; i < 15; ++i) w[i] = 0u;
    w[15] = 256u;
    const uint32_t iv[8] = SHA256_IV_INIT;
    sha256_rounds<Rounds>(iv, w, r);
}

__global__ void __launch_bounds__(kBlockSize)
    sha256d_search_cuda(Sha256dCudaResults* __restrict__ out, const Sha256dCudaParams params, uint32_t first, uint32_t count) {
    const uint32_t gid = blockIdx.x * blockDim.x + threadIdx.x;
    if (gid >= count) return;
    const uint32_t nonce = first + gid;
    uint32_t digest[8];
    sha256d_first(params, nonce, digest);
    const uint32_t iv[8] = SHA256_IV_INIT;
    uint32_t r[8];
    sha256d_second<61>(digest, r);
    if (bswap32(iv[7] + r[4]) > params.target[0]) return;
    sha256d_second<64>(digest, r);
    bool meets = true;
#pragma unroll
    for (int k = 0; k < 8; ++k) {
        const uint32_t value = bswap32(iv[7 - k] + r[7 - k]);
        if (value != params.target[k]) {
            meets = value < params.target[k];
            break;
        }
    }
    if (meets) {
        const uint32_t slot = atomicAdd(&out->count, 1u);
        if (slot < kPowCudaMaxResults) out->nonces[slot] = nonce;
    }
}

__global__ void __launch_bounds__(kBlockSize)
    sha256d_hashes_cuda(uint32_t* __restrict__ out, const Sha256dCudaParams params, uint32_t first, uint32_t count) {
    const uint32_t gid = blockIdx.x * blockDim.x + threadIdx.x;
    if (gid >= count) return;
    uint32_t digest[8];
    sha256d_first(params, first + gid, digest);
    const uint32_t iv[8] = SHA256_IV_INIT;
    uint32_t r[8];
    sha256d_second<64>(digest, r);
#pragma unroll
    for (int i = 0; i < 8; ++i) out[8u * gid + static_cast<uint32_t>(i)] = iv[i] + r[i];
}

struct DeviceBuffer {
    void* ptr = nullptr;
    ~DeviceBuffer() {
        if (ptr) cudaFree(ptr);
    }
};

Sha256dCudaParams pack_params(const Sha256dJob& job, const uint8_t target_be[32]) {
    Sha256dCudaParams params{};
    std::memcpy(params.midstate, job.midstate, sizeof(params.midstate));
    std::memcpy(params.tail, job.tail, sizeof(params.tail));
    for (int k = 0; k < 8; ++k)
        params.target[k] = static_cast<uint32_t>(target_be[4 * k]) << 24 | static_cast<uint32_t>(target_be[4 * k + 1]) << 16 |
                           static_cast<uint32_t>(target_be[4 * k + 2]) << 8 | target_be[4 * k + 3];
    return params;
}

}

struct Sha256dCudaSearcher::Impl {
    int device = 0;
    std::string name;
    DeviceBuffer results;
};

Sha256dCudaSearcher::Sha256dCudaSearcher(const GpuDeviceInfo& info) : impl_(new Impl()) {
    if (info.backend != GpuBackend::Cuda) throw std::runtime_error("Sha256dCudaSearcher needs a CUDA device");
    Impl& d = *impl_;
    d.device = info.device_index;
    d.name = info.device_name;
    check(cudaSetDevice(d.device), "cudaSetDevice (SHA-256d)");
    if (cudaSetDeviceFlags(cudaDeviceScheduleBlockingSync) != cudaSuccess) cudaGetLastError();
    check(cudaMalloc(&d.results.ptr, sizeof(Sha256dCudaResults)), "cudaMalloc (SHA-256d results)");
}

Sha256dCudaSearcher::~Sha256dCudaSearcher() {
    if (impl_) cudaSetDevice(impl_->device);
}

const std::string& Sha256dCudaSearcher::device_name() const { return impl_->name; }

uint32_t Sha256dCudaSearcher::search(const Sha256dJob& job, const uint8_t target_be[32], uint32_t first, uint32_t count,
                                     std::vector<uint32_t>& nonces) {
    Impl& d = *impl_;
    if (count == 0) return 0;
    validate_gpu_search_range(first, count);
    if (static_cast<uint64_t>(first) + count > (uint64_t{1} << 32))
        throw std::invalid_argument("SHA-256d GPU search crosses the 32-bit nonce space");
    check(cudaSetDevice(d.device), "cudaSetDevice (SHA-256d search)");
    Sha256dCudaResults results{};
    results.canary = kCanary;
    check(cudaMemcpy(d.results.ptr, &results, sizeof(results), cudaMemcpyHostToDevice), "cudaMemcpy (SHA-256d results)");
    const int blocks = static_cast<int>(gpu_search_block_count(count, kBlockSize));
    sha256d_search_cuda<<<blocks, kBlockSize>>>(static_cast<Sha256dCudaResults*>(d.results.ptr), pack_params(job, target_be), first,
                                                count);
    check(cudaGetLastError(), "sha256d_search_cuda launch");
    check(cudaDeviceSynchronize(), "cudaDeviceSynchronize (sha256d_search_cuda)");
    check(cudaMemcpy(&results, d.results.ptr, sizeof(results), cudaMemcpyDeviceToHost), "cudaMemcpy (SHA-256d results back)");
    if (results.canary != kCanary) throw std::runtime_error("SHA-256d CUDA: results canary overwritten");
    const uint32_t kept = (std::min)(results.count, kPowCudaMaxResults);
    for (uint32_t i = 0; i < kept; ++i) nonces.push_back(results.nonces[i]);
    return results.count;
}

void Sha256dCudaSearcher::hashes(const Sha256dJob& job, uint32_t first, uint32_t count, std::vector<uint8_t>& out) {
    Impl& d = *impl_;
    out.clear();
    if (count == 0) return;
    validate_gpu_search_range(first, count);
    check(cudaSetDevice(d.device), "cudaSetDevice (SHA-256d hashes)");
    const size_t bytes = static_cast<size_t>(count) * 32;
    DeviceBuffer buffer;
    check(cudaMalloc(&buffer.ptr, bytes), "cudaMalloc (SHA-256d hashes)");
    const uint8_t unused_target[32] = {};
    const int blocks = static_cast<int>(gpu_search_block_count(count, kBlockSize));
    sha256d_hashes_cuda<<<blocks, kBlockSize>>>(static_cast<uint32_t*>(buffer.ptr), pack_params(job, unused_target), first, count);
    check(cudaGetLastError(), "sha256d_hashes_cuda launch");
    check(cudaDeviceSynchronize(), "cudaDeviceSynchronize (sha256d_hashes_cuda)");
    std::vector<uint32_t> words(static_cast<size_t>(count) * 8);
    check(cudaMemcpy(words.data(), buffer.ptr, bytes, cudaMemcpyDeviceToHost), "cudaMemcpy (SHA-256d hashes back)");
    out.resize(bytes);
    for (size_t i = 0; i < words.size(); ++i) {
        out[4 * i] = static_cast<uint8_t>(words[i] >> 24);
        out[4 * i + 1] = static_cast<uint8_t>(words[i] >> 16);
        out[4 * i + 2] = static_cast<uint8_t>(words[i] >> 8);
        out[4 * i + 3] = static_cast<uint8_t>(words[i]);
    }
}

}
