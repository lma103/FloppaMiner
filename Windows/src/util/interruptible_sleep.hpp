#pragma once

#include <chrono>
#include <thread>

namespace floppa {

template <typename StopPredicate>
void interruptible_sleep(std::chrono::milliseconds duration, StopPredicate should_stop) {
    constexpr auto kSlice = std::chrono::milliseconds(100);
    auto remaining = duration;
    while (remaining > std::chrono::milliseconds::zero() && !should_stop()) {
        const auto slice = remaining < kSlice ? remaining : kSlice;
        std::this_thread::sleep_for(slice);
        remaining -= slice;
    }
}

}
