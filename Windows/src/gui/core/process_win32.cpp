#include "core/process.hpp"

#if defined(_WIN32)

#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>

#include <atomic>
#include <cstring>
#include <mutex>
#include <thread>

#include "core/paths.hpp"

namespace floppa::gui {
namespace {

std::wstring widen(const std::string& text) {
    if (text.empty()) return {};
    const int len = MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), nullptr, 0);
    if (len <= 0) return {};
    std::wstring out(static_cast<size_t>(len), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), out.data(), len);
    return out;
}

void append_quoted(std::wstring& command, const std::wstring& arg) {
    const bool needs_quotes = arg.empty() || arg.find_first_of(L" \t\n\v\"") != std::wstring::npos;
    if (!needs_quotes) {
        command += arg;
        return;
    }
    command.push_back(L'"');
    size_t backslashes = 0;
    for (wchar_t c : arg) {
        if (c == L'\\') {
            ++backslashes;
            continue;
        }
        if (c == L'"') {
            command.append(backslashes * 2 + 1, L'\\');
            command.push_back(L'"');
        } else {
            command.append(backslashes, L'\\');
            command.push_back(c);
        }
        backslashes = 0;
    }
    command.append(backslashes * 2, L'\\');
    command.push_back(L'"');
}

std::string last_error_text(DWORD code) {
    wchar_t* buffer = nullptr;
    const DWORD len = FormatMessageW(FORMAT_MESSAGE_ALLOCATE_BUFFER | FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS, nullptr,
                                     code, 0, reinterpret_cast<LPWSTR>(&buffer), 0, nullptr);
    std::string text = "error " + std::to_string(code);
    if (len && buffer) {
        std::wstring wide(buffer, len);
        while (!wide.empty() && (wide.back() == L'\r' || wide.back() == L'\n' || wide.back() == L' ')) wide.pop_back();
        const int bytes = WideCharToMultiByte(CP_UTF8, 0, wide.data(), static_cast<int>(wide.size()), nullptr, 0, nullptr, nullptr);
        if (bytes > 0) {
            text.assign(static_cast<size_t>(bytes), '\0');
            WideCharToMultiByte(CP_UTF8, 0, wide.data(), static_cast<int>(wide.size()), text.data(), bytes, nullptr, nullptr);
        }
    }
    if (buffer) LocalFree(buffer);
    return text;
}

}

struct ChildProcess::Impl {
    HANDLE process = nullptr;
    HANDLE job = nullptr;
    HANDLE out_read = nullptr;
    HANDLE err_read = nullptr;
    DWORD pid = 0;
    std::thread out_thread;
    std::thread err_thread;
    OutputFn on_output;
    std::atomic<bool> exited{false};
    std::atomic<int> exit_code{0};
    std::atomic<int> readers_active{0};
    std::mutex stop_mutex;
    bool started = false;

    void read_loop(HANDLE handle, bool is_stderr) {
        char buffer[8192];
        for (;;) {
            DWORD got = 0;
            if (!ReadFile(handle, buffer, sizeof(buffer), &got, nullptr) || got == 0) break;
            if (on_output) {
                try {
                    on_output(is_stderr, buffer, got);
                } catch (...) {
                }
            }
        }
        readers_active.fetch_sub(1);
    }

    void poll_exit() {
        if (exited.load() || !process) return;
        DWORD code = 0;
        if (WaitForSingleObject(process, 0) == WAIT_OBJECT_0 && GetExitCodeProcess(process, &code)) {
            exit_code.store(static_cast<int>(code));
            exited.store(true);
        }
    }
};

ChildProcess::ChildProcess() : impl_(std::make_unique<Impl>()) {}

ChildProcess::~ChildProcess() {
    kill();
    join_readers(2000);
    if (impl_->out_read) CloseHandle(impl_->out_read);
    if (impl_->err_read) CloseHandle(impl_->err_read);
    if (impl_->process) CloseHandle(impl_->process);
    if (impl_->job) CloseHandle(impl_->job);
}

bool ChildProcess::started() const { return impl_->started; }
unsigned long ChildProcess::pid() const { return impl_->pid; }

bool ChildProcess::start(const ProcessSpec& spec, OutputFn on_output, std::string& error) {
    if (impl_->started) {
        error = "The process was already started.";
        return false;
    }
    impl_->on_output = std::move(on_output);

    SECURITY_ATTRIBUTES sa{};
    sa.nLength = sizeof(sa);
    sa.bInheritHandle = TRUE;

    HANDLE out_read = nullptr, out_write = nullptr, err_read = nullptr, err_write = nullptr, nul = INVALID_HANDLE_VALUE;
    const auto close_all = [&]() {
        for (HANDLE* h : {&out_read, &out_write, &err_read, &err_write})
            if (*h) {
                CloseHandle(*h);
                *h = nullptr;
            }
        if (nul != INVALID_HANDLE_VALUE) {
            CloseHandle(nul);
            nul = INVALID_HANDLE_VALUE;
        }
    };
    if (!CreatePipe(&out_read, &out_write, &sa, 0) || !CreatePipe(&err_read, &err_write, &sa, 0)) {
        error = "Cannot create the output pipes: " + last_error_text(GetLastError());
        close_all();
        return false;
    }
    SetHandleInformation(out_read, HANDLE_FLAG_INHERIT, 0);
    SetHandleInformation(err_read, HANDLE_FLAG_INHERIT, 0);
    nul = CreateFileW(L"NUL", GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, &sa, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (nul == INVALID_HANDLE_VALUE) {
        error = "Cannot open NUL: " + last_error_text(GetLastError());
        close_all();
        return false;
    }

    STARTUPINFOEXW si{};
    si.StartupInfo.cb = sizeof(si);
    si.StartupInfo.dwFlags = STARTF_USESTDHANDLES | STARTF_USESHOWWINDOW;
    si.StartupInfo.wShowWindow = SW_HIDE;
    si.StartupInfo.hStdInput = nul;
    si.StartupInfo.hStdOutput = out_write;
    si.StartupInfo.hStdError = err_write;

    HANDLE inherit[3] = {nul, out_write, err_write};
    SIZE_T attr_size = 0;
    InitializeProcThreadAttributeList(nullptr, 1, 0, &attr_size);
    std::vector<char> attr_storage(attr_size);
    si.lpAttributeList = reinterpret_cast<LPPROC_THREAD_ATTRIBUTE_LIST>(attr_storage.data());
    if (!InitializeProcThreadAttributeList(si.lpAttributeList, 1, 0, &attr_size) ||
        !UpdateProcThreadAttribute(si.lpAttributeList, 0, PROC_THREAD_ATTRIBUTE_HANDLE_LIST, inherit, sizeof(inherit), nullptr, nullptr)) {
        error = "Cannot prepare the process attributes: " + last_error_text(GetLastError());
        close_all();
        return false;
    }

    std::wstring command;
    append_quoted(command, spec.executable.wstring());
    for (const auto& arg : spec.args) {
        command.push_back(L' ');
        append_quoted(command, widen(arg));
    }
    std::vector<wchar_t> command_buffer(command.begin(), command.end());
    command_buffer.push_back(L'\0');

    const std::wstring working_dir = spec.working_dir.empty() ? std::wstring() : spec.working_dir.wstring();
    PROCESS_INFORMATION pi{};
    BOOL created = FALSE;
    DWORD create_error = 0;
    for (int attempt = 0; attempt < 16; ++attempt) {
        std::vector<wchar_t> attempt_buffer = command_buffer;
        created = CreateProcessW(spec.executable.wstring().c_str(), attempt_buffer.data(), nullptr, nullptr, TRUE,
                                 EXTENDED_STARTUPINFO_PRESENT | CREATE_NO_WINDOW | CREATE_UNICODE_ENVIRONMENT | CREATE_SUSPENDED,
                                 nullptr, working_dir.empty() ? nullptr : working_dir.c_str(), &si.StartupInfo, &pi);
        create_error = GetLastError();
        if (created || (create_error != ERROR_ACCESS_DENIED && create_error != ERROR_SHARING_VIOLATION)) break;
        Sleep(500);
    }
    DeleteProcThreadAttributeList(si.lpAttributeList);
    if (!created) {
        error = "Cannot start " + path_to_utf8(spec.executable) + ": " + last_error_text(create_error);
        if (create_error == ERROR_ACCESS_DENIED || create_error == ERROR_VIRUS_INFECTED || create_error == ERROR_SHARING_VIOLATION)
            error += " (an antivirus program may be blocking or removing the file)";
        close_all();
        return false;
    }

    impl_->job = CreateJobObjectW(nullptr, nullptr);
    if (impl_->job) {
        JOBOBJECT_EXTENDED_LIMIT_INFORMATION limits{};
        limits.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
        SetInformationJobObject(impl_->job, JobObjectExtendedLimitInformation, &limits, sizeof(limits));
        AssignProcessToJobObject(impl_->job, pi.hProcess);
    }
    ResumeThread(pi.hThread);
    CloseHandle(pi.hThread);

    impl_->process = pi.hProcess;
    impl_->pid = pi.dwProcessId;
    impl_->out_read = out_read;
    impl_->err_read = err_read;
    impl_->started = true;
    CloseHandle(out_write);
    CloseHandle(err_write);
    CloseHandle(nul);

    Impl* impl = impl_.get();
    impl->readers_active.store(2);
    impl->out_thread = std::thread([impl] { impl->read_loop(impl->out_read, false); });
    impl->err_thread = std::thread([impl] { impl->read_loop(impl->err_read, true); });
    return true;
}

bool ChildProcess::is_running() {
    if (!impl_->started) return false;
    impl_->poll_exit();
    return !impl_->exited.load();
}

bool ChildProcess::wait_exit(int timeout_ms, int& exit_code) {
    if (!impl_->started) return false;
    if (!impl_->exited.load()) {
        const DWORD wait = WaitForSingleObject(impl_->process, timeout_ms < 0 ? INFINITE : static_cast<DWORD>(timeout_ms));
        if (wait != WAIT_OBJECT_0) return false;
        impl_->poll_exit();
    }
    exit_code = impl_->exit_code.load();
    return impl_->exited.load();
}

bool ChildProcess::request_stop() {
    if (!is_running()) return false;
    std::lock_guard<std::mutex> lock(impl_->stop_mutex);
    std::wstring self(32768, L'\0');
    const DWORD len = GetModuleFileNameW(nullptr, self.data(), static_cast<DWORD>(self.size()));
    if (len == 0 || len >= self.size()) return false;
    self.resize(len);
    std::wstring command;
    append_quoted(command, self);
    command += L" --floppa-send-ctrl-c " + std::to_wstring(impl_->pid);
    std::vector<wchar_t> buffer(command.begin(), command.end());
    buffer.push_back(L'\0');
    STARTUPINFOW si{};
    si.cb = sizeof(si);
    PROCESS_INFORMATION pi{};
    if (!CreateProcessW(self.c_str(), buffer.data(), nullptr, nullptr, FALSE, DETACHED_PROCESS | CREATE_NO_WINDOW, nullptr, nullptr, &si, &pi))
        return false;
    CloseHandle(pi.hThread);
    DWORD code = 1;
    const bool done = WaitForSingleObject(pi.hProcess, 5000) == WAIT_OBJECT_0 && GetExitCodeProcess(pi.hProcess, &code);
    if (!done) TerminateProcess(pi.hProcess, 1);
    CloseHandle(pi.hProcess);
    return done && code == 0;
}

void ChildProcess::kill() {
    if (!impl_->started) return;
    impl_->poll_exit();
    if (impl_->exited.load()) return;
    if (impl_->job) TerminateJobObject(impl_->job, 1);
    else if (impl_->process) TerminateProcess(impl_->process, 1);
    WaitForSingleObject(impl_->process, 3000);
    impl_->poll_exit();
}

void ChildProcess::join_readers(int timeout_ms) {
    if (!impl_->started) return;
    const ULONGLONG deadline = GetTickCount64() + static_cast<ULONGLONG>(timeout_ms < 0 ? 0 : timeout_ms);
    while (impl_->readers_active.load() > 0 && GetTickCount64() < deadline) Sleep(5);
    if (impl_->readers_active.load() > 0) {
        if (impl_->out_read) CancelIoEx(impl_->out_read, nullptr);
        if (impl_->err_read) CancelIoEx(impl_->err_read, nullptr);
    }
    if (impl_->out_thread.joinable()) impl_->out_thread.join();
    if (impl_->err_thread.joinable()) impl_->err_thread.join();
}

int run_process_helper_if_requested(int argc, char** argv) {
    if (argc == 3 && std::strcmp(argv[1], "--floppa-send-ctrl-c") == 0) {
        const unsigned long pid = std::strtoul(argv[2], nullptr, 10);
        if (pid == 0) return 2;
        FreeConsole();
        if (!AttachConsole(static_cast<DWORD>(pid))) return 1;
        SetConsoleCtrlHandler(nullptr, TRUE);
        const BOOL sent = GenerateConsoleCtrlEvent(CTRL_C_EVENT, 0);
        Sleep(300);
        FreeConsole();
        return sent ? 0 : 1;
    }
    return -1;
}

}

#endif
