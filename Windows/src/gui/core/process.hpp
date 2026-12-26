#pragma once

#include <filesystem>
#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace floppa::gui {

struct ProcessSpec {
    std::filesystem::path executable;
    std::vector<std::string> args;
    std::filesystem::path working_dir;
};

class ChildProcess {
public:
    using OutputFn = std::function<void(bool is_stderr, const char* data, size_t size)>;

    ChildProcess();
    ~ChildProcess();
    ChildProcess(const ChildProcess&) = delete;
    ChildProcess& operator=(const ChildProcess&) = delete;

    bool start(const ProcessSpec& spec, OutputFn on_output, std::string& error);
    bool started() const;
    bool is_running();
    bool wait_exit(int timeout_ms, int& exit_code);
    bool request_stop();
    void kill();
    void join_readers(int timeout_ms);
    unsigned long pid() const;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

struct CaptureResult {
    bool started = false;
    bool timed_out = false;
    int exit_code = -1;
    std::string out;
    std::string err;
    std::string error;
};

CaptureResult run_capture(const ProcessSpec& spec, int timeout_ms, size_t max_bytes = 1024 * 1024);

int run_process_helper_if_requested(int argc, char** argv);

}
