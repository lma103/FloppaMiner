#pragma once

#include <cstddef>
#include <cstdint>

#include "crypto/uint256_be.hpp"

namespace floppa {

constexpr uint32_t kAutolykosK = 32;
constexpr size_t kAutolykosMSize = 8192;
constexpr uint32_t kAutolykosV2Height = 417792;
constexpr uint32_t kAutolykosNIncreaseStart = 600 * 1024;
constexpr uint32_t kAutolykosNIncreasePeriod = 50 * 1024;
constexpr uint32_t kAutolykosNIncreaseMaxHeight = 4198400;

uint32_t autolykos_n(uint32_t height);
const uint8_t* autolykos_m();

void autolykos_element(uint32_t index, uint32_t height, uint8_t out[32]);

uint32_t autolykos_first_index(const uint8_t msg[32], const uint8_t nonce_be[8], uint32_t n);

void autolykos_hit(const uint8_t msg[32], const uint8_t nonce_be[8], uint32_t height, uint8_t hit[32]);

using AutolykosElementLookup = void (*)(void* context, uint32_t index, uint8_t out[32]);
void autolykos_hit_with_lookup(const uint8_t msg[32], const uint8_t nonce_be[8], uint32_t height,
                               AutolykosElementLookup lookup, void* context, uint8_t hit[32]);

inline void autolykos_nonce_bytes(uint64_t nonce, uint8_t out[8]) {
    for (int i = 0; i < 8; ++i) out[i] = static_cast<uint8_t>(nonce >> (56 - 8 * i));
}

}
