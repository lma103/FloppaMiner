#include "core/process.hpp"

#include <algorithm>
#include <chrono>
#include <mutex>

namespace floppa::gui {

CaptureResult run_capture(const ProcessSpec& spec, int timeout_ms, size_t max_bytes) {
    CaptureResult result;
    std::mutex mutex;
    ChildProcess child;
    const bool started = child.start(
        spec,
        [&](bool is_stderr, const char* data, size_t size) {
            std::lock_guard<std::mutex> lock(mutex);
            std::string& target = is_stderr ? result.err : result.out;
            if (target.size() < max_bytes) target.append(data, std::min(size, max_bytes - target.size()));
        },
        result.error);
    if (!started) return result;
    result.started = true;
    int code = -1;
    if (!child.wait_exit(timeout_ms, code)) {
        result.timed_out = true;
        child.kill();
        child.wait_exit(3000, code);
        result.error = "The program did not finish in time and was stopped.";
    }
    child.join_readers(2000);
    result.exit_code = code;
    return result;
}

}
