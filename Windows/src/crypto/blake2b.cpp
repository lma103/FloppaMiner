#include "blake2b.hpp"

#include <cstring>
#include <stdexcept>

namespace floppa {
namespace {

constexpr uint64_t kIv[8] = {
    0x6a09e667f3bcc908ULL, 0xbb67ae8584caa73bULL, 0x3c6ef372fe94f82bULL, 0xa54ff53a5f1d36f1ULL,
    0x510e527fade682d1ULL, 0x9b05688c2b3e6c1fULL, 0x1f83d9abfb41bd6bULL, 0x5be0cd19137e2179ULL,
};

constexpr uint8_t kSigma[12][16] = {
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

inline uint64_t rotr64(uint64_t x, unsigned n) { return (x >> n) | (x << (64 - n)); }

inline uint64_t load64(const uint8_t* p) {
    uint64_t v = 0;
    for (int i = 7; i >= 0; --i) v = (v << 8) | p[i];
    return v;
}

inline void store64(uint8_t* p, uint64_t v) {
    for (int i = 0; i < 8; ++i) p[i] = static_cast<uint8_t>(v >> (8 * i));
}

}

void blake2b_compress(uint64_t h[8], const uint8_t block[128], uint64_t t0, uint64_t t1, bool last) {
    uint64_t m[16];
    for (int i = 0; i < 16; ++i) m[i] = load64(block + 8 * i);
    uint64_t v[16];
    for (int i = 0; i < 8; ++i) {
        v[i] = h[i];
        v[i + 8] = kIv[i];
    }
    v[12] ^= t0;
    v[13] ^= t1;
    if (last) v[14] = ~v[14];
    auto g = [&v](int a, int b, int c, int d, uint64_t x, uint64_t y) {
        v[a] = v[a] + v[b] + x;
        v[d] = rotr64(v[d] ^ v[a], 32);
        v[c] = v[c] + v[d];
        v[b] = rotr64(v[b] ^ v[c], 24);
        v[a] = v[a] + v[b] + y;
        v[d] = rotr64(v[d] ^ v[a], 16);
        v[c] = v[c] + v[d];
        v[b] = rotr64(v[b] ^ v[c], 63);
    };
    for (int r = 0; r < 12; ++r) {
        const uint8_t* s = kSigma[r];
        g(0, 4, 8, 12, m[s[0]], m[s[1]]);
        g(1, 5, 9, 13, m[s[2]], m[s[3]]);
        g(2, 6, 10, 14, m[s[4]], m[s[5]]);
        g(3, 7, 11, 15, m[s[6]], m[s[7]]);
        g(0, 5, 10, 15, m[s[8]], m[s[9]]);
        g(1, 6, 11, 12, m[s[10]], m[s[11]]);
        g(2, 7, 8, 13, m[s[12]], m[s[13]]);
        g(3, 4, 9, 14, m[s[14]], m[s[15]]);
    }
    for (int i = 0; i < 8; ++i) h[i] ^= v[i] ^ v[i + 8];
}

void blake2b_init(Blake2bState& state, size_t outlen, const uint8_t* personal) {
    if (outlen == 0 || outlen > 64) throw std::invalid_argument("blake2b: digest length must be 1..64");
    for (int i = 0; i < 8; ++i) state.h[i] = kIv[i];
    state.h[0] ^= 0x01010000ULL ^ static_cast<uint64_t>(outlen);
    if (personal) {
        state.h[6] ^= load64(personal);
        state.h[7] ^= load64(personal + 8);
    }
    state.t[0] = state.t[1] = 0;
    state.buflen = 0;
    state.outlen = outlen;
    std::memset(state.buf, 0, sizeof(state.buf));
}

void blake2b_update(Blake2bState& state, const uint8_t* data, size_t size) {
    while (size > 0) {
        if (state.buflen == sizeof(state.buf)) {
            state.t[0] += sizeof(state.buf);
            if (state.t[0] < sizeof(state.buf)) ++state.t[1];
            blake2b_compress(state.h, state.buf, state.t[0], state.t[1], false);
            state.buflen = 0;
        }
        size_t take = sizeof(state.buf) - state.buflen;
        if (take > size) take = size;
        std::memcpy(state.buf + state.buflen, data, take);
        state.buflen += take;
        data += take;
        size -= take;
    }
}

void blake2b_final(Blake2bState& state, uint8_t* out) {
    state.t[0] += state.buflen;
    if (state.t[0] < state.buflen) ++state.t[1];
    std::memset(state.buf + state.buflen, 0, sizeof(state.buf) - state.buflen);
    blake2b_compress(state.h, state.buf, state.t[0], state.t[1], true);
    uint8_t full[64];
    for (int i = 0; i < 8; ++i) store64(full + 8 * i, state.h[i]);
    std::memcpy(out, full, state.outlen);
}

void blake2b(uint8_t* out, size_t outlen, const uint8_t* data, size_t size) {
    Blake2bState state;
    blake2b_init(state, outlen);
    blake2b_update(state, data, size);
    blake2b_final(state, out);
}

}
