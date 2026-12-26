#pragma once

#include <atomic>
#include <chrono>
#include <functional>
#include <string>
#include <thread>

#include "cpu/cpu_info.hpp"

namespace floppa {

struct CpuTemperature {
    bool available = false;
    int celsius = 0;
    std::string sensor;
};

bool is_cpu_thermal_label(const std::string& label);
int parse_millidegrees_celsius(const std::string& text);
CpuTemperature read_cpu_temperature(const std::string& sysfs_root = "/sys");
int default_cpu_temp_limit_c(const CpuInfo& cpu);

class CpuThermalGuard {
public:
    using Reader = std::function<CpuTemperature()>;
    using Trip = std::function<void(const CpuTemperature&)>;

    CpuThermalGuard(int limit_c, std::chrono::milliseconds interval, Reader reader, Trip on_trip);
    CpuThermalGuard(const CpuThermalGuard&) = delete;
    CpuThermalGuard& operator=(const CpuThermalGuard&) = delete;
    ~CpuThermalGuard();

    bool tripped() const { return tripped_.load(std::memory_order_relaxed); }

private:
    void run();

    int limit_c_;
    std::chrono::milliseconds interval_;
    Reader reader_;
    Trip on_trip_;
    std::atomic<bool> stop_{false};
    std::atomic<bool> tripped_{false};
    std::thread thread_;
};

}
