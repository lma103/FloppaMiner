#pragma once

#include <filesystem>
#include <string>

namespace floppa::gui {

struct CpuSensors {
    bool temp_ok = false;
    double temp_c = 0.0;
    bool power_ok = false;
    double power_w = 0.0;
    std::string note;
};

class CpuSensorReader {
public:
    CpuSensorReader();
    explicit CpuSensorReader(std::filesystem::path sys_root);

    CpuSensors sample(double now_seconds);

private:
    bool read_temperature(CpuSensors& out) const;
    bool read_power(CpuSensors& out, double now_seconds);

    std::filesystem::path root_;
    bool have_energy_ = false;
    double last_energy_uj_ = 0.0;
    double last_time_ = 0.0;
};

}
