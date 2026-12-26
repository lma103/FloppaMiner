#include "blake3.hpp"

#include <cstring>
#include <stdexcept>

namespace floppa {
namespace {

constexpr uint32_t kIv[8] = {0x6A09E667, 0xBB67AE85, 0x3C6EF372, 0xA54FF53A,
                             0x510E527F, 0x9B05688C, 0x1F83D9AB, 0x5BE0CD19};
constexpr uint8_t kPermutation[16] = {2, 6, 3, 10, 7, 0, 4, 13, 1, 11, 12, 5, 9, 14, 15, 8};

constexpr uint8_t kChunkStart = 1;
constexpr uint8_t kChunkEnd = 2;
constexpr uint8_t kParent = 4;
constexpr uint8_t kRoot = 8;
constexpr size_t kChunkLen = 1024;

inline uint32_t rotr32(uint32_t x, unsigned n) { return (x >> n) | (x << (32 - n)); }

inline void g(uint32_t s[16], int a, int b, int c, int d, uint32_t x, uint32_t y) {
    s[a] = s[a] + s[b] + x;
    s[d] = rotr32(s[d] ^ s[a], 16);
    s[c] = s[c] + s[d];
    s[b] = rotr32(s[b] ^ s[c], 12);
    s[a] = s[a] + s[b] + y;
    s[d] = rotr32(s[d] ^ s[a], 8);
    s[c] = s[c] + s[d];
    s[b] = rotr32(s[b] ^ s[c], 7);
}

}

void blake3_compress(const uint32_t cv[8], const uint8_t block[64], uint8_t block_len, uint64_t counter,
                     uint8_t flags, uint32_t out[16]) {
    uint32_t m[16];
    for (int i = 0; i < 16; ++i)
        m[i] = static_cast<uint32_t>(block[4 * i]) | static_cast<uint32_t>(block[4 * i + 1]) << 8 |
               static_cast<uint32_t>(block[4 * i + 2]) << 16 | static_cast<uint32_t>(block[4 * i + 3]) << 24;
    uint32_t s[16] = {cv[0], cv[1], cv[2], cv[3], cv[4], cv[5], cv[6], cv[7],
                      kIv[0], kIv[1], kIv[2], kIv[3],
                      static_cast<uint32_t>(counter), static_cast<uint32_t>(counter >> 32), block_len, flags};
    for (int round = 0; round < 7; ++round) {
        g(s, 0, 4, 8, 12, m[0], m[1]);
        g(s, 1, 5, 9, 13, m[2], m[3]);
        g(s, 2, 6, 10, 14, m[4], m[5]);
        g(s, 3, 7, 11, 15, m[6], m[7]);
        g(s, 0, 5, 10, 15, m[8], m[9]);
        g(s, 1, 6, 11, 12, m[10], m[11]);
        g(s, 2, 7, 8, 13, m[12], m[13]);
        g(s, 3, 4, 9, 14, m[14], m[15]);
        uint32_t permuted[16];
        for (int i = 0; i < 16; ++i) permuted[i] = m[kPermutation[i]];
        std::memcpy(m, permuted, sizeof(m));
    }
    for (int i = 0; i < 8; ++i) {
        out[i] = s[i] ^ s[i + 8];
        out[i + 8] = s[i + 8] ^ cv[i];
    }
}

void blake3_single_chunk(const uint8_t* data, size_t size, uint8_t* out, size_t outlen) {
    if (size > kBlake3MaxSingleChunk) throw std::invalid_argument("blake3: input longer than one chunk");
    uint32_t cv[8];
    std::memcpy(cv, kIv, sizeof(cv));
    size_t offset = 0;
    bool first = true;
    while (size - offset > 64) {
        uint32_t state[16];
        blake3_compress(cv, data + offset, 64, 0, first ? kChunkStart : 0, state);
        std::memcpy(cv, state, sizeof(cv));
        offset += 64;
        first = false;
    }
    uint8_t last[64] = {};
    const uint8_t last_len = static_cast<uint8_t>(size - offset);
    if (last_len) std::memcpy(last, data + offset, last_len);
    const uint8_t flags = static_cast<uint8_t>((first ? kChunkStart : 0) | kChunkEnd | kRoot);
    for (uint64_t counter = 0; outlen > 0; ++counter) {
        uint32_t words[16];
        blake3_compress(cv, last, last_len, counter, flags, words);
        uint8_t bytes[64];
        for (int i = 0; i < 16; ++i)
            for (int b = 0; b < 4; ++b) bytes[4 * i + b] = static_cast<uint8_t>(words[i] >> (8 * b));
        const size_t take = outlen < 64 ? outlen : 64;
        std::memcpy(out, bytes, take);
        out += take;
        outlen -= take;
    }
}

void blake3_hash(const uint8_t* data, size_t size, uint8_t out[32]) {
    if (size <= kChunkLen) {
        blake3_single_chunk(data, size, out, 32);
        return;
    }
    const size_t chunks = (size + kChunkLen - 1) / kChunkLen;
    uint32_t stack[64][8];
    size_t depth = 0;
    uint32_t cv[8];
    for (size_t index = 0; index < chunks; ++index) {
        const uint8_t* chunk = data + index * kChunkLen;
        const size_t length = index + 1 == chunks ? size - index * kChunkLen : kChunkLen;
        std::memcpy(cv, kIv, sizeof(cv));
        size_t offset = 0;
        bool first = true;
        while (length - offset > 64) {
            uint32_t state[16];
            blake3_compress(cv, chunk + offset, 64, index, first ? kChunkStart : 0, state);
            std::memcpy(cv, state, sizeof(cv));
            offset += 64;
            first = false;
        }
        uint8_t last[64] = {};
        const uint8_t last_len = static_cast<uint8_t>(length - offset);
        std::memcpy(last, chunk + offset, last_len);
        uint32_t state[16];
        blake3_compress(cv, last, last_len, index, static_cast<uint8_t>((first ? kChunkStart : 0) | kChunkEnd), state);
        std::memcpy(cv, state, sizeof(cv));
        if (index + 1 == chunks) break;
        uint64_t merged = index + 1;
        while ((merged & 1) == 0) {
            uint8_t block[64];
            for (int i = 0; i < 8; ++i)
                for (int b = 0; b < 4; ++b) {
                    block[4 * i + b] = static_cast<uint8_t>(stack[depth - 1][i] >> (8 * b));
                    block[32 + 4 * i + b] = static_cast<uint8_t>(cv[i] >> (8 * b));
                }
            --depth;
            blake3_compress(kIv, block, 64, 0, kParent, state);
            std::memcpy(cv, state, sizeof(cv));
            merged >>= 1;
        }
        std::memcpy(stack[depth++], cv, sizeof(cv));
    }
    while (depth > 0) {
        uint8_t block[64];
        for (int i = 0; i < 8; ++i)
            for (int b = 0; b < 4; ++b) {
                block[4 * i + b] = static_cast<uint8_t>(stack[depth - 1][i] >> (8 * b));
                block[32 + 4 * i + b] = static_cast<uint8_t>(cv[i] >> (8 * b));
            }
        --depth;
        uint32_t state[16];
        blake3_compress(kIv, block, 64, 0, static_cast<uint8_t>(kParent | (depth == 0 ? kRoot : 0)), state);
        std::memcpy(cv, state, sizeof(cv));
    }
    for (int i = 0; i < 8; ++i)
        for (int b = 0; b < 4; ++b) out[4 * i + b] = static_cast<uint8_t>(cv[i] >> (8 * b));
}

}
