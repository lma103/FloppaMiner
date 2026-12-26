#pragma once

#include <chrono>
#include <cstdint>

namespace floppa::gui {

struct SystemSample {
    double cpu_percent = -1.0;
    uint64_t memory_total = 0;
    uint64_t memory_used = 0;
};

struct ProcessSample {
    bool valid = false;
    double cpu_percent = -1.0;
    uint64_t working_set = 0;
};

class SystemMonitor {
public:
    SystemMonitor();

    SystemSample sample_system();
    ProcessSample sample_process(unsigned long pid);
    ProcessSample sample_self();
    unsigned logical_cpus() const { return logical_cpus_; }

private:
    ProcessSample sample_process_impl(unsigned long pid, bool self);

    unsigned logical_cpus_ = 1;
    uint64_t last_idle_ = 0;
    uint64_t last_total_ = 0;
    bool have_system_ = false;

    unsigned long tracked_pid_ = 0;
    uint64_t last_proc_ticks_ = 0;
    std::chrono::steady_clock::time_point last_proc_time_{};
    bool have_proc_ = false;
};

}
