#include "crypto/sha256.hpp"

#include <cstring>

namespace floppa {
namespace {

constexpr uint32_t kK[64] = {
    0x428a2f98, 0x71374491, 0xb5c0fbcf, 0xe9b5dba5, 0x3956c25b, 0x59f111f1, 0x923f82a4, 0xab1c5ed5,
    0xd807aa98, 0x12835b01, 0x243185be, 0x550c7dc3, 0x72be5d74, 0x80deb1fe, 0x9bdc06a7, 0xc19bf174,
    0xe49b69c1, 0xefbe4786, 0x0fc19dc6, 0x240ca1cc, 0x2de92c6f, 0x4a7484aa, 0x5cb0a9dc, 0x76f988da,
    0x983e5152, 0xa831c66d, 0xb00327c8, 0xbf597fc7, 0xc6e00bf3, 0xd5a79147, 0x06ca6351, 0x14292967,
    0x27b70a85, 0x2e1b2138, 0x4d2c6dfc, 0x53380d13, 0x650a7354, 0x766a0abb, 0x81c2c92e, 0x92722c85,
    0xa2bfe8a1, 0xa81a664b, 0xc24b8b70, 0xc76c51a3, 0xd192e819, 0xd6990624, 0xf40e3585, 0x106aa070,
    0x19a4c116, 0x1e376c08, 0x2748774c, 0x34b0bcb5, 0x391c0cb3, 0x4ed8aa4a, 0x5b9cca4f, 0x682e6ff3,
    0x748f82ee, 0x78a5636f, 0x84c87814, 0x8cc70208, 0x90befffa, 0xa4506ceb, 0xbef9a3f7, 0xc67178f2,
};

constexpr uint32_t kIv[8] = {0x6a09e667, 0xbb67ae85, 0x3c6ef372, 0xa54ff53a, 0x510e527f, 0x9b05688c, 0x1f83d9ab, 0x5be0cd19};

inline uint32_t rotr(uint32_t x, unsigned n) { return (x >> n) | (x << (32 - n)); }

}

void sha256_compress(uint32_t h[8], const uint8_t block[64]) {
    uint32_t w[64];
    for (int i = 0; i < 16; ++i)
        w[i] = static_cast<uint32_t>(block[4 * i]) << 24 | static_cast<uint32_t>(block[4 * i + 1]) << 16 |
               static_cast<uint32_t>(block[4 * i + 2]) << 8 | block[4 * i + 3];
    for (int i = 16; i < 64; ++i) {
        const uint32_t s0 = rotr(w[i - 15], 7) ^ rotr(w[i - 15], 18) ^ (w[i - 15] >> 3);
        const uint32_t s1 = rotr(w[i - 2], 17) ^ rotr(w[i - 2], 19) ^ (w[i - 2] >> 10);
        w[i] = w[i - 16] + s0 + w[i - 7] + s1;
    }
    uint32_t a = h[0], b = h[1], c = h[2], d = h[3], e = h[4], f = h[5], g = h[6], hh = h[7];
    for (int i = 0; i < 64; ++i) {
        const uint32_t t1 = hh + (rotr(e, 6) ^ rotr(e, 11) ^ rotr(e, 25)) + ((e & f) ^ (~e & g)) + kK[i] + w[i];
        const uint32_t t2 = (rotr(a, 2) ^ rotr(a, 13) ^ rotr(a, 22)) + ((a & b) ^ (a & c) ^ (b & c));
        hh = g;
        g = f;
        f = e;
        e = d + t1;
        d = c;
        c = b;
        b = a;
        a = t1 + t2;
    }
    h[0] += a;
    h[1] += b;
    h[2] += c;
    h[3] += d;
    h[4] += e;
    h[5] += f;
    h[6] += g;
    h[7] += hh;
}

Sha256::Sha256() : buflen(0), total(0) {
    std::memcpy(h, kIv, sizeof(h));
    std::memset(buf, 0, sizeof(buf));
}

Sha256& Sha256::write(const uint8_t* data, size_t size) {
    total += size;
    while (size > 0) {
        size_t take = 64 - buflen;
        if (take > size) take = size;
        std::memcpy(buf + buflen, data, take);
        buflen += take;
        data += take;
        size -= take;
        if (buflen == 64) {
            sha256_compress(h, buf);
            buflen = 0;
        }
    }
    return *this;
}

void Sha256::finalize(uint8_t out[32]) {
    const uint64_t bits = total * 8;
    uint8_t pad = 0x80;
    write(&pad, 1);
    const uint8_t zero = 0;
    while (buflen != 56) write(&zero, 1);
    uint8_t length[8];
    for (int i = 0; i < 8; ++i) length[i] = static_cast<uint8_t>(bits >> (56 - 8 * i));
    write(length, 8);
    for (int i = 0; i < 8; ++i)
        for (int b = 0; b < 4; ++b) out[4 * i + b] = static_cast<uint8_t>(h[i] >> (24 - 8 * b));
}

void sha256(const uint8_t* data, size_t size, uint8_t out[32]) { Sha256().write(data, size).finalize(out); }

void sha256d(const uint8_t* data, size_t size, uint8_t out[32]) {
    uint8_t first[32];
    sha256(data, size, first);
    sha256(first, 32, out);
}

HmacSha256::HmacSha256(const uint8_t* key, size_t key_size) {
    uint8_t block[64] = {};
    if (key_size > 64) {
        sha256(key, key_size, block);
    } else if (key_size) {
        std::memcpy(block, key, key_size);
    }
    uint8_t pad[64];
    for (int i = 0; i < 64; ++i) pad[i] = block[i] ^ 0x5c;
    outer.write(pad, 64);
    for (int i = 0; i < 64; ++i) pad[i] = block[i] ^ 0x36;
    inner.write(pad, 64);
}

HmacSha256& HmacSha256::write(const uint8_t* data, size_t size) {
    inner.write(data, size);
    return *this;
}

void HmacSha256::finalize(uint8_t out[32]) {
    uint8_t digest[32];
    inner.finalize(digest);
    outer.write(digest, 32);
    outer.finalize(out);
}

void pbkdf2_hmac_sha256_single(const uint8_t* password, size_t password_size, const uint8_t* salt, size_t salt_size, uint8_t* out,
                               size_t out_size) {
    HmacSha256 base(password, password_size);
    base.write(salt, salt_size);
    size_t produced = 0;
    for (uint32_t block = 1; produced < out_size; ++block) {
        HmacSha256 h = base;
        const uint8_t counter[4] = {static_cast<uint8_t>(block >> 24), static_cast<uint8_t>(block >> 16),
                                    static_cast<uint8_t>(block >> 8), static_cast<uint8_t>(block)};
        h.write(counter, 4);
        uint8_t u[32];
        h.finalize(u);
        const size_t take = out_size - produced < 32 ? out_size - produced : 32;
        std::memcpy(out + produced, u, take);
        produced += take;
    }
}

}
