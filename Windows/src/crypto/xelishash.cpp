#include "xelishash.hpp"

#include <cmath>
#include <cstring>

#include "blake3.hpp"
#include "chacha.hpp"

#if defined(_MSC_VER) && !defined(__clang__)
#include <intrin.h>
#endif

namespace floppa {
namespace {

constexpr size_t kBufferWords = kXelisV3Words / 2;
constexpr uint32_t kIterations = 2;
constexpr size_t kChunkBytes = 32;
constexpr size_t kChunks = 4;
constexpr size_t kNonceBytes = 12;
constexpr uint8_t kAesKey[16] = {'x', 'e', 'l', 'i', 's', 'h', 'a', 's', 'h', '-', 'p', 'o', 'w', '-', 'v', '3'};

struct U128 {
    uint64_t lo;
    uint64_t hi;
};

inline U128 mul64(uint64_t a, uint64_t b) {
#if defined(_MSC_VER) && !defined(__clang__) && defined(_M_X64)
    uint64_t hi = 0;
    const uint64_t lo = _umul128(a, b, &hi);
    return {lo, hi};
#elif defined(__SIZEOF_INT128__)
    const unsigned __int128 product = static_cast<unsigned __int128>(a) * b;
    return {static_cast<uint64_t>(product), static_cast<uint64_t>(product >> 64)};
#else
    const uint64_t a_lo = a & 0xffffffffULL, a_hi = a >> 32, b_lo = b & 0xffffffffULL, b_hi = b >> 32;
    const uint64_t ll = a_lo * b_lo, hl = a_hi * b_lo, lh = a_lo * b_hi, hh = a_hi * b_hi;
    const uint64_t cross = (ll >> 32) + (hl & 0xffffffffULL) + lh;
    return {(cross << 32) | (ll & 0xffffffffULL), (hl >> 32) + (cross >> 32) + hh};
#endif
}

inline uint64_t divide_128_by_64(uint64_t hi, uint64_t lo, uint64_t divisor, uint64_t* remainder) {
#if defined(_MSC_VER) && !defined(__clang__) && defined(_M_X64)
    return _udiv128(hi, lo, divisor, remainder);
#elif defined(__SIZEOF_INT128__)
    const unsigned __int128 numerator = (static_cast<unsigned __int128>(hi) << 64) | lo;
    *remainder = static_cast<uint64_t>(numerator % divisor);
    return static_cast<uint64_t>(numerator / divisor);
#else
    uint64_t quotient = 0;
    uint64_t rem = hi;
    for (int bit = 63; bit >= 0; --bit) {
        const bool carry = (rem >> 63) != 0;
        rem = (rem << 1) | ((lo >> bit) & 1u);
        if (carry || rem >= divisor) {
            rem -= divisor;
            quotient |= 1ull << bit;
        }
    }
    *remainder = rem;
    return quotient;
#endif
}

inline int count_leading_zeros(uint64_t value) {
    int count = 0;
    for (uint64_t bit = 1ull << 63; bit != 0 && (value & bit) == 0; bit >>= 1) ++count;
    return count;
}

inline bool less(U128 a, U128 b) { return a.hi != b.hi ? a.hi < b.hi : a.lo < b.lo; }

inline U128 subtract(U128 a, U128 b) {
    const uint64_t lo = a.lo - b.lo;
    return {lo, a.hi - b.hi - (a.lo < b.lo ? 1u : 0u)};
}

U128 divide(U128 n, U128 d, U128* remainder) {
    if (d.hi == 0) {
        const uint64_t high_quotient = n.hi / d.lo;
        uint64_t rem = 0;
        const uint64_t low_quotient = divide_128_by_64(n.hi % d.lo, n.lo, d.lo, &rem);
        if (remainder) *remainder = {rem, 0};
        return {low_quotient, high_quotient};
    }
    if (less(n, d)) {
        if (remainder) *remainder = n;
        return {0, 0};
    }
    const int shift = count_leading_zeros(d.hi);
    const uint64_t top = shift == 0 ? d.hi : (d.hi << shift) | (d.lo >> (64 - shift));
    const U128 half = {(n.lo >> 1) | (n.hi << 63), n.hi >> 1};
    uint64_t unused = 0;
    const uint64_t q1 = divide_128_by_64(half.hi, half.lo, top, &unused);
    uint64_t q0 = shift == 0 ? (q1 >> 63) : ((q1 << shift) >> 63) | ((q1 >> (64 - shift)) << 1);
    if (q0 != 0) --q0;
    const U128 low = mul64(q0, d.lo);
    U128 product = {low.lo, low.hi + q0 * d.hi};
    U128 rem = subtract(n, product);
    if (!less(rem, d)) {
        ++q0;
        rem = subtract(rem, d);
    }
    if (remainder) *remainder = rem;
    return {q0, 0};
}

inline uint64_t rotl64(uint64_t value, uint32_t count) {
    count &= 63;
    return count == 0 ? value : (value << count) | (value >> (64 - count));
}

inline uint64_t rotr64(uint64_t value, uint32_t count) {
    count &= 63;
    return count == 0 ? value : (value >> count) | (value << (64 - count));
}

inline uint64_t murmur3(uint64_t seed) {
    seed ^= seed >> 55;
    seed *= 0xff51afd7ed558ccdull;
    seed ^= seed >> 32;
    seed *= 0xc4ceb9fe1a85ec53ull;
    seed ^= seed >> 15;
    return seed;
}

inline size_t map_index(uint64_t x) {
    x ^= x >> 33;
    x *= 0xff51afd7ed558ccdull;
    return static_cast<size_t>(mul64(x, kBufferWords).hi);
}

inline bool pick_half(uint64_t seed) { return (murmur3(seed) & (1ull << 58)) != 0; }

uint64_t integer_sqrt(uint64_t n) {
    if (n < 2) return n;
    const uint64_t approx = static_cast<uint64_t>(std::sqrt(static_cast<double>(n)));
    if (approx * approx > n) return approx - 1;
    if ((approx + 1) * (approx + 1) <= n) return approx + 1;
    return approx;
}

uint64_t multiply_mod(uint64_t a, uint64_t b, uint64_t modulus) {
    const U128 product = mul64(a, b);
    uint64_t remainder = 0;
    divide_128_by_64(product.hi % modulus, product.lo, modulus, &remainder);
    return remainder;
}

uint64_t modular_power(uint64_t base, uint64_t exponent, uint64_t modulus) {
    if (modulus == 0) return 0;
    uint64_t result = 1;
    base %= modulus;
    while (exponent > 0) {
        if (exponent & 1) result = multiply_mod(result, base, modulus);
        base = multiply_mod(base, base, modulus);
        exponent /= 2;
    }
    return result;
}

uint64_t quotient_low(uint64_t high, uint64_t low, uint64_t divisor) {
    const U128 q = divide({low, high}, {divisor, 0}, nullptr);
    return q.lo;
}

struct AesTables {
    uint8_t sbox[256];

    AesTables() {
        uint8_t p = 1, q = 1;
        do {
            p = static_cast<uint8_t>(p ^ (p << 1) ^ ((p & 0x80) ? 0x1b : 0));
            q ^= static_cast<uint8_t>(q << 1);
            q ^= static_cast<uint8_t>(q << 2);
            q ^= static_cast<uint8_t>(q << 4);
            if (q & 0x80) q ^= 0x09;
            const uint8_t rotated = static_cast<uint8_t>(q ^ ((q << 1) | (q >> 7)) ^ ((q << 2) | (q >> 6)) ^
                                                         ((q << 3) | (q >> 5)) ^ ((q << 4) | (q >> 4)));
            sbox[p] = static_cast<uint8_t>(rotated ^ 0x63);
        } while (p != 1);
        sbox[0] = 0x63;
    }
};

const AesTables& aes_tables() {
    static const AesTables tables;
    return tables;
}

inline uint8_t xtime(uint8_t x) { return static_cast<uint8_t>((x << 1) ^ ((x & 0x80) ? 0x1b : 0)); }

void aes_encrypt_round(uint8_t block[16], const uint8_t key[16]) {
    const AesTables& tables = aes_tables();
    uint8_t shifted[16];
    for (int column = 0; column < 4; ++column)
        for (int row = 0; row < 4; ++row)
            shifted[row + 4 * column] = tables.sbox[block[row + 4 * ((column + row) % 4)]];
    for (int column = 0; column < 4; ++column) {
        const uint8_t* in = shifted + 4 * column;
        const uint8_t all = static_cast<uint8_t>(in[0] ^ in[1] ^ in[2] ^ in[3]);
        for (int row = 0; row < 4; ++row)
            block[row + 4 * column] =
                static_cast<uint8_t>(in[row] ^ all ^ xtime(static_cast<uint8_t>(in[row] ^ in[(row + 1) % 4])) ^
                                     key[row + 4 * column]);
    }
}

void stage_one(const uint8_t input[kXelisInputSize], uint8_t* scratch) {
    constexpr size_t output_bytes = kXelisV3ScratchBytes;
    uint8_t key[kChunkBytes * kChunks] = {};
    std::memcpy(key, input, kXelisInputSize);
    uint8_t buffer[kChunkBytes * 2];
    uint8_t input_hash[32];
    blake3_hash(input, kXelisInputSize, buffer);
    uint8_t* target = scratch;
    for (size_t chunk = 0; chunk < kChunks; ++chunk) {
        if (chunk != 0) std::memcpy(buffer, input_hash, kChunkBytes);
        std::memcpy(buffer + kChunkBytes, key + chunk * kChunkBytes, kChunkBytes);
        blake3_hash(buffer, sizeof(buffer), input_hash);
        const uint8_t* nonce = chunk == 0 ? buffer : target - kNonceBytes;
        chacha_keystream(input_hash, nonce, 0, 8, target, output_bytes / kChunks);
        target += output_bytes / kChunks;
    }
}

void stage_three(uint64_t* scratch) {
    uint64_t* buffer_a = scratch;
    uint64_t* buffer_b = scratch + kBufferWords;
    uint64_t addr_a = buffer_b[kBufferWords - 1];
    uint64_t addr_b = buffer_a[kBufferWords - 1] >> 32;
    uint32_t r = 0;
    for (uint32_t i = 0; i < kIterations; ++i) {
        const uint64_t mem_a = buffer_a[map_index(addr_a)];
        const uint64_t mem_b = buffer_b[map_index(mem_a ^ addr_b)];
        uint8_t block[16];
        for (int b = 0; b < 8; ++b) {
            block[b] = static_cast<uint8_t>(mem_b >> (8 * b));
            block[8 + b] = static_cast<uint8_t>(mem_a >> (8 * b));
        }
        aes_encrypt_round(block, kAesKey);
        uint64_t hash1 = 0;
        uint64_t hash2 = 0;
        for (int b = 7; b >= 0; --b) {
            hash1 = (hash1 << 8) | block[b];
            hash2 = (hash2 << 8) | block[8 + b];
        }
        uint64_t result = ~(hash1 ^ hash2);
        for (uint32_t j = 0; j < kBufferWords; ++j) {
            const uint64_t a = buffer_a[map_index(result)];
            const uint64_t b = buffer_b[map_index(a ^ ~rotr64(result, r))];
            const uint64_t c = r < kBufferWords ? buffer_a[r] : buffer_b[r - kBufferWords];
            r = r < kXelisV3Words - 1 ? r + 1 : 0;
            uint64_t v = 0;
            switch (rotl64(result, static_cast<uint32_t>(c)) & 0xf) {
                case 0: {
                    const U128 t1 = {integer_sqrt(b + j), a + i};
                    const uint64_t denominator = murmur3(c ^ result ^ i ^ j) | 1;
                    divide_128_by_64(t1.hi % denominator, t1.lo, denominator, &v);
                    break;
                }
                case 1:
                    v = rotl64((c + i) % integer_sqrt(b | 2), i + j) * integer_sqrt(a + j);
                    break;
                case 2:
                    v = (integer_sqrt(a + i) * integer_sqrt(c + j)) ^ (b + i + j);
                    break;
                case 3: v = (a + b) * c; break;
                case 4: v = (b - c) * a; break;
                case 5: v = c - a + b; break;
                case 6: v = a - b + c; break;
                case 7: v = b * c + a; break;
                case 8: v = c * a + b; break;
                case 9: v = a * b * c; break;
                case 10: {
                    const uint64_t denominator = c | 1;
                    divide_128_by_64(a % denominator, b, denominator, &v);
                    break;
                }
                case 11: {
                    const U128 t1 = {c, b};
                    const U128 t2 = {a | 2, rotl64(result, r)};
                    if (less(t1, t2)) {
                        v = c;
                    } else {
                        U128 remainder{};
                        divide(t1, t2, &remainder);
                        v = remainder.lo;
                    }
                    break;
                }
                case 12: v = quotient_low(c, a, b | 4); break;
                case 13: {
                    const U128 t1 = {b, rotl64(result, r)};
                    const U128 t2 = {c | 8, a};
                    v = less(t2, t1) ? divide(t1, t2, nullptr).lo : (a ^ b);
                    break;
                }
                case 14: v = mul64(a, c).hi + b * c; break;
                default: v = mul64(c, b).hi + a * b + c * rotr64(result, r); break;
            }
            const uint64_t index_seed = v ^ result;
            result = rotl64(index_seed, r);
            const size_t index_t = map_index(index_seed);
            const uint64_t t = (pick_half(v) ? buffer_b[index_t] : buffer_a[index_t]) ^ result;
            const size_t index_a = map_index(t ^ result ^ 0x9e3779b97f4a7c15ull);
            const size_t index_b = map_index(static_cast<uint64_t>(index_a) ^ ~result ^ 0xd2b74407b1ce6e93ull);
            const uint64_t old_a = buffer_a[index_a];
            buffer_a[index_a] = t;
            buffer_b[index_b] ^= old_a ^ rotr64(t, i + j);
        }
        addr_a = modular_power(addr_a, addr_b, result);
        addr_b = integer_sqrt(result) * (r + 1) * integer_sqrt(addr_a);
    }
}

}

void xelis_hash_v3(const uint8_t input[kXelisInputSize], uint64_t* scratch, uint8_t out[32]) {
    uint8_t* bytes = reinterpret_cast<uint8_t*>(scratch);
    stage_one(input, bytes);
    stage_three(scratch);
    blake3_hash(bytes, kXelisV3ScratchBytes, out);
}

}
