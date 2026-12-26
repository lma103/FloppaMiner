#pragma once

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <functional>
#include <mutex>
#include <string>
#include <thread>
#include <utility>
#include <vector>

namespace floppa {

enum class GpuStallVerdict {
    Alive,
    Warn,
    Fatal,
};

constexpr int64_t kGpuStallWarnMs = 120'000;
constexpr int64_t kGpuStallFatalMs = 600'000;
constexpr int64_t kGpuStallClockGapMs = 10'000;
constexpr int kStalledGpuExitCode = 3;

inline int64_t gpu_heartbeat_now_ms() {
    return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch())
        .count();
}

inline GpuStallVerdict classify_gpu_stall(int64_t silent_ms, int64_t warn_after_ms, int64_t fatal_after_ms) {
    if (silent_ms <= 0) return GpuStallVerdict::Alive;
    if (silent_ms >= fatal_after_ms) return GpuStallVerdict::Fatal;
    if (silent_ms >= warn_after_ms) return GpuStallVerdict::Warn;
    return GpuStallVerdict::Alive;
}

inline void forgive_gpu_silence(std::vector<std::atomic<int64_t>>& heartbeat_ms, int64_t now_ms) {
    for (auto& heartbeat : heartbeat_ms) {
        int64_t seen = heartbeat.load(std::memory_order_relaxed);
        if (seen != 0 && seen < now_ms) heartbeat.compare_exchange_strong(seen, now_ms, std::memory_order_relaxed);
    }
}

void check_gpu_heartbeats(const std::vector<std::atomic<int64_t>>& heartbeat_ms, int64_t now_ms,
                          const std::function<bool(size_t)>& out_of_service,
                          const std::function<std::string(size_t)>& label, std::vector<bool>& warned);

class GpuStallMonitor {
public:
    GpuStallMonitor(std::vector<std::atomic<int64_t>>& heartbeat_ms, std::function<int64_t()> clock_ms,
                    std::chrono::milliseconds period, std::function<void(int64_t)> scan)
        : heartbeat_ms_(heartbeat_ms),
          clock_ms_(std::move(clock_ms)),
          period_(period),
          scan_(std::move(scan)),
          thread_([this] { run(); }) {}
    GpuStallMonitor(const GpuStallMonitor&) = delete;
    GpuStallMonitor& operator=(const GpuStallMonitor&) = delete;
    ~GpuStallMonitor() {
        {
            std::lock_guard<std::mutex> lock(mutex_);
            stop_ = true;
        }
        wake_.notify_all();
        thread_.join();
    }

private:
    void run() {
        int64_t previous = clock_ms_();
        std::unique_lock<std::mutex> lock(mutex_);
        while (!wake_.wait_for(lock, period_, [this] { return stop_; })) {
            const int64_t now = clock_ms_();
            if (now - previous > kGpuStallClockGapMs) {
                forgive_gpu_silence(heartbeat_ms_, now);
            } else {
                scan_(now);
            }
            previous = now;
        }
    }

    std::vector<std::atomic<int64_t>>& heartbeat_ms_;
    std::function<int64_t()> clock_ms_;
    std::chrono::milliseconds period_;
    std::function<void(int64_t)> scan_;
    std::mutex mutex_;
    std::condition_variable wake_;
    bool stop_ = false;
    std::thread thread_;
};

}
