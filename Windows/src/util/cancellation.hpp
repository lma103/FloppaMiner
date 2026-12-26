#pragma once

#include <atomic>
#include <cstdint>
#include <stdexcept>

namespace floppa {

class OperationCancelled : public std::runtime_error {
public:
    explicit OperationCancelled(const char* what) : std::runtime_error(what) {}
};

void set_cancellation_source(const std::atomic<bool>* flag);

bool cancellation_requested();

void throw_if_cancelled(const char* operation);

class ScopedCancellationHeartbeat {
public:
    explicit ScopedCancellationHeartbeat(std::atomic<int64_t>* heartbeat_ms);
    ~ScopedCancellationHeartbeat();
    ScopedCancellationHeartbeat(const ScopedCancellationHeartbeat&) = delete;
    ScopedCancellationHeartbeat& operator=(const ScopedCancellationHeartbeat&) = delete;

private:
    std::atomic<int64_t>* previous_;
};

}
