#pragma once

#include <chrono>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace floppa::gui {

std::string trim(std::string_view text);
std::string to_lower(std::string_view text);
bool starts_with(std::string_view text, std::string_view prefix);
bool ends_with(std::string_view text, std::string_view suffix);
bool contains_ci(std::string_view text, std::string_view needle);
std::vector<std::string> split(std::string_view text, char separator);
std::string join(const std::vector<std::string>& parts, std::string_view separator);

std::string strip_ansi(std::string_view text);
std::string sanitize_line(std::string_view text, size_t max_bytes = 2000);

bool parse_int(std::string_view text, int& out);
bool parse_i64(std::string_view text, long long& out);
bool parse_double(std::string_view text, double& out);

std::string format_hashrate(double hashes_per_second);
std::string format_duration(std::chrono::seconds duration);
std::string format_bytes(uint64_t bytes);
std::string format_fixed(double value, int decimals);

std::string mask_middle(std::string_view text, size_t keep_head = 6, size_t keep_tail = 4);

bool is_safe_name(std::string_view name, size_t max_len);
std::string file_safe_name(std::string_view name);

}
