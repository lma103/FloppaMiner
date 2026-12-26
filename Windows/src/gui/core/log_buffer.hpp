#pragma once

#include <cstdint>
#include <deque>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <string>
#include <vector>

#include "core/stats.hpp"

namespace floppa::gui {

struct LogLine {
    uint64_t seq = 0;
    long long wall_time = 0;
    LineLevel level = LineLevel::Info;
    std::string text;
};

class LogBuffer {
public:
    explicit LogBuffer(size_t max_lines = 3000);

    void set_max_lines(size_t max_lines);
    void append(LineLevel level, const std::string& text);
    uint64_t latest_seq() const;
    uint64_t first_seq() const;
    std::vector<LogLine> read_since(uint64_t after_seq) const;
    std::vector<LogLine> all() const;
    void clear();

    bool enable_file(const std::filesystem::path& path, size_t max_bytes, std::string& error);
    void disable_file();

    static std::string format_line(const LogLine& line);

private:
    void write_file_locked(const LogLine& line);

    mutable std::mutex mutex_;
    std::deque<LogLine> lines_;
    size_t max_lines_;
    uint64_t next_seq_ = 1;
    std::filesystem::path file_path_;
    std::ofstream file_;
    size_t file_bytes_ = 0;
    size_t file_limit_ = 0;
};

}
