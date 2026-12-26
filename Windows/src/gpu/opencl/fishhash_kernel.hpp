#pragma once

namespace floppa {

inline constexpr unsigned kFishHashResultSlots = 1024;
inline constexpr unsigned kFishHashResultsCanary = 0x5AFEC0DEu;

inline constexpr const char* kFishHashKernelSource = R"CLC(
#define FISHHASH_RESULT_SLOTS 1024u
#define FNV_PRIME 0x01000193u
#define LIGHT_ITEMS 1179641u
#define DATASET_ITEMS 37748717u
#define DATASET_RECIPROCAL 3817750629UL

inline uint fnv1(uint u, uint v) { return (u * FNV_PRIME) ^ v; }

inline uint mod_items(uint x) {
    uint q = (uint)(((ulong)x * DATASET_RECIPROCAL) >> 57);
    uint r = x - q * DATASET_ITEMS;
    return r >= DATASET_ITEMS ? r - DATASET_ITEMS : r;
}

inline ulong rotl64(ulong x, uint c) { return (x << c) | (x >> (64u - c)); }

__constant ulong keccakf1600_rndc[24] = {
    0x0000000000000001UL, 0x0000000000008082UL, 0x800000000000808aUL, 0x8000000080008000UL,
    0x000000000000808bUL, 0x0000000080000001UL, 0x8000000080008081UL, 0x8000000000008009UL,
    0x000000000000008aUL, 0x0000000000000088UL, 0x0000000080008009UL, 0x000000008000000aUL,
    0x000000008000808bUL, 0x800000000000008bUL, 0x8000000000008089UL, 0x8000000000008003UL,
    0x8000000000008002UL, 0x8000000000000080UL, 0x000000000000800aUL, 0x800000008000000aUL,
    0x8000000080008081UL, 0x8000000000008080UL, 0x0000000080000001UL, 0x8000000080008008UL,
};
__constant uint keccakf_rho[24] = {1u, 3u, 6u, 10u, 15u, 21u, 28u, 36u, 45u, 55u, 2u, 14u,
                                   27u, 41u, 56u, 8u, 25u, 43u, 62u, 18u, 39u, 61u, 20u, 44u};
__constant uint keccakf_pi[24] = {10u, 7u, 11u, 17u, 18u, 3u, 5u, 16u, 8u, 21u, 24u, 4u,
                                  15u, 23u, 19u, 13u, 12u, 2u, 20u, 14u, 22u, 9u, 6u, 1u};

void keccak_f1600(ulong st[25]) {
    for (uint round = 0u; round < 24u; ++round) {
        ulong c[5];
        for (int i = 0; i < 5; ++i) c[i] = st[i] ^ st[i + 5] ^ st[i + 10] ^ st[i + 15] ^ st[i + 20];
        for (int i = 0; i < 5; ++i) {
            ulong d = c[(i + 4) % 5] ^ rotl64(c[(i + 1) % 5], 1u);
            for (int j = 0; j < 25; j += 5) st[j + i] ^= d;
        }
        ulong t = st[1];
        for (int i = 0; i < 24; ++i) {
            uint j = keccakf_pi[i];
            ulong tmp = st[j];
            st[j] = rotl64(t, keccakf_rho[i]);
            t = tmp;
        }
        for (int j = 0; j < 25; j += 5) {
            ulong a0 = st[j], a1 = st[j + 1], a2 = st[j + 2], a3 = st[j + 3], a4 = st[j + 4];
            st[j] = a0 ^ (~a1 & a2);
            st[j + 1] = a1 ^ (~a2 & a3);
            st[j + 2] = a2 ^ (~a3 & a4);
            st[j + 3] = a3 ^ (~a4 & a0);
            st[j + 4] = a4 ^ (~a0 & a1);
        }
        st[0] ^= keccakf1600_rndc[round];
    }
}

void keccak512_inplace(uint mix[16]) {
    ulong state[25];
    for (uint i = 0u; i < 8u; ++i) state[i] = ((ulong)mix[2u * i + 1u] << 32) | (ulong)mix[2u * i];
    for (uint i = 8u; i < 25u; ++i) state[i] = 0UL;
    state[8] ^= 0x8000000000000001UL;
    keccak_f1600(state);
    for (uint i = 0u; i < 8u; ++i) {
        mix[2u * i] = (uint)state[i];
        mix[2u * i + 1u] = (uint)(state[i] >> 32);
    }
}

void item_half(__global const uint* cache, uint seed, uint out[16]) {
    uint base = (seed % LIGHT_ITEMS) * 16u;
    for (uint w = 0u; w < 16u; ++w) out[w] = cache[base + w];
    out[0] ^= seed;
    keccak512_inplace(out);
    for (uint round = 0u; round < 512u; ++round) {
        uint t = fnv1(seed ^ round, out[round % 16u]);
        uint parent = (t % LIGHT_ITEMS) * 16u;
        for (uint w = 0u; w < 16u; ++w) out[w] = fnv1(out[w], cache[parent + w]);
    }
    keccak512_inplace(out);
}

__kernel void fishhash_dataset(__global uint* dataset, __global const uint* cache, uint start, uint count) {
    uint gid = (uint)get_global_id(0);
    if (gid >= count) return;
    uint index = start + gid;
    uint part[16];
    ulong base = (ulong)index * 32UL;
    item_half(cache, index * 2u, part);
    for (uint w = 0u; w < 16u; ++w) dataset[base + w] = part[w];
    item_half(cache, index * 2u + 1u, part);
    for (uint w = 0u; w < 16u; ++w) dataset[base + 16UL + w] = part[w];
}

__constant uint blake3_iv[8] = {0x6A09E667u, 0xBB67AE85u, 0x3C6EF372u, 0xA54FF53Au,
                                0x510E527Fu, 0x9B05688Cu, 0x1F83D9ABu, 0x5BE0CD19u};
__constant uchar blake3_permutation[16] = {2, 6, 3, 10, 7, 0, 4, 13, 1, 11, 12, 5, 9, 14, 15, 8};

inline uint rotr32(uint x, uint n) { return (x >> n) | (x << (32u - n)); }

#define B3_G(a, b, c, d, x, y)        \
    do {                              \
        s[a] = s[a] + s[b] + (x);     \
        s[d] = rotr32(s[d] ^ s[a], 16u); \
        s[c] = s[c] + s[d];           \
        s[b] = rotr32(s[b] ^ s[c], 12u); \
        s[a] = s[a] + s[b] + (y);     \
        s[d] = rotr32(s[d] ^ s[a], 8u);  \
        s[c] = s[c] + s[d];           \
        s[b] = rotr32(s[b] ^ s[c], 7u);  \
    } while (0)

void blake3_compress(const uint cv[8], const uint block[16], uint block_len, uint flags, uint out[16]) {
    uint m[16];
    for (uint i = 0u; i < 16u; ++i) m[i] = block[i];
    uint s[16] = {cv[0], cv[1], cv[2], cv[3], cv[4], cv[5], cv[6], cv[7],
                  blake3_iv[0], blake3_iv[1], blake3_iv[2], blake3_iv[3], 0u, 0u, block_len, flags};
    for (uint round = 0u; round < 7u; ++round) {
        B3_G(0, 4, 8, 12, m[0], m[1]);
        B3_G(1, 5, 9, 13, m[2], m[3]);
        B3_G(2, 6, 10, 14, m[4], m[5]);
        B3_G(3, 7, 11, 15, m[6], m[7]);
        B3_G(0, 5, 10, 15, m[8], m[9]);
        B3_G(1, 6, 11, 12, m[10], m[11]);
        B3_G(2, 7, 8, 13, m[12], m[13]);
        B3_G(3, 4, 9, 14, m[14], m[15]);
        uint permuted[16];
        for (uint i = 0u; i < 16u; ++i) permuted[i] = m[blake3_permutation[i]];
        for (uint i = 0u; i < 16u; ++i) m[i] = permuted[i];
    }
    for (uint i = 0u; i < 8u; ++i) {
        out[i] = s[i] ^ s[i + 8u];
        out[i + 8u] = s[i + 8u] ^ cv[i];
    }
}

#if defined(__has_builtin)
#if __has_builtin(__builtin_amdgcn_sched_barrier)
#define LOADS_ISSUED() __builtin_amdgcn_sched_barrier(0)
#endif
#endif
#ifndef LOADS_ISSUED
#define LOADS_ISSUED()
#endif

inline ulong bswap64(ulong x) {
    return ((x & 0xffUL) << 56) | ((x & 0xff00UL) << 40) | ((x & 0xff0000UL) << 24) | ((x & 0xff000000UL) << 8) |
           ((x >> 8) & 0xff000000UL) | ((x >> 24) & 0xff0000UL) | ((x >> 40) & 0xff00UL) | (x >> 56);
}

inline uint bswap32(uint x) {
    return (x >> 24) | ((x >> 8) & 0x0000ff00u) | ((x << 8) & 0x00ff0000u) | (x << 24);
}

__kernel void fishhash_search(__global uint* results, __constant uint* params, __global const uint* dataset,
                              ulong base_nonce, uint count) {
    uint gid = (uint)get_global_id(0);
    if (gid >= count) return;
    ulong nonce = base_nonce + (ulong)gid;

    uint cv[8];
    uint block[16];
    for (uint i = 0u; i < 8u; ++i) cv[i] = params[i];
    for (uint i = 0u; i < 16u; ++i) block[i] = params[8u + i];
    block[11] = bswap32((uint)(nonce >> 32));
    block[12] = bswap32((uint)nonce);
    uint seed[16];
    blake3_compress(cv, block, 52u, 2u | 8u, seed);

    uint cv2[8];
    {
        uint first_out[16];
        uint iv[8];
        for (uint i = 0u; i < 8u; ++i) iv[i] = blake3_iv[i];
        blake3_compress(iv, seed, 64u, 1u, first_out);
        for (uint i = 0u; i < 8u; ++i) cv2[i] = first_out[i];
    }

    uint mix[32];
    for (uint i = 0u; i < 16u; ++i) {
        mix[i] = seed[i];
        mix[16u + i] = seed[i];
    }
    __global const uint4* items = (__global const uint4*)dataset;
    for (uint r = 0u; r < 32u; ++r) {
        const ulong b0 = (ulong)mod_items(mix[0]) * 8UL;
        const ulong b1 = (ulong)mod_items(mix[4]) * 8UL;
        const ulong b2 = (ulong)mod_items(mix[8]) * 8UL;
        uint4 d0[8], d1[8], d2[8];
#pragma unroll
        for (uint c = 0u; c < 8u; ++c) {
            d1[c] = items[b1 + c];
            d2[c] = items[b2 + c];
            d0[c] = items[b0 + c];
        }
        LOADS_ISSUED();
#pragma unroll
        for (uint c = 0u; c < 8u; ++c) {
            const uint4 m = (uint4)(mix[4u * c], mix[4u * c + 1u], mix[4u * c + 2u], mix[4u * c + 3u]);
            const uint4 f1 = (m * FNV_PRIME) ^ d1[c];
            const uint4 f2 = m ^ d2[c];
            const ulong lo = ((ulong)d0[c].x | ((ulong)d0[c].y << 32)) * ((ulong)f1.x | ((ulong)f1.y << 32)) +
                             ((ulong)f2.x | ((ulong)f2.y << 32));
            const ulong hi = ((ulong)d0[c].z | ((ulong)d0[c].w << 32)) * ((ulong)f1.z | ((ulong)f1.w << 32)) +
                             ((ulong)f2.z | ((ulong)f2.w << 32));
            mix[4u * c] = (uint)lo;
            mix[4u * c + 1u] = (uint)(lo >> 32);
            mix[4u * c + 2u] = (uint)hi;
            mix[4u * c + 3u] = (uint)(hi >> 32);
        }
    }
    uint final_block[16];
    for (uint i = 0u; i < 32u; i += 4u)
        final_block[i / 4u] = fnv1(fnv1(fnv1(mix[i], mix[i + 1u]), mix[i + 2u]), mix[i + 3u]);
    for (uint i = 8u; i < 16u; ++i) final_block[i] = 0u;

    uint out[16];
    blake3_compress(cv2, final_block, 32u, 2u | 8u, out);

    ulong h3 = bswap64((ulong)out[0] | ((ulong)out[1] << 32));
    ulong h2 = bswap64((ulong)out[2] | ((ulong)out[3] << 32));
    ulong h1 = bswap64((ulong)out[4] | ((ulong)out[5] << 32));
    ulong h0 = bswap64((ulong)out[6] | ((ulong)out[7] << 32));
    ulong t0 = (ulong)params[24] | ((ulong)params[25] << 32);
    ulong t1 = (ulong)params[26] | ((ulong)params[27] << 32);
    ulong t2 = (ulong)params[28] | ((ulong)params[29] << 32);
    ulong t3 = (ulong)params[30] | ((ulong)params[31] << 32);
    int meets = h3 < t3 || (h3 == t3 && (h2 < t2 || (h2 == t2 && (h1 < t1 || (h1 == t1 && h0 <= t0)))));
    if (meets) {
        atomic_xchg(&results[1u + (gid % FISHHASH_RESULT_SLOTS)], gid + 1u);
        atomic_inc(&results[0]);
    }
}
)CLC";

}
