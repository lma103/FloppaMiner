#pragma once

#include <filesystem>
#include <string>

namespace floppa::gui {

std::string environment_variable(const char* name);
std::filesystem::path path_from_utf8(const std::string& text);
std::string path_to_utf8(const std::filesystem::path& path);

std::filesystem::path executable_directory();
std::filesystem::path config_directory();
std::filesystem::path profiles_directory();
std::filesystem::path logs_directory();
std::filesystem::path settings_path();
std::filesystem::path working_config_path();
std::filesystem::path miner_defaults_path();
std::filesystem::path default_miner_path();
std::string miner_file_name();

bool ensure_directory(const std::filesystem::path& dir, std::string& error);
bool read_text_file(const std::filesystem::path& path, std::string& out, size_t max_bytes, std::string& error);
bool write_text_file_atomic(const std::filesystem::path& path, const std::string& text, std::string& error);
bool ensure_miner_defaults_file(std::string& error);

}
