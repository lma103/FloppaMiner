#pragma once

#include <cstdint>

#if defined(_MSC_VER)
#include <intrin.h>
#endif

namespace floppa {

inline uint32_t rotl32(uint32_t x, unsigned c) {
    c &= 31u;
    return c == 0 ? x : (x << c) | (x >> (32u - c));
}

inline uint32_t rotr32(uint32_t x, unsigned c) {
    c &= 31u;
    return c == 0 ? x : (x >> c) | (x << (32u - c));
}

inline uint32_t clz32(uint32_t x) {
    if (x == 0) return 32;
#if defined(_MSC_VER)
    unsigned long index;
    _BitScanReverse(&index, x);
    return 31u - static_cast<uint32_t>(index);
#else
    return static_cast<uint32_t>(__builtin_clz(x));
#endif
}

inline uint32_t popcount32(uint32_t x) {
#if defined(_MSC_VER)
    return static_cast<uint32_t>(__popcnt(x));
#else
    return static_cast<uint32_t>(__builtin_popcount(x));
#endif
}

inline uint32_t mul_hi32(uint32_t a, uint32_t b) {
    return static_cast<uint32_t>((static_cast<uint64_t>(a) * static_cast<uint64_t>(b)) >> 32);
}

constexpr uint32_t fnv_prime = 0x01000193u;
constexpr uint32_t fnv_offset_basis = 0x811c9dc5u;

inline uint32_t fnv1(uint32_t u, uint32_t v) {
    return (u * fnv_prime) ^ v;
}

inline uint32_t fnv1a(uint32_t u, uint32_t v) {
    return (u ^ v) * fnv_prime;
}

}
