#pragma once

namespace floppa {

inline constexpr unsigned kNexaPowResultSlots = 1024;
inline constexpr unsigned kNexaPowResultsCanary = 0x5AFEC0DEu;

inline constexpr const char* kNexaPowKernelSource = R"CLC(
#define NEXA_RESULT_SLOTS 1024u

__constant uint sha256_k[64] = {
    0x428a2f98u, 0x71374491u, 0xb5c0fbcfu, 0xe9b5dba5u, 0x3956c25bu, 0x59f111f1u, 0x923f82a4u, 0xab1c5ed5u,
    0xd807aa98u, 0x12835b01u, 0x243185beu, 0x550c7dc3u, 0x72be5d74u, 0x80deb1feu, 0x9bdc06a7u, 0xc19bf174u,
    0xe49b69c1u, 0xefbe4786u, 0x0fc19dc6u, 0x240ca1ccu, 0x2de92c6fu, 0x4a7484aau, 0x5cb0a9dcu, 0x76f988dau,
    0x983e5152u, 0xa831c66du, 0xb00327c8u, 0xbf597fc7u, 0xc6e00bf3u, 0xd5a79147u, 0x06ca6351u, 0x14292967u,
    0x27b70a85u, 0x2e1b2138u, 0x4d2c6dfcu, 0x53380d13u, 0x650a7354u, 0x766a0abbu, 0x81c2c92eu, 0x92722c85u,
    0xa2bfe8a1u, 0xa81a664bu, 0xc24b8b70u, 0xc76c51a3u, 0xd192e819u, 0xd6990624u, 0xf40e3585u, 0x106aa070u,
    0x19a4c116u, 0x1e376c08u, 0x2748774cu, 0x34b0bcb5u, 0x391c0cb3u, 0x4ed8aa4au, 0x5b9cca4fu, 0x682e6ff3u,
    0x748f82eeu, 0x78a5636fu, 0x84c87814u, 0x8cc70208u, 0x90befffau, 0xa4506cebu, 0xbef9a3f7u, 0xc67178f2u,
};

inline uint rotr32(uint x, uint n) { return rotate(x, 32u - n); }

inline void sha256_iv(uint h[8]) {
    h[0] = 0x6a09e667u; h[1] = 0xbb67ae85u; h[2] = 0x3c6ef372u; h[3] = 0xa54ff53au;
    h[4] = 0x510e527fu; h[5] = 0x9b05688cu; h[6] = 0x1f83d9abu; h[7] = 0x5be0cd19u;
}

void sha256_compress_w(uint h[8], const uint in[16]) {
    uint w[16];
#pragma unroll
    for (uint i = 0u; i < 16u; ++i) w[i] = in[i];
    uint a = h[0], b = h[1], c = h[2], d = h[3], e = h[4], f = h[5], g = h[6], hh = h[7];
    for (uint r = 0u; r < 64u; r += 16u) {
#pragma unroll
        for (uint j = 0u; j < 16u; ++j) {
            if (r != 0u) {
                const uint x = w[(j + 1u) & 15u];
                const uint y = w[(j + 14u) & 15u];
                const uint s0 = rotr32(x, 7u) ^ rotr32(x, 18u) ^ (x >> 3);
                const uint s1 = rotr32(y, 17u) ^ rotr32(y, 19u) ^ (y >> 10);
                w[j] += s0 + w[(j + 9u) & 15u] + s1;
            }
            const uint t1 = hh + (rotr32(e, 6u) ^ rotr32(e, 11u) ^ rotr32(e, 25u)) + bitselect(g, f, e) + sha256_k[r + j] + w[j];
            const uint t2 = (rotr32(a, 2u) ^ rotr32(a, 13u) ^ rotr32(a, 22u)) + bitselect(b, a, c ^ b);
            hh = g; g = f; f = e; e = d + t1; d = c; c = b; b = a; a = t1 + t2;
        }
    }
    h[0] += a; h[1] += b; h[2] += c; h[3] += d; h[4] += e; h[5] += f; h[6] += g; h[7] += hh;
}

void sha256_32w(const uint in[8], uint out[8]) {
    uint m[16];
#pragma unroll
    for (uint i = 0u; i < 8u; ++i) m[i] = in[i];
    m[8] = 0x80000000u;
#pragma unroll
    for (uint i = 9u; i < 15u; ++i) m[i] = 0u;
    m[15] = 256u;
    sha256_iv(out);
    sha256_compress_w(out, m);
}

void sha256_64w(const uint in[16], uint out[8]) {
    uint m[16];
    sha256_iv(out);
    sha256_compress_w(out, in);
    m[0] = 0x80000000u;
#pragma unroll
    for (uint i = 1u; i < 15u; ++i) m[i] = 0u;
    m[15] = 512u;
    sha256_compress_w(out, m);
}

inline uint shifted_word(uint previous, uint current) { return (previous << 24) | (current >> 8); }

void sha256_97w(const uint a[8], uint lead, const uint b[8], const uint c[8], uint out[8]) {
    uint m[16];
#pragma unroll
    for (uint i = 0u; i < 8u; ++i) m[i] = a[i];
    m[8] = (lead << 24) | (b[0] >> 8);
#pragma unroll
    for (uint i = 1u; i < 8u; ++i) m[8u + i] = shifted_word(b[i - 1u], b[i]);
    sha256_iv(out);
    sha256_compress_w(out, m);
    m[0] = shifted_word(b[7], c[0]);
#pragma unroll
    for (uint i = 1u; i < 8u; ++i) m[i] = shifted_word(c[i - 1u], c[i]);
    m[8] = (c[7] << 24) | 0x00800000u;
#pragma unroll
    for (uint i = 9u; i < 15u; ++i) m[i] = 0u;
    m[15] = 97u * 8u;
    sha256_compress_w(out, m);
}

void hmac_pads(const uint key[8], uint inner[8], uint outer[8]) {
    uint m[16];
#pragma unroll
    for (uint i = 0u; i < 16u; ++i) m[i] = (i < 8u ? key[i] : 0u) ^ 0x36363636u;
    sha256_iv(inner);
    sha256_compress_w(inner, m);
#pragma unroll
    for (uint i = 0u; i < 16u; ++i) m[i] = (i < 8u ? key[i] : 0u) ^ 0x5c5c5c5cu;
    sha256_iv(outer);
    sha256_compress_w(outer, m);
}

void hmac_finish(uint outer[8], const uint inner[8], uint out[8]) {
    uint m[16];
#pragma unroll
    for (uint i = 0u; i < 8u; ++i) m[i] = inner[i];
    m[8] = 0x80000000u;
#pragma unroll
    for (uint i = 9u; i < 15u; ++i) m[i] = 0u;
    m[15] = (64u + 32u) * 8u;
    sha256_compress_w(outer, m);
#pragma unroll
    for (uint i = 0u; i < 8u; ++i) out[i] = outer[i];
}

void hmac32(const uint key[8], const uint v[8], uint out[8]) {
    uint inner[8], outer[8], m[16];
    hmac_pads(key, inner, outer);
#pragma unroll
    for (uint i = 0u; i < 8u; ++i) m[i] = v[i];
    m[8] = 0x80000000u;
#pragma unroll
    for (uint i = 9u; i < 15u; ++i) m[i] = 0u;
    m[15] = (64u + 32u) * 8u;
    sha256_compress_w(inner, m);
    hmac_finish(outer, inner, out);
}

#define RFC_ALGO0 0x5363686eu
#define RFC_ALGO1 0x6f72722bu
#define RFC_ALGO2 0x53484132u
#define RFC_ALGO3 0x35362020u

void hmac113(const uint key[8], const uint v[8], uint sep, const uint x[8], const uint y[8], uint out[8]) {
    uint inner[8], outer[8], m[16];
    hmac_pads(key, inner, outer);
#pragma unroll
    for (uint i = 0u; i < 8u; ++i) m[i] = v[i];
    m[8] = (sep << 24) | (x[0] >> 8);
#pragma unroll
    for (uint i = 1u; i < 8u; ++i) m[8u + i] = shifted_word(x[i - 1u], x[i]);
    sha256_compress_w(inner, m);
    m[0] = shifted_word(x[7], y[0]);
#pragma unroll
    for (uint i = 1u; i < 8u; ++i) m[i] = shifted_word(y[i - 1u], y[i]);
    m[8] = shifted_word(y[7], RFC_ALGO0);
    m[9] = shifted_word(RFC_ALGO0, RFC_ALGO1);
    m[10] = shifted_word(RFC_ALGO1, RFC_ALGO2);
    m[11] = shifted_word(RFC_ALGO2, RFC_ALGO3);
    m[12] = (RFC_ALGO3 << 24) | 0x00800000u;
    m[13] = 0u;
    m[14] = 0u;
    m[15] = (64u + 113u) * 8u;
    sha256_compress_w(inner, m);
    hmac_finish(outer, inner, out);
}

void rfc6979_w(const uint key[8], const uint msg[8], uint nonce[8]) {
    uint v[8], k[8];
#pragma unroll
    for (uint i = 0u; i < 8u; ++i) {
        v[i] = 0x01010101u;
        k[i] = 0u;
    }
    hmac113(k, v, 0x00u, key, msg, k);
    hmac32(k, v, v);
    hmac113(k, v, 0x01u, key, msg, k);
    hmac32(k, v, v);
    hmac32(k, v, nonce);
}

inline void words_to_limbs(const uint w[8], ulong r[4]) {
    r[3] = ((ulong)w[0] << 32) | (ulong)w[1];
    r[2] = ((ulong)w[2] << 32) | (ulong)w[3];
    r[1] = ((ulong)w[4] << 32) | (ulong)w[5];
    r[0] = ((ulong)w[6] << 32) | (ulong)w[7];
}

inline void limbs_to_words(const ulong a[4], uint w[8]) {
    w[0] = (uint)(a[3] >> 32); w[1] = (uint)a[3];
    w[2] = (uint)(a[2] >> 32); w[3] = (uint)a[2];
    w[4] = (uint)(a[1] >> 32); w[5] = (uint)a[1];
    w[6] = (uint)(a[0] >> 32); w[7] = (uint)a[0];
}

inline int u256_is_zero(const ulong a[4]) { return (a[0] | a[1] | a[2] | a[3]) == 0UL; }

int u256_ge(const ulong a[4], const ulong b[4]) {
    for (int i = 3; i >= 0; --i) {
        if (a[i] != b[i]) return a[i] > b[i];
    }
    return 1;
}

ulong u256_add(ulong r[4], const ulong a[4], const ulong b[4]) {
    ulong carry = 0UL;
    for (uint i = 0u; i < 4u; ++i) {
        ulong ai = a[i], bi = b[i];
        ulong s = ai + bi;
        ulong c1 = s < ai ? 1UL : 0UL;
        ulong s2 = s + carry;
        ulong c2 = s2 < s ? 1UL : 0UL;
        r[i] = s2;
        carry = c1 | c2;
    }
    return carry;
}

ulong u256_sub(ulong r[4], const ulong a[4], const ulong b[4]) {
    ulong borrow = 0UL;
    for (uint i = 0u; i < 4u; ++i) {
        ulong ai = a[i], bi = b[i];
        ulong d = ai - bi;
        ulong b1 = ai < bi ? 1UL : 0UL;
        ulong d2 = d - borrow;
        ulong b2 = d < borrow ? 1UL : 0UL;
        r[i] = d2;
        borrow = b1 | b2;
    }
    return borrow;
}

void u256_mul512(ulong t[8], const ulong a[4], const ulong b[4]) {
    for (uint i = 0u; i < 8u; ++i) t[i] = 0UL;
    for (uint i = 0u; i < 4u; ++i) {
        ulong carry = 0UL;
        for (uint j = 0u; j < 4u; ++j) {
            ulong lo = a[i] * b[j];
            ulong hi = mul_hi(a[i], b[j]);
            ulong s = t[i + j] + lo;
            ulong c1 = s < lo ? 1UL : 0UL;
            ulong s2 = s + carry;
            ulong c2 = s2 < carry ? 1UL : 0UL;
            t[i + j] = s2;
            carry = hi + c1 + c2;
        }
        t[i + 4u] = carry;
    }
}

__constant ulong FE_P[4] = {0xFFFFFFFEFFFFFC2FUL, 0xFFFFFFFFFFFFFFFFUL, 0xFFFFFFFFFFFFFFFFUL, 0xFFFFFFFFFFFFFFFFUL};

inline uint bits26(const ulong a[4], uint start) {
    uint w = start / 64u;
    uint off = start % 64u;
    ulong v = a[w] >> off;
    if (off > 38u && w < 3u) v |= a[w + 1u] << (64u - off);
    return (uint)(v & 0x3FFFFFFUL);
}

void fe10_from_u64(uint r[10], const ulong a[4]) {
    for (uint i = 0u; i < 10u; ++i) r[i] = bits26(a, 26u * i);
}

void fe10_to_u64(ulong r[4], const uint a[10]) {
    r[0] = (ulong)a[0] | ((ulong)a[1] << 26) | ((ulong)a[2] << 52);
    r[1] = ((ulong)a[2] >> 12) | ((ulong)a[3] << 14) | ((ulong)a[4] << 40);
    r[2] = ((ulong)a[4] >> 24) | ((ulong)a[5] << 2) | ((ulong)a[6] << 28) | ((ulong)a[7] << 54);
    r[3] = ((ulong)a[7] >> 10) | ((ulong)a[8] << 16) | ((ulong)a[9] << 42);
}

void fe10_copy(uint r[10], const uint a[10]) {
    for (uint i = 0u; i < 10u; ++i) r[i] = a[i];
}

void fe10_normalize(uint r[10]) {
    uint t0 = r[0], t1 = r[1], t2 = r[2], t3 = r[3], t4 = r[4], t5 = r[5], t6 = r[6], t7 = r[7], t8 = r[8], t9 = r[9];
    uint m;
    uint x = t9 >> 22;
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
    x = (t9 >> 22) | (uint)((t9 == 0x03FFFFFu) & (m == 0x3FFFFFFu) & ((t1 + 0x40u + ((t0 + 0x3D1u) >> 26)) > 0x3FFFFFFu));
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

int fe10_normalizes_to_zero_var(const uint r[10]) {
    uint t0, t1, t2, t3, t4, t5, t6, t7, t8, t9;
    uint z0, z1;
    uint x;
    t0 = r[0];
    t9 = r[9];
    x = t9 >> 22;
    t0 += x * 0x3D1u;
    z0 = t0 & 0x3FFFFFFu;
    z1 = z0 ^ 0x3D0u;
    if ((z0 != 0u) & (z1 != 0x3FFFFFFu)) return 0;
    t1 = r[1]; t2 = r[2]; t3 = r[3]; t4 = r[4]; t5 = r[5]; t6 = r[6]; t7 = r[7]; t8 = r[8];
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

void fe10_mul(uint r[10], const uint a[10], const uint b[10]) {
    ulong c, d;
    ulong u0, u1, u2, u3, u4, u5, u6, u7, u8;
    uint t9, t1, t0, t2, t3, t4, t5, t6, t7;
    const uint M = 0x3FFFFFFu, R0 = 0x3D10u, R1 = 0x400u;

    d  = (ulong)a[0] * b[9] + (ulong)a[1] * b[8] + (ulong)a[2] * b[7] + (ulong)a[3] * b[6] + (ulong)a[4] * b[5]
       + (ulong)a[5] * b[4] + (ulong)a[6] * b[3] + (ulong)a[7] * b[2] + (ulong)a[8] * b[1] + (ulong)a[9] * b[0];
    t9 = (uint)(d & M); d >>= 26;
    c  = (ulong)a[0] * b[0];
    d += (ulong)a[1] * b[9] + (ulong)a[2] * b[8] + (ulong)a[3] * b[7] + (ulong)a[4] * b[6] + (ulong)a[5] * b[5]
       + (ulong)a[6] * b[4] + (ulong)a[7] * b[3] + (ulong)a[8] * b[2] + (ulong)a[9] * b[1];
    u0 = d & M; d >>= 26; c += u0 * R0;
    t0 = (uint)(c & M); c >>= 26; c += u0 * R1;
    c += (ulong)a[0] * b[1] + (ulong)a[1] * b[0];
    d += (ulong)a[2] * b[9] + (ulong)a[3] * b[8] + (ulong)a[4] * b[7] + (ulong)a[5] * b[6] + (ulong)a[6] * b[5]
       + (ulong)a[7] * b[4] + (ulong)a[8] * b[3] + (ulong)a[9] * b[2];
    u1 = d & M; d >>= 26; c += u1 * R0;
    t1 = (uint)(c & M); c >>= 26; c += u1 * R1;
    c += (ulong)a[0] * b[2] + (ulong)a[1] * b[1] + (ulong)a[2] * b[0];
    d += (ulong)a[3] * b[9] + (ulong)a[4] * b[8] + (ulong)a[5] * b[7] + (ulong)a[6] * b[6] + (ulong)a[7] * b[5]
       + (ulong)a[8] * b[4] + (ulong)a[9] * b[3];
    u2 = d & M; d >>= 26; c += u2 * R0;
    t2 = (uint)(c & M); c >>= 26; c += u2 * R1;
    c += (ulong)a[0] * b[3] + (ulong)a[1] * b[2] + (ulong)a[2] * b[1] + (ulong)a[3] * b[0];
    d += (ulong)a[4] * b[9] + (ulong)a[5] * b[8] + (ulong)a[6] * b[7] + (ulong)a[7] * b[6] + (ulong)a[8] * b[5]
       + (ulong)a[9] * b[4];
    u3 = d & M; d >>= 26; c += u3 * R0;
    t3 = (uint)(c & M); c >>= 26; c += u3 * R1;
    c += (ulong)a[0] * b[4] + (ulong)a[1] * b[3] + (ulong)a[2] * b[2] + (ulong)a[3] * b[1] + (ulong)a[4] * b[0];
    d += (ulong)a[5] * b[9] + (ulong)a[6] * b[8] + (ulong)a[7] * b[7] + (ulong)a[8] * b[6] + (ulong)a[9] * b[5];
    u4 = d & M; d >>= 26; c += u4 * R0;
    t4 = (uint)(c & M); c >>= 26; c += u4 * R1;
    c += (ulong)a[0] * b[5] + (ulong)a[1] * b[4] + (ulong)a[2] * b[3] + (ulong)a[3] * b[2] + (ulong)a[4] * b[1]
       + (ulong)a[5] * b[0];
    d += (ulong)a[6] * b[9] + (ulong)a[7] * b[8] + (ulong)a[8] * b[7] + (ulong)a[9] * b[6];
    u5 = d & M; d >>= 26; c += u5 * R0;
    t5 = (uint)(c & M); c >>= 26; c += u5 * R1;
    c += (ulong)a[0] * b[6] + (ulong)a[1] * b[5] + (ulong)a[2] * b[4] + (ulong)a[3] * b[3] + (ulong)a[4] * b[2]
       + (ulong)a[5] * b[1] + (ulong)a[6] * b[0];
    d += (ulong)a[7] * b[9] + (ulong)a[8] * b[8] + (ulong)a[9] * b[7];
    u6 = d & M; d >>= 26; c += u6 * R0;
    t6 = (uint)(c & M); c >>= 26; c += u6 * R1;
    c += (ulong)a[0] * b[7] + (ulong)a[1] * b[6] + (ulong)a[2] * b[5] + (ulong)a[3] * b[4] + (ulong)a[4] * b[3]
       + (ulong)a[5] * b[2] + (ulong)a[6] * b[1] + (ulong)a[7] * b[0];
    d += (ulong)a[8] * b[9] + (ulong)a[9] * b[8];
    u7 = d & M; d >>= 26; c += u7 * R0;
    t7 = (uint)(c & M); c >>= 26; c += u7 * R1;
    c += (ulong)a[0] * b[8] + (ulong)a[1] * b[7] + (ulong)a[2] * b[6] + (ulong)a[3] * b[5] + (ulong)a[4] * b[4]
       + (ulong)a[5] * b[3] + (ulong)a[6] * b[2] + (ulong)a[7] * b[1] + (ulong)a[8] * b[0];
    d += (ulong)a[9] * b[9];
    u8 = d & M; d >>= 26; c += u8 * R0;
    r[3] = t3; r[4] = t4; r[5] = t5; r[6] = t6; r[7] = t7;
    r[8] = (uint)(c & M); c >>= 26; c += u8 * R1;
    c += d * R0 + t9;
    r[9] = (uint)(c & (M >> 4)); c >>= 22; c += d * (R1 << 4);
    d = c * (R0 >> 4) + t0;
    r[0] = (uint)(d & M); d >>= 26;
    d += c * (R1 >> 4) + t1;
    r[1] = (uint)(d & M); d >>= 26;
    d += t2;
    r[2] = (uint)d;
}

void fe10_sqr(uint r[10], const uint a[10]) {
    ulong c, d;
    ulong u0, u1, u2, u3, u4, u5, u6, u7, u8;
    uint t9, t0, t1, t2, t3, t4, t5, t6, t7;
    const uint M = 0x3FFFFFFu, R0 = 0x3D10u, R1 = 0x400u;

    d  = (ulong)(a[0] * 2u) * a[9] + (ulong)(a[1] * 2u) * a[8] + (ulong)(a[2] * 2u) * a[7] + (ulong)(a[3] * 2u) * a[6]
       + (ulong)(a[4] * 2u) * a[5];
    t9 = (uint)(d & M); d >>= 26;
    c  = (ulong)a[0] * a[0];
    d += (ulong)(a[1] * 2u) * a[9] + (ulong)(a[2] * 2u) * a[8] + (ulong)(a[3] * 2u) * a[7] + (ulong)(a[4] * 2u) * a[6]
       + (ulong)a[5] * a[5];
    u0 = d & M; d >>= 26; c += u0 * R0;
    t0 = (uint)(c & M); c >>= 26; c += u0 * R1;
    c += (ulong)(a[0] * 2u) * a[1];
    d += (ulong)(a[2] * 2u) * a[9] + (ulong)(a[3] * 2u) * a[8] + (ulong)(a[4] * 2u) * a[7] + (ulong)(a[5] * 2u) * a[6];
    u1 = d & M; d >>= 26; c += u1 * R0;
    t1 = (uint)(c & M); c >>= 26; c += u1 * R1;
    c += (ulong)(a[0] * 2u) * a[2] + (ulong)a[1] * a[1];
    d += (ulong)(a[3] * 2u) * a[9] + (ulong)(a[4] * 2u) * a[8] + (ulong)(a[5] * 2u) * a[7] + (ulong)a[6] * a[6];
    u2 = d & M; d >>= 26; c += u2 * R0;
    t2 = (uint)(c & M); c >>= 26; c += u2 * R1;
    c += (ulong)(a[0] * 2u) * a[3] + (ulong)(a[1] * 2u) * a[2];
    d += (ulong)(a[4] * 2u) * a[9] + (ulong)(a[5] * 2u) * a[8] + (ulong)(a[6] * 2u) * a[7];
    u3 = d & M; d >>= 26; c += u3 * R0;
    t3 = (uint)(c & M); c >>= 26; c += u3 * R1;
    c += (ulong)(a[0] * 2u) * a[4] + (ulong)(a[1] * 2u) * a[3] + (ulong)a[2] * a[2];
    d += (ulong)(a[5] * 2u) * a[9] + (ulong)(a[6] * 2u) * a[8] + (ulong)a[7] * a[7];
    u4 = d & M; d >>= 26; c += u4 * R0;
    t4 = (uint)(c & M); c >>= 26; c += u4 * R1;
    c += (ulong)(a[0] * 2u) * a[5] + (ulong)(a[1] * 2u) * a[4] + (ulong)(a[2] * 2u) * a[3];
    d += (ulong)(a[6] * 2u) * a[9] + (ulong)(a[7] * 2u) * a[8];
    u5 = d & M; d >>= 26; c += u5 * R0;
    t5 = (uint)(c & M); c >>= 26; c += u5 * R1;
    c += (ulong)(a[0] * 2u) * a[6] + (ulong)(a[1] * 2u) * a[5] + (ulong)(a[2] * 2u) * a[4] + (ulong)a[3] * a[3];
    d += (ulong)(a[7] * 2u) * a[9] + (ulong)a[8] * a[8];
    u6 = d & M; d >>= 26; c += u6 * R0;
    t6 = (uint)(c & M); c >>= 26; c += u6 * R1;
    c += (ulong)(a[0] * 2u) * a[7] + (ulong)(a[1] * 2u) * a[6] + (ulong)(a[2] * 2u) * a[5] + (ulong)(a[3] * 2u) * a[4];
    d += (ulong)(a[8] * 2u) * a[9];
    u7 = d & M; d >>= 26; c += u7 * R0;
    t7 = (uint)(c & M); c >>= 26; c += u7 * R1;
    c += (ulong)(a[0] * 2u) * a[8] + (ulong)(a[1] * 2u) * a[7] + (ulong)(a[2] * 2u) * a[6] + (ulong)(a[3] * 2u) * a[5]
       + (ulong)a[4] * a[4];
    d += (ulong)a[9] * a[9];
    u8 = d & M; d >>= 26; c += u8 * R0;
    r[3] = t3; r[4] = t4; r[5] = t5; r[6] = t6; r[7] = t7;
    r[8] = (uint)(c & M); c >>= 26; c += u8 * R1;
    c += d * R0 + t9;
    r[9] = (uint)(c & (M >> 4)); c >>= 22; c += d * (R1 << 4);
    d = c * (R0 >> 4) + t0;
    r[0] = (uint)(d & M); d >>= 26;
    d += c * (R1 >> 4) + t1;
    r[1] = (uint)(d & M); d >>= 26;
    d += t2;
    r[2] = (uint)d;
}

void fe10_add(uint r[10], const uint a[10]) {
    for (uint i = 0u; i < 10u; ++i) r[i] += a[i];
}

void fe10_mul_int(uint r[10], uint k) {
    for (uint i = 0u; i < 10u; ++i) r[i] *= k;
}

void fe10_negate(uint r[10], const uint a[10], uint m) {
    uint k = 2u * (m + 1u);
    r[0] = 0x3FFFC2Fu * k - a[0];
    r[1] = 0x3FFFFBFu * k - a[1];
    for (uint i = 2u; i < 9u; ++i) r[i] = 0x3FFFFFFu * k - a[i];
    r[9] = 0x03FFFFFu * k - a[9];
}

void fe10_half(uint r[10]) {
    uint t0 = r[0], t1 = r[1], t2 = r[2], t3 = r[3], t4 = r[4], t5 = r[5], t6 = r[6], t7 = r[7], t8 = r[8], t9 = r[9];
    uint mask = (0u - (t0 & 1u)) >> 6;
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

void fe10_sqr_n(uint r[10], uint n) {
    for (uint i = 0u; i < n; ++i) fe10_sqr(r, r);
}

void fe10_chain_223(const uint a[10], uint x2[10], uint x3[10], uint x22[10], uint x223[10]) {
    uint x6[10], x9[10], x11[10], x44[10], x88[10], x176[10], x220[10];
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

void fe10_inv(uint r[10], const uint a[10]) {
    uint x2[10], x3[10], x22[10], t[10];
    fe10_chain_223(a, x2, x3, x22, t);
    fe10_sqr_n(t, 23u); fe10_mul(t, t, x22);
    fe10_sqr_n(t, 5u); fe10_mul(t, t, a);
    fe10_sqr_n(t, 3u); fe10_mul(t, t, x2);
    fe10_sqr_n(t, 2u); fe10_mul(r, t, a);
}

int fe_is_quad_chain(const ulong a4[4]) {
    if (u256_is_zero(a4)) return 0;
    uint a[10], x2[10], x3[10], x22[10], t[10], check[10];
    fe10_from_u64(a, a4);
    fe10_chain_223(a, x2, x3, x22, t);
    fe10_sqr_n(t, 23u); fe10_mul(t, t, x22);
    fe10_sqr_n(t, 6u); fe10_mul(t, t, x2);
    fe10_sqr_n(t, 2u);
    fe10_sqr(check, t);
    fe10_normalize(check);
    for (uint i = 0u; i < 10u; ++i)
        if (check[i] != a[i]) return 0;
    return 1;
}

int fe_is_quad(const ulong a_in[4]) {
    if (u256_is_zero(a_in)) return 0;
    ulong a[4], n[4];
    for (uint i = 0u; i < 4u; ++i) {
        a[i] = a_in[i];
        n[i] = FE_P[i];
    }
    int sign = 1;
    for (uint iter = 0u; iter < 1024u; ++iter) {
        if (u256_is_zero(a)) {
            return sign == 1;
        }
        while (a[0] == 0UL) {
            a[0] = a[1];
            a[1] = a[2];
            a[2] = a[3];
            a[3] = 0UL;
        }
        ulong low = a[0] & (~a[0] + 1UL);
        uint tz = 63u - (uint)clz(low);
        if (tz != 0u) {
            uint back = 64u - tz;
            a[0] = (a[0] >> tz) | (a[1] << back);
            a[1] = (a[1] >> tz) | (a[2] << back);
            a[2] = (a[2] >> tz) | (a[3] << back);
            a[3] >>= tz;
            ulong r8 = n[0] & 7UL;
            if ((tz & 1u) != 0u && (r8 == 3UL || r8 == 5UL)) sign = -sign;
        }
        if (!u256_ge(a, n)) {
            for (uint i = 0u; i < 4u; ++i) {
                ulong t = a[i];
                a[i] = n[i];
                n[i] = t;
            }
            if ((a[0] & 3UL) == 3UL && (n[0] & 3UL) == 3UL) sign = -sign;
        }
        u256_sub(a, a, n);
    }
    return fe_is_quad_chain(a_in);
}

__constant ulong SC_N[4] = {0xBFD25E8CD0364141UL, 0xBAAEDCE6AF48A03BUL, 0xFFFFFFFFFFFFFFFEUL, 0xFFFFFFFFFFFFFFFFUL};
__constant ulong SC_C[3] = {0x402DA1732FC9BEBFUL, 0x4551231950B75FC4UL, 0x1UL};

void sc_add_mul_c(ulong* r, uint rlen, uint off, ulong v) {
    ulong carry = 0UL;
    for (uint j = 0u; j < 3u; ++j) {
        ulong lo = v * SC_C[j];
        ulong hi = mul_hi(v, SC_C[j]);
        ulong s = r[off + j] + lo;
        ulong c1 = s < lo ? 1UL : 0UL;
        ulong s2 = s + carry;
        ulong c2 = s2 < carry ? 1UL : 0UL;
        r[off + j] = s2;
        carry = hi + c1 + c2;
    }
    for (uint k = off + 3u; carry && k < rlen; ++k) {
        ulong s = r[k] + carry;
        carry = s < carry ? 1UL : 0UL;
        r[k] = s;
    }
}

void sc_mul(ulong r[4], const ulong a[4], const ulong b[4]) {
    ulong t[8];
    u256_mul512(t, a, b);
    ulong m[8];
    for (uint i = 0u; i < 8u; ++i) m[i] = i < 4u ? t[i] : 0UL;
    for (uint i = 0u; i < 4u; ++i) sc_add_mul_c(m, 8u, i, t[4u + i]);
    ulong q[8];
    for (uint i = 0u; i < 8u; ++i) q[i] = i < 4u ? m[i] : 0UL;
    for (uint i = 0u; i < 4u; ++i) sc_add_mul_c(q, 8u, i, m[4u + i]);
    for (uint round = 0u; round < 3u; ++round) {
        if ((q[4] | q[5] | q[6] | q[7]) == 0UL) break;
        ulong w[8];
        for (uint i = 0u; i < 8u; ++i) w[i] = i < 4u ? q[i] : 0UL;
        for (uint i = 0u; i < 4u; ++i) sc_add_mul_c(w, 8u, i, q[4u + i]);
        for (uint i = 0u; i < 8u; ++i) q[i] = w[i];
    }
    ulong res[4];
    for (uint i = 0u; i < 4u; ++i) res[i] = q[i];
    ulong n[4];
    for (uint i = 0u; i < 4u; ++i) n[i] = SC_N[i];
    while (u256_ge(res, n)) u256_sub(res, res, n);
    for (uint i = 0u; i < 4u; ++i) r[i] = res[i];
}

void sc_add(ulong r[4], const ulong a[4], const ulong b[4]) {
    ulong t[5];
    ulong low[4];
    ulong carry = u256_add(low, a, b);
    for (uint i = 0u; i < 4u; ++i) t[i] = low[i];
    t[4] = 0UL;
    if (carry) sc_add_mul_c(t, 5u, 0u, 1UL);
    ulong res[4];
    for (uint i = 0u; i < 4u; ++i) res[i] = t[i];
    ulong n[4];
    for (uint i = 0u; i < 4u; ++i) n[i] = SC_N[i];
    while (u256_ge(res, n)) u256_sub(res, res, n);
    for (uint i = 0u; i < 4u; ++i) r[i] = res[i];
}

int sc_valid(const ulong a[4]) {
    ulong n[4];
    for (uint i = 0u; i < 4u; ++i) n[i] = SC_N[i];
    return !u256_is_zero(a) && !u256_ge(a, n);
}

void sc_negate(ulong r[4], const ulong a[4]) {
    ulong n[4];
    for (uint i = 0u; i < 4u; ++i) n[i] = SC_N[i];
    u256_sub(r, n, a);
}

void gej10_double(uint x[10], uint y[10], uint z[10]) {
    uint l[10], s[10], t[10];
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

void gej10_add_ge_var(uint x[10], uint y[10], uint z[10], int* inf, const uint qx[10], const uint qy[10]) {
    if (*inf) {
        fe10_copy(x, qx);
        fe10_copy(y, qy);
        for (uint i = 0u; i < 10u; ++i) z[i] = i == 0u ? 1u : 0u;
        *inf = 0;
        return;
    }
    uint z12[10], u1[10], u2[10], s1[10], s2[10], h[10], i1[10], h2[10], h3[10], t[10];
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
            *inf = 1;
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

int mul_g_jac10(__global const ulong* table, const ulong k[4], uint x[10], uint y[10], uint z[10]) {
    int inf = 1;
    ulong k0 = k[0], k1 = k[1], k2 = k[2], k3 = k[3];
    for (uint w = 0u; w < 16u; ++w) {
        const uint j = (uint)(k0 & 0xFFFFUL);
        k0 = (k0 >> 16) | (k1 << 48);
        k1 = (k1 >> 16) | (k2 << 48);
        k2 = (k2 >> 16) | (k3 << 48);
        k3 >>= 16;
        if (j == 0u) continue;
        ulong base = ((ulong)w * 65535UL + (ulong)(j - 1u)) * 8UL;
        ulong qx[4], qy[4];
        for (uint i = 0u; i < 4u; ++i) {
            qx[i] = table[base + i];
            qy[i] = table[base + 4UL + i];
        }
        uint qx10[10], qy10[10];
        fe10_from_u64(qx10, qx);
        fe10_from_u64(qy10, qy);
        gej10_add_ge_var(x, y, z, &inf, qx10, qy10);
    }
    return !inf;
}

int mul_g(__global const ulong* table, const ulong k[4], ulong ax[4], ulong ay[4]) {
    uint x[10], y[10], z[10];
    if (!mul_g_jac10(table, k, x, y, z)) return 0;
    uint zi[10], zi2[10], t[10], rx[10], ry[10];
    fe10_inv(zi, z);
    fe10_sqr(zi2, zi);
    fe10_mul(rx, x, zi2);
    fe10_mul(t, zi2, zi);
    fe10_mul(ry, y, t);
    fe10_normalize(rx);
    fe10_normalize(ry);
    fe10_to_u64(ax, rx);
    fe10_to_u64(ay, ry);
    return 1;
}

inline uint be32_at(__constant uchar* p, uint at) {
    return ((uint)p[at] << 24) | ((uint)p[at + 1u] << 16) | ((uint)p[at + 2u] << 8) | (uint)p[at + 3u];
}

inline uint le32_at(__constant uchar* p, uint at) {
    return (uint)p[at] | ((uint)p[at + 1u] << 8) | ((uint)p[at + 2u] << 16) | ((uint)p[at + 3u] << 24);
}

inline uint bswap32(uint x) { return rotate(x & 0x00ff00ffu, 24u) | rotate(x & 0xff00ff00u, 8u); }

void load_commitment(__constant uchar* params, uint cw[8]) {
#pragma unroll
    for (uint i = 0u; i < 8u; ++i) cw[i] = be32_at(params, 4u * i);
}

void build_nonce(__constant uchar* params, ulong counter, uint nw[4]) {
    const uint size = params[32];
    const uint prefix = params[33];
#pragma unroll
    for (uint w = 0u; w < 4u; ++w) nw[w] = 0u;
#pragma unroll
    for (uint i = 0u; i < 16u; ++i) {
        uint byte = 0u;
        if (i < prefix) byte = params[34u + i];
        else if (i < size) byte = (uint)(counter >> (8u * (size - 1u - i))) & 0xFFu;
        nw[i >> 2] |= byte << (24u - 8u * (i & 3u));
    }
}

void mining_hash_of(const uint cw[8], const uint nw[4], uint size, uint mining[8]) {
    uint m[16];
#pragma unroll
    for (uint i = 0u; i < 8u; ++i) m[i] = cw[i];
#pragma unroll
    for (uint i = 8u; i < 16u; ++i) m[i] = 0u;
#pragma unroll
    for (uint j = 0u; j < 20u; ++j) {
        uint byte = 0u;
        if (j == 0u) byte = size;
        else if (j <= 16u && j <= size) byte = (nw[(j - 1u) >> 2] >> (24u - 8u * ((j - 1u) & 3u))) & 0xFFu;
        else if (j == size + 1u) byte = 0x80u;
        m[8u + (j >> 2)] |= byte << (24u - 8u * (j & 3u));
    }
    m[15] = (33u + size) * 8u;
    uint first[8];
    sha256_iv(first);
    sha256_compress_w(first, m);
    sha256_32w(first, mining);
}

int schnorr_sign(__global const ulong* table, const uint key[8], const uint msg[8], uint sig[16]) {
    ulong x[4];
    words_to_limbs(key, x);
    if (!sc_valid(x)) return 0;
    uint kw[8];
    rfc6979_w(key, msg, kw);
    ulong k[4];
    words_to_limbs(kw, k);
    if (!sc_valid(k)) return 2;

    uint rjx[10], rjy[10], rjz[10], pjx[10], pjy[10], pjz[10];
    if (!mul_g_jac10(table, k, rjx, rjy, rjz)) return 2;
    if (!mul_g_jac10(table, x, pjx, pjy, pjz)) return 2;
    uint zz[10], inv[10], rzi[10], pzi[10], t[10];
    fe10_mul(zz, rjz, pjz);
    fe10_inv(inv, zz);
    fe10_mul(rzi, inv, pjz);
    fe10_mul(pzi, inv, rjz);

    uint rx10[10], yz10[10];
    fe10_sqr(t, rzi);
    fe10_mul(rx10, rjx, t);
    fe10_normalize(rx10);
    ulong rx[4];
    fe10_to_u64(rx, rx10);
    fe10_mul(yz10, rjy, rjz);
    fe10_normalize(yz10);
    ulong yz[4];
    fe10_to_u64(yz, yz10);
    if (!fe_is_quad(yz)) sc_negate(k, k);

    uint px10[10], py10[10];
    fe10_sqr(t, pzi);
    fe10_mul(px10, pjx, t);
    fe10_mul(t, t, pzi);
    fe10_mul(py10, pjy, t);
    fe10_normalize(px10);
    fe10_normalize(py10);
    ulong px[4], py[4];
    fe10_to_u64(px, px10);
    fe10_to_u64(py, py10);

    uint rxw[8], pxw[8], ew[8];
    limbs_to_words(rx, rxw);
    limbs_to_words(px, pxw);
    sha256_97w(rxw, (py[0] & 1UL) ? 0x03u : 0x02u, pxw, msg, ew);
    ulong e[4];
    words_to_limbs(ew, e);
    if (!sc_valid(e)) return 0;
    ulong s[4];
    sc_mul(s, e, x);
    sc_add(s, s, k);
    uint sw[8];
    limbs_to_words(s, sw);
#pragma unroll
    for (uint i = 0u; i < 8u; ++i) {
        sig[i] = rxw[i];
        sig[8u + i] = sw[i];
    }
    return 1;
}

int nexapow_one(__global const ulong* table, const uint cw[8], const uint nw[4], uint size, uint pow[8]) {
    uint mining[8], h1[8], sig[16];
    mining_hash_of(cw, nw, size, mining);
    sha256_32w(mining, h1);
    const int status = schnorr_sign(table, mining, h1, sig);
    if (status != 1) return status;
    sha256_64w(sig, pow);
    return 1;
}

__kernel void nexapow_search(__global uint* results, __constant uchar* params, __global const ulong* table,
                             ulong base, uint count) {
    uint gid = (uint)get_global_id(0);
    if (gid >= count) return;
    uint cw[8];
    load_commitment(params, cw);
    uint nw[4];
    build_nonce(params, base + (ulong)gid, nw);
    uint pow[8];
    int status = nexapow_one(table, cw, nw, params[32], pow);
    int meets = 0;
    if (status == 2) {
        meets = 1;
    } else if (status == 1) {
        meets = 1;
#pragma unroll
        for (int i = 7; i >= 0; --i) {
            const uint h = bswap32(pow[i]);
            const uint t = le32_at(params, 64u + 4u * (uint)i);
            if (h != t) {
                meets = h < t;
                break;
            }
        }
    }
    if (meets) {
        atomic_xchg(&results[1u + (gid % NEXA_RESULT_SLOTS)], gid + 1u);
        atomic_inc(&results[0]);
    }
}

__kernel void nexapow_debug(__global ulong* io, __constant uchar* params, __global const ulong* table, uint op, uint count) {
    uint gid = (uint)get_global_id(0);
    if (gid >= count) return;
    ulong base = (ulong)gid * 16UL;
    ulong a[4], b[4], r[4], r2[4];
    for (uint i = 0u; i < 4u; ++i) {
        a[i] = io[base + i];
        b[i] = io[base + 4UL + i];
        r[i] = 0UL;
        r2[i] = 0UL;
    }
    if (op == 0u) {
        uint a10[10], b10[10], r10[10];
        fe10_from_u64(a10, a);
        fe10_from_u64(b10, b);
        fe10_mul(r10, a10, b10);
        fe10_normalize(r10);
        fe10_to_u64(r, r10);
    } else if (op == 1u) {
        uint a10[10], r10[10];
        fe10_from_u64(a10, a);
        fe10_inv(r10, a10);
        fe10_normalize(r10);
        fe10_to_u64(r, r10);
    } else if (op == 2u) {
        r[0] = (ulong)fe_is_quad(a);
        r[1] = (ulong)fe_is_quad_chain(a);
    } else if (op == 3u) {
        sc_mul(r, a, b);
    } else if (op == 4u) {
        r2[0] = (ulong)mul_g(table, a, r, r2);
    } else if (op == 5u) {
        uint cw[8], nw[4], pow[8];
        load_commitment(params, cw);
        build_nonce(params, a[0], nw);
        const int status = nexapow_one(table, cw, nw, params[32], pow);
        for (uint i = 0u; i < 4u; ++i) r[i] = (ulong)bswap32(pow[2u * i]) | ((ulong)bswap32(pow[2u * i + 1u]) << 32);
        r2[0] = (ulong)status;
    } else if (op == 6u) {
        sc_add(r, a, b);
    } else if (op == 7u) {
        uint key[8], msg[8], out[8];
        limbs_to_words(a, key);
        limbs_to_words(b, msg);
        rfc6979_w(key, msg, out);
        words_to_limbs(out, r);
    } else if (op == 8u) {
        uint cw[8], nw[4], mining[8];
        load_commitment(params, cw);
        build_nonce(params, a[0], nw);
        mining_hash_of(cw, nw, params[32], mining);
        words_to_limbs(mining, r);
    } else if (op == 9u) {
        uint in[8], out[8];
        limbs_to_words(a, in);
        sha256_32w(in, out);
        words_to_limbs(out, r);
    } else if (op == 10u) {
        uint key[8], msg[8], sig[16];
        limbs_to_words(a, key);
        limbs_to_words(b, msg);
        const int status = schnorr_sign(table, key, msg, sig);
        if (status == 1) {
            words_to_limbs(sig, r);
            words_to_limbs(sig + 8, r2);
        }
    } else if (op == 11u) {
        uint key[8], msg[8], out[8];
        limbs_to_words(a, key);
        limbs_to_words(b, msg);
        hmac32(key, msg, out);
        words_to_limbs(out, r);
    }
    for (uint i = 0u; i < 4u; ++i) {
        io[base + 8UL + i] = r[i];
        io[base + 12UL + i] = r2[i];
    }
}
)CLC";

}
