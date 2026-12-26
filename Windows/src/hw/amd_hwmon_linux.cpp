#include "amd_hwmon.hpp"

#ifndef CL_TARGET_OPENCL_VERSION
#define CL_TARGET_OPENCL_VERSION 120
#endif
#include <CL/cl.h>
#include <CL/cl_ext.h>

#include <cstdio>
#include <filesystem>
#include <fstream>
#include <system_error>

namespace floppa {
namespace {

std::optional<long long> read_number(const std::filesystem::path& path) {
    std::ifstream in(path);
    long long value = 0;
    if (!(in >> value)) return std::nullopt;
    return value;
}

std::string read_word(const std::filesystem::path& path) {
    std::ifstream in(path);
    std::string value;
    in >> value;
    return value;
}

int milli_to_unit(const std::optional<long long>& value) {
    return value ? static_cast<int>(*value / 1000) : 0;
}

std::optional<long long> labelled(const std::filesystem::path& hwmon, const char* prefix, const char* label) {
    for (int i = 0; i <= 8; ++i) {
        const std::string base = std::string(prefix) + std::to_string(i);
        if (read_word(hwmon / (base + "_label")) == label) return read_number(hwmon / (base + "_input"));
    }
    return std::nullopt;
}

}

std::optional<AmdGpuTelemetry> read_amd_hwmon_telemetry(const std::string& pci_devices_root, unsigned domain,
                                                        unsigned bus, unsigned device, unsigned function) {
    char name[32];
    std::snprintf(name, sizeof(name), "%04x:%02x:%02x.%x", domain & 0xffffu, bus & 0xffu, device & 0x1fu,
                  function & 0x7u);
    const std::filesystem::path pci = std::filesystem::path(pci_devices_root) / name;
    if (read_word(pci / "vendor") != "0x1002") return std::nullopt;

    std::error_code ec;
    std::filesystem::path hwmon;
    for (std::filesystem::directory_iterator it(pci / "hwmon", ec), end; !ec && it != end; it.increment(ec)) {
        if (read_word(it->path() / "name") == "amdgpu") {
            hwmon = it->path();
            break;
        }
    }
    if (hwmon.empty()) return std::nullopt;

    AmdGpuTelemetry telemetry;
    const auto edge = labelled(hwmon, "temp", "edge");
    telemetry.temp_edge_c = milli_to_unit(edge ? edge : read_number(hwmon / "temp1_input"));
    telemetry.temp_hotspot_c = milli_to_unit(labelled(hwmon, "temp", "junction"));
    telemetry.temp_mem_c = milli_to_unit(labelled(hwmon, "temp", "mem"));
    if (telemetry.temp_edge_c <= 0 && telemetry.temp_hotspot_c <= 0) return std::nullopt;

    char pcie[16];
    std::snprintf(pcie, sizeof(pcie), "%02x:%02x.%x", bus & 0xffu, device & 0x1fu, function & 0x7u);
    telemetry.pcie = pcie;

    const auto sclk = labelled(hwmon, "freq", "sclk");
    const auto mclk = labelled(hwmon, "freq", "mclk");
    telemetry.core_mhz = sclk ? static_cast<int>(*sclk / 1000000) : 0;
    telemetry.mem_mhz = mclk ? static_cast<int>(*mclk / 1000000) : 0;
    const auto vddgfx = labelled(hwmon, "in", "vddgfx");
    telemetry.vddc_mv = vddgfx ? static_cast<int>(*vddgfx) : 0;

    auto power = read_number(hwmon / "power1_average");
    if (!power) power = read_number(hwmon / "power1_input");
    telemetry.power_w = power ? static_cast<int>(*power / 1000000) : 0;

    const auto rpm = read_number(hwmon / "fan1_input");
    telemetry.fan_rpm = rpm ? static_cast<int>(*rpm) : 0;
    const auto pwm = read_number(hwmon / "pwm1");
    const auto pwm_max = read_number(hwmon / "pwm1_max");
    if (pwm && *pwm >= 0) telemetry.fan_pct = 100.0 * static_cast<double>(*pwm) / static_cast<double>(pwm_max && *pwm_max > 0 ? *pwm_max : 255);
    return telemetry;
}

std::optional<AmdGpuTelemetry> query_amd_gpu_telemetry(cl_device_id device) {
    if (device == nullptr) return std::nullopt;
    cl_device_pci_bus_info_khr pci{};
    if (clGetDeviceInfo(device, CL_DEVICE_PCI_BUS_INFO_KHR, sizeof(pci), &pci, nullptr) != CL_SUCCESS)
        return std::nullopt;
    return read_amd_hwmon_telemetry("/sys/bus/pci/devices", pci.pci_domain, pci.pci_bus, pci.pci_device,
                                    pci.pci_function);
}

}
