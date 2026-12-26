#pragma once

#include <optional>
#include <filesystem>
#include <string>

#include "cli_options.hpp"

namespace floppa {

std::filesystem::path executable_directory(const char* argv0);

std::filesystem::path default_config_path(const char* argv0);

#if !defined(_WIN32)
bool is_system_install_directory(const std::filesystem::path& directory);
#endif

std::optional<std::string> find_config_path_override(int argc, char** argv);

CliOptions load_config_defaults(const std::filesystem::path& path, bool required = false);

}
