#pragma once

#include <atomic>
#include <chrono>
#include <cstdint>
#include <limits>

namespace floppa {

class PoolLinkGate {
public:
    using Clock = std::chrono::steady_clock;

    explicit PoolLinkGate(std::chrono::milliseconds grace = std::chrono::seconds(5)) : grace_ms_(grace.count()) {}

    bool poll(bool linked) {
        if (linked) {
            mark_linked();
            return true;
        }
        return mark_unlinked(Clock::now());
    }

    bool update(bool linked, Clock::time_point now) {
        if (linked) {
            mark_linked();
            return true;
        }
        return mark_unlinked(now);
    }

private:
    static constexpr int64_t kLinked = (std::numeric_limits<int64_t>::min)();

    void mark_linked() {
        if (down_since_ms_.load(std::memory_order_relaxed) != kLinked) down_since_ms_.store(kLinked, std::memory_order_relaxed);
    }

    bool mark_unlinked(Clock::time_point now) {
        const int64_t t = std::chrono::duration_cast<std::chrono::milliseconds>(now.time_since_epoch()).count();
        int64_t since = down_since_ms_.load(std::memory_order_relaxed);
        if (since == kLinked) {
            if (down_since_ms_.compare_exchange_strong(since, t, std::memory_order_relaxed)) return true;
            if (since == kLinked) return true;
        }
        return t - since < grace_ms_;
    }

    int64_t grace_ms_;
    std::atomic<int64_t> down_since_ms_{kLinked};
};

}
