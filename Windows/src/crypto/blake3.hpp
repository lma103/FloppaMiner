#pragma once

#include <cstddef>
#include <cstdint>

namespace floppa {

constexpr size_t kBlake3MaxSingleChunk = 1024;

void blake3_single_chunk(const uint8_t* data, size_t size, uint8_t* out, size_t outlen);

void blake3_hash(const uint8_t* data, size_t size, uint8_t out[32]);

void blake3_compress(const uint32_t cv[8], const uint8_t block[64], uint8_t block_len, uint64_t counter,
                     uint8_t flags, uint32_t out[16]);

}
