#pragma once

#include <string>

#include "core/cpu_sensors.hpp"
#include "core/stats.hpp"

namespace floppa::gui {

struct GpuReading {
    bool present = false;
    int edge = -1;
    int hotspot = -1;
    int mem_temp = -1;
    int power_w = -1;
    int core_mhz = -1;
    int mem_mhz = -1;
};

GpuReading aggregate_gpu(const SessionStat& session);
std::string format_gpu_line(const GpuReading& reading);
std::string format_cpu_line(int threads, unsigned logical_cpus, double miner_cpu_percent, const CpuSensors& sensors);

}
