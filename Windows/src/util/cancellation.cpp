#include "cancellation.hpp"

#include <chrono>
#include <string>

namespace floppa {
namespace {

std::atomic<const std::atomic<bool>*> g_cancellation_flag{nullptr};
thread_local std::atomic<int64_t>* t_heartbeat_ms = nullptr;

}

void set_cancellation_source(const std::atomic<bool>* flag) {
    g_cancellation_flag.store(flag, std::memory_order_relaxed);
}

bool cancellation_requested() {
    if (t_heartbeat_ms) {
        t_heartbeat_ms->store(std::chrono::duration_cast<std::chrono::milliseconds>(
                                  std::chrono::steady_clock::now().time_since_epoch())
                                  .count(),
                              std::memory_order_relaxed);
    }
    const std::atomic<bool>* flag = g_cancellation_flag.load(std::memory_order_relaxed);
    return flag != nullptr && flag->load(std::memory_order_relaxed);
}

void throw_if_cancelled(const char* operation) {
    if (!cancellation_requested()) return;
    throw OperationCancelled((std::string("cancelled during ") + operation).c_str());
}

ScopedCancellationHeartbeat::ScopedCancellationHeartbeat(std::atomic<int64_t>* heartbeat_ms)
    : previous_(t_heartbeat_ms) {
    t_heartbeat_ms = heartbeat_ms;
}

ScopedCancellationHeartbeat::~ScopedCancellationHeartbeat() { t_heartbeat_ms = previous_; }

}
