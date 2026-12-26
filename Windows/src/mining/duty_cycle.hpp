#pragma once

#include <chrono>
#include <thread>

namespace floppa {

class DutyCycleIdle {
public:
    using Clock = std::chrono::steady_clock;
    static constexpr double kMinSleepSeconds = 0.020;
    static constexpr double kMaxCreditSeconds = 0.050;

    template <class Sleeper = void (*)(double)>
    double owe_and_pay(double seconds, Sleeper sleep = &sleep_seconds) {
        if (seconds > 0.0) debt_ += seconds;
        if (debt_ < kMinSleepSeconds) return 0.0;
        const auto start = Clock::now();
        sleep(debt_);
        const double slept = std::chrono::duration<double>(Clock::now() - start).count();
        debt_ -= slept;
        if (debt_ < -kMaxCreditSeconds) debt_ = -kMaxCreditSeconds;
        return slept;
    }

    double debt_seconds() const { return debt_; }

    static void sleep_seconds(double seconds) { std::this_thread::sleep_for(std::chrono::duration<double>(seconds)); }

private:
    double debt_ = 0.0;
};

}
