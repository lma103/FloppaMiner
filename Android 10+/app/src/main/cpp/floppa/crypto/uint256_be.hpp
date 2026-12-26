#pragma once

#include <array>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <string>
#include <string_view>

namespace floppa {

using U256Be = std::array<uint8_t, 32>;

inline int compare_u256_be(const uint8_t* a, const uint8_t* b) { return std::memcmp(a, b, 32); }

inline bool parse_decimal_u256(std::string_view text, U256Be& out) {
    if (text.empty() || text.size() > 100) return false;
    U256Be value{};
    for (char c : text) {
        if (c < '0' || c > '9') return false;
        unsigned carry = static_cast<unsigned>(c - '0');
        for (int i = 31; i >= 0; --i) {
            const unsigned product = static_cast<unsigned>(value[i]) * 10u + carry;
            value[i] = static_cast<uint8_t>(product & 0xff);
            carry = product >> 8;
        }
        if (carry) return false;
    }
    out = value;
    return true;
}

inline std::string u256_be_to_decimal(const U256Be& input) {
    U256Be value = input;
    std::string digits;
    while (true) {
        bool zero = true;
        for (uint8_t b : value)
            if (b) { zero = false; break; }
        if (zero) break;
        unsigned remainder = 0;
        for (auto& b : value) {
            const unsigned current = (remainder << 8) | b;
            b = static_cast<uint8_t>(current / 10);
            remainder = current % 10;
        }
        digits.push_back(static_cast<char>('0' + remainder));
    }
    if (digits.empty()) return "0";
    return std::string(digits.rbegin(), digits.rend());
}

inline U256Be u256_be_scale(const U256Be& value, double factor) {
    U256Be out{};
    if (!(factor > 0.0) || value == out) return out;
    if (std::isinf(factor)) { out.fill(0xff); return out; }
    int exponent = 0;
    const uint64_t significand = static_cast<uint64_t>(std::frexp(factor, &exponent) * 9007199254740992.0);
    uint8_t product[39] = {};
    for (size_t i = 0; i < value.size(); ++i) {
        unsigned carry = 0;
        for (size_t j = 0; j < 7; ++j) {
            const unsigned term = product[i + j] + static_cast<unsigned>(value[31 - i]) *
                                  static_cast<unsigned>((significand >> (8 * j)) & 0xff) + carry;
            product[i + j] = static_cast<uint8_t>(term);
            carry = term >> 8;
        }
        for (size_t k = i + 7; carry && k < sizeof(product); ++k) {
            carry += product[k];
            product[k] = static_cast<uint8_t>(carry);
            carry >>= 8;
        }
    }
    const int shift = exponent - 53;
    for (int bit = 0; bit < static_cast<int>(sizeof(product) * 8); ++bit) {
        if ((product[bit / 8] & (1u << (bit % 8))) == 0) continue;
        const int destination = bit + shift;
        if (destination >= 256) { out.fill(0xff); return out; }
        if (destination >= 0)
            out[static_cast<size_t>(31 - destination / 8)] |= static_cast<uint8_t>(1u << (destination % 8));
    }
    return out;
}

inline double u256_be_to_double(const U256Be& value) {
    double result = 0.0;
    for (uint8_t b : value) result = result * 256.0 + b;
    return result;
}

}
