#pragma once

#include <algorithm>
#include <cctype>
#include <string>
#include <string_view>

namespace floppa {

inline bool is_stale_rejection(std::string_view reason) {
    std::string lower(reason);
    std::transform(lower.begin(), lower.end(), lower.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    static constexpr std::string_view kMarkers[] = {"stale", "expired", "job not found", "invalid job", "unknown job",
                                                    "old job", "outdated"};
    for (std::string_view marker : kMarkers)
        if (lower.find(marker) != std::string::npos) return true;
    return false;
}

}
