#pragma once

#include <atomic>
#include <cstdint>
#include <deque>
#include <mutex>
#include <string>
#include <vector>

namespace floppa::android {

enum class LogLevel : char { Info = 'I', Good = 'G', Warn = 'W', Error = 'E', Stat = 'S' };

class LogRing {
public:
    static constexpr size_t kCapacity = 500;
    static constexpr size_t kMaxLineChars = 400;

    static LogRing& instance();

    void push(LogLevel level, const std::string& text);

    std::vector<std::string> since(uint64_t after, size_t max_lines, uint64_t& last) const;

    void clear();

    uint64_t newest() const { return newest_.load(std::memory_order_relaxed); }

    void set_verbose_logcat(bool verbose) { verbose_logcat_.store(verbose, std::memory_order_relaxed); }

private:
    struct Line {
        uint64_t seq;
        LogLevel level;
        std::string text;
    };
    mutable std::mutex mutex_;
    std::deque<Line> lines_;
    uint64_t next_seq_ = 1;
    std::atomic<uint64_t> newest_{0};
    std::atomic<bool> verbose_logcat_{true};
};

std::string clean_log_text(const std::string& text);

}
