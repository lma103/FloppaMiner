#include "sanitize.hpp"

#include <algorithm>
#include <cstdio>

namespace floppa {

namespace {
constexpr size_t kMaxSanitizedLength = 256;
}

std::string sanitize_for_console(std::string_view input) {
    const size_t limit = (std::min)(input.size(), kMaxSanitizedLength);

    std::string out;
    out.reserve(limit);
    for (size_t i = 0; i < limit; ++i) {
        const unsigned char c = static_cast<unsigned char>(input[i]);
        if (c < 0x20 || c == 0x7F) {
            char escaped[8];
            std::snprintf(escaped, sizeof(escaped), "\\x%02X", c);
            out += escaped;
        } else {
            out.push_back(static_cast<char>(c));
        }
    }
    if (input.size() > kMaxSanitizedLength) out += "...(truncated)";
    return out;
}

}
