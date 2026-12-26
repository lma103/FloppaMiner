#include "core/process.hpp"

#if !defined(_WIN32)

#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <sys/wait.h>
#include <unistd.h>

#if defined(__linux__)
#include <sys/prctl.h>
#include <sys/syscall.h>
#endif

#include <atomic>
#include <cerrno>
#include <chrono>
#include <cstring>
#include <filesystem>
#include <system_error>
#include <thread>

#include "core/paths.hpp"

namespace floppa::gui {
namespace {

void close_inherited_descriptors(int fallback_limit) {
#if defined(__linux__) && defined(SYS_close_range)
    if (syscall(SYS_close_range, 3U, ~0U, 0U) == 0) return;
#endif
    for (int fd = 3; fd < fallback_limit; ++fd) close(fd);
}

bool make_pipe(int fds[2]) {
#if defined(__linux__)
    return pipe2(fds, O_CLOEXEC) == 0;
#else
    if (pipe(fds) != 0) return false;
    fcntl(fds[0], F_SETFD, FD_CLOEXEC);
    fcntl(fds[1], F_SETFD, FD_CLOEXEC);
    return true;
#endif
}

}

struct ChildProcess::Impl {
    pid_t pid = -1;
    int out_fd = -1;
    int err_fd = -1;
    std::thread out_thread;
    std::thread err_thread;
    OutputFn on_output;
    std::atomic<bool> exited{false};
    std::atomic<int> exit_code{0};
    std::atomic<int> readers_active{0};
    bool started = false;

    std::atomic<bool> abandon{false};

    void read_loop(int fd, bool is_stderr) {
        char buffer[8192];
        for (;;) {
            struct pollfd entry;
            entry.fd = fd;
            entry.events = POLLIN;
            entry.revents = 0;
            const int ready = poll(&entry, 1, 200);
            if (ready == 0) {
                if (abandon.load()) break;
                continue;
            }
            if (ready < 0) {
                if (errno == EINTR) continue;
                break;
            }
            const ssize_t got = read(fd, buffer, sizeof(buffer));
            if (got > 0) {
                if (on_output) {
                    try {
                        on_output(is_stderr, buffer, static_cast<size_t>(got));
                    } catch (...) {
                    }
                }
                continue;
            }
            if (got < 0 && errno == EINTR) continue;
            break;
        }
        readers_active.fetch_sub(1);
    }

    void poll_exit() {
        if (exited.load() || pid <= 0) return;
        int status = 0;
        const pid_t result = waitpid(pid, &status, WNOHANG);
        if (result == pid) {
            if (WIFEXITED(status)) exit_code.store(WEXITSTATUS(status));
            else if (WIFSIGNALED(status)) exit_code.store(128 + WTERMSIG(status));
            exited.store(true);
        } else if (result < 0 && errno == ECHILD) {
            exited.store(true);
        }
    }
};

ChildProcess::ChildProcess() : impl_(std::make_unique<Impl>()) {}

ChildProcess::~ChildProcess() {
    kill();
    join_readers(2000);
    if (impl_->out_fd >= 0) close(impl_->out_fd);
    if (impl_->err_fd >= 0) close(impl_->err_fd);
}

bool ChildProcess::started() const { return impl_->started; }
unsigned long ChildProcess::pid() const { return static_cast<unsigned long>(impl_->pid); }

bool ChildProcess::start(const ProcessSpec& spec, OutputFn on_output, std::string& error) {
    if (impl_->started) {
        error = "The process was already started.";
        return false;
    }
    impl_->on_output = std::move(on_output);

    int out_pipe[2] = {-1, -1};
    int err_pipe[2] = {-1, -1};
    if (!make_pipe(out_pipe) || !make_pipe(err_pipe)) {
        error = std::string("Cannot create the output pipes: ") + std::strerror(errno);
        for (int fd : {out_pipe[0], out_pipe[1], err_pipe[0], err_pipe[1]})
            if (fd >= 0) close(fd);
        return false;
    }

    std::error_code absolute_ec;
    const std::filesystem::path absolute_exe = std::filesystem::absolute(spec.executable, absolute_ec);
    const std::string exe = path_to_utf8(absolute_ec ? spec.executable : absolute_exe);
    const long open_max = sysconf(_SC_OPEN_MAX);
    const int fallback_limit = open_max > 4096 || open_max <= 0 ? 4096 : static_cast<int>(open_max);
    const std::string cwd = spec.working_dir.empty() ? std::string() : path_to_utf8(spec.working_dir);
    std::vector<std::string> storage;
    storage.push_back(exe);
    for (const auto& arg : spec.args) storage.push_back(arg);
    std::vector<char*> argv;
    for (auto& item : storage) argv.push_back(item.data());
    argv.push_back(nullptr);

    const pid_t parent = getpid();
    const pid_t child = fork();
    if (child < 0) {
        error = std::string("Cannot start the process: ") + std::strerror(errno);
        for (int fd : {out_pipe[0], out_pipe[1], err_pipe[0], err_pipe[1]}) close(fd);
        return false;
    }
    if (child == 0) {
#if defined(__linux__)
        prctl(PR_SET_PDEATHSIG, SIGTERM);
        if (getppid() != parent) _exit(1);
#else
        (void)parent;
#endif
        const int devnull = open("/dev/null", O_RDONLY);
        if (devnull >= 0) dup2(devnull, 0);
        dup2(out_pipe[1], 1);
        dup2(err_pipe[1], 2);
        close_inherited_descriptors(fallback_limit);
        if (!cwd.empty() && chdir(cwd.c_str()) != 0) _exit(126);
        execv(exe.c_str(), argv.data());
        _exit(127);
    }
    close(out_pipe[1]);
    close(err_pipe[1]);
    impl_->pid = child;
    impl_->out_fd = out_pipe[0];
    impl_->err_fd = err_pipe[0];
    impl_->started = true;

    Impl* impl = impl_.get();
    impl->readers_active.store(2);
    impl->out_thread = std::thread([impl] { impl->read_loop(impl->out_fd, false); });
    impl->err_thread = std::thread([impl] { impl->read_loop(impl->err_fd, true); });
    return true;
}

bool ChildProcess::is_running() {
    if (!impl_->started) return false;
    impl_->poll_exit();
    return !impl_->exited.load();
}

bool ChildProcess::wait_exit(int timeout_ms, int& exit_code) {
    if (!impl_->started) return false;
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeout_ms < 0 ? 0 : timeout_ms);
    for (;;) {
        impl_->poll_exit();
        if (impl_->exited.load()) {
            exit_code = impl_->exit_code.load();
            return true;
        }
        if (timeout_ms >= 0 && std::chrono::steady_clock::now() >= deadline) return false;
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
}

bool ChildProcess::request_stop() {
    if (!is_running()) return false;
    return ::kill(impl_->pid, SIGINT) == 0;
}

void ChildProcess::kill() {
    if (!impl_->started) return;
    impl_->poll_exit();
    if (impl_->exited.load()) return;
    ::kill(impl_->pid, SIGKILL);
    int code = 0;
    wait_exit(3000, code);
}

void ChildProcess::join_readers(int timeout_ms) {
    if (!impl_->started) return;
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeout_ms < 0 ? 0 : timeout_ms);
    while (impl_->readers_active.load() > 0 && std::chrono::steady_clock::now() < deadline)
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    impl_->abandon.store(true);
    if (impl_->out_thread.joinable()) impl_->out_thread.join();
    if (impl_->err_thread.joinable()) impl_->err_thread.join();
}

int run_process_helper_if_requested(int, char**) { return -1; }

}

#endif
