#pragma once

#include <string_view>

namespace floppa {

inline bool is_pool_refusal(std::string_view what) {
    static constexpr std::string_view kMarkers[] = {
        "Pool rejected",
        "Pool did not confirm",
        "Pool login status is not OK",
        "Pool login response has no result",
        "carries no usable extranonce",
    };
    for (std::string_view marker : kMarkers)
        if (what.find(marker) != std::string_view::npos) return true;
    return false;
}

}
