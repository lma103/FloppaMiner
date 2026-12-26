#pragma once

#include <cstddef>
#include <cstdint>

namespace floppa {

struct Blake2bState {
    uint64_t h[8];
    uint64_t t[2];
    uint8_t buf[128];
    size_t buflen;
    size_t outlen;
};

void blake2b_init(Blake2bState& state, size_t outlen, const uint8_t* personal = nullptr);
void blake2b_update(Blake2bState& state, const uint8_t* data, size_t size);
void blake2b_final(Blake2bState& state, uint8_t* out);

void blake2b(uint8_t* out, size_t outlen, const uint8_t* data, size_t size);

void blake2b_compress(uint64_t h[8], const uint8_t block[128], uint64_t t0, uint64_t t1, bool last);

}
