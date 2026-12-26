#include "android/log_ring.hpp"

#if defined(__ANDROID__)
#include <android/log.h>
#endif

namespace floppa::android {

LogRing& LogRing::instance() {
    static LogRing ring;
    return ring;
}

std::string clean_log_text(const std::string& text) {
    std::string out;
    out.reserve(text.size());
    for (size_t i = 0; i < text.size(); ++i) {
        const unsigned char c = static_cast<unsigned char>(text[i]);
        if (c == 0x1b) {
            if (i + 1 < text.size() && text[i + 1] == '[') {
                i += 2;
                while (i < text.size() && !(text[i] >= 0x40 && text[i] <= 0x7e)) ++i;
            }
            continue;
        }
        if (c == '\t') {
            out.push_back(' ');
        } else if (c >= 0x20 && c != 0x7f) {
            out.push_back(static_cast<char>(c));
        }
    }
    return out;
}

void LogRing::push(LogLevel level, const std::string& text) {
    size_t start = 0;
    std::lock_guard<std::mutex> lock(mutex_);
    while (start <= text.size()) {
        size_t end = text.find('\n', start);
        if (end == std::string::npos) end = text.size();
        std::string line = clean_log_text(text.substr(start, end - start));
        start = end + 1;
        if (line.empty()) {
            if (end == text.size()) break;
            continue;
        }
        if (line.size() > kMaxLineChars) {
            line.resize(kMaxLineChars - 3);
            line += "...";
        }
#if defined(__ANDROID__)
        const bool important = level == LogLevel::Error || level == LogLevel::Warn;
        if (important || verbose_logcat_.load(std::memory_order_relaxed))
            __android_log_print(level == LogLevel::Error ? ANDROID_LOG_ERROR
                                : level == LogLevel::Warn ? ANDROID_LOG_WARN
                                                          : ANDROID_LOG_INFO,
                                "FloppaMiner", "%s", line.c_str());
#endif
        newest_.store(next_seq_, std::memory_order_relaxed);
        lines_.push_back(Line{next_seq_++, level, std::move(line)});
        while (lines_.size() > kCapacity) lines_.pop_front();
        if (end == text.size()) break;
    }
}

std::vector<std::string> LogRing::since(uint64_t after, size_t max_lines, uint64_t& last) const {
    std::vector<std::string> out;
    std::lock_guard<std::mutex> lock(mutex_);
    for (const Line& line : lines_) {
        if (line.seq <= after) continue;
        if (out.size() >= max_lines) break;
        out.push_back(std::string(1, static_cast<char>(line.level)) + line.text);
        last = line.seq;
    }
    return out;
}

void LogRing::clear() {
    std::lock_guard<std::mutex> lock(mutex_);
    lines_.clear();
}

}
