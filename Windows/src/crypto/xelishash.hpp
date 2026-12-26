#pragma once

#include <cstddef>
#include <cstdint>

namespace floppa {

constexpr size_t kXelisInputSize = 112;
constexpr size_t kXelisV3Words = 531 * 128;
constexpr size_t kXelisV3ScratchBytes = kXelisV3Words * sizeof(uint64_t);

void xelis_hash_v3(const uint8_t input[kXelisInputSize], uint64_t* scratch, uint8_t out[32]);

}
