#pragma once

#include <cstddef>
#include <cstdint>

namespace floppa {

void chacha_keystream(const uint8_t key[32], const uint8_t nonce[12], uint32_t counter, unsigned rounds, uint8_t* out,
                      size_t size);

}
