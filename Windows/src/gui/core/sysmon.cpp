#include "core/sysmon.hpp"

#include <algorithm>
#include <fstream>
#include <sstream>
#include <string>
#include <thread>

#if defined(_WIN32)
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <psapi.h>
#else
#include <unistd.h>
#endif

namespace floppa::gui {

SystemMonitor::SystemMonitor() {
    const unsigned n = std::thread::hardware_concurrency();
    logical_cpus_ = n ? n : 1;
}

ProcessSample SystemMonitor::sample_process(unsigned long pid) { return sample_process_impl(pid, false); }

#if defined(_WIN32)

namespace {

uint64_t filetime_to_u64(const FILETIME& ft) {
    return (static_cast<uint64_t>(ft.dwHighDateTime) << 32) | ft.dwLowDateTime;
}

}

SystemSample SystemMonitor::sample_system() {
    SystemSample sample;
    FILETIME idle, kernel, user;
    if (GetSystemTimes(&idle, &kernel, &user)) {
        const uint64_t idle_t = filetime_to_u64(idle);
        const uint64_t total = filetime_to_u64(kernel) + filetime_to_u64(user);
        if (have_system_ && total > last_total_) {
            const double busy = static_cast<double>((total - last_total_) - (idle_t - last_idle_));
            sample.cpu_percent = std::clamp(100.0 * busy / static_cast<double>(total - last_total_), 0.0, 100.0);
        }
        last_idle_ = idle_t;
        last_total_ = total;
        have_system_ = true;
    }
    MEMORYSTATUSEX mem{};
    mem.dwLength = sizeof(mem);
    if (GlobalMemoryStatusEx(&mem)) {
        sample.memory_total = mem.ullTotalPhys;
        sample.memory_used = mem.ullTotalPhys - mem.ullAvailPhys;
    }
    return sample;
}

ProcessSample SystemMonitor::sample_self() { return sample_process_impl(GetCurrentProcessId(), true); }

ProcessSample SystemMonitor::sample_process_impl(unsigned long pid, bool self) {
    ProcessSample sample;
    HANDLE handle = self ? GetCurrentProcess() : OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION | PROCESS_VM_READ, FALSE, static_cast<DWORD>(pid));
    if (!handle) return sample;
    FILETIME creation, exit_time, kernel, user;
    if (GetProcessTimes(handle, &creation, &exit_time, &kernel, &user)) {
        const uint64_t ticks = filetime_to_u64(kernel) + filetime_to_u64(user);
        const auto now = std::chrono::steady_clock::now();
        if (have_proc_ && tracked_pid_ == pid && ticks >= last_proc_ticks_) {
            const double elapsed = std::chrono::duration<double>(now - last_proc_time_).count();
            if (elapsed > 0.05) {
                const double cpu_seconds = static_cast<double>(ticks - last_proc_ticks_) / 1e7;
                sample.cpu_percent = std::clamp(100.0 * cpu_seconds / (elapsed * logical_cpus_), 0.0, 100.0);
            }
        }
        if (!have_proc_ || tracked_pid_ != pid || std::chrono::duration<double>(now - last_proc_time_).count() > 0.05) {
            last_proc_ticks_ = ticks;
            last_proc_time_ = now;
            tracked_pid_ = pid;
            have_proc_ = true;
        }
        sample.valid = true;
    }
    PROCESS_MEMORY_COUNTERS counters{};
    if (GetProcessMemoryInfo(handle, &counters, sizeof(counters))) {
        sample.working_set = counters.WorkingSetSize;
        sample.valid = true;
    }
    if (!self) CloseHandle(handle);
    return sample;
}

#else

namespace {

bool read_cpu_times(uint64_t& idle, uint64_t& total) {
    std::ifstream file("/proc/stat");
    std::string label;
    if (!(file >> label) || label != "cpu") return false;
    uint64_t values[10] = {};
    int count = 0;
    std::string line;
    std::getline(file, line);
    std::istringstream stream(line);
    while (count < 10 && stream >> values[count]) ++count;
    if (count < 4) return false;
    idle = values[3] + (count > 4 ? values[4] : 0);
    total = 0;
    for (int i = 0; i < std::min(count, 8); ++i) total += values[i];
    return true;
}

}

SystemSample SystemMonitor::sample_system() {
    SystemSample sample;
    uint64_t idle = 0, total = 0;
    if (read_cpu_times(idle, total)) {
        if (have_system_ && total > last_total_) {
            const double busy = static_cast<double>((total - last_total_) - (idle - last_idle_));
            sample.cpu_percent = std::clamp(100.0 * busy / static_cast<double>(total - last_total_), 0.0, 100.0);
        }
        last_idle_ = idle;
        last_total_ = total;
        have_system_ = true;
    }
    std::ifstream meminfo("/proc/meminfo");
    std::string key;
    uint64_t value = 0;
    std::string unit;
    uint64_t total_kb = 0, avail_kb = 0;
    while (meminfo >> key >> value >> unit) {
        if (key == "MemTotal:") total_kb = value;
        else if (key == "MemAvailable:") avail_kb = value;
    }
    sample.memory_total = total_kb * 1024;
    sample.memory_used = total_kb >= avail_kb ? (total_kb - avail_kb) * 1024 : 0;
    return sample;
}

ProcessSample SystemMonitor::sample_self() { return sample_process_impl(static_cast<unsigned long>(getpid()), true); }

ProcessSample SystemMonitor::sample_process_impl(unsigned long pid, bool) {
    ProcessSample sample;
    std::ifstream stat("/proc/" + std::to_string(pid) + "/stat");
    std::string text;
    std::getline(stat, text);
    const auto close = text.rfind(')');
    if (close == std::string::npos) return sample;
    std::istringstream fields(text.substr(close + 2));
    std::string skip;
    uint64_t utime = 0, stime = 0;
    for (int i = 3; i <= 13; ++i) fields >> skip;
    fields >> utime >> stime;
    const uint64_t ticks = utime + stime;
    const long hz = sysconf(_SC_CLK_TCK);
    const auto now = std::chrono::steady_clock::now();
    if (have_proc_ && tracked_pid_ == pid && ticks >= last_proc_ticks_ && hz > 0) {
        const double elapsed = std::chrono::duration<double>(now - last_proc_time_).count();
        if (elapsed > 0.05) {
            const double cpu_seconds = static_cast<double>(ticks - last_proc_ticks_) / static_cast<double>(hz);
            sample.cpu_percent = std::clamp(100.0 * cpu_seconds / (elapsed * logical_cpus_), 0.0, 100.0);
        }
    }
    if (!have_proc_ || tracked_pid_ != pid || std::chrono::duration<double>(now - last_proc_time_).count() > 0.05) {
        last_proc_ticks_ = ticks;
        last_proc_time_ = now;
        tracked_pid_ = pid;
        have_proc_ = true;
    }
    sample.valid = true;
    std::ifstream statm("/proc/" + std::to_string(pid) + "/statm");
    uint64_t size_pages = 0, resident_pages = 0;
    if (statm >> size_pages >> resident_pages) {
        const long page = sysconf(_SC_PAGESIZE);
        sample.working_set = resident_pages * static_cast<uint64_t>(page > 0 ? page : 4096);
    }
    return sample;
}

#endif

}
