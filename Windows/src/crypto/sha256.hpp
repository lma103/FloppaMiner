#pragma once

#include <cstddef>
#include <cstdint>

namespace floppa {

struct Sha256 {
    uint32_t h[8];
    uint8_t buf[64];
    size_t buflen;
    uint64_t total;

    Sha256();
    Sha256& write(const uint8_t* data, size_t size);
    void finalize(uint8_t out[32]);
};

void sha256(const uint8_t* data, size_t size, uint8_t out[32]);
void sha256d(const uint8_t* data, size_t size, uint8_t out[32]);

struct HmacSha256 {
    Sha256 inner;
    Sha256 outer;

    HmacSha256(const uint8_t* key, size_t key_size);
    HmacSha256& write(const uint8_t* data, size_t size);
    void finalize(uint8_t out[32]);
};

void pbkdf2_hmac_sha256_single(const uint8_t* password, size_t password_size, const uint8_t* salt, size_t salt_size, uint8_t* out,
                               size_t out_size);

void sha256_compress(uint32_t h[8], const uint8_t block[64]);

}
