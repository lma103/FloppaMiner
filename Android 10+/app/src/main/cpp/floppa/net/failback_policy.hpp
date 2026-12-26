#pragma once

#include <algorithm>
#include <chrono>
#include <cstddef>

namespace floppa {

class FailbackPolicy {
public:
    using Clock = std::chrono::steady_clock;
    using Duration = std::chrono::milliseconds;

    static constexpr Duration kDefaultInitialInterval = std::chrono::minutes(10);
    static constexpr Duration kDefaultMaximumInterval = std::chrono::minutes(60);

    explicit FailbackPolicy(Duration initial = kDefaultInitialInterval, Duration maximum = kDefaultMaximumInterval) {
        set_intervals(initial, maximum);
    }

    void set_intervals(Duration initial, Duration maximum) {
        initial_ = (std::max)(initial, Duration(1));
        maximum_ = (std::max)(initial_, maximum);
        interval_ = initial_;
    }

    void on_connected(size_t endpoint, Clock::time_point now) {
        if (probing_) {
            probing_ = false;
            if (endpoint == 0) interval_ = initial_;
        }
        if (!has_connection_ || endpoint != connected_endpoint_) {
            connected_endpoint_ = endpoint;
            since_ = now;
            has_connection_ = true;
        }
    }

    bool should_probe(size_t current, size_t endpoint_count, Clock::time_point now) const {
        return !probing_ && endpoint_count > 1 && current != 0 && has_connection_ && connected_endpoint_ == current &&
               now - since_ >= interval_;
    }

    size_t begin_probe(size_t current) {
        probing_ = true;
        backup_ = current;
        return 0;
    }

    bool probing() const { return probing_; }

    size_t probe_failed(Clock::time_point now) {
        probing_ = false;
        interval_ = (std::min)(maximum_, interval_ * 2);
        connected_endpoint_ = backup_;
        since_ = now;
        has_connection_ = true;
        return backup_;
    }

    Duration interval() const { return interval_; }

private:
    Duration initial_{kDefaultInitialInterval};
    Duration maximum_{kDefaultMaximumInterval};
    Duration interval_{kDefaultInitialInterval};
    bool has_connection_ = false;
    size_t connected_endpoint_ = 0;
    Clock::time_point since_{};
    bool probing_ = false;
    size_t backup_ = 0;
};

}
