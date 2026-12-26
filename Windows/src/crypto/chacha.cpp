#include "chacha.hpp"

#include <cstring>

namespace floppa {
namespace {

inline uint32_t rotl32(uint32_t x, unsigned n) { return (x << n) | (x >> (32 - n)); }

inline void quarter(uint32_t& a, uint32_t& b, uint32_t& c, uint32_t& d) {
    a += b;
    d = rotl32(d ^ a, 16);
    c += d;
    b = rotl32(b ^ c, 12);
    a += b;
    d = rotl32(d ^ a, 8);
    c += d;
    b = rotl32(b ^ c, 7);
}

inline uint32_t load_le32(const uint8_t* p) {
    return static_cast<uint32_t>(p[0]) | static_cast<uint32_t>(p[1]) << 8 | static_cast<uint32_t>(p[2]) << 16 |
           static_cast<uint32_t>(p[3]) << 24;
}

}

void chacha_keystream(const uint8_t key[32], const uint8_t nonce[12], uint32_t counter, unsigned rounds, uint8_t* out,
                      size_t size) {
    uint32_t base[16] = {0x61707865u, 0x3320646eu, 0x79622d32u, 0x6b206574u};
    for (int i = 0; i < 8; ++i) base[4 + i] = load_le32(key + 4 * i);
    base[12] = counter;
    for (int i = 0; i < 3; ++i) base[13 + i] = load_le32(nonce + 4 * i);
    while (size > 0) {
        uint32_t x[16];
        std::memcpy(x, base, sizeof(x));
        for (unsigned round = 0; round < rounds; round += 2) {
            quarter(x[0], x[4], x[8], x[12]);
            quarter(x[1], x[5], x[9], x[13]);
            quarter(x[2], x[6], x[10], x[14]);
            quarter(x[3], x[7], x[11], x[15]);
            quarter(x[0], x[5], x[10], x[15]);
            quarter(x[1], x[6], x[11], x[12]);
            quarter(x[2], x[7], x[8], x[13]);
            quarter(x[3], x[4], x[9], x[14]);
        }
        uint8_t block[64];
        for (int i = 0; i < 16; ++i) {
            const uint32_t word = x[i] + base[i];
            for (int b = 0; b < 4; ++b) block[4 * i + b] = static_cast<uint8_t>(word >> (8 * b));
        }
        const size_t take = size < 64 ? size : 64;
        std::memcpy(out, block, take);
        out += take;
        size -= take;
        ++base[12];
    }
}

}
