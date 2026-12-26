#include "core/hw_format.hpp"

#include <algorithm>
#include <vector>

#include "core/text.hpp"

namespace floppa::gui {

GpuReading aggregate_gpu(const SessionStat& session) {
    GpuReading reading;
    for (const auto& device : session.devices) {
        if (!device.hw.present) continue;
        reading.present = true;
        reading.edge = std::max(reading.edge, device.hw.temp_edge);
        reading.hotspot = std::max(reading.hotspot, device.hw.temp_hotspot);
        reading.mem_temp = std::max(reading.mem_temp, device.hw.temp_mem);
        reading.core_mhz = std::max(reading.core_mhz, device.hw.core_mhz);
        reading.mem_mhz = std::max(reading.mem_mhz, device.hw.mem_mhz);
        if (device.hw.power_w >= 0) reading.power_w = std::max(0, reading.power_w) + device.hw.power_w;
    }
    return reading;
}

std::string format_gpu_line(const GpuReading& reading) {
    if (!reading.present) return "sensors N/A (the engine reports them for AMD cards only)";
    const auto part = [](const std::string& label, int value, const char* unit) {
        return label + (value >= 0 ? std::to_string(value) + " " + unit : std::string("N/A"));
    };
    const std::vector<std::string> parts = {
        part("", reading.edge, "C"),           part("hotspot ", reading.hotspot, "C"),   part("memory ", reading.mem_temp, "C"),
        part("", reading.power_w, "W"),        part("core ", reading.core_mhz, "MHz"),   part("memory ", reading.mem_mhz, "MHz"),
    };
    return join(parts, "   ");
}

std::string format_cpu_line(int threads, unsigned logical_cpus, double miner_cpu_percent, const CpuSensors& sensors) {
    std::vector<std::string> parts;
    if (threads > 0) parts.push_back(std::to_string(threads) + (logical_cpus ? " of " + std::to_string(logical_cpus) : std::string()) + " threads");
    else parts.push_back("threads N/A");
    parts.push_back(miner_cpu_percent >= 0.0 ? "miner load " + format_fixed(miner_cpu_percent, 0) + " %" : std::string("miner load N/A"));
    parts.push_back(sensors.temp_ok ? "temperature " + format_fixed(sensors.temp_c, 0) + " C" : std::string("temperature N/A"));
    parts.push_back(sensors.power_ok ? "power " + format_fixed(sensors.power_w, 0) + " W" : std::string("power N/A"));
    return join(parts, "   ");
}

}
