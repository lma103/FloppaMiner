#pragma once

#include <charconv>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <stdexcept>
#include <string_view>

#include <nlohmann/json.hpp>

namespace floppa {

struct NetworkJsonLimits {
    size_t bytes = 1u << 20;
    size_t depth = 32;
    size_t tokens = 4096;
    size_t string_bytes = 16384;
};

inline nlohmann::json parse_network_json(std::string_view input, NetworkJsonLimits limits = {}) {
    if (input.size() > limits.bytes) throw std::runtime_error("JSON message exceeds byte limit");
    size_t depth = 0;
    size_t tokens = 0;
    size_t string_bytes = 0;
    bool in_string = false;
    bool escaped = false;
    for (char c : input) {
        if (in_string) {
            if (!escaped && c == '"') { in_string = false; continue; }
            if (++string_bytes > limits.string_bytes) throw std::runtime_error("JSON string exceeds byte limit");
            if (escaped) escaped = false;
            else if (c == '\\') escaped = true;
            continue;
        }
        if (c == '"') {
            in_string = true;
            string_bytes = 0;
        } else if (c == '{' || c == '[') {
            if (++depth > limits.depth) throw std::runtime_error("JSON nesting exceeds depth limit");
        } else if (c == '}' || c == ']') {
            if (depth == 0) throw std::runtime_error("JSON has unmatched closing delimiter");
            --depth;
        }
        if (c == '"' || c == '{' || c == '[' || c == ',' || c == ':') {
            if (++tokens > limits.tokens) throw std::runtime_error("JSON structure exceeds token limit");
        }
    }
    return nlohmann::json::parse(input.begin(), input.end());
}

inline bool json_integer_in_range(const nlohmann::json& value, int minimum, int maximum, int& out) {
    if (value.is_number_unsigned()) {
        const auto n = value.get<uint64_t>();
        if (maximum < 0 || n > static_cast<uint64_t>(maximum) ||
            (minimum > 0 && n < static_cast<uint64_t>(minimum))) return false;
        out = static_cast<int>(n);
        return true;
    }
    if (!value.is_number_integer()) return false;
    const auto n = value.get<int64_t>();
    if (n < minimum || n > maximum) return false;
    out = static_cast<int>(n);
    return true;
}

inline bool parse_bounded_unsigned(std::string_view value, uint64_t maximum, uint64_t& out, int base = 10) {
    if (value.empty()) return false;
    uint64_t parsed = 0;
    const auto result = std::from_chars(value.data(), value.data() + value.size(), parsed, base);
    if (result.ec != std::errc{} || result.ptr != value.data() + value.size() || parsed > maximum) return false;
    out = parsed;
    return true;
}

}
