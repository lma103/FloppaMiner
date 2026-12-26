#include "core/cpu_sensors.hpp"

#include <algorithm>
#include <fstream>
#include <vector>

#include "core/text.hpp"

namespace floppa::gui {
namespace {

namespace fs = std::filesystem;

bool read_line(const fs::path& path, std::string& out) {
    std::ifstream file(path);
    if (!file) return false;
    std::getline(file, out);
    out = trim(out);
    return !out.empty();
}

bool read_number(const fs::path& path, double& out) {
    std::string text;
    return read_line(path, text) && parse_double(text, out);
}

bool is_cpu_hwmon(const std::string& name) {
    return name == "k10temp" || name == "coretemp" || name == "zenpower" || name == "cpu_thermal" || name == "cpu-thermal";
}

int label_rank(const std::string& label) {
    if (label == "Tdie" || label == "Package id 0" || label == "Package") return 0;
    if (label == "Tctl") return 1;
    return 2;
}

}

CpuSensorReader::CpuSensorReader() {
#if !defined(_WIN32)
    root_ = "/sys";
#endif
}

CpuSensorReader::CpuSensorReader(fs::path sys_root) : root_(std::move(sys_root)) {}

bool CpuSensorReader::read_temperature(CpuSensors& out) const {
    std::error_code ec;
    const fs::path hwmon = root_ / "class" / "hwmon";
    if (!fs::is_directory(hwmon, ec)) return false;
    std::vector<fs::path> dirs;
    for (const auto& entry : fs::directory_iterator(hwmon, ec)) dirs.push_back(entry.path());
    std::sort(dirs.begin(), dirs.end());
    for (const auto& dir : dirs) {
        std::string name;
        if (!read_line(dir / "name", name) || !is_cpu_hwmon(name)) continue;
        int best_rank = 99;
        double best_value = 0.0;
        for (int i = 1; i <= 16; ++i) {
            const fs::path input = dir / ("temp" + std::to_string(i) + "_input");
            double milli = 0.0;
            if (!fs::is_regular_file(input, ec) || !read_number(input, milli)) continue;
            std::string label;
            read_line(dir / ("temp" + std::to_string(i) + "_label"), label);
            const int rank = label_rank(label);
            if (rank < best_rank) {
                best_rank = rank;
                best_value = milli;
            }
        }
        if (best_rank < 99) {
            out.temp_ok = true;
            out.temp_c = best_value / 1000.0;
            return true;
        }
    }
    return false;
}

bool CpuSensorReader::read_power(CpuSensors& out, double now_seconds) {
    std::error_code ec;
    const fs::path powercap = root_ / "class" / "powercap";
    if (!fs::is_directory(powercap, ec)) return false;
    std::vector<fs::path> dirs;
    for (const auto& entry : fs::directory_iterator(powercap, ec)) dirs.push_back(entry.path());
    std::sort(dirs.begin(), dirs.end());
    fs::path domain;
    for (const auto& dir : dirs) {
        std::string name;
        if (dir.filename().string().rfind("intel-rapl", 0) == 0 && read_line(dir / "name", name) && name.rfind("package", 0) == 0) {
            domain = dir;
            break;
        }
    }
    if (domain.empty()) return false;
    double energy = 0.0;
    if (!read_number(domain / "energy_uj", energy)) return false;
    double range = 0.0;
    read_number(domain / "max_energy_range_uj", range);
    if (have_energy_ && now_seconds > last_time_) {
        double delta = energy - last_energy_uj_;
        if (delta < 0.0 && range > 0.0) delta += range;
        if (delta >= 0.0) {
            out.power_ok = true;
            out.power_w = delta / 1e6 / (now_seconds - last_time_);
        }
    }
    last_energy_uj_ = energy;
    last_time_ = now_seconds;
    have_energy_ = true;
    return out.power_ok;
}

CpuSensors CpuSensorReader::sample(double now_seconds) {
    CpuSensors out;
    if (root_.empty()) {
        out.note = "This system gives a normal program no CPU temperature or power reading (Windows needs a hardware driver, which FloppaMiner does not install).";
        return out;
    }
    read_temperature(out);
    read_power(out, now_seconds);
    if (!out.temp_ok && !out.power_ok)
        out.note = "No supported CPU sensor was found (k10temp or coretemp for the temperature, RAPL energy counters for the power, which may need root).";
    return out;
}

}
