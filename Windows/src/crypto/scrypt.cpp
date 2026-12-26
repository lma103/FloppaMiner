#include "crypto/scrypt.hpp"

#include <cstring>

#include "crypto/sha256.hpp"

namespace floppa {
namespace {

inline uint32_t rotl32(uint32_t value, unsigned bits) { return (value << bits) | (value >> (32 - bits)); }

inline uint32_t load_le32(const uint8_t* p) {
    return static_cast<uint32_t>(p[0]) | static_cast<uint32_t>(p[1]) << 8 | static_cast<uint32_t>(p[2]) << 16 | static_cast<uint32_t>(p[3]) << 24;
}

inline void store_le32(uint8_t* p, uint32_t value) {
    p[0] = static_cast<uint8_t>(value);
    p[1] = static_cast<uint8_t>(value >> 8);
    p[2] = static_cast<uint8_t>(value >> 16);
    p[3] = static_cast<uint8_t>(value >> 24);
}

void salsa20_8(uint32_t b[16]) {
    uint32_t x[16];
    std::memcpy(x, b, sizeof(x));
    for (int round = 0; round < 8; round += 2) {
        x[4] ^= rotl32(x[0] + x[12], 7);
        x[8] ^= rotl32(x[4] + x[0], 9);
        x[12] ^= rotl32(x[8] + x[4], 13);
        x[0] ^= rotl32(x[12] + x[8], 18);
        x[9] ^= rotl32(x[5] + x[1], 7);
        x[13] ^= rotl32(x[9] + x[5], 9);
        x[1] ^= rotl32(x[13] + x[9], 13);
        x[5] ^= rotl32(x[1] + x[13], 18);
        x[14] ^= rotl32(x[10] + x[6], 7);
        x[2] ^= rotl32(x[14] + x[10], 9);
        x[6] ^= rotl32(x[2] + x[14], 13);
        x[10] ^= rotl32(x[6] + x[2], 18);
        x[3] ^= rotl32(x[15] + x[11], 7);
        x[7] ^= rotl32(x[3] + x[15], 9);
        x[11] ^= rotl32(x[7] + x[3], 13);
        x[15] ^= rotl32(x[11] + x[7], 18);
        x[1] ^= rotl32(x[0] + x[3], 7);
        x[2] ^= rotl32(x[1] + x[0], 9);
        x[3] ^= rotl32(x[2] + x[1], 13);
        x[0] ^= rotl32(x[3] + x[2], 18);
        x[6] ^= rotl32(x[5] + x[4], 7);
        x[7] ^= rotl32(x[6] + x[5], 9);
        x[4] ^= rotl32(x[7] + x[6], 13);
        x[5] ^= rotl32(x[4] + x[7], 18);
        x[11] ^= rotl32(x[10] + x[9], 7);
        x[8] ^= rotl32(x[11] + x[10], 9);
        x[9] ^= rotl32(x[8] + x[11], 13);
        x[10] ^= rotl32(x[9] + x[8], 18);
        x[12] ^= rotl32(x[15] + x[14], 7);
        x[13] ^= rotl32(x[12] + x[15], 9);
        x[14] ^= rotl32(x[13] + x[12], 13);
        x[15] ^= rotl32(x[14] + x[13], 18);
    }
    for (int i = 0; i < 16; ++i) b[i] += x[i];
}

void block_mix(const uint32_t* in, uint32_t* out, uint32_t r) {
    uint32_t x[16];
    std::memcpy(x, in + static_cast<size_t>(2 * r - 1) * 16, sizeof(x));
    for (uint32_t i = 0; i < 2 * r; ++i) {
        const uint32_t* block = in + static_cast<size_t>(i) * 16;
        for (int k = 0; k < 16; ++k) x[k] ^= block[k];
        salsa20_8(x);
        const uint32_t slot = (i & 1) ? r + i / 2 : i / 2;
        std::memcpy(out + static_cast<size_t>(slot) * 16, x, sizeof(x));
    }
}

}

bool scrypt_params_valid(uint32_t n, uint32_t r, uint32_t p) {
    if (n < 2 || (n & (n - 1)) != 0 || r == 0 || r > 32 || p == 0 || p > 64) return false;
    const uint64_t memory = static_cast<uint64_t>(128) * n * r;
    return memory <= kScryptMaxMemory;
}

bool ScryptHasher::hash(const uint8_t* password, size_t password_size, const uint8_t* salt, size_t salt_size, uint32_t n, uint32_t r,
                        uint32_t p, uint8_t* out, size_t out_size) {
    if (!scrypt_params_valid(n, r, p) || !out || out_size == 0 || (password_size && !password) || (salt_size && !salt)) return false;
    const size_t block_words = static_cast<size_t>(32) * r;
    const size_t block_bytes = block_words * 4;
    v_.resize(block_words * n);
    x_.resize(block_words);
    y_.resize(block_words);
    b_.resize(block_bytes * p);

    pbkdf2_hmac_sha256_single(password, password_size, salt, salt_size, b_.data(), b_.size());

    for (uint32_t lane = 0; lane < p; ++lane) {
        uint8_t* lane_bytes = b_.data() + block_bytes * lane;
        for (size_t i = 0; i < block_words; ++i) x_[i] = load_le32(lane_bytes + 4 * i);
        for (uint32_t i = 0; i < n; ++i) {
            std::memcpy(v_.data() + block_words * i, x_.data(), block_bytes);
            block_mix(x_.data(), y_.data(), r);
            x_.swap(y_);
        }
        for (uint32_t i = 0; i < n; ++i) {
            const uint32_t j = x_[static_cast<size_t>(2 * r - 1) * 16] & (n - 1);
            const uint32_t* row = v_.data() + block_words * j;
            for (size_t k = 0; k < block_words; ++k) x_[k] ^= row[k];
            block_mix(x_.data(), y_.data(), r);
            x_.swap(y_);
        }
        for (size_t i = 0; i < block_words; ++i) store_le32(lane_bytes + 4 * i, x_[i]);
    }

    pbkdf2_hmac_sha256_single(password, password_size, b_.data(), b_.size(), out, out_size);
    return true;
}

}
