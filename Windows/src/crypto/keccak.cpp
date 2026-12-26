#include "keccak.hpp"

#include <cstring>

namespace floppa {
namespace {

constexpr uint64_t kRoundConstants[24] = {
    0x0000000000000001ull, 0x0000000000008082ull, 0x800000000000808aull,
    0x8000000080008000ull, 0x000000000000808bull, 0x0000000080000001ull,
    0x8000000080008081ull, 0x8000000000008009ull, 0x000000000000008aull,
    0x0000000000000088ull, 0x0000000080008009ull, 0x000000008000000aull,
    0x000000008000808bull, 0x800000000000008bull, 0x8000000000008089ull,
    0x8000000000008003ull, 0x8000000000008002ull, 0x8000000000000080ull,
    0x000000000000800aull, 0x800000008000000aull, 0x8000000080008081ull,
    0x8000000000008080ull, 0x0000000080000001ull, 0x8000000080008008ull,
};

constexpr unsigned kRhoOffsets[24] = {
    1, 3, 6, 10, 15, 21, 28, 36, 45, 55, 2, 14,
    27, 41, 56, 8, 25, 43, 62, 18, 39, 61, 20, 44,
};

constexpr unsigned kPiLane[24] = {
    10, 7, 11, 17, 18, 3, 5, 16, 8, 21, 24, 4,
    15, 23, 19, 13, 12, 2, 20, 14, 22, 9, 6, 1,
};

template <typename Lane>
inline Lane rotl(Lane x, unsigned c) {
    constexpr unsigned bits = sizeof(Lane) * 8;
    c %= bits;
    if (c == 0) return x;
    return static_cast<Lane>((x << c) | (x >> (bits - c)));
}

template <typename Lane, unsigned Rounds>
void keccakf(Lane state[25]) {
    for (unsigned round = 0; round < Rounds; ++round) {
        Lane c[5];
        for (int i = 0; i < 5; ++i)
            c[i] = state[i] ^ state[i + 5] ^ state[i + 10] ^ state[i + 15] ^ state[i + 20];

        for (int i = 0; i < 5; ++i) {
            Lane d = c[(i + 4) % 5] ^ rotl(c[(i + 1) % 5], 1);
            for (int j = 0; j < 25; j += 5)
                state[j + i] ^= d;
        }

        Lane t = state[1];
        for (int i = 0; i < 24; ++i) {
            int j = kPiLane[i];
            Lane tmp = state[j];
            state[j] = rotl(t, kRhoOffsets[i]);
            t = tmp;
        }

        for (int j = 0; j < 25; j += 5) {
            Lane a0 = state[j], a1 = state[j + 1], a2 = state[j + 2], a3 = state[j + 3],
                 a4 = state[j + 4];
            state[j] = a0 ^ (~a1 & a2);
            state[j + 1] = a1 ^ (~a2 & a3);
            state[j + 2] = a2 ^ (~a3 & a4);
            state[j + 3] = a3 ^ (~a4 & a0);
            state[j + 4] = a4 ^ (~a0 & a1);
        }

        state[0] ^= static_cast<Lane>(kRoundConstants[round]);
    }
}

void absorb_block(uint64_t state[25], const uint8_t* block, size_t rate_bytes) {
    for (size_t i = 0; i < rate_bytes / 8; ++i) {
        uint64_t word;
        std::memcpy(&word, block + i * 8, 8);
        state[i] ^= word;
    }
    keccakf1600(state);
}

void keccak_sponge(uint64_t* out_words, size_t out_bytes, const uint8_t* data, size_t size) {
    const size_t rate = 200 - 2 * out_bytes;
    uint64_t state[25] = {};

    while (size >= rate) {
        absorb_block(state, data, rate);
        data += rate;
        size -= rate;
    }

    uint8_t block[136] = {};
    std::memcpy(block, data, size);
    block[size] ^= 0x01;
    block[rate - 1] ^= 0x80;
    absorb_block(state, block, rate);

    std::memcpy(out_words, state, out_bytes);
}

}

void keccakf1600(uint64_t state[25]) { keccakf<uint64_t, 24>(state); }
void keccakf800(uint32_t state[25]) { keccakf<uint32_t, 22>(state); }

Hash256 keccak256(const uint8_t* data, size_t size) {
    Hash256 out{};
    keccak_sponge(out.words64, 32, data, size);
    return out;
}

Hash512 keccak512(const uint8_t* data, size_t size) {
    Hash512 out{};
    keccak_sponge(out.words64, 64, data, size);
    return out;
}

}
