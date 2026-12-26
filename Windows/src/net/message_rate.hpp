#pragma once

#include <chrono>

namespace floppa {

class MessageRateLimiter {
public:
    enum class Verdict {
        Ok,
        Warn,
        Excessive,
    };

    static constexpr int kWarnPerWindow = 120;
    static constexpr int kExcessivePerWindow = 1200;
    static constexpr std::chrono::seconds kWindow{10};

    Verdict note_message(std::chrono::steady_clock::time_point now) {
        if (!started_ || now - window_start_ >= kWindow) {
            started_ = true;
            window_start_ = now;
            count_ = 0;
        }
        ++count_;
        if (count_ >= kExcessivePerWindow) {
            started_ = false;
            return Verdict::Excessive;
        }
        if (count_ == kWarnPerWindow) return Verdict::Warn;
        return Verdict::Ok;
    }

private:
    bool started_ = false;
    std::chrono::steady_clock::time_point window_start_{};
    int count_ = 0;
};

}
