#pragma once

#include <cstdint>

namespace floppa {
namespace cuda_detail {

static __constant__ uint64_t kBlake2bIv[8] = {
    0x6a09e667f3bcc908ULL, 0xbb67ae8584caa73bULL, 0x3c6ef372fe94f82bULL, 0xa54ff53a5f1d36f1ULL,
    0x510e527fade682d1ULL, 0x9b05688c2b3e6c1fULL, 0x1f83d9abfb41bd6bULL, 0x5be0cd19137e2179ULL,
};

static __constant__ uint8_t kBlake2bSigma[12][16] = {
    {0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15},
    {14, 10, 4, 8, 9, 15, 13, 6, 1, 12, 0, 2, 11, 7, 5, 3},
    {11, 8, 12, 0, 5, 2, 15, 13, 10, 14, 3, 6, 7, 1, 9, 4},
    {7, 9, 3, 1, 13, 12, 11, 14, 2, 6, 5, 10, 4, 0, 15, 8},
    {9, 0, 5, 7, 2, 4, 10, 15, 14, 1, 11, 12, 6, 8, 3, 13},
    {2, 12, 6, 10, 0, 11, 8, 3, 4, 13, 7, 5, 15, 14, 1, 9},
    {12, 5, 1, 15, 14, 13, 4, 10, 0, 7, 6, 3, 9, 2, 8, 11},
    {13, 11, 7, 14, 12, 1, 3, 9, 5, 0, 15, 4, 8, 6, 2, 10},
    {6, 15, 14, 9, 11, 3, 0, 8, 12, 2, 13, 7, 1, 4, 10, 5},
    {10, 2, 8, 4, 7, 6, 1, 5, 15, 11, 9, 14, 3, 12, 13, 0},
    {0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15},
    {14, 10, 4, 8, 9, 15, 13, 6, 1, 12, 0, 2, 11, 7, 5, 3},
};

static __device__ __forceinline__ uint64_t rotr64(uint64_t x, unsigned n) { return (x >> n) | (x << (64u - n)); }

static __device__ __forceinline__ uint64_t bswap64(uint64_t x) {
    return ((x & 0xffULL) << 56) | ((x & 0xff00ULL) << 40) | ((x & 0xff0000ULL) << 24) | ((x & 0xff000000ULL) << 8) |
           ((x >> 8) & 0xff000000ULL) | ((x >> 24) & 0xff0000ULL) | ((x >> 40) & 0xff00ULL) | (x >> 56);
}

static __device__ __forceinline__ void blake2b_g(uint64_t v[16], int a, int b, int c, int d, uint64_t x, uint64_t y) {
    v[a] = v[a] + v[b] + x;
    v[d] = rotr64(v[d] ^ v[a], 32u);
    v[c] = v[c] + v[d];
    v[b] = rotr64(v[b] ^ v[c], 24u);
    v[a] = v[a] + v[b] + y;
    v[d] = rotr64(v[d] ^ v[a], 16u);
    v[c] = v[c] + v[d];
    v[b] = rotr64(v[b] ^ v[c], 63u);
}

static __device__ void blake2b_compress(uint64_t h[8], const uint64_t m[16], uint64_t t, bool last) {
    uint64_t v[16];
    for (unsigned i = 0u; i < 8u; ++i) {
        v[i] = h[i];
        v[i + 8u] = kBlake2bIv[i];
    }
    v[12] ^= t;
    if (last) v[14] = ~v[14];
    for (unsigned r = 0u; r < 12u; ++r) {
        const uint8_t* s = kBlake2bSigma[r];
        blake2b_g(v, 0, 4, 8, 12, m[s[0]], m[s[1]]);
        blake2b_g(v, 1, 5, 9, 13, m[s[2]], m[s[3]]);
        blake2b_g(v, 2, 6, 10, 14, m[s[4]], m[s[5]]);
        blake2b_g(v, 3, 7, 11, 15, m[s[6]], m[s[7]]);
        blake2b_g(v, 0, 5, 10, 15, m[s[8]], m[s[9]]);
        blake2b_g(v, 1, 6, 11, 12, m[s[10]], m[s[11]]);
        blake2b_g(v, 2, 7, 8, 13, m[s[12]], m[s[13]]);
        blake2b_g(v, 3, 4, 9, 14, m[s[14]], m[s[15]]);
    }
    for (unsigned i = 0u; i < 8u; ++i) h[i] ^= v[i] ^ v[i + 8u];
}

static __device__ __forceinline__ void blake2b256_init(uint64_t h[8]) {
    for (unsigned i = 0u; i < 8u; ++i) h[i] = kBlake2bIv[i];
    h[0] ^= 0x01010020ULL;
}

static __constant__ uint32_t kBlake3Iv[8] = {0x6A09E667u, 0xBB67AE85u, 0x3C6EF372u, 0xA54FF53Au,
                                            0x510E527Fu, 0x9B05688Cu, 0x1F83D9ABu, 0x5BE0CD19u};

static __device__ __forceinline__ uint32_t rotr32(uint32_t x, unsigned n) { return (x >> n) | (x << (32u - n)); }

static __device__ __forceinline__ void blake3_g(uint32_t s[16], int a, int b, int c, int d, uint32_t x, uint32_t y) {
    s[a] = s[a] + s[b] + x;
    s[d] = rotr32(s[d] ^ s[a], 16u);
    s[c] = s[c] + s[d];
    s[b] = rotr32(s[b] ^ s[c], 12u);
    s[a] = s[a] + s[b] + y;
    s[d] = rotr32(s[d] ^ s[a], 8u);
    s[c] = s[c] + s[d];
    s[b] = rotr32(s[b] ^ s[c], 7u);
}

static __constant__ uint8_t kBlake3Permutation[16] = {2, 6, 3, 10, 7, 0, 4, 13, 1, 11, 12, 5, 9, 14, 15, 8};

static __device__ void blake3_compress(const uint32_t cv[8], const uint32_t block[16], uint32_t block_len,
                                       uint32_t flags, uint32_t out[16]) {
    uint32_t m[16];
    for (unsigned i = 0u; i < 16u; ++i) m[i] = block[i];
    uint32_t s[16] = {cv[0], cv[1], cv[2], cv[3], cv[4], cv[5], cv[6], cv[7],
                      kBlake3Iv[0], kBlake3Iv[1], kBlake3Iv[2], kBlake3Iv[3], 0u, 0u, block_len, flags};
    for (unsigned round = 0u; round < 7u; ++round) {
        blake3_g(s, 0, 4, 8, 12, m[0], m[1]);
        blake3_g(s, 1, 5, 9, 13, m[2], m[3]);
        blake3_g(s, 2, 6, 10, 14, m[4], m[5]);
        blake3_g(s, 3, 7, 11, 15, m[6], m[7]);
        blake3_g(s, 0, 5, 10, 15, m[8], m[9]);
        blake3_g(s, 1, 6, 11, 12, m[10], m[11]);
        blake3_g(s, 2, 7, 8, 13, m[12], m[13]);
        blake3_g(s, 3, 4, 9, 14, m[14], m[15]);
        uint32_t permuted[16];
        for (unsigned i = 0u; i < 16u; ++i) permuted[i] = m[kBlake3Permutation[i]];
        for (unsigned i = 0u; i < 16u; ++i) m[i] = permuted[i];
    }
    for (unsigned i = 0u; i < 8u; ++i) {
        out[i] = s[i] ^ s[i + 8u];
        out[i + 8u] = s[i + 8u] ^ cv[i];
    }
}

}
}
