#include "core/log_buffer.hpp"

#include <algorithm>
#include <ctime>
#include <system_error>

#include "core/paths.hpp"

namespace floppa::gui {

LogBuffer::LogBuffer(size_t max_lines) : max_lines_(std::max<size_t>(50, max_lines)) {}

void LogBuffer::set_max_lines(size_t max_lines) {
    std::lock_guard<std::mutex> lock(mutex_);
    max_lines_ = std::max<size_t>(50, max_lines);
    while (lines_.size() > max_lines_) lines_.pop_front();
}

std::string LogBuffer::format_line(const LogLine& line) {
    std::tm tm_buf{};
    const std::time_t t = static_cast<std::time_t>(line.wall_time);
#if defined(_WIN32)
    localtime_s(&tm_buf, &t);
#else
    localtime_r(&t, &tm_buf);
#endif
    char stamp[32];
    std::strftime(stamp, sizeof(stamp), "%H:%M:%S", &tm_buf);
    return std::string(stamp) + "  " + line.text;
}

void LogBuffer::append(LineLevel level, const std::string& text) {
    std::lock_guard<std::mutex> lock(mutex_);
    LogLine line;
    line.seq = next_seq_++;
    line.wall_time = static_cast<long long>(std::time(nullptr));
    line.level = level;
    line.text = text;
    lines_.push_back(line);
    while (lines_.size() > max_lines_) lines_.pop_front();
    write_file_locked(line);
}

uint64_t LogBuffer::latest_seq() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return next_seq_ - 1;
}

uint64_t LogBuffer::first_seq() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return lines_.empty() ? next_seq_ : lines_.front().seq;
}

std::vector<LogLine> LogBuffer::read_since(uint64_t after_seq) const {
    std::lock_guard<std::mutex> lock(mutex_);
    std::vector<LogLine> out;
    if (lines_.empty() || lines_.back().seq <= after_seq) return out;
    const uint64_t first = lines_.front().seq;
    const size_t start = after_seq + 1 <= first ? 0 : static_cast<size_t>(after_seq + 1 - first);
    out.reserve(lines_.size() - start);
    for (size_t i = start; i < lines_.size(); ++i) out.push_back(lines_[i]);
    return out;
}

std::vector<LogLine> LogBuffer::all() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return std::vector<LogLine>(lines_.begin(), lines_.end());
}

void LogBuffer::clear() {
    std::lock_guard<std::mutex> lock(mutex_);
    lines_.clear();
}

bool LogBuffer::enable_file(const std::filesystem::path& path, size_t max_bytes, std::string& error) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (file_.is_open()) file_.close();
    if (!ensure_directory(path.parent_path(), error)) return false;
    std::error_code ec;
    file_bytes_ = std::filesystem::exists(path, ec) ? static_cast<size_t>(std::filesystem::file_size(path, ec)) : 0;
    file_.open(path, std::ios::app | std::ios::binary);
    if (!file_.is_open()) {
        error = "Cannot open the log file " + path_to_utf8(path) + " (check the folder permissions).";
        return false;
    }
    file_path_ = path;
    file_limit_ = std::max<size_t>(max_bytes, 64 * 1024);
    return true;
}

void LogBuffer::disable_file() {
    std::lock_guard<std::mutex> lock(mutex_);
    if (file_.is_open()) file_.close();
    file_path_.clear();
}

void LogBuffer::write_file_locked(const LogLine& line) {
    if (!file_.is_open()) return;
    std::string text = format_line(line) + "\n";
    file_.write(text.data(), static_cast<std::streamsize>(text.size()));
    file_.flush();
    file_bytes_ += text.size();
    if (file_bytes_ < file_limit_) return;
    file_.close();
    std::error_code ec;
    std::filesystem::path rotated = file_path_;
    rotated += ".1";
    std::filesystem::remove(rotated, ec);
    std::filesystem::rename(file_path_, rotated, ec);
    file_.open(file_path_, std::ios::trunc | std::ios::binary);
    file_bytes_ = 0;
}

}
