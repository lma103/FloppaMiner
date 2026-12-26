#pragma once

#include <optional>
#include <string>
#include <vector>

struct _cl_device_id;
using cl_device_id = _cl_device_id*;

namespace floppa {

struct AmdGpuTelemetry {
    int cus = 0;
    std::string pcie;
    int core_mhz = 0;
    int soc_mhz = 0;
    int mem_mhz = 0;
    int temp_edge_c = 0;
    int temp_hotspot_c = 0;
    int temp_mem_c = 0;
    double fan_pct = 0.0;
    int fan_rpm = 0;
    int vddc_mv = 0;
    int power_w = 0;
};

std::optional<AmdGpuTelemetry> query_amd_gpu_telemetry(cl_device_id device);

struct AdapterPciId {
    int adapter_index = 0;
    int bus = 0;
    int device = 0;
    int function = 0;
};
std::optional<int> find_matching_adapter_index(int target_bus, int target_device, int target_function,
                                                const std::vector<AdapterPciId>& candidates);

}
