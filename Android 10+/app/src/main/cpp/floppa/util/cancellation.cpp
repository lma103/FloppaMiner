#include "cancellation.hpp"

#include <string>

namespace floppa {
namespace {

std::atomic<const std::atomic<bool>*> g_cancellation_flag{nullptr};

}

void set_cancellation_source(const std::atomic<bool>* flag) {
    g_cancellation_flag.store(flag, std::memory_order_relaxed);
}

bool cancellation_requested() {
    const std::atomic<bool>* flag = g_cancellation_flag.load(std::memory_order_relaxed);
    return flag != nullptr && flag->load(std::memory_order_relaxed);
}

void throw_if_cancelled(const char* operation) {
    if (!cancellation_requested()) return;
    throw OperationCancelled((std::string("cancelled during ") + operation).c_str());
}

}
