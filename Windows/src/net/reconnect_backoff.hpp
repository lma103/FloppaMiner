#pragma once

#include <algorithm>
#include <chrono>

namespace floppa {

inline std::chrono::milliseconds reconnect_backoff(std::chrono::milliseconds base, int failures) {
    constexpr int kMaxDoublings = 4;
    const std::chrono::milliseconds ceiling = (std::max)(base, std::chrono::milliseconds(60000));
    const int doublings = (std::clamp)(failures, 0, kMaxDoublings);
    return (std::min)(base * (1 << doublings), ceiling);
}

}
