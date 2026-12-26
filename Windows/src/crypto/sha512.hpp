#pragma once

#include <cstddef>
#include <cstdint>

namespace floppa {

void sha512_256(const uint8_t* data, size_t size, uint8_t out[32]);
void sha512_256d(const uint8_t* data, size_t size, uint8_t out[32]);

}
