#include <cuda_runtime.h>

#include <algorithm>
#include <cstdint>
#include <cstring>
#include <mutex>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

#include "crypto/nexapow.hpp"
#include "crypto/secp256k1_schnorr.hpp"
#include "pow_cuda.hpp"
#include "gpu/search_validation.hpp"

namespace floppa {
namespace {

constexpr int kBlockSize = 256;
constexpr uint32_t kCanary = 0x5AFEC0DEu;
constexpr uint64_t kVramReserveBytes = 256ull << 20;
constexpr size_t kHashIoWords = 6;

struct NexaPowCudaResults {
    uint64_t counters[kPowCudaMaxResults];
    uint32_t count;
    uint32_t canary;
};

void check(cudaError_t err, const char* what) {
    if (err != cudaSuccess) throw std::runtime_error(std::string(what) + " failed: " + cudaGetErrorString(err));
}

const std::vector<uint64_t>& g_table() {
    static std::once_flag once;
    static std::vector<uint64_t> table;
    std::call_once(once, [] {
        table.resize(kSecp256k1GTableWords);
        const unsigned threads = std::thread::hardware_concurrency();
        secp256k1_build_g_table(table.data(), threads ? threads : 1);
    });
    return table;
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

static __device__ __forceinline__ uint32_t rotr32(uint32_t x, uint32_t n) { return (x >> n) | (x << (32u - n)); }

static __device__ void sha256_init(uint32_t h[8]) {
    h[0] = 0x6a09e667u; h[1] = 0xbb67ae85u; h[2] = 0x3c6ef372u; h[3] = 0xa54ff53au;
    h[4] = 0x510e527fu; h[5] = 0x9b05688cu; h[6] = 0x1f83d9abu; h[7] = 0x5be0cd19u;
}

static __device__ void sha256_compress(uint32_t h[8], const uint8_t block[64]) {
    uint32_t w[16];
#pragma unroll
    for (unsigned i = 0u; i < 16u; ++i)
        w[i] = (static_cast<uint32_t>(block[4u * i]) << 24) | (static_cast<uint32_t>(block[4u * i + 1u]) << 16) |
               (static_cast<uint32_t>(block[4u * i + 2u]) << 8) | static_cast<uint32_t>(block[4u * i + 3u]);
    uint32_t a = h[0], b = h[1], c = h[2], d = h[3], e = h[4], f = h[5], g = h[6], hh = h[7];
#pragma unroll
    for (unsigned i = 0u; i < 64u; ++i) {
        if (i >= 16u) {
            const uint32_t w15 = w[(i - 15u) & 15u];
            const uint32_t w2 = w[(i - 2u) & 15u];
            const uint32_t s0 = rotr32(w15, 7u) ^ rotr32(w15, 18u) ^ (w15 >> 3);
            const uint32_t s1 = rotr32(w2, 17u) ^ rotr32(w2, 19u) ^ (w2 >> 10);
            w[i & 15u] = w[i & 15u] + s0 + w[(i - 7u) & 15u] + s1;
        }
        const uint32_t t1 = hh + (rotr32(e, 6u) ^ rotr32(e, 11u) ^ rotr32(e, 25u)) + ((e & f) ^ (~e & g)) + kSha256K[i] +
                            w[i & 15u];
        const uint32_t t2 = (rotr32(a, 2u) ^ rotr32(a, 13u) ^ rotr32(a, 22u)) + ((a & b) ^ (a & c) ^ (b & c));
        hh = g; g = f; f = e; e = d + t1; d = c; c = b; b = a; a = t1 + t2;
    }
    h[0] += a; h[1] += b; h[2] += c; h[3] += d; h[4] += e; h[5] += f; h[6] += g; h[7] += hh;
}

static __device__ void sha256_finish(uint32_t h[8], uint64_t prefix_bytes, const uint8_t* data, uint32_t len, uint8_t out[32]) {
    uint8_t block[256];
    for (uint32_t i = 0u; i < len; ++i) block[i] = data[i];
    uint32_t total = len + 1u;
    block[len] = 0x80;
    while ((total % 64u) != 56u) block[total++] = 0;
    const uint64_t bits = (prefix_bytes + len) * 8ULL;
    for (unsigned i = 0u; i < 8u; ++i) block[total++] = static_cast<uint8_t>(bits >> (56u - 8u * i));
    for (uint32_t off = 0u; off < total; off += 64u) sha256_compress(h, block + off);
    for (unsigned i = 0u; i < 8u; ++i) {
        out[4u * i] = static_cast<uint8_t>(h[i] >> 24);
        out[4u * i + 1u] = static_cast<uint8_t>(h[i] >> 16);
        out[4u * i + 2u] = static_cast<uint8_t>(h[i] >> 8);
        out[4u * i + 3u] = static_cast<uint8_t>(h[i]);
    }
}

static __device__ void sha256_bytes(const uint8_t* data, uint32_t len, uint8_t out[32]) {
    uint32_t h[8];
    sha256_init(h);
    sha256_finish(h, 0ULL, data, len, out);
}

static __device__ void hmac_sha256(const uint8_t key[32], const uint8_t* msg, uint32_t len, uint8_t out[32]) {
    uint8_t pad[64];
    uint32_t inner[8];
    uint32_t outer[8];
    for (unsigned i = 0u; i < 64u; ++i) pad[i] = static_cast<uint8_t>((i < 32u ? key[i] : 0) ^ 0x36);
    sha256_init(inner);
    sha256_compress(inner, pad);
    for (unsigned i = 0u; i < 64u; ++i) pad[i] = static_cast<uint8_t>((i < 32u ? key[i] : 0) ^ 0x5c);
    sha256_init(outer);
    sha256_compress(outer, pad);
    uint8_t digest[32];
    sha256_finish(inner, 64ULL, msg, len, digest);
    sha256_finish(outer, 64ULL, digest, 32u, out);
}

static __device__ void rfc6979_nonce(const uint8_t key[32], const uint8_t msg[32], uint8_t nonce[32]) {
    uint8_t v[32];
    uint8_t k[32];
    uint8_t buf[113];
    const uint8_t algo[16] = {'S', 'c', 'h', 'n', 'o', 'r', 'r', '+', 'S', 'H', 'A', '2', '5', '6', ' ', ' '};
    for (unsigned i = 0u; i < 32u; ++i) {
        v[i] = 0x01;
        k[i] = 0x00;
    }
    for (unsigned i = 0u; i < 32u; ++i) buf[i] = v[i];
    buf[32] = 0x00;
    for (unsigned i = 0u; i < 32u; ++i) {
        buf[33u + i] = key[i];
        buf[65u + i] = msg[i];
    }
    for (unsigned i = 0u; i < 16u; ++i) buf[97u + i] = algo[i];
    hmac_sha256(k, buf, 113u, k);
    hmac_sha256(k, v, 32u, v);
    for (unsigned i = 0u; i < 32u; ++i) buf[i] = v[i];
    buf[32] = 0x01;
    hmac_sha256(k, buf, 113u, k);
    hmac_sha256(k, v, 32u, v);
    hmac_sha256(k, v, 32u, v);
    for (unsigned i = 0u; i < 32u; ++i) nonce[i] = v[i];
}

static __device__ void u256_from_be(uint64_t r[4], const uint8_t b[32]) {
    for (unsigned limb = 0u; limb < 4u; ++limb) {
        uint64_t x = 0ULL;
        for (unsigned i = 0u; i < 8u; ++i) x = (x << 8) | b[24u - 8u * limb + i];
        r[limb] = x;
    }
}

static __device__ void u256_to_be(const uint64_t a[4], uint8_t b[32]) {
    for (unsigned limb = 0u; limb < 4u; ++limb)
        for (unsigned i = 0u; i < 8u; ++i) b[24u - 8u * limb + i] = static_cast<uint8_t>(a[limb] >> (56u - 8u * i));
}

static __device__ __forceinline__ bool u256_is_zero(const uint64_t a[4]) { return (a[0] | a[1] | a[2] | a[3]) == 0ULL; }

static __device__ bool u256_ge(const uint64_t a[4], const uint64_t b[4]) {
    for (int i = 3; i >= 0; --i) {
        if (a[i] != b[i]) return a[i] > b[i];
    }
    return true;
}

static __device__ uint64_t u256_add(uint64_t r[4], const uint64_t a[4], const uint64_t b[4]) {
    uint64_t carry = 0ULL;
    for (unsigned i = 0u; i < 4u; ++i) {
        const uint64_t ai = a[i], bi = b[i];
        const uint64_t s = ai + bi;
        const uint64_t c1 = s < ai ? 1ULL : 0ULL;
        const uint64_t s2 = s + carry;
        const uint64_t c2 = s2 < s ? 1ULL : 0ULL;
        r[i] = s2;
        carry = c1 | c2;
    }
    return carry;
}

static __device__ uint64_t u256_sub(uint64_t r[4], const uint64_t a[4], const uint64_t b[4]) {
    uint64_t borrow = 0ULL;
    for (unsigned i = 0u; i < 4u; ++i) {
        const uint64_t ai = a[i], bi = b[i];
        const uint64_t d = ai - bi;
        const uint64_t b1 = ai < bi ? 1ULL : 0ULL;
        const uint64_t d2 = d - borrow;
        const uint64_t b2 = d < borrow ? 1ULL : 0ULL;
        r[i] = d2;
        borrow = b1 | b2;
    }
    return borrow;
}

static __device__ __forceinline__ uint64_t mulhi64(uint64_t a, uint64_t b) {
    const uint64_t a_lo = a & 0xffffffffULL, a_hi = a >> 32, b_lo = b & 0xffffffffULL, b_hi = b >> 32;
    const uint64_t ll = a_lo * b_lo, hl = a_hi * b_lo, lh = a_lo * b_hi, hh = a_hi * b_hi;
    const uint64_t cross = (ll >> 32) + (hl & 0xffffffffULL) + lh;
    return (hl >> 32) + (cross >> 32) + hh;
}

static __device__ uint32_t clz64(uint64_t x) {
    uint32_t n = 0u;
    if ((x >> 32) == 0ULL) { n += 32u; x <<= 32; }
    if ((x >> 48) == 0ULL) { n += 16u; x <<= 16; }
    if ((x >> 56) == 0ULL) { n += 8u; x <<= 8; }
    if ((x >> 60) == 0ULL) { n += 4u; x <<= 4; }
    if ((x >> 62) == 0ULL) { n += 2u; x <<= 2; }
    if ((x >> 63) == 0ULL) n += 1u;
    return n;
}

static __device__ void u256_mul512(uint64_t t[8], const uint64_t a[4], const uint64_t b[4]) {
    for (unsigned i = 0u; i < 8u; ++i) t[i] = 0ULL;
    for (unsigned i = 0u; i < 4u; ++i) {
        uint64_t carry = 0ULL;
        for (unsigned j = 0u; j < 4u; ++j) {
            const uint64_t lo = a[i] * b[j];
            const uint64_t hi = mulhi64(a[i], b[j]);
            const uint64_t s = t[i + j] + lo;
            const uint64_t c1 = s < lo ? 1ULL : 0ULL;
            const uint64_t s2 = s + carry;
            const uint64_t c2 = s2 < carry ? 1ULL : 0ULL;
            t[i + j] = s2;
            carry = hi + c1 + c2;
        }
        t[i + 4u] = carry;
    }
}

static __device__ __forceinline__ uint32_t bits26(const uint64_t a[4], uint32_t start) {
    const uint32_t w = start / 64u;
    const uint32_t off = start % 64u;
    uint64_t v = a[w] >> off;
    if (off > 38u && w < 3u) v |= a[w + 1u] << (64u - off);
    return static_cast<uint32_t>(v & 0x3FFFFFFULL);
}

static __device__ void fe10_from_u64(uint32_t r[10], const uint64_t a[4]) {
    for (unsigned i = 0u; i < 10u; ++i) r[i] = bits26(a, 26u * i);
}

static __device__ void fe10_to_u64(uint64_t r[4], const uint32_t a[10]) {
    r[0] = static_cast<uint64_t>(a[0]) | (static_cast<uint64_t>(a[1]) << 26) | (static_cast<uint64_t>(a[2]) << 52);
    r[1] = (static_cast<uint64_t>(a[2]) >> 12) | (static_cast<uint64_t>(a[3]) << 14) | (static_cast<uint64_t>(a[4]) << 40);
    r[2] = (static_cast<uint64_t>(a[4]) >> 24) | (static_cast<uint64_t>(a[5]) << 2) | (static_cast<uint64_t>(a[6]) << 28) |
           (static_cast<uint64_t>(a[7]) << 54);
    r[3] = (static_cast<uint64_t>(a[7]) >> 10) | (static_cast<uint64_t>(a[8]) << 16) | (static_cast<uint64_t>(a[9]) << 42);
}

static __device__ __forceinline__ void fe10_copy(uint32_t r[10], const uint32_t a[10]) {
    for (unsigned i = 0u; i < 10u; ++i) r[i] = a[i];
}

static __device__ void fe10_normalize(uint32_t r[10]) {
    uint32_t t0 = r[0], t1 = r[1], t2 = r[2], t3 = r[3], t4 = r[4], t5 = r[5], t6 = r[6], t7 = r[7], t8 = r[8], t9 = r[9];
    uint32_t m;
    uint32_t x = t9 >> 22;
    t9 &= 0x03FFFFFu;
    t0 += x * 0x3D1u; t1 += (x << 6);
    t1 += (t0 >> 26); t0 &= 0x3FFFFFFu;
    t2 += (t1 >> 26); t1 &= 0x3FFFFFFu;
    t3 += (t2 >> 26); t2 &= 0x3FFFFFFu; m = t2;
    t4 += (t3 >> 26); t3 &= 0x3FFFFFFu; m &= t3;
    t5 += (t4 >> 26); t4 &= 0x3FFFFFFu; m &= t4;
    t6 += (t5 >> 26); t5 &= 0x3FFFFFFu; m &= t5;
    t7 += (t6 >> 26); t6 &= 0x3FFFFFFu; m &= t6;
    t8 += (t7 >> 26); t7 &= 0x3FFFFFFu; m &= t7;
    t9 += (t8 >> 26); t8 &= 0x3FFFFFFu; m &= t8;
    x = (t9 >> 22) | static_cast<uint32_t>((t9 == 0x03FFFFFu) & (m == 0x3FFFFFFu) &
                                           ((t1 + 0x40u + ((t0 + 0x3D1u) >> 26)) > 0x3FFFFFFu));
    t0 += x * 0x3D1u; t1 += (x << 6);
    t1 += (t0 >> 26); t0 &= 0x3FFFFFFu;
    t2 += (t1 >> 26); t1 &= 0x3FFFFFFu;
    t3 += (t2 >> 26); t2 &= 0x3FFFFFFu;
    t4 += (t3 >> 26); t3 &= 0x3FFFFFFu;
    t5 += (t4 >> 26); t4 &= 0x3FFFFFFu;
    t6 += (t5 >> 26); t5 &= 0x3FFFFFFu;
    t7 += (t6 >> 26); t6 &= 0x3FFFFFFu;
    t8 += (t7 >> 26); t7 &= 0x3FFFFFFu;
    t9 += (t8 >> 26); t8 &= 0x3FFFFFFu;
    t9 &= 0x03FFFFFu;
    r[0] = t0; r[1] = t1; r[2] = t2; r[3] = t3; r[4] = t4;
    r[5] = t5; r[6] = t6; r[7] = t7; r[8] = t8; r[9] = t9;
}

static __device__ bool fe10_normalizes_to_zero_var(const uint32_t r[10]) {
    uint32_t t0 = r[0], t9 = r[9];
    const uint32_t x = t9 >> 22;
    t0 += x * 0x3D1u;
    uint32_t z0 = t0 & 0x3FFFFFFu;
    uint32_t z1 = z0 ^ 0x3D0u;
    if ((z0 != 0u) & (z1 != 0x3FFFFFFu)) return false;
    uint32_t t1 = r[1], t2 = r[2], t3 = r[3], t4 = r[4], t5 = r[5], t6 = r[6], t7 = r[7], t8 = r[8];
    t9 &= 0x03FFFFFu;
    t1 += (x << 6);
    t1 += (t0 >> 26);
    t2 += (t1 >> 26); t1 &= 0x3FFFFFFu; z0 |= t1; z1 &= t1 ^ 0x40u;
    t3 += (t2 >> 26); t2 &= 0x3FFFFFFu; z0 |= t2; z1 &= t2;
    t4 += (t3 >> 26); t3 &= 0x3FFFFFFu; z0 |= t3; z1 &= t3;
    t5 += (t4 >> 26); t4 &= 0x3FFFFFFu; z0 |= t4; z1 &= t4;
    t6 += (t5 >> 26); t5 &= 0x3FFFFFFu; z0 |= t5; z1 &= t5;
    t7 += (t6 >> 26); t6 &= 0x3FFFFFFu; z0 |= t6; z1 &= t6;
    t8 += (t7 >> 26); t7 &= 0x3FFFFFFu; z0 |= t7; z1 &= t7;
    t9 += (t8 >> 26); t8 &= 0x3FFFFFFu; z0 |= t8; z1 &= t8;
                                         z0 |= t9; z1 &= t9 ^ 0x3C00000u;
    return (z0 == 0u) | (z1 == 0x3FFFFFFu);
}

static __device__ void fe10_mul(uint32_t r[10], const uint32_t a[10], const uint32_t b[10]) {
    uint64_t c, d;
    uint64_t u0, u1, u2, u3, u4, u5, u6, u7, u8;
    uint32_t t9, t1, t0, t2, t3, t4, t5, t6, t7;
    const uint32_t M = 0x3FFFFFFu, R0 = 0x3D10u, R1 = 0x400u;

    d  = static_cast<uint64_t>(a[0]) * b[9] + static_cast<uint64_t>(a[1]) * b[8] + static_cast<uint64_t>(a[2]) * b[7] +
         static_cast<uint64_t>(a[3]) * b[6] + static_cast<uint64_t>(a[4]) * b[5] + static_cast<uint64_t>(a[5]) * b[4] +
         static_cast<uint64_t>(a[6]) * b[3] + static_cast<uint64_t>(a[7]) * b[2] + static_cast<uint64_t>(a[8]) * b[1] +
         static_cast<uint64_t>(a[9]) * b[0];
    t9 = static_cast<uint32_t>(d & M); d >>= 26;
    c  = static_cast<uint64_t>(a[0]) * b[0];
    d += static_cast<uint64_t>(a[1]) * b[9] + static_cast<uint64_t>(a[2]) * b[8] + static_cast<uint64_t>(a[3]) * b[7] +
         static_cast<uint64_t>(a[4]) * b[6] + static_cast<uint64_t>(a[5]) * b[5] + static_cast<uint64_t>(a[6]) * b[4] +
         static_cast<uint64_t>(a[7]) * b[3] + static_cast<uint64_t>(a[8]) * b[2] + static_cast<uint64_t>(a[9]) * b[1];
    u0 = d & M; d >>= 26; c += u0 * R0;
    t0 = static_cast<uint32_t>(c & M); c >>= 26; c += u0 * R1;
    c += static_cast<uint64_t>(a[0]) * b[1] + static_cast<uint64_t>(a[1]) * b[0];
    d += static_cast<uint64_t>(a[2]) * b[9] + static_cast<uint64_t>(a[3]) * b[8] + static_cast<uint64_t>(a[4]) * b[7] +
         static_cast<uint64_t>(a[5]) * b[6] + static_cast<uint64_t>(a[6]) * b[5] + static_cast<uint64_t>(a[7]) * b[4] +
         static_cast<uint64_t>(a[8]) * b[3] + static_cast<uint64_t>(a[9]) * b[2];
    u1 = d & M; d >>= 26; c += u1 * R0;
    t1 = static_cast<uint32_t>(c & M); c >>= 26; c += u1 * R1;
    c += static_cast<uint64_t>(a[0]) * b[2] + static_cast<uint64_t>(a[1]) * b[1] + static_cast<uint64_t>(a[2]) * b[0];
    d += static_cast<uint64_t>(a[3]) * b[9] + static_cast<uint64_t>(a[4]) * b[8] + static_cast<uint64_t>(a[5]) * b[7] +
         static_cast<uint64_t>(a[6]) * b[6] + static_cast<uint64_t>(a[7]) * b[5] + static_cast<uint64_t>(a[8]) * b[4] +
         static_cast<uint64_t>(a[9]) * b[3];
    u2 = d & M; d >>= 26; c += u2 * R0;
    t2 = static_cast<uint32_t>(c & M); c >>= 26; c += u2 * R1;
    c += static_cast<uint64_t>(a[0]) * b[3] + static_cast<uint64_t>(a[1]) * b[2] + static_cast<uint64_t>(a[2]) * b[1] +
         static_cast<uint64_t>(a[3]) * b[0];
    d += static_cast<uint64_t>(a[4]) * b[9] + static_cast<uint64_t>(a[5]) * b[8] + static_cast<uint64_t>(a[6]) * b[7] +
         static_cast<uint64_t>(a[7]) * b[6] + static_cast<uint64_t>(a[8]) * b[5] + static_cast<uint64_t>(a[9]) * b[4];
    u3 = d & M; d >>= 26; c += u3 * R0;
    t3 = static_cast<uint32_t>(c & M); c >>= 26; c += u3 * R1;
    c += static_cast<uint64_t>(a[0]) * b[4] + static_cast<uint64_t>(a[1]) * b[3] + static_cast<uint64_t>(a[2]) * b[2] +
         static_cast<uint64_t>(a[3]) * b[1] + static_cast<uint64_t>(a[4]) * b[0];
    d += static_cast<uint64_t>(a[5]) * b[9] + static_cast<uint64_t>(a[6]) * b[8] + static_cast<uint64_t>(a[7]) * b[7] +
         static_cast<uint64_t>(a[8]) * b[6] + static_cast<uint64_t>(a[9]) * b[5];
    u4 = d & M; d >>= 26; c += u4 * R0;
    t4 = static_cast<uint32_t>(c & M); c >>= 26; c += u4 * R1;
    c += static_cast<uint64_t>(a[0]) * b[5] + static_cast<uint64_t>(a[1]) * b[4] + static_cast<uint64_t>(a[2]) * b[3] +
         static_cast<uint64_t>(a[3]) * b[2] + static_cast<uint64_t>(a[4]) * b[1] + static_cast<uint64_t>(a[5]) * b[0];
    d += static_cast<uint64_t>(a[6]) * b[9] + static_cast<uint64_t>(a[7]) * b[8] + static_cast<uint64_t>(a[8]) * b[7] +
         static_cast<uint64_t>(a[9]) * b[6];
    u5 = d & M; d >>= 26; c += u5 * R0;
    t5 = static_cast<uint32_t>(c & M); c >>= 26; c += u5 * R1;
    c += static_cast<uint64_t>(a[0]) * b[6] + static_cast<uint64_t>(a[1]) * b[5] + static_cast<uint64_t>(a[2]) * b[4] +
         static_cast<uint64_t>(a[3]) * b[3] + static_cast<uint64_t>(a[4]) * b[2] + static_cast<uint64_t>(a[5]) * b[1] +
         static_cast<uint64_t>(a[6]) * b[0];
    d += static_cast<uint64_t>(a[7]) * b[9] + static_cast<uint64_t>(a[8]) * b[8] + static_cast<uint64_t>(a[9]) * b[7];
    u6 = d & M; d >>= 26; c += u6 * R0;
    t6 = static_cast<uint32_t>(c & M); c >>= 26; c += u6 * R1;
    c += static_cast<uint64_t>(a[0]) * b[7] + static_cast<uint64_t>(a[1]) * b[6] + static_cast<uint64_t>(a[2]) * b[5] +
         static_cast<uint64_t>(a[3]) * b[4] + static_cast<uint64_t>(a[4]) * b[3] + static_cast<uint64_t>(a[5]) * b[2] +
         static_cast<uint64_t>(a[6]) * b[1] + static_cast<uint64_t>(a[7]) * b[0];
    d += static_cast<uint64_t>(a[8]) * b[9] + static_cast<uint64_t>(a[9]) * b[8];
    u7 = d & M; d >>= 26; c += u7 * R0;
    t7 = static_cast<uint32_t>(c & M); c >>= 26; c += u7 * R1;
    c += static_cast<uint64_t>(a[0]) * b[8] + static_cast<uint64_t>(a[1]) * b[7] + static_cast<uint64_t>(a[2]) * b[6] +
         static_cast<uint64_t>(a[3]) * b[5] + static_cast<uint64_t>(a[4]) * b[4] + static_cast<uint64_t>(a[5]) * b[3] +
         static_cast<uint64_t>(a[6]) * b[2] + static_cast<uint64_t>(a[7]) * b[1] + static_cast<uint64_t>(a[8]) * b[0];
    d += static_cast<uint64_t>(a[9]) * b[9];
    u8 = d & M; d >>= 26; c += u8 * R0;
    r[3] = t3; r[4] = t4; r[5] = t5; r[6] = t6; r[7] = t7;
    r[8] = static_cast<uint32_t>(c & M); c >>= 26; c += u8 * R1;
    c += d * R0 + t9;
    r[9] = static_cast<uint32_t>(c & (M >> 4)); c >>= 22; c += d * (R1 << 4);
    d = c * (R0 >> 4) + t0;
    r[0] = static_cast<uint32_t>(d & M); d >>= 26;
    d += c * (R1 >> 4) + t1;
    r[1] = static_cast<uint32_t>(d & M); d >>= 26;
    d += t2;
    r[2] = static_cast<uint32_t>(d);
}

static __device__ void fe10_sqr(uint32_t r[10], const uint32_t a[10]) {
    uint64_t c, d;
    uint64_t u0, u1, u2, u3, u4, u5, u6, u7, u8;
    uint32_t t9, t0, t1, t2, t3, t4, t5, t6, t7;
    const uint32_t M = 0x3FFFFFFu, R0 = 0x3D10u, R1 = 0x400u;
    const uint64_t a0 = a[0], a1 = a[1], a2 = a[2], a3 = a[3], a4 = a[4], a5 = a[5], a6 = a[6], a7 = a[7], a8 = a[8],
                   a9 = a[9];
    const uint64_t d0 = a[0] * 2u, d1 = a[1] * 2u, d2 = a[2] * 2u, d3 = a[3] * 2u, d4 = a[4] * 2u, d5 = a[5] * 2u,
                   d6 = a[6] * 2u, d7 = a[7] * 2u, d8 = a[8] * 2u;

    d  = d0 * a9 + d1 * a8 + d2 * a7 + d3 * a6 + d4 * a5;
    t9 = static_cast<uint32_t>(d & M); d >>= 26;
    c  = a0 * a0;
    d += d1 * a9 + d2 * a8 + d3 * a7 + d4 * a6 + a5 * a5;
    u0 = d & M; d >>= 26; c += u0 * R0;
    t0 = static_cast<uint32_t>(c & M); c >>= 26; c += u0 * R1;
    c += d0 * a1;
    d += d2 * a9 + d3 * a8 + d4 * a7 + d5 * a6;
    u1 = d & M; d >>= 26; c += u1 * R0;
    t1 = static_cast<uint32_t>(c & M); c >>= 26; c += u1 * R1;
    c += d0 * a2 + a1 * a1;
    d += d3 * a9 + d4 * a8 + d5 * a7 + a6 * a6;
    u2 = d & M; d >>= 26; c += u2 * R0;
    t2 = static_cast<uint32_t>(c & M); c >>= 26; c += u2 * R1;
    c += d0 * a3 + d1 * a2;
    d += d4 * a9 + d5 * a8 + d6 * a7;
    u3 = d & M; d >>= 26; c += u3 * R0;
    t3 = static_cast<uint32_t>(c & M); c >>= 26; c += u3 * R1;
    c += d0 * a4 + d1 * a3 + a2 * a2;
    d += d5 * a9 + d6 * a8 + a7 * a7;
    u4 = d & M; d >>= 26; c += u4 * R0;
    t4 = static_cast<uint32_t>(c & M); c >>= 26; c += u4 * R1;
    c += d0 * a5 + d1 * a4 + d2 * a3;
    d += d6 * a9 + d7 * a8;
    u5 = d & M; d >>= 26; c += u5 * R0;
    t5 = static_cast<uint32_t>(c & M); c >>= 26; c += u5 * R1;
    c += d0 * a6 + d1 * a5 + d2 * a4 + a3 * a3;
    d += d7 * a9 + a8 * a8;
    u6 = d & M; d >>= 26; c += u6 * R0;
    t6 = static_cast<uint32_t>(c & M); c >>= 26; c += u6 * R1;
    c += d0 * a7 + d1 * a6 + d2 * a5 + d3 * a4;
    d += d8 * a9;
    u7 = d & M; d >>= 26; c += u7 * R0;
    t7 = static_cast<uint32_t>(c & M); c >>= 26; c += u7 * R1;
    c += d0 * a8 + d1 * a7 + d2 * a6 + d3 * a5 + a4 * a4;
    d += a9 * a9;
    u8 = d & M; d >>= 26; c += u8 * R0;
    r[3] = t3; r[4] = t4; r[5] = t5; r[6] = t6; r[7] = t7;
    r[8] = static_cast<uint32_t>(c & M); c >>= 26; c += u8 * R1;
    c += d * R0 + t9;
    r[9] = static_cast<uint32_t>(c & (M >> 4)); c >>= 22; c += d * (R1 << 4);
    d = c * (R0 >> 4) + t0;
    r[0] = static_cast<uint32_t>(d & M); d >>= 26;
    d += c * (R1 >> 4) + t1;
    r[1] = static_cast<uint32_t>(d & M); d >>= 26;
    d += t2;
    r[2] = static_cast<uint32_t>(d);
}

static __device__ __forceinline__ void fe10_add(uint32_t r[10], const uint32_t a[10]) {
    for (unsigned i = 0u; i < 10u; ++i) r[i] += a[i];
}

static __device__ __forceinline__ void fe10_mul_int(uint32_t r[10], uint32_t k) {
    for (unsigned i = 0u; i < 10u; ++i) r[i] *= k;
}

static __device__ void fe10_negate(uint32_t r[10], const uint32_t a[10], uint32_t m) {
    const uint32_t k = 2u * (m + 1u);
    r[0] = 0x3FFFC2Fu * k - a[0];
    r[1] = 0x3FFFFBFu * k - a[1];
    for (unsigned i = 2u; i < 9u; ++i) r[i] = 0x3FFFFFFu * k - a[i];
    r[9] = 0x03FFFFFu * k - a[9];
}

static __device__ void fe10_half(uint32_t r[10]) {
    uint32_t t0 = r[0], t1 = r[1], t2 = r[2], t3 = r[3], t4 = r[4], t5 = r[5], t6 = r[6], t7 = r[7], t8 = r[8], t9 = r[9];
    const uint32_t mask = (0u - (t0 & 1u)) >> 6;
    t0 += 0x3FFFC2Fu & mask;
    t1 += 0x3FFFFBFu & mask;
    t2 += mask; t3 += mask; t4 += mask; t5 += mask; t6 += mask; t7 += mask; t8 += mask;
    t9 += mask >> 4;
    r[0] = (t0 >> 1) + ((t1 & 1u) << 25);
    r[1] = (t1 >> 1) + ((t2 & 1u) << 25);
    r[2] = (t2 >> 1) + ((t3 & 1u) << 25);
    r[3] = (t3 >> 1) + ((t4 & 1u) << 25);
    r[4] = (t4 >> 1) + ((t5 & 1u) << 25);
    r[5] = (t5 >> 1) + ((t6 & 1u) << 25);
    r[6] = (t6 >> 1) + ((t7 & 1u) << 25);
    r[7] = (t7 >> 1) + ((t8 & 1u) << 25);
    r[8] = (t8 >> 1) + ((t9 & 1u) << 25);
    r[9] = (t9 >> 1);
}

static __device__ void fe10_sqr_n(uint32_t r[10], unsigned n) {
    for (unsigned i = 0u; i < n; ++i) fe10_sqr(r, r);
}

static __device__ void fe10_chain_223(const uint32_t a[10], uint32_t x2[10], uint32_t x3[10], uint32_t x22[10],
                                      uint32_t x223[10]) {
    uint32_t x6[10], x9[10], x11[10], x44[10], x88[10], x176[10], x220[10];
    fe10_sqr(x2, a); fe10_mul(x2, x2, a);
    fe10_sqr(x3, x2); fe10_mul(x3, x3, a);
    fe10_copy(x6, x3); fe10_sqr_n(x6, 3u); fe10_mul(x6, x6, x3);
    fe10_copy(x9, x6); fe10_sqr_n(x9, 3u); fe10_mul(x9, x9, x3);
    fe10_copy(x11, x9); fe10_sqr_n(x11, 2u); fe10_mul(x11, x11, x2);
    fe10_copy(x22, x11); fe10_sqr_n(x22, 11u); fe10_mul(x22, x22, x11);
    fe10_copy(x44, x22); fe10_sqr_n(x44, 22u); fe10_mul(x44, x44, x22);
    fe10_copy(x88, x44); fe10_sqr_n(x88, 44u); fe10_mul(x88, x88, x44);
    fe10_copy(x176, x88); fe10_sqr_n(x176, 88u); fe10_mul(x176, x176, x88);
    fe10_copy(x220, x176); fe10_sqr_n(x220, 44u); fe10_mul(x220, x220, x44);
    fe10_copy(x223, x220); fe10_sqr_n(x223, 3u); fe10_mul(x223, x223, x3);
}

static __device__ void fe10_inv(uint32_t r[10], const uint32_t a[10]) {
    uint32_t x2[10], x3[10], x22[10], t[10];
    fe10_chain_223(a, x2, x3, x22, t);
    fe10_sqr_n(t, 23u); fe10_mul(t, t, x22);
    fe10_sqr_n(t, 5u); fe10_mul(t, t, a);
    fe10_sqr_n(t, 3u); fe10_mul(t, t, x2);
    fe10_sqr_n(t, 2u); fe10_mul(r, t, a);
}

static __device__ bool fe_is_quad_chain(const uint64_t a4[4]) {
    if (u256_is_zero(a4)) return false;
    uint32_t a[10], x2[10], x3[10], x22[10], t[10], check[10];
    fe10_from_u64(a, a4);
    fe10_chain_223(a, x2, x3, x22, t);
    fe10_sqr_n(t, 23u); fe10_mul(t, t, x22);
    fe10_sqr_n(t, 6u); fe10_mul(t, t, x2);
    fe10_sqr_n(t, 2u);
    fe10_sqr(check, t);
    fe10_normalize(check);
    for (unsigned i = 0u; i < 10u; ++i)
        if (check[i] != a[i]) return false;
    return true;
}

static __device__ bool fe_is_quad(const uint64_t a_in[4]) {
    if (u256_is_zero(a_in)) return false;
    uint64_t a[4] = {a_in[0], a_in[1], a_in[2], a_in[3]};
    uint64_t n[4] = {0xFFFFFFFEFFFFFC2FULL, 0xFFFFFFFFFFFFFFFFULL, 0xFFFFFFFFFFFFFFFFULL, 0xFFFFFFFFFFFFFFFFULL};
    int sign = 1;
    for (unsigned iter = 0u; iter < 1024u; ++iter) {
        if (u256_is_zero(a)) return sign == 1;
        while (a[0] == 0ULL) {
            a[0] = a[1];
            a[1] = a[2];
            a[2] = a[3];
            a[3] = 0ULL;
        }
        const uint64_t low = a[0] & (~a[0] + 1ULL);
        const uint32_t tz = 63u - clz64(low);
        if (tz != 0u) {
            const uint32_t back = 64u - tz;
            a[0] = (a[0] >> tz) | (a[1] << back);
            a[1] = (a[1] >> tz) | (a[2] << back);
            a[2] = (a[2] >> tz) | (a[3] << back);
            a[3] >>= tz;
            const uint64_t r8 = n[0] & 7ULL;
            if ((tz & 1u) != 0u && (r8 == 3ULL || r8 == 5ULL)) sign = -sign;
        }
        if (!u256_ge(a, n)) {
            for (unsigned i = 0u; i < 4u; ++i) {
                const uint64_t t = a[i];
                a[i] = n[i];
                n[i] = t;
            }
            if ((a[0] & 3ULL) == 3ULL && (n[0] & 3ULL) == 3ULL) sign = -sign;
        }
        u256_sub(a, a, n);
    }
    return fe_is_quad_chain(a_in);
}

static __device__ __forceinline__ void sc_load_n(uint64_t n[4]) {
    n[0] = 0xBFD25E8CD0364141ULL;
    n[1] = 0xBAAEDCE6AF48A03BULL;
    n[2] = 0xFFFFFFFFFFFFFFFEULL;
    n[3] = 0xFFFFFFFFFFFFFFFFULL;
}

static __device__ void sc_add_mul_c(uint64_t* r, unsigned rlen, unsigned off, uint64_t v) {
    const uint64_t c[3] = {0x402DA1732FC9BEBFULL, 0x4551231950B75FC4ULL, 0x1ULL};
    uint64_t carry = 0ULL;
    for (unsigned j = 0u; j < 3u; ++j) {
        const uint64_t lo = v * c[j];
        const uint64_t hi = mulhi64(v, c[j]);
        const uint64_t s = r[off + j] + lo;
        const uint64_t c1 = s < lo ? 1ULL : 0ULL;
        const uint64_t s2 = s + carry;
        const uint64_t c2 = s2 < carry ? 1ULL : 0ULL;
        r[off + j] = s2;
        carry = hi + c1 + c2;
    }
    for (unsigned k = off + 3u; carry && k < rlen; ++k) {
        const uint64_t s = r[k] + carry;
        carry = s < carry ? 1ULL : 0ULL;
        r[k] = s;
    }
}

static __device__ void sc_mul(uint64_t r[4], const uint64_t a[4], const uint64_t b[4]) {
    uint64_t t[8];
    u256_mul512(t, a, b);
    uint64_t m[8];
    for (unsigned i = 0u; i < 8u; ++i) m[i] = i < 4u ? t[i] : 0ULL;
    for (unsigned i = 0u; i < 4u; ++i) sc_add_mul_c(m, 8u, i, t[4u + i]);
    uint64_t q[8];
    for (unsigned i = 0u; i < 8u; ++i) q[i] = i < 4u ? m[i] : 0ULL;
    for (unsigned i = 0u; i < 4u; ++i) sc_add_mul_c(q, 8u, i, m[4u + i]);
    for (unsigned round = 0u; round < 3u; ++round) {
        if ((q[4] | q[5] | q[6] | q[7]) == 0ULL) break;
        uint64_t w[8];
        for (unsigned i = 0u; i < 8u; ++i) w[i] = i < 4u ? q[i] : 0ULL;
        for (unsigned i = 0u; i < 4u; ++i) sc_add_mul_c(w, 8u, i, q[4u + i]);
        for (unsigned i = 0u; i < 8u; ++i) q[i] = w[i];
    }
    uint64_t res[4] = {q[0], q[1], q[2], q[3]};
    uint64_t n[4];
    sc_load_n(n);
    while (u256_ge(res, n)) u256_sub(res, res, n);
    for (unsigned i = 0u; i < 4u; ++i) r[i] = res[i];
}

static __device__ void sc_add(uint64_t r[4], const uint64_t a[4], const uint64_t b[4]) {
    uint64_t low[4];
    const uint64_t carry = u256_add(low, a, b);
    uint64_t t[5] = {low[0], low[1], low[2], low[3], 0ULL};
    if (carry) sc_add_mul_c(t, 5u, 0u, 1ULL);
    uint64_t res[4] = {t[0], t[1], t[2], t[3]};
    uint64_t n[4];
    sc_load_n(n);
    while (u256_ge(res, n)) u256_sub(res, res, n);
    for (unsigned i = 0u; i < 4u; ++i) r[i] = res[i];
}

static __device__ bool sc_valid(const uint64_t a[4]) {
    uint64_t n[4];
    sc_load_n(n);
    return !u256_is_zero(a) && !u256_ge(a, n);
}

static __device__ void sc_negate(uint64_t r[4], const uint64_t a[4]) {
    uint64_t n[4];
    sc_load_n(n);
    u256_sub(r, n, a);
}

static __device__ void gej10_double(uint32_t x[10], uint32_t y[10], uint32_t z[10]) {
    uint32_t l[10], s[10], t[10];
    fe10_mul(z, z, y);
    fe10_sqr(s, y);
    fe10_sqr(l, x);
    fe10_mul_int(l, 3u);
    fe10_half(l);
    fe10_negate(t, s, 1u);
    fe10_mul(t, t, x);
    fe10_sqr(x, l);
    fe10_add(x, t);
    fe10_add(x, t);
    fe10_sqr(s, s);
    fe10_add(t, x);
    fe10_mul(y, t, l);
    fe10_add(y, s);
    fe10_negate(y, y, 2u);
}

static __device__ void gej10_add_ge_var(uint32_t x[10], uint32_t y[10], uint32_t z[10], bool* inf, const uint32_t qx[10],
                                        const uint32_t qy[10]) {
    if (*inf) {
        fe10_copy(x, qx);
        fe10_copy(y, qy);
        for (unsigned i = 0u; i < 10u; ++i) z[i] = i == 0u ? 1u : 0u;
        *inf = false;
        return;
    }
    uint32_t z12[10], u1[10], u2[10], s1[10], s2[10], h[10], i1[10], h2[10], h3[10], t[10];
    fe10_sqr(z12, z);
    fe10_copy(u1, x);
    fe10_mul(u2, qx, z12);
    fe10_copy(s1, y);
    fe10_mul(s2, qy, z12);
    fe10_mul(s2, s2, z);
    fe10_negate(h, u1, 4u);
    fe10_add(h, u2);
    fe10_negate(i1, s2, 1u);
    fe10_add(i1, s1);
    if (fe10_normalizes_to_zero_var(h)) {
        if (fe10_normalizes_to_zero_var(i1)) {
            gej10_double(x, y, z);
        } else {
            *inf = true;
        }
        return;
    }
    fe10_mul(z, z, h);
    fe10_sqr(h2, h);
    fe10_negate(h2, h2, 1u);
    fe10_mul(h3, h2, h);
    fe10_mul(t, u1, h2);
    fe10_sqr(x, i1);
    fe10_add(x, h3);
    fe10_add(x, t);
    fe10_add(x, t);
    fe10_add(t, x);
    fe10_mul(y, t, i1);
    fe10_mul(h3, h3, s1);
    fe10_add(y, h3);
}

static __device__ bool mul_g_jac10(const uint64_t* table, const uint8_t k[32], uint32_t x[10], uint32_t y[10], uint32_t z[10]) {
    bool inf = true;
    for (unsigned w = 0u; w < 16u; ++w) {
        const uint32_t j = static_cast<uint32_t>(k[31u - 2u * w]) | (static_cast<uint32_t>(k[30u - 2u * w]) << 8);
        if (j == 0u) continue;
        const uint64_t base = (static_cast<uint64_t>(w) * 65535ULL + (j - 1u)) * 8ULL;
        uint64_t qx[4], qy[4];
        for (unsigned i = 0u; i < 4u; ++i) {
            qx[i] = table[base + i];
            qy[i] = table[base + 4u + i];
        }
        uint32_t qx10[10], qy10[10];
        fe10_from_u64(qx10, qx);
        fe10_from_u64(qy10, qy);
        gej10_add_ge_var(x, y, z, &inf, qx10, qy10);
    }
    return !inf;
}

static __device__ void mining_hash_of(const uint8_t commitment[32], const uint8_t* nonce, uint32_t nonce_size, uint8_t mining[32]) {
    uint8_t msg[64];
    for (unsigned i = 0u; i < 32u; ++i) msg[i] = commitment[i];
    msg[32] = static_cast<uint8_t>(nonce_size);
    for (uint32_t i = 0u; i < nonce_size; ++i) msg[33u + i] = nonce[i];
    uint8_t first[32];
    sha256_bytes(msg, 33u + nonce_size, first);
    sha256_bytes(first, 32u, mining);
}

static __device__ int schnorr_sign(const uint64_t* table, const uint8_t key[32], const uint8_t msg[32], uint8_t sig[64]) {
    uint64_t x[4];
    u256_from_be(x, key);
    if (!sc_valid(x)) return 0;
    uint8_t k32[32];
    rfc6979_nonce(key, msg, k32);
    uint64_t k[4];
    u256_from_be(k, k32);
    if (!sc_valid(k)) return 2;

    uint32_t rjx[10], rjy[10], rjz[10], pjx[10], pjy[10], pjz[10];
    if (!mul_g_jac10(table, k32, rjx, rjy, rjz)) return 2;
    if (!mul_g_jac10(table, key, pjx, pjy, pjz)) return 2;
    uint32_t zz[10], inv[10], rzi[10], pzi[10], t[10];
    fe10_mul(zz, rjz, pjz);
    fe10_inv(inv, zz);
    fe10_mul(rzi, inv, pjz);
    fe10_mul(pzi, inv, rjz);

    uint32_t rx10[10], yz10[10];
    fe10_sqr(t, rzi);
    fe10_mul(rx10, rjx, t);
    fe10_normalize(rx10);
    uint64_t rx[4];
    fe10_to_u64(rx, rx10);
    fe10_mul(yz10, rjy, rjz);
    fe10_normalize(yz10);
    uint64_t yz[4];
    fe10_to_u64(yz, yz10);
    if (!fe_is_quad(yz)) sc_negate(k, k);

    uint32_t px10[10], py10[10];
    fe10_sqr(t, pzi);
    fe10_mul(px10, pjx, t);
    fe10_mul(t, t, pzi);
    fe10_mul(py10, pjy, t);
    fe10_normalize(px10);
    fe10_normalize(py10);
    uint64_t px[4], py[4];
    fe10_to_u64(px, px10);
    fe10_to_u64(py, py10);

    u256_to_be(rx, sig);
    uint8_t ebuf[97];
    for (unsigned i = 0u; i < 32u; ++i) ebuf[i] = sig[i];
    ebuf[32] = static_cast<uint8_t>((py[0] & 1ULL) ? 0x03 : 0x02);
    uint8_t pxb[32];
    u256_to_be(px, pxb);
    for (unsigned i = 0u; i < 32u; ++i) ebuf[33u + i] = pxb[i];
    for (unsigned i = 0u; i < 32u; ++i) ebuf[65u + i] = msg[i];
    uint8_t e32[32];
    sha256_bytes(ebuf, 97u, e32);
    uint64_t e[4];
    u256_from_be(e, e32);
    if (!sc_valid(e)) return 0;
    uint64_t s[4];
    sc_mul(s, e, x);
    sc_add(s, s, k);
    uint8_t sb[32];
    u256_to_be(s, sb);
    for (unsigned i = 0u; i < 32u; ++i) sig[32u + i] = sb[i];
    return 1;
}

static __device__ int nexapow_one(const uint64_t* table, const uint8_t commitment[32], const uint8_t* nonce, uint32_t nonce_size,
                                  uint8_t pow[32]) {
    uint8_t mining[32];
    mining_hash_of(commitment, nonce, nonce_size, mining);
    uint8_t h1[32];
    sha256_bytes(mining, 32u, h1);
    uint8_t sig[64];
    const int status = schnorr_sign(table, mining, h1, sig);
    if (status != 1) return status;
    sha256_bytes(sig, 64u, pow);
    return 1;
}

static __device__ void build_nonce(const uint8_t* params, uint64_t counter, uint8_t nonce[16]) {
    const uint32_t size = params[32];
    const uint32_t prefix = params[33];
    for (uint32_t i = 0u; i < prefix; ++i) nonce[i] = params[34u + i];
    const uint32_t rest = size - prefix;
    for (uint32_t i = 0u; i < rest; ++i) nonce[prefix + i] = static_cast<uint8_t>(counter >> (8u * (rest - 1u - i)));
}

__global__ void __launch_bounds__(kBlockSize)
    nexapow_search_cuda(NexaPowCudaResults* __restrict__ out, const uint8_t* __restrict__ params,
                        const uint64_t* __restrict__ table, uint64_t base, uint32_t count) {
    const uint32_t gid = blockIdx.x * blockDim.x + threadIdx.x;
    if (gid >= count) return;
    uint8_t p[96];
    for (unsigned i = 0u; i < 96u; ++i) p[i] = params[i];
    uint8_t commitment[32];
    for (unsigned i = 0u; i < 32u; ++i) commitment[i] = p[i];
    uint8_t nonce[16];
    build_nonce(p, base + gid, nonce);
    uint8_t pow[32];
    const int status = nexapow_one(table, commitment, nonce, p[32], pow);
    bool meets = status == 2;
    if (status == 1) {
        meets = true;
        for (int i = 31; i >= 0; --i) {
            if (pow[i] != p[64 + i]) {
                meets = pow[i] < p[64 + i];
                break;
            }
        }
    }
    if (meets) {
        const uint32_t slot = atomicAdd(&out->count, 1u);
        if (slot < kPowCudaMaxResults) out->counters[slot] = base + gid;
    }
}

__global__ void __launch_bounds__(kBlockSize)
    nexapow_hash_cuda(uint64_t* __restrict__ io, const uint8_t* __restrict__ params, const uint64_t* __restrict__ table,
                      uint32_t count) {
    const uint32_t gid = blockIdx.x * blockDim.x + threadIdx.x;
    if (gid >= count) return;
    const uint64_t at = static_cast<uint64_t>(gid) * kHashIoWords;
    uint8_t p[96];
    for (unsigned i = 0u; i < 96u; ++i) p[i] = params[i];
    uint8_t commitment[32];
    for (unsigned i = 0u; i < 32u; ++i) commitment[i] = p[i];
    uint8_t nonce[16];
    build_nonce(p, io[at], nonce);
    uint8_t pow[32];
    const int status = nexapow_one(table, commitment, nonce, p[32], pow);
    for (unsigned limb = 0u; limb < 4u; ++limb) {
        uint64_t v = 0ULL;
        for (int b = 7; b >= 0; --b) v = (v << 8) | pow[limb * 8u + static_cast<unsigned>(b)];
        io[at + 1u + limb] = v;
    }
    io[at + 5u] = static_cast<uint64_t>(status);
}

struct DeviceBuffer {
    void* ptr = nullptr;
    ~DeviceBuffer() {
        if (ptr) cudaFree(ptr);
    }
};

void pack_params(uint8_t bytes[96], const uint8_t commitment[32], const uint8_t* prefix, size_t prefix_len, size_t nonce_size,
                 const uint8_t* target_le) {
    if (nonce_size > kNexaMaxNonceSize || prefix_len > nonce_size || prefix_len > 16 || nonce_size - prefix_len > 8)
        throw std::runtime_error("NexaPoW CUDA: unsupported nonce layout");
    std::memset(bytes, 0, 96);
    std::memcpy(bytes, commitment, 32);
    bytes[32] = static_cast<uint8_t>(nonce_size);
    bytes[33] = static_cast<uint8_t>(prefix_len);
    if (prefix_len) std::memcpy(bytes + 34, prefix, prefix_len);
    if (target_le) std::memcpy(bytes + 64, target_le, 32);
}

}

struct NexaPowCudaSearcher::Impl {
    int device = 0;
    std::string name;
    DeviceBuffer table;
    DeviceBuffer params;
    DeviceBuffer results;
};

NexaPowCudaSearcher::NexaPowCudaSearcher(const GpuDeviceInfo& info) : impl_(new Impl()) {
    if (info.backend != GpuBackend::Cuda) throw std::runtime_error("NexaPowCudaSearcher needs a CUDA device");
    Impl& d = *impl_;
    d.device = info.device_index;
    d.name = info.device_name;
    check(cudaSetDevice(d.device), "cudaSetDevice (NexaPoW)");
    if (cudaSetDeviceFlags(cudaDeviceScheduleBlockingSync) != cudaSuccess) cudaGetLastError();
    const std::vector<uint64_t>& table = g_table();
    const size_t table_bytes = table.size() * sizeof(uint64_t);
    size_t free_bytes = 0, total_bytes = 0;
    check(cudaMemGetInfo(&free_bytes, &total_bytes), "cudaMemGetInfo (NexaPoW)");
    if (table_bytes + kVramReserveBytes > free_bytes)
        throw std::runtime_error("NexaPoW table (" + std::to_string(table_bytes >> 20) + " MiB) does not fit in " +
                                 std::to_string(free_bytes >> 20) + " MiB of free VRAM");
    check(cudaMalloc(&d.table.ptr, table_bytes), "cudaMalloc (NexaPoW table)");
    check(cudaMemcpy(d.table.ptr, table.data(), table_bytes, cudaMemcpyHostToDevice), "cudaMemcpy (NexaPoW table)");
    check(cudaMalloc(&d.params.ptr, 96), "cudaMalloc (NexaPoW params)");
    check(cudaMalloc(&d.results.ptr, sizeof(NexaPowCudaResults)), "cudaMalloc (NexaPoW results)");
}

NexaPowCudaSearcher::~NexaPowCudaSearcher() {
    if (impl_) cudaSetDevice(impl_->device);
}

const std::string& NexaPowCudaSearcher::device_name() const { return impl_->name; }

uint32_t NexaPowCudaSearcher::search(const uint8_t commitment[32], const uint8_t* prefix, size_t prefix_len, size_t nonce_size,
                                     uint64_t base, uint32_t count, const uint8_t target_le[32],
                                     std::vector<uint64_t>& counters) {
    Impl& d = *impl_;
    if (count == 0) return 0;
    validate_gpu_search_range(base, count);
    check(cudaSetDevice(d.device), "cudaSetDevice (NexaPoW search)");
    uint8_t params[96];
    pack_params(params, commitment, prefix, prefix_len, nonce_size, target_le);
    NexaPowCudaResults results{};
    results.canary = kCanary;
    check(cudaMemcpy(d.params.ptr, params, sizeof(params), cudaMemcpyHostToDevice), "cudaMemcpy (NexaPoW params)");
    check(cudaMemcpy(d.results.ptr, &results, sizeof(results), cudaMemcpyHostToDevice), "cudaMemcpy (NexaPoW results)");
    const int blocks = static_cast<int>(gpu_search_block_count(count, kBlockSize));
    nexapow_search_cuda<<<blocks, kBlockSize>>>(static_cast<NexaPowCudaResults*>(d.results.ptr),
                                                 static_cast<const uint8_t*>(d.params.ptr),
                                                 static_cast<const uint64_t*>(d.table.ptr), base, count);
    check(cudaGetLastError(), "nexapow_search_cuda launch");
    check(cudaDeviceSynchronize(), "cudaDeviceSynchronize (nexapow_search_cuda)");
    check(cudaMemcpy(&results, d.results.ptr, sizeof(results), cudaMemcpyDeviceToHost), "cudaMemcpy (NexaPoW results back)");
    if (results.canary != kCanary) throw std::runtime_error("NexaPoW CUDA: results canary overwritten");
    const uint32_t kept = (std::min)(results.count, kPowCudaMaxResults);
    for (uint32_t i = 0; i < kept; ++i) counters.push_back(results.counters[i]);
    return results.count;
}

void NexaPowCudaSearcher::hash(const uint8_t commitment[32], const uint8_t* prefix, size_t prefix_len, size_t nonce_size,
                               std::vector<uint64_t>& io) {
    Impl& d = *impl_;
    if (io.empty() || io.size() % kHashIoWords != 0) throw std::runtime_error("NexaPoW CUDA hash: io needs 6 words per item");
    check(cudaSetDevice(d.device), "cudaSetDevice (NexaPoW hash)");
    uint8_t params[96];
    pack_params(params, commitment, prefix, prefix_len, nonce_size, nullptr);
    check(cudaMemcpy(d.params.ptr, params, sizeof(params), cudaMemcpyHostToDevice), "cudaMemcpy (NexaPoW params)");
    const size_t bytes = io.size() * sizeof(uint64_t);
    DeviceBuffer buffer;
    check(cudaMalloc(&buffer.ptr, bytes), "cudaMalloc (NexaPoW hash io)");
    check(cudaMemcpy(buffer.ptr, io.data(), bytes, cudaMemcpyHostToDevice), "cudaMemcpy (NexaPoW hash io)");
    const uint32_t count = static_cast<uint32_t>(io.size() / kHashIoWords);
    const int blocks = static_cast<int>(gpu_search_block_count(count, kBlockSize));
    nexapow_hash_cuda<<<blocks, kBlockSize>>>(static_cast<uint64_t*>(buffer.ptr), static_cast<const uint8_t*>(d.params.ptr),
                                               static_cast<const uint64_t*>(d.table.ptr), count);
    check(cudaGetLastError(), "nexapow_hash_cuda launch");
    check(cudaDeviceSynchronize(), "cudaDeviceSynchronize (nexapow_hash_cuda)");
    check(cudaMemcpy(io.data(), buffer.ptr, bytes, cudaMemcpyDeviceToHost), "cudaMemcpy (NexaPoW hash io back)");
}

}
