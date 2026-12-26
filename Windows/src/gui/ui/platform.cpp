#include "ui/platform.hpp"

#include <FL/filename.H>

#include "core/updater.hpp"

#if defined(_WIN32)
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <shellapi.h>
#endif

namespace floppa::gui::ui {
namespace {

#if defined(_WIN32)
std::wstring widen(const std::string& text) {
    if (text.empty()) return {};
    const int len = MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), nullptr, 0);
    std::wstring out(static_cast<size_t>(len), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), out.data(), len);
    return out;
}
#endif

}

void open_folder(const std::string& utf8_path) {
#if defined(_WIN32)
    ShellExecuteW(nullptr, L"open", widen(utf8_path).c_str(), nullptr, nullptr, SW_SHOWNORMAL);
#else
    fl_open_uri(("file://" + utf8_path).c_str());
#endif
}

void open_link(const std::string& https_url) {
    if (!safe_release_link(https_url)) return;
#if defined(_WIN32)
    ShellExecuteW(nullptr, L"open", widen(https_url).c_str(), nullptr, nullptr, SW_SHOWNORMAL);
#else
    fl_open_uri(https_url.c_str());
#endif
}

}
