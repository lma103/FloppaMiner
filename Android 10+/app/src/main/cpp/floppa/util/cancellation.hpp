#pragma once

#include <atomic>
#include <stdexcept>

namespace floppa {

class OperationCancelled : public std::runtime_error {
public:
    explicit OperationCancelled(const char* what) : std::runtime_error(what) {}
};

void set_cancellation_source(const std::atomic<bool>* flag);

bool cancellation_requested();

void throw_if_cancelled(const char* operation);

}
