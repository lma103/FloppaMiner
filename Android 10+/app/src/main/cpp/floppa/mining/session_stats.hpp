#pragma once

#include <atomic>
#include <cstdint>
#include <mutex>
#include <string>

namespace floppa {

enum class SessionPhase : int {
    Idle = 0,
    SelfTest = 1,
    Connecting = 2,
    Preparing = 3,
    Mining = 4,
    Stopping = 5,
    Stopped = 6,
    Failed = 7,
};

enum class DatasetMode : int { None = 0, Light = 1, Full = 2 };

struct SessionStats {
    std::atomic<double> hashrate_10s{0.0};
    std::atomic<double> hashrate_avg{0.0};
    std::atomic<uint64_t> total_hashes{0};
    std::atomic<uint64_t> submitted{0};
    std::atomic<uint64_t> accepted{0};
    std::atomic<uint64_t> rejected{0};
    std::atomic<uint64_t> stale{0};
    std::atomic<bool> connected{false};
    std::atomic<unsigned> threads_active{0};
    std::atomic<unsigned> threads_configured{0};
    std::atomic<double> difficulty{0.0};
    std::atomic<int> phase{static_cast<int>(SessionPhase::Idle)};
    std::atomic<int> dataset{static_cast<int>(DatasetMode::None)};
    std::atomic<int64_t> mining_since_ms{0};

    void set_phase(SessionPhase p) { phase.store(static_cast<int>(p), std::memory_order_relaxed); }

    void set_error(const std::string& message) {
        std::lock_guard<std::mutex> lock(text_mutex);
        last_error = message;
    }
    void set_engine(const std::string& description) {
        std::lock_guard<std::mutex> lock(text_mutex);
        engine = description;
    }
    void set_pool(const std::string& endpoint) {
        std::lock_guard<std::mutex> lock(text_mutex);
        pool = endpoint;
    }
    std::string error_text() const {
        std::lock_guard<std::mutex> lock(text_mutex);
        return last_error;
    }
    std::string engine_text() const {
        std::lock_guard<std::mutex> lock(text_mutex);
        return engine;
    }
    std::string pool_text() const {
        std::lock_guard<std::mutex> lock(text_mutex);
        return pool;
    }

    void reset() {
        hashrate_10s = 0.0;
        hashrate_avg = 0.0;
        total_hashes = 0;
        submitted = 0;
        accepted = 0;
        rejected = 0;
        stale = 0;
        connected = false;
        threads_active = 0;
        threads_configured = 0;
        difficulty = 0.0;
        dataset = static_cast<int>(DatasetMode::None);
        mining_since_ms = 0;
        set_phase(SessionPhase::Idle);
        std::lock_guard<std::mutex> lock(text_mutex);
        last_error.clear();
        engine.clear();
        pool.clear();
    }

private:
    mutable std::mutex text_mutex;
    std::string last_error;
    std::string engine;
    std::string pool;
};

}
