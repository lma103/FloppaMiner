#pragma once

#include <cstdint>

namespace floppa {
namespace cuda_detail {

constexpr uint32_t kFnvPrime = 0x01000193u;

static __device__ __forceinline__ uint64_t rotl64(uint64_t x, unsigned c) {
    c &= 63u;
    return c == 0u ? x : (x << c) | (x >> (64u - c));
}

static __device__ __forceinline__ uint32_t fnv1_word(uint32_t x, uint32_t y) { return (x * kFnvPrime) ^ y; }

static __device__ __forceinline__ uint32_t bswap32(uint32_t x) {
    return (x << 24) | ((x << 8) & 0x00FF0000u) | ((x >> 8) & 0x0000FF00u) | (x >> 24);
}

static __constant__ uint64_t keccakf1600_rndc[24] = {
    0x0000000000000001ULL, 0x0000000000008082ULL, 0x800000000000808aULL, 0x8000000080008000ULL,
    0x000000000000808bULL, 0x0000000080000001ULL, 0x8000000080008081ULL, 0x8000000000008009ULL,
    0x000000000000008aULL, 0x0000000000000088ULL, 0x0000000080008009ULL, 0x000000008000000aULL,
    0x000000008000808bULL, 0x800000000000008bULL, 0x8000000000008089ULL, 0x8000000000008003ULL,
    0x8000000000008002ULL, 0x8000000000000080ULL, 0x000000000000800aULL, 0x800000008000000aULL,
    0x8000000080008081ULL, 0x8000000000008080ULL, 0x0000000080000001ULL, 0x8000000080008008ULL,
};

#define KECCAK1600_RHO_PI(J, R)          \
    {                                     \
        uint64_t keccak_tmp = st[J];      \
        st[J] = rotl64(t, R##u);          \
        t = keccak_tmp;                   \
    }

static __device__ void keccak_f1600(uint64_t st[25]) {
    for (unsigned round = 0u; round < 24u; ++round) {
        uint64_t c[5];
#pragma unroll
        for (int i = 0; i < 5; ++i) c[i] = st[i] ^ st[i + 5] ^ st[i + 10] ^ st[i + 15] ^ st[i + 20];
#pragma unroll
        for (int i = 0; i < 5; ++i) {
            uint64_t d = c[(i + 4) % 5] ^ rotl64(c[(i + 1) % 5], 1u);
#pragma unroll
            for (int j = 0; j < 25; j += 5) st[j + i] ^= d;
        }

        uint64_t t = st[1];
        KECCAK1600_RHO_PI(10, 1)
        KECCAK1600_RHO_PI(7, 3)
        KECCAK1600_RHO_PI(11, 6)
        KECCAK1600_RHO_PI(17, 10)
        KECCAK1600_RHO_PI(18, 15)
        KECCAK1600_RHO_PI(3, 21)
        KECCAK1600_RHO_PI(5, 28)
        KECCAK1600_RHO_PI(16, 36)
        KECCAK1600_RHO_PI(8, 45)
        KECCAK1600_RHO_PI(21, 55)
        KECCAK1600_RHO_PI(24, 2)
        KECCAK1600_RHO_PI(4, 14)
        KECCAK1600_RHO_PI(15, 27)
        KECCAK1600_RHO_PI(23, 41)
        KECCAK1600_RHO_PI(19, 56)
        KECCAK1600_RHO_PI(13, 8)
        KECCAK1600_RHO_PI(12, 25)
        KECCAK1600_RHO_PI(2, 43)
        KECCAK1600_RHO_PI(20, 62)
        KECCAK1600_RHO_PI(14, 18)
        KECCAK1600_RHO_PI(22, 39)
        KECCAK1600_RHO_PI(9, 61)
        KECCAK1600_RHO_PI(6, 20)
        KECCAK1600_RHO_PI(1, 44)

#pragma unroll
        for (int j = 0; j < 25; j += 5) {
            uint64_t a0 = st[j], a1 = st[j + 1], a2 = st[j + 2], a3 = st[j + 3], a4 = st[j + 4];
            st[j] = a0 ^ (~a1 & a2);
            st[j + 1] = a1 ^ (~a2 & a3);
            st[j + 2] = a2 ^ (~a3 & a4);
            st[j + 3] = a3 ^ (~a4 & a0);
            st[j + 4] = a4 ^ (~a0 & a1);
        }
        st[0] ^= keccakf1600_rndc[round];
    }
}

static __device__ void keccak512_inplace(uint32_t mix[16]) {
    uint64_t state[25];
    for (uint32_t i = 0u; i < 8u; ++i)
        state[i] = (static_cast<uint64_t>(mix[2u * i + 1u]) << 32) | static_cast<uint64_t>(mix[2u * i]);
    for (uint32_t i = 8u; i < 25u; ++i) state[i] = 0ULL;
    state[8] ^= 0x8000000000000001ULL;

    keccak_f1600(state);

    for (uint32_t i = 0u; i < 8u; ++i) {
        mix[2u * i] = static_cast<uint32_t>(state[i] & 0xFFFFFFFFULL);
        mix[2u * i + 1u] = static_cast<uint32_t>(state[i] >> 32);
    }
}

}
}
