#pragma once

#include <atomic>
#include <condition_variable>
#include <filesystem>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "core/log_buffer.hpp"
#include "core/output_parser.hpp"
#include "core/process.hpp"
#include "core/stats.hpp"

namespace floppa::gui {

enum class MiningState { Idle, Starting, Running, Stopping, Stopped, Failed };

struct StartRequest {
    std::filesystem::path miner;
    std::vector<std::string> args;
    std::vector<SessionHint> hints;
    std::string display_command;
    bool validate_first = true;
};

struct MiningStatus {
    MiningState state = MiningState::Idle;
    int exit_code = 0;
    bool unexpected = false;
    bool forced_kill = false;
    std::string message;
    unsigned long pid = 0;
    Clock::time_point started{};
};

std::string mining_state_name(MiningState state);

class MiningController {
public:
    MiningController(StatsModel& stats, LogBuffer& log);
    ~MiningController();

    bool start(const StartRequest& request, std::string& error);
    void stop();
    bool wait_until_idle(int timeout_ms);

    MiningStatus status() const;
    bool active() const;

    void set_stop_grace_ms(int grace_ms) { stop_grace_ms_ = grace_ms; }
    uint64_t generation() const { return generation_.load(); }

private:
    void supervise(StartRequest request);
    void feed_chunk(bool is_stderr, const char* data, size_t size);
    void flush_partial();
    void set_status(MiningState state, const std::string& message, int exit_code = 0, bool unexpected = false);

    StatsModel& stats_;
    LogBuffer& log_;
    OutputParser parser_;

    mutable std::mutex mutex_;
    std::condition_variable cv_;
    MiningStatus status_;
    std::thread supervisor_;
    std::atomic<bool> stop_requested_{false};
    std::atomic<uint64_t> generation_{0};
    int stop_grace_ms_ = 25000;

    std::mutex line_mutex_;
    std::string partial_[2];
};

}
