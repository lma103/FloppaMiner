#include "mining_difficulty.hpp"

#include <cmath>
#include <cstdint>

namespace floppa {

Hash256 difficulty_to_target(double difficulty) {
    Hash256 target{};
    if (!(difficulty > 0.0) || !std::isfinite(difficulty)) difficulty = 1.0;

    const double value = std::ldexp(65535.0 / difficulty, 208);
    if (value < 1.0) return target;

    if (!std::isfinite(value)) {
        for (uint8_t& b : target.bytes) b = 0xFF;
        return target;
    }

    int exp = 0;
    const double mantissa = std::frexp(value, &exp);

    if (exp > 256) {
        for (uint8_t& b : target.bytes) b = 0xFF;
        return target;
    }

    const auto mantissa_bits = static_cast<uint64_t>(mantissa * std::ldexp(1.0, 64));
    const int shift = exp - 64;

    for (int bit_in_mantissa = 63; bit_in_mantissa >= 0; --bit_in_mantissa) {
        const int global_bit = shift + bit_in_mantissa;
        if (global_bit < 0 || global_bit > 255) continue;
        if (((mantissa_bits >> bit_in_mantissa) & 1u) == 0) continue;
        const int byte_index = 31 - global_bit / 8;
        target.bytes[byte_index] |= static_cast<uint8_t>(1u << (global_bit % 8));
    }
    return target;
}

TargetPlausibility classify_target_plausibility(const Hash256& boundary) {
    int leading_zero_bits = 0;
    for (const uint8_t byte : boundary.bytes) {
        if (byte == 0) {
            leading_zero_bits += 8;
            continue;
        }
        for (int bit = 7; bit >= 0; --bit) {
            if ((byte >> bit) & 1u) break;
            ++leading_zero_bits;
        }
        break;
    }
    if (leading_zero_bits < 12) return TargetPlausibility::SuspiciouslyEasy;
    if (leading_zero_bits > 80) return TargetPlausibility::PracticallyImpossible;
    return TargetPlausibility::Plausible;
}

}
