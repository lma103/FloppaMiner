#pragma once

#include <chrono>
#include <cstdint>
#include <deque>
#include <utility>

namespace floppa {

class HashrateMeter {
public:
    using Clock = std::chrono::steady_clock;
    explicit HashrateMeter(std::chrono::seconds window = std::chrono::seconds(10)) : window_(window) {}

    void start(Clock::time_point now, uint64_t total) {
        samples_.clear();
        samples_.emplace_back(now, total);
        started_ = now;
        start_total_ = total;
    }

    void sample(Clock::time_point now, uint64_t total) {
        samples_.emplace_back(now, total);
        while (samples_.size() > 2 && now - samples_[1].first >= window_) samples_.pop_front();
    }

    double windowed() const {
        if (samples_.size() < 2) return 0.0;
        const auto& first = samples_.front();
        const auto& last = samples_.back();
        const double seconds = std::chrono::duration<double>(last.first - first.first).count();
        return seconds > 0 ? static_cast<double>(last.second - first.second) / seconds : 0.0;
    }

    double average(Clock::time_point now, uint64_t total) const {
        const double seconds = std::chrono::duration<double>(now - started_).count();
        return seconds > 0 ? static_cast<double>(total - start_total_) / seconds : 0.0;
    }

private:
    std::chrono::seconds window_;
    std::deque<std::pair<Clock::time_point, uint64_t>> samples_;
    Clock::time_point started_{};
    uint64_t start_total_ = 0;
};

}
