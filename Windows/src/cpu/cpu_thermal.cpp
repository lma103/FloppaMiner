#include "cpu/cpu_thermal.hpp"

#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <utility>

#include "util/interruptible_sleep.hpp"

#if defined(__linux__)
#include <filesystem>
#include <fstream>
#endif

namespace floppa {
namespace {

std::string lower_copy(std::string text) {
    std::transform(text.begin(), text.end(), text.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return text;
}

#if defined(__linux__)
std::string read_first_line(const std::filesystem::path& path) {
    std::ifstream file(path);
    std::string line;
    if (file) std::getline(file, line);
    while (!line.empty() && (line.back() == '\r' || line.back() == ' ' || line.back() == '\t')) line.pop_back();
    return line;
}

void consider(CpuTemperature& best, const std::string& sensor, const std::string& raw_value) {
    const int celsius = parse_millidegrees_celsius(raw_value);
    if (celsius < 0) return;
    if (!best.available || celsius > best.celsius) {
        best.available = true;
        best.celsius = celsius;
        best.sensor = sensor;
    }
}
#endif

}

bool is_cpu_thermal_label(const std::string& label) {
    const std::string text = lower_copy(label);
    static const char* const kExcluded[] = {"gpu", "batt", "bat0", "nvme", "wifi", "iwl", "pmic", "charger", "ddr", "mem", "modem", "pll"};
    for (const char* word : kExcluded)
        if (text.find(word) != std::string::npos) return false;
    static const char* const kIncluded[] = {"cpu", "soc", "x86_pkg", "package", "core", "tctl", "tdie", "coretemp", "k10temp",
                                            "zenpower", "a57", "a53", "a55", "a72", "a73", "a76", "big", "little"};
    for (const char* word : kIncluded)
        if (text.find(word) != std::string::npos) return true;
    return false;
}

int parse_millidegrees_celsius(const std::string& text) {
    const auto first = text.find_first_not_of(" \t\r\n");
    if (first == std::string::npos) return -1;
    char* end = nullptr;
    const long long milli = std::strtoll(text.c_str() + first, &end, 10);
    if (end == text.c_str() + first || milli < 0 || milli > 200000) return -1;
    return static_cast<int>((milli + 500) / 1000);
}

CpuTemperature read_cpu_temperature(const std::string& sysfs_root) {
    CpuTemperature best;
#if defined(__linux__)
    namespace fs = std::filesystem;
    std::error_code ec;
    for (const auto& zone : fs::directory_iterator(fs::path(sysfs_root) / "class" / "thermal", ec)) {
        const std::string name = zone.path().filename().string();
        if (name.compare(0, 12, "thermal_zone") != 0) continue;
        const std::string type = read_first_line(zone.path() / "type");
        if (!is_cpu_thermal_label(type)) continue;
        consider(best, type, read_first_line(zone.path() / "temp"));
    }
    ec.clear();
    for (const auto& hwmon : fs::directory_iterator(fs::path(sysfs_root) / "class" / "hwmon", ec)) {
        const std::string chip = read_first_line(hwmon.path() / "name");
        std::error_code inner;
        for (const auto& entry : fs::directory_iterator(hwmon.path(), inner)) {
            const std::string file = entry.path().filename().string();
            if (file.compare(0, 4, "temp") != 0 || file.size() < 11 || file.compare(file.size() - 6, 6, "_input") != 0) continue;
            const std::string label = read_first_line(hwmon.path() / (file.substr(0, file.size() - 6) + "_label"));
            const std::string sensor = label.empty() ? chip : chip + " " + label;
            if (!is_cpu_thermal_label(sensor)) continue;
            consider(best, sensor, read_first_line(entry.path()));
        }
    }
#else
    (void)sysfs_root;
#endif
    return best;
}

int default_cpu_temp_limit_c(const CpuInfo& cpu) { return is_arm_cpu(cpu) && cpu.logical_cores <= 8 ? 90 : 0; }

CpuThermalGuard::CpuThermalGuard(int limit_c, std::chrono::milliseconds interval, Reader reader, Trip on_trip)
    : limit_c_(limit_c), interval_(interval), reader_(std::move(reader)), on_trip_(std::move(on_trip)) {
    if (limit_c_ > 0 && reader_) thread_ = std::thread([this] { run(); });
}

CpuThermalGuard::~CpuThermalGuard() {
    stop_.store(true, std::memory_order_relaxed);
    if (thread_.joinable()) thread_.join();
}

void CpuThermalGuard::run() {
    const auto should_stop = [this] { return stop_.load(std::memory_order_relaxed); };
    while (!should_stop()) {
        const CpuTemperature now = reader_();
        if (now.available && now.celsius >= limit_c_) {
            tripped_.store(true, std::memory_order_relaxed);
            if (on_trip_) on_trip_(now);
            return;
        }
        interruptible_sleep(interval_, should_stop);
    }
}

}
