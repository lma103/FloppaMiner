#pragma once

namespace floppa {

inline constexpr unsigned kKHeavyHashResultSlots = 1024;
inline constexpr unsigned kKHeavyHashResultsCanary = 0x5AFEC0DEu;

inline constexpr const char* kKHeavyHashKernelSource = R"CLC(
#define KH_RESULT_SLOTS 1024u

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

void kheavyhash_one(__constant ulong* pow_state, __constant ulong* heavy_state, __constant uchar* matrix, ulong nonce,
                    ulong out[4]) {
    ulong st[25];
    for (int i = 0; i < 25; ++i) st[i] = pow_state[i];
    st[9] ^= nonce;
    keccak_f1600(st);
    uchar hb[32];
    uchar vec[64];
    for (int w = 0; w < 4; ++w)
        for (int b = 0; b < 8; ++b) hb[8 * w + b] = (uchar)(st[w] >> (8 * b));
    for (int i = 0; i < 32; ++i) {
        vec[2 * i] = hb[i] >> 4;
        vec[2 * i + 1] = hb[i] & 15;
    }
    uchar product[32];
    for (int i = 0; i < 32; ++i) {
        uint sum1 = 0u;
        uint sum2 = 0u;
        for (int j = 0; j < 64; ++j) {
            sum1 += (uint)matrix[(2 * i) * 64 + j] * (uint)vec[j];
            sum2 += (uint)matrix[(2 * i + 1) * 64 + j] * (uint)vec[j];
        }
        product[i] = (uchar)((((sum1 >> 10) << 4) | (sum2 >> 10)) ^ (uint)hb[i]);
    }
    ulong hs[25];
    for (int i = 0; i < 25; ++i) hs[i] = heavy_state[i];
    for (int w = 0; w < 4; ++w) {
        ulong v = 0UL;
        for (int b = 0; b < 8; ++b) v |= (ulong)product[8 * w + b] << (8 * b);
        hs[w] ^= v;
    }
    keccak_f1600(hs);
    for (int w = 0; w < 4; ++w) out[w] = hs[w];
}

__kernel void kheavyhash_search(__global uint* results, __constant ulong* pow_state, __constant ulong* heavy_state,
                                __constant uchar* matrix, __constant ulong* target, ulong base, uint count) {
    uint gid = (uint)get_global_id(0);
    if (gid >= count) return;
    ulong h[4];
    kheavyhash_one(pow_state, heavy_state, matrix, base + (ulong)gid, h);
    int meets = 1;
    for (int k = 0; k < 4; ++k) {
        ulong value = h[3 - k];
        ulong limit = target[k];
        if (value != limit) {
            meets = value < limit;
            break;
        }
    }
    if (meets) {
        atomic_xchg(&results[1u + (gid % KH_RESULT_SLOTS)], gid + 1u);
        atomic_inc(&results[0]);
    }
}

__kernel void kheavyhash_hashes(__global ulong* out, __constant ulong* pow_state, __constant ulong* heavy_state,
                                __constant uchar* matrix, ulong base, uint count) {
    uint gid = (uint)get_global_id(0);
    if (gid >= count) return;
    ulong h[4];
    kheavyhash_one(pow_state, heavy_state, matrix, base + (ulong)gid, h);
    for (int w = 0; w < 4; ++w) out[4u * gid + (uint)w] = h[w];
}
)CLC";

}
