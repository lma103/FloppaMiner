#include "core/controller.hpp"

#include <chrono>

#include "core/paths.hpp"
#include "core/text.hpp"

namespace floppa::gui {
namespace {

constexpr size_t kMaxPartialLine = 8192;

std::string describe_exit(int code) {
    if (code == 0) return "The miner exited on its own (exit code 0). It was not stopped from this window.";
    return "The miner stopped unexpectedly (exit code " + std::to_string(code) + "). See the Logs page for the reason.";
}

}

std::string mining_state_name(MiningState state) {
    switch (state) {
        case MiningState::Idle: return "Idle";
        case MiningState::Starting: return "Starting";
        case MiningState::Running: return "Running";
        case MiningState::Stopping: return "Stopping";
        case MiningState::Stopped: return "Stopped";
        case MiningState::Failed: return "Failed";
    }
    return "Idle";
}

MiningController::MiningController(StatsModel& stats, LogBuffer& log) : stats_(stats), log_(log), parser_(stats) {}

MiningController::~MiningController() {
    stop();
    if (supervisor_.joinable()) supervisor_.join();
}

MiningStatus MiningController::status() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return status_;
}

bool MiningController::active() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return status_.state == MiningState::Starting || status_.state == MiningState::Running || status_.state == MiningState::Stopping;
}

void MiningController::set_status(MiningState state, const std::string& message, int exit_code, bool unexpected) {
    {
        std::lock_guard<std::mutex> lock(mutex_);
        status_.state = state;
        status_.message = message;
        status_.exit_code = exit_code;
        status_.unexpected = unexpected;
    }
    cv_.notify_all();
}

bool MiningController::start(const StartRequest& request, std::string& error) {
    if (active()) {
        error = "Mining is already running.";
        return false;
    }
    if (supervisor_.joinable()) supervisor_.join();
    std::error_code ec;
    if (!std::filesystem::is_regular_file(request.miner, ec)) {
        error = "The mining engine was not found at " + path_to_utf8(request.miner) + ".";
        return false;
    }
    stop_requested_.store(false);
    {
        std::lock_guard<std::mutex> lock(line_mutex_);
        partial_[0].clear();
        partial_[1].clear();
    }
    {
        std::lock_guard<std::mutex> lock(mutex_);
        status_ = MiningStatus{};
        status_.state = MiningState::Starting;
        status_.message = "Checking the configuration...";
        status_.started = Clock::now();
    }
    stats_.reset(Clock::now());
    stats_.set_running(true);
    parser_.set_hints(request.hints);
    generation_.fetch_add(1);
    supervisor_ = std::thread([this, request] { supervise(request); });
    return true;
}

void MiningController::stop() {
    stop_requested_.store(true);
    cv_.notify_all();
}

bool MiningController::wait_until_idle(int timeout_ms) {
    std::unique_lock<std::mutex> lock(mutex_);
    return cv_.wait_for(lock, std::chrono::milliseconds(timeout_ms), [this] {
        return status_.state != MiningState::Starting && status_.state != MiningState::Running && status_.state != MiningState::Stopping;
    });
}

void MiningController::feed_chunk(bool is_stderr, const char* data, size_t size) {
    std::vector<std::string> lines;
    {
        std::lock_guard<std::mutex> lock(line_mutex_);
        std::string& buffer = partial_[is_stderr ? 1 : 0];
        for (size_t i = 0; i < size; ++i) {
            const char c = data[i];
            if (c == '\n' || c == '\r') {
                if (!buffer.empty()) lines.push_back(std::move(buffer));
                buffer.clear();
            } else if (buffer.size() < kMaxPartialLine) {
                buffer.push_back(c);
            }
        }
    }
    const auto now = Clock::now();
    for (const auto& line : lines) {
        const ParsedLine parsed = parser_.feed(line, is_stderr, now);
        if (!parsed.text.empty()) log_.append(parsed.level, parsed.text);
    }
}

void MiningController::flush_partial() {
    std::string pending[2];
    {
        std::lock_guard<std::mutex> lock(line_mutex_);
        pending[0] = std::move(partial_[0]);
        pending[1] = std::move(partial_[1]);
        partial_[0].clear();
        partial_[1].clear();
    }
    for (int i = 0; i < 2; ++i) {
        if (pending[i].empty()) continue;
        const ParsedLine parsed = parser_.feed(pending[i], i == 1, Clock::now());
        if (!parsed.text.empty()) log_.append(parsed.level, parsed.text);
    }
}

void MiningController::supervise(StartRequest request) {
    log_.append(LineLevel::Info, "Starting: " + request.display_command);

    if (request.validate_first) {
        ProcessSpec check;
        check.executable = request.miner;
        check.args = request.args;
        check.args.push_back("--validate-config");
        const CaptureResult result = run_capture(check, 15000);
        if (stop_requested_.load()) {
            stats_.set_running(false);
            set_status(MiningState::Stopped, "Start cancelled.");
            return;
        }
        if (!result.started) {
            const std::string reason = result.error.empty() ? "The mining engine could not be started." : result.error;
            log_.append(LineLevel::Error, reason);
            stats_.set_running(false);
            set_status(MiningState::Failed, "The mining engine could not be started. " + reason);
            return;
        }
        if (result.timed_out || result.exit_code != 0) {
            std::string reason = trim(strip_ansi(result.err));
            if (reason.empty()) reason = trim(strip_ansi(result.out));
            const auto line_end = reason.find('\n');
            if (line_end != std::string::npos) reason = trim(reason.substr(0, line_end));
            if (reason.empty()) reason = result.error;
            if (reason.empty()) reason = "The mining engine rejected this configuration (exit code " + std::to_string(result.exit_code) + ").";
            if (starts_with(reason, "Error: ")) reason = reason.substr(7);
            log_.append(LineLevel::Error, "Configuration rejected by the engine: " + reason);
            stats_.set_running(false);
            set_status(MiningState::Failed, "The engine rejected the configuration: " + reason, result.exit_code, false);
            return;
        }
    }

    ChildProcess child;
    std::string error;
    const bool started = child.start(
        ProcessSpec{request.miner, request.args, request.miner.parent_path()},
        [this](bool is_stderr, const char* data, size_t size) { feed_chunk(is_stderr, data, size); }, error);
    if (!started) {
        log_.append(LineLevel::Error, error);
        stats_.set_running(false);
        set_status(MiningState::Failed, error);
        return;
    }
    {
        std::lock_guard<std::mutex> lock(mutex_);
        status_.pid = child.pid();
        status_.state = MiningState::Running;
        status_.message = "Mining engine running (process " + std::to_string(child.pid()) + ").";
        status_.started = Clock::now();
    }
    cv_.notify_all();
    stats_.reset(Clock::now());
    stats_.set_running(true);

    bool stop_sent = false;
    bool forced = false;
    Clock::time_point stop_time{};
    int exit_code = 0;
    for (;;) {
        if (child.wait_exit(100, exit_code)) break;
        if (stop_requested_.load() && !stop_sent) {
            stop_sent = true;
            stop_time = Clock::now();
            set_status(MiningState::Stopping, "Stopping the miner...");
            log_.append(LineLevel::Info, "Stop requested: asking the miner to shut down cleanly.");
            if (!child.request_stop()) log_.append(LineLevel::Warning, "The stop signal could not be delivered; the miner will be ended forcibly if it does not exit.");
        }
        if (stop_sent && !forced && Clock::now() - stop_time > std::chrono::milliseconds(stop_grace_ms_)) {
            forced = true;
            log_.append(LineLevel::Warning, "The miner did not stop in time and is being ended forcibly.");
            child.kill();
        }
    }
    child.join_readers(3000);
    flush_partial();
    stats_.set_running(false);
    {
        std::lock_guard<std::mutex> lock(mutex_);
        status_.forced_kill = forced;
    }
    if (stop_sent) {
        log_.append(LineLevel::Info, forced ? "The miner was ended forcibly." : "The miner stopped cleanly.");
        set_status(MiningState::Stopped, forced ? "Mining stopped (the engine had to be ended forcibly)." : "Mining stopped.", exit_code, false);
    } else {
        const std::string message = describe_exit(exit_code);
        log_.append(LineLevel::Error, message);
        set_status(exit_code == 0 ? MiningState::Stopped : MiningState::Failed, message, exit_code, true);
    }
}

}
