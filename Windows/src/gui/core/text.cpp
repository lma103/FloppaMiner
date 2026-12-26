#include "core/text.hpp"

#include <algorithm>
#include <cctype>
#include <charconv>
#include <cmath>
#include <cstdio>
#include <cstdlib>

namespace floppa::gui {

std::string trim(std::string_view text) {
    size_t begin = 0;
    size_t end = text.size();
    while (begin < end && std::isspace(static_cast<unsigned char>(text[begin]))) ++begin;
    while (end > begin && std::isspace(static_cast<unsigned char>(text[end - 1]))) --end;
    return std::string(text.substr(begin, end - begin));
}

std::string to_lower(std::string_view text) {
    std::string out(text);
    std::transform(out.begin(), out.end(), out.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return out;
}

bool starts_with(std::string_view text, std::string_view prefix) {
    return text.size() >= prefix.size() && text.compare(0, prefix.size(), prefix) == 0;
}

bool ends_with(std::string_view text, std::string_view suffix) {
    return text.size() >= suffix.size() && text.compare(text.size() - suffix.size(), suffix.size(), suffix) == 0;
}

bool contains_ci(std::string_view text, std::string_view needle) {
    if (needle.empty()) return true;
    return to_lower(text).find(to_lower(needle)) != std::string::npos;
}

std::vector<std::string> split(std::string_view text, char separator) {
    std::vector<std::string> parts;
    size_t begin = 0;
    while (true) {
        const size_t at = text.find(separator, begin);
        if (at == std::string_view::npos) {
            parts.emplace_back(text.substr(begin));
            break;
        }
        parts.emplace_back(text.substr(begin, at - begin));
        begin = at + 1;
    }
    return parts;
}

std::string join(const std::vector<std::string>& parts, std::string_view separator) {
    std::string out;
    for (size_t i = 0; i < parts.size(); ++i) {
        if (i) out.append(separator);
        out.append(parts[i]);
    }
    return out;
}

std::string strip_ansi(std::string_view text) {
    std::string out;
    out.reserve(text.size());
    for (size_t i = 0; i < text.size(); ++i) {
        const unsigned char c = static_cast<unsigned char>(text[i]);
        if (c == 0x1b) {
            if (i + 1 < text.size() && text[i + 1] == '[') {
                i += 2;
                while (i < text.size() && !(text[i] >= 0x40 && text[i] <= 0x7e)) ++i;
            } else if (i + 1 < text.size() && text[i + 1] == ']') {
                i += 2;
                while (i < text.size() && text[i] != 0x07 && !(text[i] == 0x1b && i + 1 < text.size() && text[i + 1] == '\\')) ++i;
                if (i < text.size() && text[i] == 0x1b) ++i;
            } else if (i + 1 < text.size()) {
                ++i;
            }
            continue;
        }
        out.push_back(text[i]);
    }
    return out;
}

std::string sanitize_line(std::string_view text, size_t max_bytes) {
    std::string clean = strip_ansi(text);
    std::string out;
    out.reserve(std::min(clean.size(), max_bytes));
    for (size_t i = 0; i < clean.size() && out.size() < max_bytes; ++i) {
        const unsigned char c = static_cast<unsigned char>(clean[i]);
        if (c == '\t') {
            out.push_back(' ');
        } else if (c < 0x20 || c == 0x7f) {
            continue;
        } else if (c == 0xC2 && i + 1 < clean.size() && static_cast<unsigned char>(clean[i + 1]) >= 0x80 &&
                   static_cast<unsigned char>(clean[i + 1]) <= 0x9f) {
            ++i;
        } else {
            out.push_back(static_cast<char>(c));
        }
    }
    return out;
}

bool parse_int(std::string_view text, int& out) {
    long long value = 0;
    if (!parse_i64(text, value) || value < INT32_MIN || value > INT32_MAX) return false;
    out = static_cast<int>(value);
    return true;
}

bool parse_i64(std::string_view text, long long& out) {
    if (text.empty()) return false;
    long long value = 0;
    const auto result = std::from_chars(text.data(), text.data() + text.size(), value);
    if (result.ec != std::errc() || result.ptr != text.data() + text.size()) return false;
    out = value;
    return true;
}

bool parse_double(std::string_view text, double& out) {
    if (text.empty() || text.size() > 64) return false;
    const std::string copy(text);
    char* end = nullptr;
    const double value = std::strtod(copy.c_str(), &end);
    if (end != copy.c_str() + copy.size() || !std::isfinite(value)) return false;
    out = value;
    return true;
}

std::string format_fixed(double value, int decimals) {
    char buf[64];
    std::snprintf(buf, sizeof(buf), "%.*f", decimals, value);
    return buf;
}

std::string format_hashrate(double hashes_per_second) {
    if (!std::isfinite(hashes_per_second) || hashes_per_second < 0) return "N/A";
    static const char* units[] = {"H/s", "kH/s", "MH/s", "GH/s", "TH/s"};
    size_t unit = 0;
    while (hashes_per_second >= 1000.0 && unit < 4) {
        hashes_per_second /= 1000.0;
        ++unit;
    }
    char buf[64];
    std::snprintf(buf, sizeof(buf), "%.2f %s", hashes_per_second, units[unit]);
    return buf;
}

std::string format_duration(std::chrono::seconds duration) {
    long long total = duration.count();
    if (total < 0) total = 0;
    const long long days = total / 86400;
    const long long hours = (total % 86400) / 3600;
    const long long minutes = (total % 3600) / 60;
    const long long seconds = total % 60;
    char buf[64];
    if (days > 0) std::snprintf(buf, sizeof(buf), "%lldd %02lld:%02lld:%02lld", days, hours, minutes, seconds);
    else std::snprintf(buf, sizeof(buf), "%02lld:%02lld:%02lld", hours, minutes, seconds);
    return buf;
}

std::string format_bytes(uint64_t bytes) {
    static const char* units[] = {"B", "KiB", "MiB", "GiB", "TiB"};
    double value = static_cast<double>(bytes);
    size_t unit = 0;
    while (value >= 1024.0 && unit < 4) {
        value /= 1024.0;
        ++unit;
    }
    char buf[64];
    if (unit == 0) std::snprintf(buf, sizeof(buf), "%llu %s", static_cast<unsigned long long>(bytes), units[unit]);
    else std::snprintf(buf, sizeof(buf), "%.1f %s", value, units[unit]);
    return buf;
}

std::string mask_middle(std::string_view text, size_t keep_head, size_t keep_tail) {
    if (text.size() <= keep_head + keep_tail + 3) return std::string(text.empty() ? "" : "***");
    std::string out(text.substr(0, keep_head));
    out += "...";
    out.append(text.substr(text.size() - keep_tail));
    return out;
}

bool is_safe_name(std::string_view name, size_t max_len) {
    if (name.empty() || name.size() > max_len) return false;
    if (name.front() == ' ' || name.back() == ' ' || name.front() == '.') return false;
    for (unsigned char c : name) {
        if (c < 0x20 || c == 0x7f) return false;
        if (c == '/' || c == '\\' || c == ':' || c == '*' || c == '?' || c == '"' || c == '<' || c == '>' || c == '|') return false;
    }
    return true;
}

std::string file_safe_name(std::string_view name) {
    std::string out;
    for (unsigned char c : name) {
        if (std::isalnum(c) || c == '-' || c == '_') out.push_back(static_cast<char>(c));
        else if (c == ' ' || c == '.') out.push_back('_');
        else if (c >= 0x80) out.push_back('x');
    }
    if (out.empty()) out = "profile";
    if (out.size() > 80) out.resize(80);
    return out;
}

}
