#pragma once

namespace floppa {

inline constexpr unsigned kAutolykosResultSlots = 1024;
inline constexpr unsigned kAutolykosResultsCanary = 0x5AFEC0DEu;

inline constexpr const char* kAutolykosKernelSource = R"CLC(
#define AUTOLYKOS_RESULT_SLOTS 1024u
#define AUTOLYKOS_LOAD_GROUP 8u

#if defined(__has_builtin)
#if __has_builtin(__builtin_amdgcn_sched_barrier)
#define LOADS_ISSUED() __builtin_amdgcn_sched_barrier(0)
#endif
#endif
#ifndef LOADS_ISSUED
#define LOADS_ISSUED()
#endif

__constant ulong blake2b_iv[8] = {
    0x6a09e667f3bcc908UL, 0xbb67ae8584caa73bUL, 0x3c6ef372fe94f82bUL, 0xa54ff53a5f1d36f1UL,
    0x510e527fade682d1UL, 0x9b05688c2b3e6c1fUL, 0x1f83d9abfb41bd6bUL, 0x5be0cd19137e2179UL,
};

__constant uchar blake2b_sigma[12][16] = {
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

inline ulong bswap64(ulong x) {
    return ((x & 0xffUL) << 56) | ((x & 0xff00UL) << 40) | ((x & 0xff0000UL) << 24) | ((x & 0xff000000UL) << 8) |
           ((x >> 8) & 0xff000000UL) | ((x >> 24) & 0xff0000UL) | ((x >> 40) & 0xff00UL) | (x >> 56);
}

#define ROTR64(x, n) (((x) >> (n)) | ((x) << (64u - (n))))
#define B2B_G(a, b, c, d, x, y)          \
    do {                                 \
        v[a] = v[a] + v[b] + (x);        \
        v[d] = ROTR64(v[d] ^ v[a], 32u); \
        v[c] = v[c] + v[d];              \
        v[b] = ROTR64(v[b] ^ v[c], 24u); \
        v[a] = v[a] + v[b] + (y);        \
        v[d] = ROTR64(v[d] ^ v[a], 16u); \
        v[c] = v[c] + v[d];              \
        v[b] = ROTR64(v[b] ^ v[c], 63u); \
    } while (0)

void blake2b_compress(ulong h[8], const ulong m[16], ulong t, int last) {
    ulong v[16];
    for (uint i = 0; i < 8u; ++i) {
        v[i] = h[i];
        v[i + 8u] = blake2b_iv[i];
    }
    v[12] ^= t;
    if (last) v[14] = ~v[14];
    for (uint r = 0; r < 12u; ++r) {
        B2B_G(0, 4, 8, 12, m[blake2b_sigma[r][0]], m[blake2b_sigma[r][1]]);
        B2B_G(1, 5, 9, 13, m[blake2b_sigma[r][2]], m[blake2b_sigma[r][3]]);
        B2B_G(2, 6, 10, 14, m[blake2b_sigma[r][4]], m[blake2b_sigma[r][5]]);
        B2B_G(3, 7, 11, 15, m[blake2b_sigma[r][6]], m[blake2b_sigma[r][7]]);
        B2B_G(0, 5, 10, 15, m[blake2b_sigma[r][8]], m[blake2b_sigma[r][9]]);
        B2B_G(1, 6, 11, 12, m[blake2b_sigma[r][10]], m[blake2b_sigma[r][11]]);
        B2B_G(2, 7, 8, 13, m[blake2b_sigma[r][12]], m[blake2b_sigma[r][13]]);
        B2B_G(3, 4, 9, 14, m[blake2b_sigma[r][14]], m[blake2b_sigma[r][15]]);
    }
    for (uint i = 0; i < 8u; ++i) h[i] ^= v[i] ^ v[i + 8u];
}

inline void blake2b256_init(ulong h[8]) {
    for (uint i = 0; i < 8u; ++i) h[i] = blake2b_iv[i];
    h[0] ^= 0x01010020UL;
}

void autolykos_element(uint index, uint height, ulong limbs[4]) {
    ulong h[8];
    ulong m[16];
    blake2b256_init(h);
    m[0] = bswap64(((ulong)index << 32) | (ulong)height);
    for (uint w = 1; w < 16u; ++w) m[w] = bswap64((ulong)(w - 1u));
    blake2b_compress(h, m, 128UL, 0);
    for (uint k = 1; k < 64u; ++k) {
        ulong first = (ulong)(16u * k - 1u);
        for (uint w = 0; w < 16u; ++w) m[w] = bswap64(first + (ulong)w);
        blake2b_compress(h, m, 128UL * (ulong)(k + 1u), 0);
    }
    m[0] = bswap64(1023UL);
    for (uint w = 1; w < 16u; ++w) m[w] = 0UL;
    blake2b_compress(h, m, 8200UL, 1);
    limbs[0] = bswap64(h[3]);
    limbs[1] = bswap64(h[2]);
    limbs[2] = bswap64(h[1]);
    limbs[3] = bswap64(h[0]) & 0x00ffffffffffffffUL;
}

__kernel void autolykos_table(__global ulong* table, uint start, uint height, uint count) {
    uint gid = (uint)get_global_id(0);
    if (gid >= count) return;
    uint index = start + gid;
    ulong limbs[4];
    autolykos_element(index, height, limbs);
    ulong base = (ulong)index * 4UL;
    table[base] = limbs[0];
    table[base + 1UL] = limbs[1];
    table[base + 2UL] = limbs[2];
    table[base + 3UL] = limbs[3];
}

__kernel void autolykos_search(__global uint* results, __constant ulong* params, __global const ulong* table,
                               ulong base_nonce, uint n, uint count) {
    uint gid = (uint)get_global_id(0);
    if (gid >= count) return;
    ulong nonce = base_nonce + (ulong)gid;

    ulong h[8];
    ulong m[16];
    blake2b256_init(h);
    m[0] = params[0];
    m[1] = params[1];
    m[2] = params[2];
    m[3] = params[3];
    m[4] = bswap64(nonce);
    for (uint w = 5; w < 16u; ++w) m[w] = 0UL;
    blake2b_compress(h, m, 40UL, 1);
    uint first = (uint)(bswap64(h[3]) % (ulong)n);

    uchar seed[128];
    ulong fb = (ulong)first * 4UL;
    for (uint k = 1; k < 32u; ++k) seed[k - 1u] = (uchar)(table[fb + 3UL - (ulong)(k / 8u)] >> (56u - 8u * (k % 8u)));
    for (uint k = 0; k < 32u; ++k) seed[31u + k] = (uchar)(params[k / 8u] >> (8u * (k % 8u)));
    for (uint k = 0; k < 8u; ++k) seed[63u + k] = (uchar)(nonce >> (56u - 8u * k));
    for (uint k = 71; k < 128u; ++k) seed[k] = 0;
    for (uint w = 0; w < 16u; ++w) {
        ulong word = 0UL;
        for (int b = 7; b >= 0; --b) word = (word << 8) | (ulong)seed[w * 8u + (uint)b];
        m[w] = word;
    }
    blake2b256_init(h);
    blake2b_compress(h, m, 71UL, 1);

    uchar hb[35];
    for (uint k = 0; k < 32u; ++k) hb[k] = (uchar)(h[k / 8u] >> (8u * (k % 8u)));
    hb[32] = hb[0];
    hb[33] = hb[1];
    hb[34] = hb[2];

    __global const uint4* elements = (__global const uint4*)table;
    ulong s0 = 0UL, s1 = 0UL, s2 = 0UL, s3 = 0UL;
#pragma unroll
    for (uint g = 0; g < 32u; g += AUTOLYKOS_LOAD_GROUP) {
        uint4 lo[AUTOLYKOS_LOAD_GROUP], hi[AUTOLYKOS_LOAD_GROUP];
#pragma unroll
        for (uint j = 0; j < AUTOLYKOS_LOAD_GROUP; ++j) {
            const uint k = g + j;
            const uint idx = (((uint)hb[k] << 24) | ((uint)hb[k + 1u] << 16) | ((uint)hb[k + 2u] << 8) | (uint)hb[k + 3u]) % n;
            lo[j] = elements[(ulong)idx * 2UL];
            hi[j] = elements[(ulong)idx * 2UL + 1UL];
        }
        LOADS_ISSUED();
#pragma unroll
        for (uint j = 0; j < AUTOLYKOS_LOAD_GROUP; ++j) {
            const ulong a0 = (ulong)lo[j].x | ((ulong)lo[j].y << 32);
            const ulong a1 = (ulong)lo[j].z | ((ulong)lo[j].w << 32);
            const ulong a2 = (ulong)hi[j].x | ((ulong)hi[j].y << 32);
            const ulong a3 = (ulong)hi[j].z | ((ulong)hi[j].w << 32);
            ulong t0 = s0 + a0;
            ulong c = t0 < a0 ? 1UL : 0UL;
            s0 = t0;
            ulong t1 = s1 + a1;
            ulong c1 = t1 < a1 ? 1UL : 0UL;
            t1 += c;
            c1 += t1 < c ? 1UL : 0UL;
            s1 = t1;
            ulong t2 = s2 + a2;
            ulong c2 = t2 < a2 ? 1UL : 0UL;
            t2 += c1;
            c2 += t2 < c1 ? 1UL : 0UL;
            s2 = t2;
            s3 = s3 + a3 + c2;
        }
        LOADS_ISSUED();
    }

    blake2b256_init(h);
    m[0] = bswap64(s3);
    m[1] = bswap64(s2);
    m[2] = bswap64(s1);
    m[3] = bswap64(s0);
    for (uint w = 4; w < 16u; ++w) m[w] = 0UL;
    blake2b_compress(h, m, 32UL, 1);

    ulong h3 = bswap64(h[0]), h2 = bswap64(h[1]), h1 = bswap64(h[2]), h0 = bswap64(h[3]);
    ulong t3 = params[7], t2 = params[6], t1 = params[5], t0 = params[4];
    int below = h3 < t3 || (h3 == t3 && (h2 < t2 || (h2 == t2 && (h1 < t1 || (h1 == t1 && h0 < t0)))));
    if (below) {
        atomic_xchg(&results[1u + (gid % AUTOLYKOS_RESULT_SLOTS)], gid + 1u);
        atomic_inc(&results[0]);
    }
}
)CLC";

}
