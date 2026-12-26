#include "crypto/verushash.hpp"

#include <algorithm>
#include <atomic>
#include <array>
#include <cstring>

#include <stdexcept>
#include <vector>

#include "crypto/hex.hpp"

#include "util/arch.hpp"

#if defined(FLOPPA_ARCH_ARM64) && !defined(_MSC_VER)
#define FLOPPA_VERUS_ARM 1
#include <arm_neon.h>
#include <asm/hwcap.h>
#include <sys/auxv.h>
#define FLOPPA_VERUS_ARM_TARGET FLOPPA_ARM_CRYPTO_TARGET
#else
#define FLOPPA_VERUS_ARM_TARGET
#endif

#if defined(_M_X64) || defined(__x86_64__)
#define FLOPPA_VERUS_SIMD 1
#include <immintrin.h>
#if defined(_MSC_VER)
#include <intrin.h>
#define FLOPPA_VERUS_TARGET
#else
#include <cpuid.h>
#define FLOPPA_VERUS_TARGET __attribute__((target("aes,pclmul,ssse3,sse4.1")))
#endif
#endif

namespace floppa {
namespace {

using Sbox = std::array<uint8_t, 256>;

const Sbox& aes_sbox() {
    static const Sbox table = [] {
        Sbox s{};
        auto rotl8 = [](uint8_t x, int shift) {
            return static_cast<uint8_t>((x << shift) | (x >> (8 - shift)));
        };
        uint8_t p = 1, q = 1;
        do {
            p = static_cast<uint8_t>(p ^ (p << 1) ^ ((p & 0x80) ? 0x1B : 0));
            q = static_cast<uint8_t>(q ^ (q << 1));
            q = static_cast<uint8_t>(q ^ (q << 2));
            q = static_cast<uint8_t>(q ^ (q << 4));
            if (q & 0x80) q ^= 0x09;
            s[p] = static_cast<uint8_t>(q ^ rotl8(q, 1) ^ rotl8(q, 2) ^ rotl8(q, 3) ^ rotl8(q, 4) ^ 0x63);
        } while (p != 1);
        s[0] = 0x63;
        return s;
    }();
    return table;
}

inline uint8_t xtime(uint8_t x) { return static_cast<uint8_t>((x << 1) ^ ((x & 0x80) ? 0x1B : 0)); }

void aesenc(uint8_t* state, const uint8_t* round_key) {
    static const int kShift[16] = {0, 5, 10, 15, 4, 9, 14, 3, 8, 13, 2, 7, 12, 1, 6, 11};
    const Sbox& sbox = aes_sbox();
    uint8_t t[16];
    for (int i = 0; i < 16; ++i) t[i] = sbox[state[kShift[i]]];
    for (int c = 0; c < 4; ++c) {
        const uint8_t a0 = t[4 * c], a1 = t[4 * c + 1], a2 = t[4 * c + 2], a3 = t[4 * c + 3];
        state[4 * c] = static_cast<uint8_t>(xtime(a0) ^ xtime(a1) ^ a1 ^ a2 ^ a3 ^ round_key[4 * c]);
        state[4 * c + 1] = static_cast<uint8_t>(a0 ^ xtime(a1) ^ xtime(a2) ^ a2 ^ a3 ^ round_key[4 * c + 1]);
        state[4 * c + 2] = static_cast<uint8_t>(a0 ^ a1 ^ xtime(a2) ^ xtime(a3) ^ a3 ^ round_key[4 * c + 2]);
        state[4 * c + 3] = static_cast<uint8_t>(xtime(a0) ^ a0 ^ a1 ^ a2 ^ xtime(a3) ^ round_key[4 * c + 3]);
    }
}

void unpacklo32(uint8_t* out, const uint8_t* a, const uint8_t* b) {
    uint8_t tmp[16];
    std::memcpy(tmp, a, 4);
    std::memcpy(tmp + 4, b, 4);
    std::memcpy(tmp + 8, a + 4, 4);
    std::memcpy(tmp + 12, b + 4, 4);
    std::memcpy(out, tmp, 16);
}

void unpackhi32(uint8_t* out, const uint8_t* a, const uint8_t* b) {
    uint8_t tmp[16];
    std::memcpy(tmp, a + 8, 4);
    std::memcpy(tmp + 4, b + 8, 4);
    std::memcpy(tmp + 8, a + 12, 4);
    std::memcpy(tmp + 12, b + 12, 4);
    std::memcpy(out, tmp, 16);
}

const uint8_t kHarakaRoundConstants[40][16] = {
    {0x9d, 0x7b, 0x81, 0x75, 0xf0, 0xfe, 0xc5, 0xb2, 0x0a, 0xc0, 0x20, 0xe6, 0x4c, 0x70, 0x84, 0x06},
    {0x17, 0xf7, 0x08, 0x2f, 0xa4, 0x6b, 0x0f, 0x64, 0x6b, 0xa0, 0xf3, 0x88, 0xe1, 0xb4, 0x66, 0x8b},
    {0x14, 0x91, 0x02, 0x9f, 0x60, 0x9d, 0x02, 0xcf, 0x98, 0x84, 0xf2, 0x53, 0x2d, 0xde, 0x02, 0x34},
    {0x79, 0x4f, 0x5b, 0xfd, 0xaf, 0xbc, 0xf3, 0xbb, 0x08, 0x4f, 0x7b, 0x2e, 0xe6, 0xea, 0xd6, 0x0e},
    {0x44, 0x70, 0x39, 0xbe, 0x1c, 0xcd, 0xee, 0x79, 0x8b, 0x44, 0x72, 0x48, 0xcb, 0xb0, 0xcf, 0xcb},
    {0x7b, 0x05, 0x8a, 0x2b, 0xed, 0x35, 0x53, 0x8d, 0xb7, 0x32, 0x90, 0x6e, 0xee, 0xcd, 0xea, 0x7e},
    {0x1b, 0xef, 0x4f, 0xda, 0x61, 0x27, 0x41, 0xe2, 0xd0, 0x7c, 0x2e, 0x5e, 0x43, 0x8f, 0xc2, 0x67},
    {0x3b, 0x0b, 0xc7, 0x1f, 0xe2, 0xfd, 0x5f, 0x67, 0x07, 0xcc, 0xca, 0xaf, 0xb0, 0xd9, 0x24, 0x29},
    {0xee, 0x65, 0xd4, 0xb9, 0xca, 0x8f, 0xdb, 0xec, 0xe9, 0x7f, 0x86, 0xe6, 0xf1, 0x63, 0x4d, 0xab},
    {0x33, 0x7e, 0x03, 0xad, 0x4f, 0x40, 0x2a, 0x5b, 0x64, 0xcd, 0xb7, 0xd4, 0x84, 0xbf, 0x30, 0x1c},
    {0x00, 0x98, 0xf6, 0x8d, 0x2e, 0x8b, 0x02, 0x69, 0xbf, 0x23, 0x17, 0x94, 0xb9, 0x0b, 0xcc, 0xb2},
    {0x8a, 0x2d, 0x9d, 0x5c, 0xc8, 0x9e, 0xaa, 0x4a, 0x72, 0x55, 0x6f, 0xde, 0xa6, 0x78, 0x04, 0xfa},
    {0xd4, 0x9f, 0x12, 0x29, 0x2e, 0x4f, 0xfa, 0x0e, 0x12, 0x2a, 0x77, 0x6b, 0x2b, 0x9f, 0xb4, 0xdf},
    {0xee, 0x12, 0x6a, 0xbb, 0xae, 0x11, 0xd6, 0x32, 0x36, 0xa2, 0x49, 0xf4, 0x44, 0x03, 0xa1, 0x1e},
    {0xa6, 0xec, 0xa8, 0x9c, 0xc9, 0x00, 0x96, 0x5f, 0x84, 0x00, 0x05, 0x4b, 0x88, 0x49, 0x04, 0xaf},
    {0xec, 0x93, 0xe5, 0x27, 0xe3, 0xc7, 0xa2, 0x78, 0x4f, 0x9c, 0x19, 0x9d, 0xd8, 0x5e, 0x02, 0x21},
    {0x73, 0x01, 0xd4, 0x82, 0xcd, 0x2e, 0x28, 0xb9, 0xb7, 0xc9, 0x59, 0xa7, 0xf8, 0xaa, 0x3a, 0xbf},
    {0x6b, 0x7d, 0x30, 0x10, 0xd9, 0xef, 0xf2, 0x37, 0x17, 0xb0, 0x86, 0x61, 0x0d, 0x70, 0x60, 0x62},
    {0xc6, 0x9a, 0xfc, 0xf6, 0x53, 0x91, 0xc2, 0x81, 0x43, 0x04, 0x30, 0x21, 0xc2, 0x45, 0xca, 0x5a},
    {0x3a, 0x94, 0xd1, 0x36, 0xe8, 0x92, 0xaf, 0x2c, 0xbb, 0x68, 0x6b, 0x22, 0x3c, 0x97, 0x23, 0x92},
    {0xb4, 0x71, 0x10, 0xe5, 0x58, 0xb9, 0xba, 0x6c, 0xeb, 0x86, 0x58, 0x22, 0x38, 0x92, 0xbf, 0xd3},
    {0x8d, 0x12, 0xe1, 0x24, 0xdd, 0xfd, 0x3d, 0x93, 0x77, 0xc6, 0xf0, 0xae, 0xe5, 0x3c, 0x86, 0xdb},
    {0xb1, 0x12, 0x22, 0xcb, 0xe3, 0x8d, 0xe4, 0x83, 0x9c, 0xa0, 0xeb, 0xff, 0x68, 0x62, 0x60, 0xbb},
    {0x7d, 0xf7, 0x2b, 0xc7, 0x4e, 0x1a, 0xb9, 0x2d, 0x9c, 0xd1, 0xe4, 0xe2, 0xdc, 0xd3, 0x4b, 0x73},
    {0x4e, 0x92, 0xb3, 0x2c, 0xc4, 0x15, 0x14, 0x4b, 0x43, 0x1b, 0x30, 0x61, 0xc3, 0x47, 0xbb, 0x43},
    {0x99, 0x68, 0xeb, 0x16, 0xdd, 0x31, 0xb2, 0x03, 0xf6, 0xef, 0x07, 0xe7, 0xa8, 0x75, 0xa7, 0xdb},
    {0x2c, 0x47, 0xca, 0x7e, 0x02, 0x23, 0x5e, 0x8e, 0x77, 0x59, 0x75, 0x3c, 0x4b, 0x61, 0xf3, 0x6d},
    {0xf9, 0x17, 0x86, 0xb8, 0xb9, 0xe5, 0x1b, 0x6d, 0x77, 0x7d, 0xde, 0xd6, 0x17, 0x5a, 0xa7, 0xcd},
    {0x5d, 0xee, 0x46, 0xa9, 0x9d, 0x06, 0x6c, 0x9d, 0xaa, 0xe9, 0xa8, 0x6b, 0xf0, 0x43, 0x6b, 0xec},
    {0xc1, 0x27, 0xf3, 0x3b, 0x59, 0x11, 0x53, 0xa2, 0x2b, 0x33, 0x57, 0xf9, 0x50, 0x69, 0x1e, 0xcb},
    {0xd9, 0xd0, 0x0e, 0x60, 0x53, 0x03, 0xed, 0xe4, 0x9c, 0x61, 0xda, 0x00, 0x75, 0x0c, 0xee, 0x2c},
    {0x50, 0xa3, 0xa4, 0x63, 0xbc, 0xba, 0xbb, 0x80, 0xab, 0x0c, 0xe9, 0x96, 0xa1, 0xa5, 0xb1, 0xf0},
    {0x39, 0xca, 0x8d, 0x93, 0x30, 0xde, 0x0d, 0xab, 0x88, 0x29, 0x96, 0x5e, 0x02, 0xb1, 0x3d, 0xae},
    {0x42, 0xb4, 0x75, 0x2e, 0xa8, 0xf3, 0x14, 0x88, 0x0b, 0xa4, 0x54, 0xd5, 0x38, 0x8f, 0xbb, 0x17},
    {0xf6, 0x16, 0x0a, 0x36, 0x79, 0xb7, 0xb6, 0xae, 0xd7, 0x7f, 0x42, 0x5f, 0x5b, 0x8a, 0xbb, 0x34},
    {0xde, 0xaf, 0xba, 0xff, 0x18, 0x59, 0xce, 0x43, 0x38, 0x54, 0xe5, 0xcb, 0x41, 0x52, 0xf6, 0x26},
    {0x78, 0xc9, 0x9e, 0x83, 0xf7, 0x9c, 0xca, 0xa2, 0x6a, 0x02, 0xf3, 0xb9, 0x54, 0x9a, 0xe9, 0x4c},
    {0x35, 0x12, 0x90, 0x22, 0x28, 0x6e, 0xc0, 0x40, 0xbe, 0xf7, 0xdf, 0x1b, 0x1a, 0xa5, 0x51, 0xae},
    {0xcf, 0x59, 0xa6, 0x48, 0x0f, 0xbc, 0x73, 0xc1, 0x2b, 0xd2, 0x7e, 0xba, 0x3c, 0x61, 0xc1, 0xa0},
    {0xa1, 0x9d, 0xc5, 0xe9, 0xfd, 0xbd, 0xd6, 0x4a, 0x88, 0x82, 0x28, 0x02, 0x03, 0xcc, 0x6a, 0x75},
};

void haraka512_perm(uint8_t* out, const uint8_t* in, const uint8_t* rc) {
    uint8_t s[64], tmp[16];
    std::memcpy(s, in, 64);
    for (int i = 0; i < 5; ++i) {
        for (int j = 0; j < 2; ++j) {
            const int base = 4 * 2 * i + 4 * j;
            aesenc(s, rc + 16 * base);
            aesenc(s + 16, rc + 16 * (base + 1));
            aesenc(s + 32, rc + 16 * (base + 2));
            aesenc(s + 48, rc + 16 * (base + 3));
        }
        unpacklo32(tmp, s, s + 16);
        unpackhi32(s, s, s + 16);
        unpacklo32(s + 16, s + 32, s + 48);
        unpackhi32(s + 32, s + 32, s + 48);
        unpacklo32(s + 48, s, s + 32);
        unpackhi32(s, s, s + 32);
        unpackhi32(s + 32, s + 16, tmp);
        unpacklo32(s + 16, s + 16, tmp);
    }
    std::memcpy(out, s, 64);
}

void haraka512_with(uint8_t* out, const uint8_t* in, const uint8_t* rc) {
    uint8_t buf[64];
    haraka512_perm(buf, in, rc);
    for (int i = 0; i < 64; ++i) buf[i] ^= in[i];
    std::memcpy(out, buf + 8, 8);
    std::memcpy(out + 8, buf + 24, 8);
    std::memcpy(out + 16, buf + 32, 8);
    std::memcpy(out + 24, buf + 48, 8);
}

struct U128 {
    uint64_t lo = 0;
    uint64_t hi = 0;
};

inline U128 load(const uint8_t* p) {
    U128 v;
    std::memcpy(&v.lo, p, 8);
    std::memcpy(&v.hi, p + 8, 8);
    return v;
}

inline void store(uint8_t* p, const U128& v) {
    std::memcpy(p, &v.lo, 8);
    std::memcpy(p + 8, &v.hi, 8);
}

inline U128 operator^(const U128& a, const U128& b) { return {a.lo ^ b.lo, a.hi ^ b.hi}; }

inline U128 clmul64(uint64_t a, uint64_t b) {
    U128 r;
    for (int i = 0; i < 64; ++i) {
        if ((b >> i) & 1) {
            r.lo ^= a << i;
            if (i != 0) r.hi ^= a >> (64 - i);
        }
    }
    return r;
}

inline U128 mulhrs_epi16(const U128& a, const U128& b) {
    uint8_t ab[16], bb[16], rb[16];
    store(ab, a);
    store(bb, b);
    for (int i = 0; i < 8; ++i) {
        int16_t x, y;
        std::memcpy(&x, ab + 2 * i, 2);
        std::memcpy(&y, bb + 2 * i, 2);
        const int16_t r = static_cast<int16_t>((static_cast<int32_t>(x) * static_cast<int32_t>(y) + 0x4000) >> 15);
        std::memcpy(rb + 2 * i, &r, 2);
    }
    return load(rb);
}

inline U128 aes_lane(const U128& state, const uint8_t* round_key) {
    uint8_t s[16];
    store(s, state);
    aesenc(s, round_key);
    return load(s);
}

struct PortableOps {
    static U128 aes(const U128& state, const uint8_t* round_key) { return aes_lane(state, round_key); }
    static U128 clmul(uint64_t a, uint64_t b) { return clmul64(a, b); }
    static U128 mulhrs(const U128& a, const U128& b) { return mulhrs_epi16(a, b); }
};

template <class Ops>
FLOPPA_VERUS_ARM_TARGET inline void aes2(U128& s0, U128& s1, const uint8_t* rc, uint64_t rci) {
    s0 = Ops::aes(s0, rc + 16 * rci);
    s1 = Ops::aes(s1, rc + 16 * (rci + 1));
    s0 = Ops::aes(s0, rc + 16 * (rci + 2));
    s1 = Ops::aes(s1, rc + 16 * (rci + 3));
}

inline void mix2(U128& s0, U128& s1) {
    uint8_t a[16], b[16], lo[16], hi[16];
    store(a, s0);
    store(b, s1);
    unpacklo32(lo, a, b);
    unpackhi32(hi, a, b);
    s0 = load(lo);
    s1 = load(hi);
}

inline U128 cvtsi32(uint32_t lo) { return {lo, 0}; }

template <class Ops>
FLOPPA_VERUS_ARM_TARGET uint64_t precomp_reduction64(const U128& a) {
    static const uint8_t kTable[16] = {0, 27, 54, 45, 108, 119, 90, 65, 216, 195, 238, 245, 180, 175, 130, 153};
    const U128 q2 = Ops::clmul(a.hi, 27);
    uint8_t shifted[16]{}, q3b[16];
    std::memcpy(shifted, &q2.hi, 8);
    for (int i = 0; i < 16; ++i) q3b[i] = (shifted[i] & 0x80) ? 0 : kTable[shifted[i] & 0x0f];
    const U128 final_value = load(q3b) ^ (q2 ^ a);
    return final_value.lo;
}

template <class Ops>
FLOPPA_VERUS_ARM_TARGET uint64_t verusclhash_sv2_2_t(uint8_t* key, const uint8_t* buf, uint8_t** moved) {
    const uint64_t mask = kVerusKeyMask >> 4;
    const U128 b0 = load(buf), b1 = load(buf + 16), b2 = load(buf + 32), b3 = load(buf + 48);
    const U128 pbuf_copy[4] = {b0 ^ b2, b1 ^ b3, b2, b3};
    auto lane = [key](uint64_t index) { return key + 16 * index; };

    U128 acc = load(lane(mask + 2));
    for (int i = 0; i < 32; ++i) {
        const uint64_t selector = acc.lo;
        uint8_t* prand = lane((selector >> 5) & mask);
        uint8_t* prandex = lane((selector >> 32) & mask);
        *moved++ = prand;
        *moved++ = prandex;
        const size_t pb = selector & 3;
        const size_t pb_alt = (selector & 1) ? pb - 1 : pb + 1;
        const U128 pbuf = pbuf_copy[pb];
        const U128 pbuf_alt = pbuf_copy[pb_alt];

        switch (selector & 0x1c) {
            case 0x00: {
                const U128 temp1 = load(prandex);
                const U128 add1 = temp1 ^ pbuf_alt;
                acc = Ops::clmul((add1).lo, (add1).hi) ^ acc;
                const U128 tempa2 = Ops::mulhrs(acc, temp1) ^ temp1;
                const U128 temp12 = load(prand);
                store(prand, tempa2);
                const U128 add12 = temp12 ^ pbuf;
                acc = Ops::clmul((add12).lo, (add12).hi) ^ acc;
                store(prandex, Ops::mulhrs(acc, temp12) ^ temp12);
                break;
            }
            case 0x04: {
                const U128 temp1 = load(prand);
                const U128 temp2 = pbuf;
                const U128 add1 = temp1 ^ temp2;
                acc = Ops::clmul((add1).lo, (add1).hi) ^ acc;
                acc = Ops::clmul((temp2).lo, (temp2).hi) ^ acc;
                const U128 tempa2 = Ops::mulhrs(acc, temp1) ^ temp1;
                const U128 temp12 = load(prandex);
                store(prandex, tempa2);
                const U128 add12 = temp12 ^ pbuf_alt;
                acc = add12 ^ acc;
                store(prand, Ops::mulhrs(acc, temp12) ^ temp12);
                break;
            }
            case 0x08: {
                const U128 temp1 = load(prandex);
                const U128 add1 = temp1 ^ pbuf;
                acc = add1 ^ acc;
                const U128 tempa2 = Ops::mulhrs(acc, temp1) ^ temp1;
                const U128 temp12 = load(prand);
                store(prand, tempa2);
                const U128 temp22 = pbuf_alt;
                const U128 add12 = temp12 ^ temp22;
                acc = Ops::clmul((add12).lo, (add12).hi) ^ acc;
                acc = Ops::clmul((temp22).lo, (temp22).hi) ^ acc;
                store(prandex, Ops::mulhrs(acc, temp12) ^ temp12);
                break;
            }
            case 0x0c: {
                const U128 temp1 = load(prand);
                const U128 add1 = temp1 ^ pbuf_alt;
                const int32_t divisor = static_cast<int32_t>(static_cast<uint32_t>(selector));
                acc = add1 ^ acc;
                const int64_t dividend = static_cast<int64_t>(acc.lo);
                acc = cvtsi32(static_cast<uint32_t>(dividend % divisor)) ^ acc;
                const U128 tempa2 = Ops::mulhrs(acc, temp1) ^ temp1;
                if (dividend & 1) {
                    const U128 temp12 = load(prandex);
                    store(prandex, tempa2);
                    const U128 temp22 = pbuf;
                    const U128 add12 = temp12 ^ temp22;
                    acc = Ops::clmul((add12).lo, (add12).hi) ^ acc;
                    acc = Ops::clmul((temp22).lo, (temp22).hi) ^ acc;
                    store(prand, Ops::mulhrs(acc, temp12) ^ temp12);
                } else {
                    const U128 tempb3 = load(prandex);
                    store(prandex, tempa2);
                    store(prand, tempb3);
                    acc = pbuf ^ acc;
                }
                break;
            }
            case 0x10: {
                const uint8_t* rc = prand;
                U128 temp1 = pbuf_alt;
                U128 temp2 = pbuf;
                aes2<Ops>(temp1, temp2, rc, 0);
                mix2(temp1, temp2);
                aes2<Ops>(temp1, temp2, rc, 4);
                mix2(temp1, temp2);
                aes2<Ops>(temp1, temp2, rc, 8);
                mix2(temp1, temp2);
                acc = temp1 ^ acc;
                acc = temp2 ^ acc;
                const U128 tempa1 = load(prand);
                const U128 tempa3 = tempa1 ^ Ops::mulhrs(acc, tempa1);
                const U128 tempa4 = load(prandex);
                store(prandex, tempa3);
                store(prand, tempa4);
                break;
            }
            case 0x14: {
                const U128 buftmp = pbuf_alt;
                uint64_t rounds = selector >> 61;
                const uint8_t* rc = prand;
                uint64_t aesround = 0;
                do {
                    if (selector & (static_cast<uint64_t>(0x10000000) << rounds)) {
                        const U128 onekey = load(rc);
                        rc += 16;
                        const U128 add1 = onekey ^ ((rounds & 1) ? pbuf : buftmp);
                        acc = Ops::clmul((add1).lo, (add1).hi) ^ acc;
                    } else {
                        U128 onekey = load(rc);
                        rc += 16;
                        U128 temp2 = (rounds & 1) ? buftmp : pbuf;
                        const uint64_t roundidx = aesround++ << 2;
                        aes2<Ops>(onekey, temp2, rc, roundidx);
                        mix2(onekey, temp2);
                        acc = onekey ^ acc;
                        acc = temp2 ^ acc;
                    }
                } while (rounds--);
                const U128 tempa1 = load(prand);
                const U128 tempa3 = tempa1 ^ Ops::mulhrs(acc, tempa1);
                const U128 tempa4 = load(prandex);
                store(prandex, tempa3);
                store(prand, tempa4);
                break;
            }
            case 0x18: {
                const U128 buftmp = pbuf_alt;
                uint64_t rounds = selector >> 61;
                const uint8_t* rc = prand;
                U128 onekey;
                do {
                    if (selector & (static_cast<uint64_t>(0x10000000) << rounds)) {
                        onekey = load(rc);
                        rc += 16;
                        onekey = onekey ^ ((rounds & 1) ? pbuf : buftmp);
                        const int32_t divisor = static_cast<int32_t>(static_cast<uint32_t>(selector));
                        const int64_t dividend = static_cast<int64_t>(onekey.lo);
                        acc = cvtsi32(static_cast<uint32_t>(dividend % divisor)) ^ acc;
                    } else {
                        onekey = load(rc);
                        rc += 16;
                        const U128 add1 = onekey ^ ((rounds & 1) ? buftmp : pbuf);
                        onekey = Ops::clmul((add1).lo, (add1).hi);
                        acc = Ops::mulhrs(acc, onekey) ^ acc;
                    }
                } while (rounds--);
                const U128 tempa4 = load(prandex) ^ acc;
                store(prandex, onekey);
                store(prand, tempa4);
                break;
            }
            case 0x1c: {
                const U128 temp2 = load(prandex);
                const U128 add1 = pbuf ^ temp2;
                acc = Ops::clmul((add1).lo, (add1).hi) ^ acc;
                const U128 tempa2 = Ops::mulhrs(acc, temp2) ^ temp2;
                const U128 tempa3 = load(prand);
                store(prand, tempa2);
                acc = tempa3 ^ acc;
                acc = pbuf_alt ^ acc;
                store(prandex, Ops::mulhrs(acc, tempa3) ^ tempa3);
                break;
            }
        }
    }

    acc = acc ^ Ops::clmul(64, 1024);
    return precomp_reduction64<Ops>(acc);
}

uint64_t verusclhash_sv2_2(uint8_t* key, const uint8_t* buf, uint8_t** moved) {
    return verusclhash_sv2_2_t<PortableOps>(key, buf, moved);
}

}

namespace {
std::atomic<bool> g_verus_hardware_allowed{true};
bool verus_hardware_allowed() { return g_verus_hardware_allowed.load(std::memory_order_relaxed); }
}

void verushash_set_hardware_allowed(bool allowed) { g_verus_hardware_allowed.store(allowed); }

#if defined(FLOPPA_VERUS_ARM)
namespace {

inline uint8x16_t to_vec(const U128& a) { return vreinterpretq_u8_u64(vcombine_u64(vcreate_u64(a.lo), vcreate_u64(a.hi))); }
inline U128 from_vec(uint8x16_t v) {
    const uint64x2_t q = vreinterpretq_u64_u8(v);
    return {vgetq_lane_u64(q, 0), vgetq_lane_u64(q, 1)};
}
FLOPPA_VERUS_ARM_TARGET inline uint8x16_t aesenc_arm(uint8x16_t state, uint8x16_t round_key) {
    return veorq_u8(vaesmcq_u8(vaeseq_u8(state, vdupq_n_u8(0))), round_key);
}
inline uint8x16_t unpacklo32_arm(uint8x16_t a, uint8x16_t b) {
    return vreinterpretq_u8_u32(vzip1q_u32(vreinterpretq_u32_u8(a), vreinterpretq_u32_u8(b)));
}
inline uint8x16_t unpackhi32_arm(uint8x16_t a, uint8x16_t b) {
    return vreinterpretq_u8_u32(vzip2q_u32(vreinterpretq_u32_u8(a), vreinterpretq_u32_u8(b)));
}

struct ArmOps {
    FLOPPA_VERUS_ARM_TARGET static U128 aes(const U128& state, const uint8_t* round_key) {
        return from_vec(aesenc_arm(to_vec(state), vld1q_u8(round_key)));
    }
    FLOPPA_VERUS_ARM_TARGET static U128 clmul(uint64_t a, uint64_t b) {
        const poly128_t product = vmull_p64(static_cast<poly64_t>(a), static_cast<poly64_t>(b));
        const uint64x2_t q = vreinterpretq_u64_p128(product);
        return {vgetq_lane_u64(q, 0), vgetq_lane_u64(q, 1)};
    }
    static U128 mulhrs(const U128& a, const U128& b) {
        const int16x8_t x = vreinterpretq_s16_u8(to_vec(a));
        const int16x8_t y = vreinterpretq_s16_u8(to_vec(b));
        const int32x4_t lo = vmull_s16(vget_low_s16(x), vget_low_s16(y));
        const int32x4_t hi = vmull_high_s16(x, y);
        return from_vec(vreinterpretq_u8_s16(vcombine_s16(vrshrn_n_s32(lo, 15), vrshrn_n_s32(hi, 15))));
    }
};

FLOPPA_VERUS_ARM_TARGET void haraka512_arm(uint8_t* out, const uint8_t* in, const uint8_t* rc) {
    const uint8x16_t i0 = vld1q_u8(in), i1 = vld1q_u8(in + 16), i2 = vld1q_u8(in + 32), i3 = vld1q_u8(in + 48);
    uint8x16_t s0 = i0, s1 = i1, s2 = i2, s3 = i3, tmp;
    for (int i = 0; i < 5; ++i) {
        for (int j = 0; j < 2; ++j) {
            const int base = 4 * 2 * i + 4 * j;
            s0 = aesenc_arm(s0, vld1q_u8(rc + 16 * base));
            s1 = aesenc_arm(s1, vld1q_u8(rc + 16 * (base + 1)));
            s2 = aesenc_arm(s2, vld1q_u8(rc + 16 * (base + 2)));
            s3 = aesenc_arm(s3, vld1q_u8(rc + 16 * (base + 3)));
        }
        tmp = unpacklo32_arm(s0, s1);
        s0 = unpackhi32_arm(s0, s1);
        s1 = unpacklo32_arm(s2, s3);
        s2 = unpackhi32_arm(s2, s3);
        s3 = unpacklo32_arm(s0, s2);
        s0 = unpackhi32_arm(s0, s2);
        s2 = unpackhi32_arm(s1, tmp);
        s1 = unpacklo32_arm(s1, tmp);
    }
    uint8_t buf[64];
    vst1q_u8(buf, veorq_u8(s0, i0));
    vst1q_u8(buf + 16, veorq_u8(s1, i1));
    vst1q_u8(buf + 32, veorq_u8(s2, i2));
    vst1q_u8(buf + 48, veorq_u8(s3, i3));
    std::memcpy(out, buf + 8, 8);
    std::memcpy(out + 8, buf + 24, 8);
    std::memcpy(out + 16, buf + 32, 8);
    std::memcpy(out + 24, buf + 48, 8);
}

FLOPPA_VERUS_ARM_TARGET void haraka256_arm(uint8_t* out, const uint8_t* in) {
    const uint8x16_t i0 = vld1q_u8(in), i1 = vld1q_u8(in + 16);
    uint8x16_t s0 = i0, s1 = i1, tmp;
    for (int i = 0; i < 5; ++i) {
        for (int j = 0; j < 2; ++j) {
            s0 = aesenc_arm(s0, vld1q_u8(kHarakaRoundConstants[2 * 2 * i + 2 * j]));
            s1 = aesenc_arm(s1, vld1q_u8(kHarakaRoundConstants[2 * 2 * i + 2 * j + 1]));
        }
        tmp = unpacklo32_arm(s0, s1);
        s1 = unpackhi32_arm(s0, s1);
        s0 = tmp;
    }
    vst1q_u8(out, veorq_u8(s0, i0));
    vst1q_u8(out + 16, veorq_u8(s1, i1));
}

FLOPPA_VERUS_ARM_TARGET uint64_t verusclhash_sv2_2_arm(uint8_t* key, const uint8_t* buf, uint8_t** moved) {
    return verusclhash_sv2_2_t<ArmOps>(key, buf, moved);
}

bool arm_crypto_hwcap() {
    const unsigned long hwcap = getauxval(AT_HWCAP);
    return (hwcap & HWCAP_AES) != 0 && (hwcap & HWCAP_PMULL) != 0;
}

struct XorShift {
    uint64_t state;
    uint8_t next() {
        state ^= state << 13;
        state ^= state >> 7;
        state ^= state << 17;
        return static_cast<uint8_t>(state >> 32);
    }
    void fill(uint8_t* p, size_t n) {
        for (size_t i = 0; i < n; ++i) p[i] = next();
    }
};

bool same(const U128& a, const U128& b) { return a.lo == b.lo && a.hi == b.hi; }

FLOPPA_VERUS_ARM_TARGET bool verus_arm_matches_portable() {
    XorShift rng{0x9e3779b97f4a7c15ull};
    for (int round = 0; round < 48; ++round) {
        uint8_t in[64], rc[40 * 16], a[32], b[32];
        rng.fill(in, sizeof(in));
        rng.fill(rc, sizeof(rc));
        haraka512_with(a, in, rc);
        haraka512_arm(b, in, rc);
        if (std::memcmp(a, b, 32) != 0) return false;
        haraka256_portable(a, in);
        haraka256_arm(b, in);
        if (std::memcmp(a, b, 32) != 0) return false;
        const U128 x = load(in), y = load(in + 16);
        if (!same(PortableOps::mulhrs(x, y), ArmOps::mulhrs(x, y))) return false;
        if (!same(PortableOps::clmul(x.lo, y.hi), ArmOps::clmul(x.lo, y.hi))) return false;
        if (!same(PortableOps::aes(x, rc), ArmOps::aes(x, rc))) return false;
    }
    const U128 edge{0x8000800080008000ull, 0x7fff80000001ffffull};
    if (!same(PortableOps::mulhrs(edge, edge), ArmOps::mulhrs(edge, edge))) return false;

    std::vector<uint8_t> key1(kVerusKeySize), key2(kVerusKeySize);
    for (int round = 0; round < 24; ++round) {
        uint8_t buf[64];
        rng.fill(key1.data(), key1.size());
        key2 = key1;
        rng.fill(buf, sizeof(buf));
        uint8_t* moved1[64];
        uint8_t* moved2[64];
        const uint64_t r1 = verusclhash_sv2_2(key1.data(), buf, moved1);
        const uint64_t r2 = verusclhash_sv2_2_arm(key2.data(), buf, moved2);
        if (r1 != r2 || key1 != key2) return false;
    }
    return true;
}

}

bool verushash_simd_supported() {
    if (!verus_hardware_allowed()) return false;
    static const bool supported = arm_crypto_hwcap() && verus_arm_matches_portable();
    return supported;
}

bool verushash_arm_hwcap() { return arm_crypto_hwcap(); }
#endif

#if defined(FLOPPA_VERUS_SIMD)
namespace {

#define VERUS_LOAD(p) _mm_loadu_si128(static_cast<const __m128i*>(static_cast<const void*>(p)))
#define VERUS_STORE(p, v) _mm_storeu_si128(static_cast<__m128i*>(static_cast<void*>(p)), (v))

FLOPPA_VERUS_TARGET
void haraka512_simd(uint8_t* out, const uint8_t* in, const uint8_t* rc) {
    const __m128i i0 = VERUS_LOAD(in), i1 = VERUS_LOAD(in + 16), i2 = VERUS_LOAD(in + 32), i3 = VERUS_LOAD(in + 48);
    __m128i s0 = i0, s1 = i1, s2 = i2, s3 = i3, tmp;
    for (int i = 0; i < 5; ++i) {
        for (int j = 0; j < 2; ++j) {
            const int base = 4 * 2 * i + 4 * j;
            s0 = _mm_aesenc_si128(s0, VERUS_LOAD(rc + 16 * base));
            s1 = _mm_aesenc_si128(s1, VERUS_LOAD(rc + 16 * (base + 1)));
            s2 = _mm_aesenc_si128(s2, VERUS_LOAD(rc + 16 * (base + 2)));
            s3 = _mm_aesenc_si128(s3, VERUS_LOAD(rc + 16 * (base + 3)));
        }
        tmp = _mm_unpacklo_epi32(s0, s1);
        s0 = _mm_unpackhi_epi32(s0, s1);
        s1 = _mm_unpacklo_epi32(s2, s3);
        s2 = _mm_unpackhi_epi32(s2, s3);
        s3 = _mm_unpacklo_epi32(s0, s2);
        s0 = _mm_unpackhi_epi32(s0, s2);
        s2 = _mm_unpackhi_epi32(s1, tmp);
        s1 = _mm_unpacklo_epi32(s1, tmp);
    }
    uint8_t buf[64];
    VERUS_STORE(buf, _mm_xor_si128(s0, i0));
    VERUS_STORE(buf + 16, _mm_xor_si128(s1, i1));
    VERUS_STORE(buf + 32, _mm_xor_si128(s2, i2));
    VERUS_STORE(buf + 48, _mm_xor_si128(s3, i3));
    std::memcpy(out, buf + 8, 8);
    std::memcpy(out + 8, buf + 24, 8);
    std::memcpy(out + 16, buf + 32, 8);
    std::memcpy(out + 24, buf + 48, 8);
}

FLOPPA_VERUS_TARGET
void haraka256_simd(uint8_t* out, const uint8_t* in) {
    const __m128i i0 = VERUS_LOAD(in), i1 = VERUS_LOAD(in + 16);
    __m128i s0 = i0, s1 = i1, tmp;
    for (int i = 0; i < 5; ++i) {
        for (int j = 0; j < 2; ++j) {
            s0 = _mm_aesenc_si128(s0, VERUS_LOAD(kHarakaRoundConstants[2 * 2 * i + 2 * j]));
            s1 = _mm_aesenc_si128(s1, VERUS_LOAD(kHarakaRoundConstants[2 * 2 * i + 2 * j + 1]));
        }
        tmp = _mm_unpacklo_epi32(s0, s1);
        s1 = _mm_unpackhi_epi32(s0, s1);
        s0 = tmp;
    }
    VERUS_STORE(out, _mm_xor_si128(s0, i0));
    VERUS_STORE(out + 16, _mm_xor_si128(s1, i1));
}

#define VERUS_AES2_MIX2(s0, s1, rc, rci)                                   \
    do {                                                                    \
        s0 = _mm_aesenc_si128(s0, VERUS_LOAD((rc) + 16 * (rci)));           \
        s1 = _mm_aesenc_si128(s1, VERUS_LOAD((rc) + 16 * ((rci) + 1)));     \
        s0 = _mm_aesenc_si128(s0, VERUS_LOAD((rc) + 16 * ((rci) + 2)));     \
        s1 = _mm_aesenc_si128(s1, VERUS_LOAD((rc) + 16 * ((rci) + 3)));     \
        const __m128i mixed_lo = _mm_unpacklo_epi32(s0, s1);                \
        s1 = _mm_unpackhi_epi32(s0, s1);                                    \
        s0 = mixed_lo;                                                      \
    } while (0)

FLOPPA_VERUS_TARGET
uint64_t verusclhash_sv2_2_simd(uint8_t* key, const uint8_t* buf, uint8_t** moved) {
    const uint64_t mask = kVerusKeyMask >> 4;
    const __m128i b0 = VERUS_LOAD(buf), b1 = VERUS_LOAD(buf + 16), b2 = VERUS_LOAD(buf + 32), b3 = VERUS_LOAD(buf + 48);
    const __m128i pbuf_copy[4] = {_mm_xor_si128(b0, b2), _mm_xor_si128(b1, b3), b2, b3};

    __m128i acc = VERUS_LOAD(key + 16 * (mask + 2));
    for (int round = 0; round < 32; ++round) {
        const uint64_t selector = static_cast<uint64_t>(_mm_cvtsi128_si64(acc));
        uint8_t* rand_lane = key + 16 * ((selector >> 5) & mask);
        uint8_t* randex_lane = key + 16 * ((selector >> 32) & mask);
        *moved++ = rand_lane;
        *moved++ = randex_lane;
        const size_t index = selector & 3;
        const __m128i pbuf = pbuf_copy[index];
        const __m128i pbuf_alt = pbuf_copy[(selector & 1) ? index - 1 : index + 1];

        switch (selector & 0x1c) {
            case 0x00: {
                const __m128i temp1 = VERUS_LOAD(randex_lane);
                const __m128i add1 = _mm_xor_si128(temp1, pbuf_alt);
                acc = _mm_xor_si128(_mm_clmulepi64_si128(add1, add1, 0x10), acc);
                const __m128i tempa2 = _mm_xor_si128(_mm_mulhrs_epi16(acc, temp1), temp1);
                const __m128i temp12 = VERUS_LOAD(rand_lane);
                VERUS_STORE(rand_lane, tempa2);
                const __m128i add12 = _mm_xor_si128(temp12, pbuf);
                acc = _mm_xor_si128(_mm_clmulepi64_si128(add12, add12, 0x10), acc);
                VERUS_STORE(randex_lane, _mm_xor_si128(_mm_mulhrs_epi16(acc, temp12), temp12));
                break;
            }
            case 0x04: {
                const __m128i temp1 = VERUS_LOAD(rand_lane);
                const __m128i add1 = _mm_xor_si128(temp1, pbuf);
                acc = _mm_xor_si128(_mm_clmulepi64_si128(add1, add1, 0x10), acc);
                acc = _mm_xor_si128(_mm_clmulepi64_si128(pbuf, pbuf, 0x10), acc);
                const __m128i tempa2 = _mm_xor_si128(_mm_mulhrs_epi16(acc, temp1), temp1);
                const __m128i temp12 = VERUS_LOAD(randex_lane);
                VERUS_STORE(randex_lane, tempa2);
                acc = _mm_xor_si128(_mm_xor_si128(temp12, pbuf_alt), acc);
                VERUS_STORE(rand_lane, _mm_xor_si128(_mm_mulhrs_epi16(acc, temp12), temp12));
                break;
            }
            case 0x08: {
                const __m128i temp1 = VERUS_LOAD(randex_lane);
                acc = _mm_xor_si128(_mm_xor_si128(temp1, pbuf), acc);
                const __m128i tempa2 = _mm_xor_si128(_mm_mulhrs_epi16(acc, temp1), temp1);
                const __m128i temp12 = VERUS_LOAD(rand_lane);
                VERUS_STORE(rand_lane, tempa2);
                const __m128i add12 = _mm_xor_si128(temp12, pbuf_alt);
                acc = _mm_xor_si128(_mm_clmulepi64_si128(add12, add12, 0x10), acc);
                acc = _mm_xor_si128(_mm_clmulepi64_si128(pbuf_alt, pbuf_alt, 0x10), acc);
                VERUS_STORE(randex_lane, _mm_xor_si128(_mm_mulhrs_epi16(acc, temp12), temp12));
                break;
            }
            case 0x0c: {
                const __m128i temp1 = VERUS_LOAD(rand_lane);
                const __m128i add1 = _mm_xor_si128(temp1, pbuf_alt);
                const int32_t divisor = static_cast<int32_t>(static_cast<uint32_t>(selector));
                acc = _mm_xor_si128(add1, acc);
                const int64_t dividend = static_cast<int64_t>(_mm_cvtsi128_si64(acc));
                acc = _mm_xor_si128(_mm_cvtsi32_si128(static_cast<int>(static_cast<uint32_t>(dividend % divisor))), acc);
                const __m128i tempa2 = _mm_xor_si128(_mm_mulhrs_epi16(acc, temp1), temp1);
                if (dividend & 1) {
                    const __m128i temp12 = VERUS_LOAD(randex_lane);
                    VERUS_STORE(randex_lane, tempa2);
                    const __m128i add12 = _mm_xor_si128(temp12, pbuf);
                    acc = _mm_xor_si128(_mm_clmulepi64_si128(add12, add12, 0x10), acc);
                    acc = _mm_xor_si128(_mm_clmulepi64_si128(pbuf, pbuf, 0x10), acc);
                    VERUS_STORE(rand_lane, _mm_xor_si128(_mm_mulhrs_epi16(acc, temp12), temp12));
                } else {
                    const __m128i tempb3 = VERUS_LOAD(randex_lane);
                    VERUS_STORE(randex_lane, tempa2);
                    VERUS_STORE(rand_lane, tempb3);
                    acc = _mm_xor_si128(pbuf, acc);
                }
                break;
            }
            case 0x10: {
                const uint8_t* rc = rand_lane;
                __m128i temp1 = pbuf_alt;
                __m128i temp2 = pbuf;
                VERUS_AES2_MIX2(temp1, temp2, rc, 0);
                VERUS_AES2_MIX2(temp1, temp2, rc, 4);
                VERUS_AES2_MIX2(temp1, temp2, rc, 8);
                acc = _mm_xor_si128(temp1, acc);
                acc = _mm_xor_si128(temp2, acc);
                const __m128i tempa1 = VERUS_LOAD(rand_lane);
                const __m128i tempa3 = _mm_xor_si128(tempa1, _mm_mulhrs_epi16(acc, tempa1));
                const __m128i tempa4 = VERUS_LOAD(randex_lane);
                VERUS_STORE(randex_lane, tempa3);
                VERUS_STORE(rand_lane, tempa4);
                break;
            }
            case 0x14: {
                const __m128i buftmp = pbuf_alt;
                uint64_t rounds = selector >> 61;
                const uint8_t* rc = rand_lane;
                uint64_t aesround = 0;
                do {
                    if (selector & (static_cast<uint64_t>(0x10000000) << rounds)) {
                        const __m128i onekey = VERUS_LOAD(rc);
                        rc += 16;
                        const __m128i add1 = _mm_xor_si128(onekey, (rounds & 1) ? pbuf : buftmp);
                        acc = _mm_xor_si128(_mm_clmulepi64_si128(add1, add1, 0x10), acc);
                    } else {
                        __m128i onekey = VERUS_LOAD(rc);
                        rc += 16;
                        __m128i temp2 = (rounds & 1) ? buftmp : pbuf;
                        const uint64_t roundidx = aesround++ << 2;
                        VERUS_AES2_MIX2(onekey, temp2, rc, roundidx);
                        acc = _mm_xor_si128(onekey, acc);
                        acc = _mm_xor_si128(temp2, acc);
                    }
                } while (rounds--);
                const __m128i tempa1 = VERUS_LOAD(rand_lane);
                const __m128i tempa3 = _mm_xor_si128(tempa1, _mm_mulhrs_epi16(acc, tempa1));
                const __m128i tempa4 = VERUS_LOAD(randex_lane);
                VERUS_STORE(randex_lane, tempa3);
                VERUS_STORE(rand_lane, tempa4);
                break;
            }
            case 0x18: {
                const __m128i buftmp = pbuf_alt;
                uint64_t rounds = selector >> 61;
                const uint8_t* rc = rand_lane;
                __m128i onekey = _mm_setzero_si128();
                do {
                    if (selector & (static_cast<uint64_t>(0x10000000) << rounds)) {
                        onekey = _mm_xor_si128(VERUS_LOAD(rc), (rounds & 1) ? pbuf : buftmp);
                        rc += 16;
                        const int32_t divisor = static_cast<int32_t>(static_cast<uint32_t>(selector));
                        const int64_t dividend = static_cast<int64_t>(_mm_cvtsi128_si64(onekey));
                        acc = _mm_xor_si128(_mm_cvtsi32_si128(static_cast<int>(static_cast<uint32_t>(dividend % divisor))), acc);
                    } else {
                        const __m128i add1 = _mm_xor_si128(VERUS_LOAD(rc), (rounds & 1) ? buftmp : pbuf);
                        rc += 16;
                        onekey = _mm_clmulepi64_si128(add1, add1, 0x10);
                        acc = _mm_xor_si128(_mm_mulhrs_epi16(acc, onekey), acc);
                    }
                } while (rounds--);
                const __m128i tempa4 = _mm_xor_si128(VERUS_LOAD(randex_lane), acc);
                VERUS_STORE(randex_lane, onekey);
                VERUS_STORE(rand_lane, tempa4);
                break;
            }
            case 0x1c: {
                const __m128i temp2 = VERUS_LOAD(randex_lane);
                const __m128i add1 = _mm_xor_si128(pbuf, temp2);
                acc = _mm_xor_si128(_mm_clmulepi64_si128(add1, add1, 0x10), acc);
                const __m128i tempa2 = _mm_xor_si128(_mm_mulhrs_epi16(acc, temp2), temp2);
                const __m128i tempa3 = VERUS_LOAD(rand_lane);
                VERUS_STORE(rand_lane, tempa2);
                acc = _mm_xor_si128(tempa3, acc);
                acc = _mm_xor_si128(pbuf_alt, acc);
                VERUS_STORE(randex_lane, _mm_xor_si128(_mm_mulhrs_epi16(acc, tempa3), tempa3));
                break;
            }
        }
    }

    const __m128i lengths = _mm_set_epi64x(1024, 64);
    acc = _mm_xor_si128(acc, _mm_clmulepi64_si128(lengths, lengths, 0x10));
    const __m128i c = _mm_cvtsi64_si128(27);
    const __m128i q2 = _mm_clmulepi64_si128(acc, c, 0x01);
    const __m128i q3 = _mm_shuffle_epi8(_mm_setr_epi8(0, 27, 54, 45, 108, 119, 90, 65, static_cast<char>(216), static_cast<char>(195),
                                                      static_cast<char>(238), static_cast<char>(245), static_cast<char>(180),
                                                      static_cast<char>(175), static_cast<char>(130), static_cast<char>(153)),
                                        _mm_srli_si128(q2, 8));
    return static_cast<uint64_t>(_mm_cvtsi128_si64(_mm_xor_si128(q3, _mm_xor_si128(q2, acc))));
}

#undef VERUS_AES2_MIX2
#undef VERUS_LOAD
#undef VERUS_STORE

bool detect_verus_simd() {
#if defined(_MSC_VER)
    int info[4] = {0, 0, 0, 0};
    __cpuid(info, 1);
    const unsigned ecx = static_cast<unsigned>(info[2]);
#else
    unsigned eax = 0, ebx = 0, ecx = 0, edx = 0;
    if (!__get_cpuid(1, &eax, &ebx, &ecx, &edx)) return false;
#endif
    const bool pclmul = (ecx & (1u << 1)) != 0;
    const bool ssse3 = (ecx & (1u << 9)) != 0;
    const bool sse41 = (ecx & (1u << 19)) != 0;
    const bool aes = (ecx & (1u << 25)) != 0;
    return pclmul && ssse3 && sse41 && aes;
}

}

bool verushash_simd_supported() {
    if (!verus_hardware_allowed()) return false;
    static const bool supported = detect_verus_simd();
    return supported;
}
#elif !defined(FLOPPA_VERUS_ARM)
bool verushash_simd_supported() { return false; }
#endif

#if !defined(FLOPPA_VERUS_ARM)
bool verushash_arm_hwcap() { return false; }
#endif

void haraka256_portable(uint8_t out[32], const uint8_t in[32]) {
    uint8_t s[32], tmp[16];
    std::memcpy(s, in, 32);
    for (int i = 0; i < 5; ++i) {
        for (int j = 0; j < 2; ++j) {
            aesenc(s, kHarakaRoundConstants[2 * 2 * i + 2 * j]);
            aesenc(s + 16, kHarakaRoundConstants[2 * 2 * i + 2 * j + 1]);
        }
        unpacklo32(tmp, s, s + 16);
        unpackhi32(s + 16, s, s + 16);
        std::memcpy(s, tmp, 16);
    }
    for (int i = 0; i < 32; ++i) out[i] = static_cast<uint8_t>(in[i] ^ s[i]);
}

void haraka512_portable(uint8_t out[32], const uint8_t in[64]) {
    haraka512_with(out, in, kHarakaRoundConstants[0]);
}

void haraka512_keyed_portable(uint8_t out[32], const uint8_t in[64], const uint8_t* round_keys) {
    haraka512_with(out, in, round_keys);
}

VerusHasherV2_2::VerusHasherV2_2(VerusImplementation implementation) : key_(kVerusKeySize + (kVerusKeyMask + 1), 0) {
    const bool simd = implementation == VerusImplementation::Simd ||
                      (implementation == VerusImplementation::Auto && verushash_simd_supported());
    if (simd && !verushash_simd_supported())
        throw std::runtime_error("VerusHash hardware path requested without the CPU support it needs");
#if defined(FLOPPA_VERUS_SIMD)
    if (simd) {
        simd_ = true;
        name_ = "AES-NI/PCLMULQDQ";
        haraka512_ = &haraka512_simd;
        haraka256_ = &haraka256_simd;
        clhash_ = &verusclhash_sv2_2_simd;
        return;
    }
#endif
#if defined(FLOPPA_VERUS_ARM)
    if (simd) {
        simd_ = true;
        name_ = "ARMv8 AES/PMULL";
        haraka512_ = &haraka512_arm;
        haraka256_ = &haraka256_arm;
        clhash_ = &verusclhash_sv2_2_arm;
        return;
    }
#endif
    haraka512_ = &haraka512_with;
    haraka256_ = &haraka256_portable;
    clhash_ = &verusclhash_sv2_2;
}

void VerusHasherV2_2::reset() {
    cur_ = buf1_;
    result_ = buf2_;
    cur_pos_ = 0;
    std::memset(buf1_, 0, sizeof(buf1_));
}

void VerusHasherV2_2::write(const uint8_t* data, size_t len) {
    for (size_t pos = 0; pos < len;) {
        const size_t room = 32 - cur_pos_;
        if (len - pos >= room) {
            std::memcpy(cur_ + 32 + cur_pos_, data + pos, room);
            haraka512_(result_, cur_, kHarakaRoundConstants[0]);
            std::swap(cur_, result_);
            pos += room;
            cur_pos_ = 0;
        } else {
            std::memcpy(cur_ + 32 + cur_pos_, data + pos, len - pos);
            cur_pos_ += len - pos;
            pos = len;
        }
    }
}

uint8_t* VerusHasherV2_2::key_for_chain_state() {
    uint8_t* key = key_.data();
    const size_t refresh = static_cast<size_t>(kVerusKeyMask + 1);
    if (!key_valid_ || std::memcmp(key_seed_, cur_, 32) != 0) {
        const uint8_t* src = cur_;
        uint8_t* dst = key;
        for (size_t i = 0; i < kVerusKeySize / 32; ++i) {
            haraka256_(dst, src);
            src = dst;
            dst += 32;
        }
        std::memcpy(key_seed_, cur_, 32);
        std::memcpy(key + kVerusKeySize, key, refresh);
        key_valid_ = true;
        moved_valid_ = false;
    } else if (moved_valid_) {
        for (uint8_t* lane : moved_) std::memcpy(lane, lane + kVerusKeySize, 16);
    } else {
        std::memcpy(key, key + kVerusKeySize, refresh);
    }
    return key;
}

void VerusHasherV2_2::finalize2b(uint8_t out[32]) {
    {
        size_t pos = cur_pos_;
        size_t left = 32 - pos;
        do {
            const size_t len = left > 16 ? 16 : left;
            std::memcpy(cur_ + 32 + pos, cur_, len);
            pos += len;
            left -= len;
        } while (left > 0);
    }
    uint8_t* key = key_for_chain_state();
    const uint64_t intermediate = clhash_(key, cur_, moved_);
    moved_valid_ = true;
    {
        size_t pos = cur_pos_;
        size_t left = 32 - pos;
        do {
            const size_t len = left > 8 ? 8 : left;
            std::memcpy(cur_ + 32 + pos, &intermediate, len);
            pos += len;
            left -= len;
        } while (left > 0);
    }
    const uint64_t offset = intermediate & (kVerusKeyMask >> 4);
    haraka512_(out, cur_, key + 16 * offset);
}

std::array<uint8_t, 32> VerusHasherV2_2::hash(const uint8_t* data, size_t len) {
    reset();
    write(data, len);
    std::array<uint8_t, 32> out{};
    finalize2b(out.data());
    prepared_valid_ = false;
    return out;
}

void VerusHasherV2_2::prepare(const uint8_t* prefix, size_t len) {
    prepared_valid_ = false;
    if (len % 32 != 0) throw std::invalid_argument("VerusHash prefix length must be a multiple of 32");
    reset();
    write(prefix, len);
    std::memcpy(prepared_, cur_, sizeof(prepared_));
    prepared_valid_ = cur_pos_ == 0;
}

std::array<uint8_t, 32> VerusHasherV2_2::hash_tail(const uint8_t* tail, size_t len) {
    std::array<uint8_t, 32> out{};
    if (!prepared_valid_) throw std::logic_error("VerusHash tail requires a prepared prefix");
    if (len >= 32) throw std::invalid_argument("VerusHash tail must be shorter than 32 bytes");
    cur_ = buf1_;
    result_ = buf2_;
    std::memcpy(cur_, prepared_, sizeof(prepared_));
    if (len) std::memcpy(cur_ + 32, tail, len);
    cur_pos_ = len;
    finalize2b(out.data());
    return out;
}

bool verus_clear_non_canonical(uint8_t* data, size_t len) {
    if (len < kVerusHashedSize) return false;
    uint8_t* solution = data + kVerusHeaderSize + 3;
    const uint32_t version = static_cast<uint32_t>(solution[0]) | (static_cast<uint32_t>(solution[1]) << 8) |
                             (static_cast<uint32_t>(solution[2]) << 16) | (static_cast<uint32_t>(solution[3]) << 24);
    if (version <= 6 || solution[5] == 0) return false;
    std::memset(data + 4, 0, 32 + 32 + 32);
    std::memset(data + 4 + 32 + 32 + 32 + 4, 0, 4);
    std::memset(data + 4 + 32 + 32 + 32 + 4 + 4, 0, 32);
    std::memset(solution + 8, 0, 32 + 32);
    return true;
}

std::array<uint8_t, 32> verus_share_hash(VerusHasherV2_2& hasher, std::vector<uint8_t> data) {
    verus_clear_non_canonical(data.data(), data.size());
    return hasher.hash(data.data(), data.size());
}

namespace {
#include "crypto/verushash_reference_block.inc"
}

const std::array<uint8_t, kVerusHashedSize>& verushash_reference_block() {
    static const std::array<uint8_t, kVerusHashedSize> block = [] {
        std::array<uint8_t, kVerusHashedSize> bytes{};
        if (!hex_to_bytes(kReferenceBlockHex, bytes.data(), bytes.size())) bytes.fill(0);
        return bytes;
    }();
    return block;
}

bool verushash_self_test(std::string& detail) {
    VerusHasherV2_2 hasher;
    const auto& block = verushash_reference_block();
    std::vector<uint8_t> data(block.begin(), block.end());
    const std::array<uint8_t, 32> full = verus_share_hash(hasher, data);

    verus_clear_non_canonical(data.data(), data.size());
    hasher.prepare(data.data(), kVerusHashedSize - kVerusNonceSpaceSize);
    const std::array<uint8_t, 32> fast =
        hasher.hash_tail(data.data() + kVerusHashedSize - kVerusNonceSpaceSize, kVerusNonceSpaceSize);

    VerusHasherV2_2 portable(VerusImplementation::Portable);
    const std::array<uint8_t, 32> reference = verus_share_hash(portable, std::vector<uint8_t>(block.begin(), block.end()));

    std::array<uint8_t, 32> display{};
    std::reverse_copy(full.begin(), full.end(), display.begin());
    const std::string got = to_hex(display.data(), display.size());
    if (got != kReferenceBlockHashDisplay || fast != full || reference != full) {
        detail = std::string("VerusHash 2.2 self-test FAILED (") + hasher.implementation_name() + ") on VRSC block " +
                 std::to_string(kReferenceBlockHeight) + ": got " + got + (fast != full ? " (fast path disagrees)" : "") +
                 (reference != full ? " (portable reference disagrees)" : "") + ", want " + kReferenceBlockHashDisplay;
        return false;
    }
    detail = std::string("VerusHash 2.2 self-test passed (") + hasher.implementation_name() + ", VRSC block " +
             std::to_string(kReferenceBlockHeight) + " hash matches the chain)";
    return true;
}

}
