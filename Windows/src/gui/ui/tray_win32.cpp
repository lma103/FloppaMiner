#include "ui/tray.hpp"

#if defined(_WIN32)

#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <shellapi.h>

#include <cstring>

namespace floppa::gui::ui {
namespace {

constexpr UINT kTrayMessage = WM_APP + 41;
constexpr UINT kTrayId = 1;
constexpr UINT kMenuShow = 1001;
constexpr UINT kMenuStop = 1002;
constexpr UINT kMenuStopExit = 1003;
const wchar_t* kClassName = L"FloppaMinerTrayWindow";

std::wstring widen(const std::string& text) {
    if (text.empty()) return {};
    const int len = MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), nullptr, 0);
    std::wstring out(static_cast<size_t>(len), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), out.data(), len);
    return out;
}

void copy_text(wchar_t* destination, size_t capacity, const std::string& text) {
    const std::wstring wide = widen(text);
    const size_t count = wide.size() < capacity - 1 ? wide.size() : capacity - 1;
    std::memcpy(destination, wide.data(), count * sizeof(wchar_t));
    destination[count] = L'\0';
}

}

struct Tray::Impl {
    TrayCallbacks callbacks;
    HWND hwnd = nullptr;
    HICON icon = nullptr;
    bool added = false;
    bool wanted = false;
    UINT taskbar_created = 0;
    std::string tooltip;

    static LRESULT CALLBACK proc(HWND window, UINT message, WPARAM wparam, LPARAM lparam) {
        auto* self = reinterpret_cast<Impl*>(GetWindowLongPtrW(window, GWLP_USERDATA));
        if (message == WM_NCCREATE) {
            auto* create = reinterpret_cast<CREATESTRUCTW*>(lparam);
            SetWindowLongPtrW(window, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(create->lpCreateParams));
            return DefWindowProcW(window, message, wparam, lparam);
        }
        if (!self) return DefWindowProcW(window, message, wparam, lparam);
        if (message == kTrayMessage) {
            const UINT event = LOWORD(lparam);
            if (event == WM_LBUTTONUP || event == WM_LBUTTONDBLCLK) {
                if (self->callbacks.show_window) self->callbacks.show_window();
            } else if (event == WM_RBUTTONUP || event == WM_CONTEXTMENU) {
                self->context_menu();
            }
            return 0;
        }
        if (self->taskbar_created && message == self->taskbar_created && self->wanted) {
            self->added = false;
            self->add(self->tooltip);
            return 0;
        }
        return DefWindowProcW(window, message, wparam, lparam);
    }

    void context_menu() {
        HMENU menu = CreatePopupMenu();
        if (!menu) return;
        AppendMenuW(menu, MF_STRING, kMenuShow, L"Show FloppaMiner");
        AppendMenuW(menu, MF_STRING, kMenuStop, L"Stop mining");
        AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
        AppendMenuW(menu, MF_STRING, kMenuStopExit, L"Stop mining and exit");
        POINT point;
        GetCursorPos(&point);
        SetForegroundWindow(hwnd);
        const UINT command = static_cast<UINT>(TrackPopupMenu(menu, TPM_RETURNCMD | TPM_RIGHTBUTTON | TPM_NONOTIFY, point.x, point.y, 0, hwnd, nullptr));
        DestroyMenu(menu);
        PostMessageW(hwnd, WM_NULL, 0, 0);
        if (command == kMenuShow && callbacks.show_window) callbacks.show_window();
        else if (command == kMenuStop && callbacks.stop_mining) callbacks.stop_mining();
        else if (command == kMenuStopExit && callbacks.stop_and_exit) callbacks.stop_and_exit();
    }

    bool add(const std::string& text) {
        NOTIFYICONDATAW data{};
        data.cbSize = sizeof(data);
        data.hWnd = hwnd;
        data.uID = kTrayId;
        data.uFlags = NIF_MESSAGE | NIF_ICON | NIF_TIP;
        data.uCallbackMessage = kTrayMessage;
        data.hIcon = icon;
        copy_text(data.szTip, sizeof(data.szTip) / sizeof(wchar_t), text);
        if (Shell_NotifyIconW(NIM_ADD, &data) == TRUE) {
            added = true;
            return true;
        }
        added = Shell_NotifyIconW(NIM_MODIFY, &data) == TRUE;
        return added;
    }
};

Tray::Tray(Fl_Window*, TrayCallbacks callbacks) : impl_(std::make_unique<Impl>()) {
    impl_->callbacks = std::move(callbacks);
    HINSTANCE instance = GetModuleHandleW(nullptr);
    WNDCLASSW cls{};
    cls.lpfnWndProc = Impl::proc;
    cls.hInstance = instance;
    cls.lpszClassName = kClassName;
    RegisterClassW(&cls);
    impl_->hwnd = CreateWindowExW(WS_EX_TOOLWINDOW, kClassName, L"FloppaMiner tray", WS_POPUP, 0, 0, 0, 0, nullptr, nullptr, instance, impl_.get());
    impl_->icon = static_cast<HICON>(LoadImageW(instance, MAKEINTRESOURCEW(101), IMAGE_ICON, GetSystemMetrics(SM_CXSMICON), GetSystemMetrics(SM_CYSMICON), LR_DEFAULTCOLOR));
    if (!impl_->icon) impl_->icon = LoadIconW(nullptr, MAKEINTRESOURCEW(32512));
    impl_->taskbar_created = RegisterWindowMessageW(L"TaskbarCreated");
    if (impl_->hwnd && impl_->taskbar_created) ChangeWindowMessageFilterEx(impl_->hwnd, impl_->taskbar_created, MSGFLT_ALLOW, nullptr);
}

Tray::~Tray() {
    hide();
    if (impl_->hwnd) DestroyWindow(impl_->hwnd);
    if (impl_->icon) DestroyIcon(impl_->icon);
}

bool Tray::supported() { return true; }

bool Tray::show(const std::string& tooltip) {
    if (!impl_->hwnd) return false;
    impl_->tooltip = tooltip;
    if (!impl_->add(tooltip)) return false;
    impl_->wanted = true;
    return true;
}

void Tray::update(const std::string& tooltip) {
    if (!impl_->wanted) return;
    if (impl_->added && tooltip == impl_->tooltip) return;
    impl_->tooltip = tooltip;
    if (impl_->added) {
        NOTIFYICONDATAW data{};
        data.cbSize = sizeof(data);
        data.hWnd = impl_->hwnd;
        data.uID = kTrayId;
        data.uFlags = NIF_TIP;
        copy_text(data.szTip, sizeof(data.szTip) / sizeof(wchar_t), tooltip);
        if (Shell_NotifyIconW(NIM_MODIFY, &data) == TRUE) return;
        impl_->added = false;
    }
    impl_->add(tooltip);
}

void Tray::hide() {
    impl_->wanted = false;
    if (!impl_->hwnd) return;
    NOTIFYICONDATAW data{};
    data.cbSize = sizeof(data);
    data.hWnd = impl_->hwnd;
    data.uID = kTrayId;
    Shell_NotifyIconW(NIM_DELETE, &data);
    impl_->added = false;
}

void Tray::balloon(const std::string& title, const std::string& text) {
    if (!impl_->added) return;
    NOTIFYICONDATAW data{};
    data.cbSize = sizeof(data);
    data.hWnd = impl_->hwnd;
    data.uID = kTrayId;
    data.uFlags = NIF_INFO;
    data.dwInfoFlags = NIIF_WARNING;
    copy_text(data.szInfoTitle, sizeof(data.szInfoTitle) / sizeof(wchar_t), title);
    copy_text(data.szInfo, sizeof(data.szInfo) / sizeof(wchar_t), text);
    Shell_NotifyIconW(NIM_MODIFY, &data);
}

bool Tray::visible() const { return impl_->wanted; }

}

#endif
