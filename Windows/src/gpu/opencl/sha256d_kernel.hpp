#pragma once

namespace floppa {

inline constexpr unsigned kSha256dResultSlots = 1024;
inline constexpr unsigned kSha256dResultsCanary = 0x5AFEC0DEu;
inline constexpr unsigned kSha256dParamWords = 19;
inline constexpr unsigned kSha256dWorkgroup = 256;

inline constexpr const char* kSha256dKernelSource = R"CLC(
#define SHA256D_RESULT_SLOTS 1024u

#define ROTR(x, n) rotate((uint)(x), (uint)(32 - (n)))
#define BIG_S0(x) (ROTR(x, 2) ^ ROTR(x, 13) ^ ROTR(x, 22))
#define BIG_S1(x) (ROTR(x, 6) ^ ROTR(x, 11) ^ ROTR(x, 25))
#define SMALL_S0(x) (ROTR(x, 7) ^ ROTR(x, 18) ^ ((x) >> 3))
#define SMALL_S1(x) (ROTR(x, 17) ^ ROTR(x, 19) ^ ((x) >> 10))
#define CH(x, y, z) bitselect((z), (y), (x))
#define MAJ(x, y, z) bitselect((x), (y), ((x) ^ (z)))

__constant uint K256[64] = {
    0x428a2f98u, 0x71374491u, 0xb5c0fbcfu, 0xe9b5dba5u, 0x3956c25bu, 0x59f111f1u, 0x923f82a4u, 0xab1c5ed5u,
    0xd807aa98u, 0x12835b01u, 0x243185beu, 0x550c7dc3u, 0x72be5d74u, 0x80deb1feu, 0x9bdc06a7u, 0xc19bf174u,
    0xe49b69c1u, 0xefbe4786u, 0x0fc19dc6u, 0x240ca1ccu, 0x2de92c6fu, 0x4a7484aau, 0x5cb0a9dcu, 0x76f988dau,
    0x983e5152u, 0xa831c66du, 0xb00327c8u, 0xbf597fc7u, 0xc6e00bf3u, 0xd5a79147u, 0x06ca6351u, 0x14292967u,
    0x27b70a85u, 0x2e1b2138u, 0x4d2c6dfcu, 0x53380d13u, 0x650a7354u, 0x766a0abbu, 0x81c2c92eu, 0x92722c85u,
    0xa2bfe8a1u, 0xa81a664bu, 0xc24b8b70u, 0xc76c51a3u, 0xd192e819u, 0xd6990624u, 0xf40e3585u, 0x106aa070u,
    0x19a4c116u, 0x1e376c08u, 0x2748774cu, 0x34b0bcb5u, 0x391c0cb3u, 0x4ed8aa4au, 0x5b9cca4fu, 0x682e6ff3u,
    0x748f82eeu, 0x78a5636fu, 0x84c87814u, 0x8cc70208u, 0x90befffau, 0xa4506cebu, 0xbef9a3f7u, 0xc67178f2u,
};

inline uint bswap32(uint x) { return (x << 24) | ((x << 8) & 0x00FF0000u) | ((x >> 8) & 0x0000FF00u) | (x >> 24); }

void sha256_rounds(const uint init[8], uint w[16], const uint rounds, uint out[8]) {
    uint a = init[0], b = init[1], c = init[2], d = init[3], e = init[4], f = init[5], g = init[6], h = init[7];
#pragma unroll
    for (uint i = 0; i < 64u; ++i) {
        if (i == rounds) break;
        uint wi;
        if (i < 16u) {
            wi = w[i];
        } else {
            wi = w[i & 15u] + SMALL_S0(w[(i + 1u) & 15u]) + w[(i + 9u) & 15u] + SMALL_S1(w[(i + 14u) & 15u]);
            w[i & 15u] = wi;
        }
        const uint t1 = h + BIG_S1(e) + CH(e, f, g) + K256[i] + wi;
        const uint t2 = BIG_S0(a) + MAJ(a, b, c);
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

#define SHA256_IV0 0x6a09e667u
#define SHA256_IV1 0xbb67ae85u
#define SHA256_IV2 0x3c6ef372u
#define SHA256_IV3 0xa54ff53au
#define SHA256_IV4 0x510e527fu
#define SHA256_IV5 0x9b05688cu
#define SHA256_IV6 0x1f83d9abu
#define SHA256_IV7 0x5be0cd19u

void sha256d_first(__constant uint* params, uint nonce, uint digest[8]) {
    uint w[16];
    w[0] = params[8];
    w[1] = params[9];
    w[2] = params[10];
    w[3] = bswap32(nonce);
    w[4] = 0x80000000u;
#pragma unroll
    for (int i = 5; i < 15; ++i) w[i] = 0u;
    w[15] = 640u;
    uint init[8];
#pragma unroll
    for (int i = 0; i < 8; ++i) init[i] = params[i];
    uint r[8];
    sha256_rounds(init, w, 64u, r);
#pragma unroll
    for (int i = 0; i < 8; ++i) digest[i] = init[i] + r[i];
}

void sha256d_second_words(const uint digest[8], uint hash[8]) {
    uint w[16];
#pragma unroll
    for (int i = 0; i < 8; ++i) w[i] = digest[i];
    w[8] = 0x80000000u;
#pragma unroll
    for (int i = 9; i < 15; ++i) w[i] = 0u;
    w[15] = 256u;
    uint init[8] = {SHA256_IV0, SHA256_IV1, SHA256_IV2, SHA256_IV3, SHA256_IV4, SHA256_IV5, SHA256_IV6, SHA256_IV7};
    uint r[8];
    sha256_rounds(init, w, 64u, r);
#pragma unroll
    for (int i = 0; i < 8; ++i) hash[i] = init[i] + r[i];
}

uint sha256d_second_top(const uint digest[8]) {
    uint w[16];
#pragma unroll
    for (int i = 0; i < 8; ++i) w[i] = digest[i];
    w[8] = 0x80000000u;
#pragma unroll
    for (int i = 9; i < 15; ++i) w[i] = 0u;
    w[15] = 256u;
    uint init[8] = {SHA256_IV0, SHA256_IV1, SHA256_IV2, SHA256_IV3, SHA256_IV4, SHA256_IV5, SHA256_IV6, SHA256_IV7};
    uint r[8];
    sha256_rounds(init, w, 61u, r);
    return bswap32(SHA256_IV7 + r[4]);
}

__kernel void sha256d_search(__global uint* results, __constant uint* params, uint first, uint count) {
    const uint gid = (uint)get_global_id(0);
    if (gid >= count) return;
    const uint nonce = first + gid;
    uint digest[8];
    sha256d_first(params, nonce, digest);
    const uint top = sha256d_second_top(digest);
    const uint limit = params[11];
    if (top > limit) return;
    uint hash[8];
    sha256d_second_words(digest, hash);
    int meets = 1;
    for (int k = 0; k < 8; ++k) {
        const uint value = bswap32(hash[7 - k]);
        const uint bound = params[11 + k];
        if (value != bound) {
            meets = value < bound;
            break;
        }
    }
    if (meets) {
        atomic_xchg(&results[1u + (gid % SHA256D_RESULT_SLOTS)], gid + 1u);
        atomic_inc(&results[0]);
    }
}

__kernel void sha256d_hashes(__global uint* out, __constant uint* params, uint first, uint count) {
    const uint gid = (uint)get_global_id(0);
    if (gid >= count) return;
    uint digest[8];
    sha256d_first(params, first + gid, digest);
    uint hash[8];
    sha256d_second_words(digest, hash);
#pragma unroll
    for (int i = 0; i < 8; ++i) out[8u * gid + (uint)i] = hash[i];
}
)CLC";

}
