#include "core/paths.hpp"

#include <cerrno>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <system_error>
#include <thread>
#include <vector>

#if defined(_WIN32)
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#else
#include <climits>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

namespace floppa::gui {
namespace fs = std::filesystem;

fs::path path_from_utf8(const std::string& text) {
#if defined(_WIN32)
    if (text.empty()) return {};
    const int wide_len = MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), nullptr, 0);
    if (wide_len <= 0) return fs::path(text);
    std::wstring wide(static_cast<size_t>(wide_len), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), wide.data(), wide_len);
    return fs::path(wide);
#else
    return fs::path(text);
#endif
}

std::string path_to_utf8(const fs::path& path) {
#if defined(_WIN32)
    const std::wstring wide = path.wstring();
    if (wide.empty()) return {};
    const int len = WideCharToMultiByte(CP_UTF8, 0, wide.data(), static_cast<int>(wide.size()), nullptr, 0, nullptr, nullptr);
    if (len <= 0) return {};
    std::string out(static_cast<size_t>(len), '\0');
    WideCharToMultiByte(CP_UTF8, 0, wide.data(), static_cast<int>(wide.size()), out.data(), len, nullptr, nullptr);
    return out;
#else
    return path.string();
#endif
}

fs::path executable_directory() {
#if defined(_WIN32)
    std::wstring buf(32768, L'\0');
    const DWORD len = GetModuleFileNameW(nullptr, buf.data(), static_cast<DWORD>(buf.size()));
    if (len > 0 && len < buf.size()) {
        buf.resize(len);
        return fs::path(buf).parent_path();
    }
    return fs::current_path();
#else
    char buf[PATH_MAX];
    const ssize_t len = readlink("/proc/self/exe", buf, sizeof(buf) - 1);
    if (len > 0) return fs::path(std::string(buf, static_cast<size_t>(len))).parent_path();
    return fs::current_path();
#endif
}

namespace {

fs::path env_path(const char* name) {
#if defined(_WIN32)
    wchar_t* buffer = nullptr;
    size_t length = 0;
    const std::wstring wide_name(name, name + std::strlen(name));
    if (_wdupenv_s(&buffer, &length, wide_name.c_str()) != 0 || !buffer) return {};
    fs::path result(buffer);
    free(buffer);
    return result;
#else
    const char* value = std::getenv(name);
    if (!value || !*value) return {};
    return path_from_utf8(value);
#endif
}

}

std::string environment_variable(const char* name) { return path_to_utf8(env_path(name)); }

fs::path config_directory() {
    if (const fs::path override_dir = env_path("FLOPPA_GUI_HOME"); !override_dir.empty()) return override_dir;
#if defined(_WIN32)
    const fs::path appdata = env_path("APPDATA");
    if (!appdata.empty()) return appdata / "FloppaMiner" / "gui";
    return executable_directory() / "gui-data";
#else
    const fs::path xdg = env_path("XDG_CONFIG_HOME");
    if (!xdg.empty() && xdg.is_absolute()) return xdg / "floppaminer" / "gui";
    const fs::path home = env_path("HOME");
    if (!home.empty() && home.is_absolute()) return home / ".config" / "floppaminer" / "gui";
    return executable_directory() / "gui-data";
#endif
}

fs::path profiles_directory() { return config_directory() / "profiles"; }
fs::path logs_directory() { return config_directory() / "logs"; }
fs::path settings_path() { return config_directory() / "settings.json"; }
fs::path working_config_path() { return config_directory() / "current.json"; }
fs::path miner_defaults_path() { return config_directory() / "miner-defaults.json"; }

std::string miner_file_name() {
#if defined(_WIN32)
    return "floppaminer.exe";
#else
    return "floppaminer";
#endif
}

fs::path default_miner_path() {
    if (const fs::path override_path = env_path("FLOPPA_MINER_PATH"); !override_path.empty()) return override_path;
    const fs::path directory = executable_directory();
#if defined(_WIN32)
    const char* names[] = {"floppaminer.exe", "FloppaMiner-no-tls.exe"};
#else
    const char* names[] = {"floppaminer"};
#endif
    std::error_code ec;
    for (const char* name : names)
        if (fs::is_regular_file(directory / name, ec)) return directory / name;
    return directory / miner_file_name();
}

bool ensure_directory(const fs::path& dir, std::string& error) {
    std::error_code ec;
    if (fs::is_directory(dir, ec)) return true;
    std::vector<fs::path> missing;
    for (fs::path probe = dir; !probe.empty() && !fs::exists(probe, ec); probe = probe.parent_path()) {
        missing.push_back(probe);
        if (probe == probe.parent_path()) break;
    }
    ec.clear();
    fs::create_directories(dir, ec);
    if (ec || !fs::is_directory(dir, ec)) {
        error = "Cannot create the folder " + path_to_utf8(dir) + (ec ? ": " + ec.message() : ".");
        return false;
    }
#if !defined(_WIN32)
    for (const auto& created : missing) {
        std::error_code ignore;
        fs::permissions(created, fs::perms::owner_all, fs::perm_options::replace, ignore);
    }
#endif
    return true;
}

bool read_text_file(const fs::path& path, std::string& out, size_t max_bytes, std::string& error) {
    std::error_code ec;
    const auto size = fs::file_size(path, ec);
    if (ec) {
        error = "Cannot read " + path_to_utf8(path) + ": " + ec.message();
        return false;
    }
    if (size > max_bytes) {
        error = "The file " + path_to_utf8(path) + " is larger than the allowed " + std::to_string(max_bytes) + " bytes.";
        return false;
    }
    std::ifstream file(path, std::ios::binary);
    if (!file.is_open()) {
        error = "Cannot open " + path_to_utf8(path) + " (check the file permissions).";
        return false;
    }
    out.assign(static_cast<size_t>(size), '\0');
    file.read(out.data(), static_cast<std::streamsize>(size));
    if (file.bad()) {
        error = "Error while reading " + path_to_utf8(path) + ".";
        return false;
    }
    out.resize(static_cast<size_t>(file.gcount()));
    return true;
}

namespace {

#if defined(_WIN32)
constexpr int kRenameAttempts = 6;
#else
constexpr int kRenameAttempts = 1;
#endif

bool write_temp_file(const fs::path& temp, const std::string& text, std::string& error) {
#if defined(_WIN32)
    std::ofstream file(temp, std::ios::binary | std::ios::trunc);
    if (!file.is_open()) {
        error = "Cannot write " + path_to_utf8(temp) + " (check the folder permissions).";
        return false;
    }
    file.write(text.data(), static_cast<std::streamsize>(text.size()));
    file.flush();
    if (!file) {
        error = "Error while writing " + path_to_utf8(temp) + " (disk full?).";
        return false;
    }
    return true;
#else
    const int fd = ::open(temp.c_str(), O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC | O_NOFOLLOW, 0600);
    if (fd < 0) {
        error = "Cannot write " + path_to_utf8(temp) + " (check the folder permissions).";
        return false;
    }
    fchmod(fd, 0600);
    size_t done = 0;
    while (done < text.size()) {
        const ssize_t written = ::write(fd, text.data() + done, text.size() - done);
        if (written < 0) {
            if (errno == EINTR) continue;
            break;
        }
        done += static_cast<size_t>(written);
    }
    bool ok = done == text.size();
    if (ok && fsync(fd) != 0 && errno != EINVAL && errno != ENOTSUP && errno != EROFS) ok = false;
    if (close(fd) != 0 && errno != EINTR) ok = false;
    if (!ok) error = "Error while writing " + path_to_utf8(temp) + " (disk full?).";
    return ok;
#endif
}

}

bool write_text_file_atomic(const fs::path& path, const std::string& text, std::string& error) {
    if (!ensure_directory(path.parent_path(), error)) return false;
    const fs::path temp = path.parent_path() / (path.filename().string() + ".tmp");
    std::error_code ec;
    if (!write_temp_file(temp, text, error)) {
        fs::remove(temp, ec);
        return false;
    }
    for (int attempt = 0; attempt < kRenameAttempts; ++attempt) {
        if (attempt > 0) std::this_thread::sleep_for(std::chrono::milliseconds(60 * attempt));
        ec.clear();
        fs::rename(temp, path, ec);
        if (!ec) return true;
    }
    error = "Cannot replace " + path_to_utf8(path) + ": " + ec.message() + ". The previous file was kept.";
    std::error_code remove_ec;
    fs::remove(temp, remove_ec);
    return false;
}

bool ensure_miner_defaults_file(std::string& error) {
    const fs::path path = miner_defaults_path();
    std::error_code ec;
    if (fs::is_regular_file(path, ec)) return true;
    return write_text_file_atomic(path, "{}\n", error);
}

}
