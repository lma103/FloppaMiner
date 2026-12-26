#include "amd_adl.hpp"

#include <cstdlib>
#include <cstring>

std::optional<int> floppa::find_matching_adapter_index(int target_bus, int target_device, int target_function,
                                                         const std::vector<AdapterPciId>& candidates) {
    for (const auto& candidate : candidates) {
        if (candidate.bus == target_bus && candidate.device == target_device && candidate.function == target_function)
            return candidate.adapter_index;
    }
    return std::nullopt;
}

#if defined(_WIN32) && defined(FLOPPA_HAVE_AMD_ADL)

#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>

#include <cstdio>
#include <atomic>
#include <mutex>
#include <tuple>
#include <utility>

#include <CL/cl_ext.h>

#include "adl_sdk.h"
#include "util/console_output.hpp"

namespace floppa {
namespace {

constexpr cl_uint kClDeviceTopologyTypePcieAmd = 1;
union ClDeviceTopologyAmd {
    struct {
        cl_uint type;
        cl_uint data[5];
    } raw;
    struct {
        cl_uint type;
        cl_uchar unused[17];
        cl_uchar bus;
        cl_uchar device;
        cl_uchar function;
    } pcie;
};

using PfnAdlMainControlCreate = int(__stdcall*)(ADL_MAIN_MALLOC_CALLBACK, int);
using PfnAdlMainControlDestroy = int(__stdcall*)();
using PfnAdlAdapterNumberOfAdaptersGet = int(__stdcall*)(int*);
using PfnAdlAdapterAdapterInfoGet = int(__stdcall*)(LPAdapterInfo, int);
using PfnAdl2NewQueryPMLogDataGet = int(__stdcall*)(ADL_CONTEXT_HANDLE, int, ADLPMLogDataOutput*);

void* __stdcall adl_malloc(int size) { return std::malloc(static_cast<size_t>(size)); }

struct AdlCore {
    bool available = false;
    HMODULE dll = nullptr;
    PfnAdlMainControlDestroy main_control_destroy = nullptr;
    PfnAdl2NewQueryPMLogDataGet query_pmlog = nullptr;
    std::vector<AdapterPciId> candidates;

    AdlCore() = default;
    AdlCore(const AdlCore&) = delete;
    AdlCore& operator=(const AdlCore&) = delete;
    AdlCore(AdlCore&& other) noexcept
        : available(other.available), dll(std::exchange(other.dll, nullptr)),
          main_control_destroy(std::exchange(other.main_control_destroy, nullptr)),
          query_pmlog(other.query_pmlog), candidates(std::move(other.candidates)) {
        other.available = false;
        other.query_pmlog = nullptr;
    }

    ~AdlCore() {
        if (main_control_destroy) main_control_destroy();
        if (dll) FreeLibrary(dll);
    }
};

void log_unavailable(const char* reason) {
    ConsoleOutput::instance().log_line(std::string("Note: --hwinfo requested but ") + reason +
                                        " -- hardware telemetry unavailable for this run.");
}

void log_unavailable_once(const char* reason) {
    static std::atomic<bool> logged{false};
    if (logged.exchange(true, std::memory_order_relaxed)) return;
    log_unavailable(reason);
}

HMODULE load_amd_driver_dll(const char* name) {
    HMODULE dll = LoadLibraryExA(name, nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
    if (!dll && GetLastError() == ERROR_INVALID_PARAMETER) {
        char system_directory[MAX_PATH + 1]{};
        const UINT size = GetSystemDirectoryA(system_directory, MAX_PATH + 1);
        if (size == 0 || size > MAX_PATH) return nullptr;
        const std::string path = std::string(system_directory) + "\\" + name;
        dll = LoadLibraryA(path.c_str());
    }
    return dll;
}

AdlCore init_adl_core() {
    AdlCore core;

    HMODULE dll = load_amd_driver_dll("atiadlxx.dll");
    if (!dll) dll = load_amd_driver_dll("atiadlxy.dll");
    if (!dll) {
        log_unavailable_once("atiadlxx.dll/atiadlxy.dll was not found (is an AMD driver installed?)");
        return core;
    }

    const auto main_control_create =
        reinterpret_cast<PfnAdlMainControlCreate>(GetProcAddress(dll, "ADL_Main_Control_Create"));
    const auto main_control_destroy =
        reinterpret_cast<PfnAdlMainControlDestroy>(GetProcAddress(dll, "ADL_Main_Control_Destroy"));
    const auto num_adapters_get =
        reinterpret_cast<PfnAdlAdapterNumberOfAdaptersGet>(GetProcAddress(dll, "ADL_Adapter_NumberOfAdapters_Get"));
    const auto adapter_info_get =
        reinterpret_cast<PfnAdlAdapterAdapterInfoGet>(GetProcAddress(dll, "ADL_Adapter_AdapterInfo_Get"));
    const auto query_pmlog =
        reinterpret_cast<PfnAdl2NewQueryPMLogDataGet>(GetProcAddress(dll, "ADL2_New_QueryPMLogData_Get"));
    if (!main_control_create || !main_control_destroy || !num_adapters_get || !adapter_info_get || !query_pmlog) {
        log_unavailable_once("this AMD driver doesn't expose the ADL functions FloppaMiner needs");
        FreeLibrary(dll);
        return core;
    }

    if (main_control_create(adl_malloc, 1) != ADL_OK) {
        log_unavailable_once("ADL_Main_Control_Create failed");
        FreeLibrary(dll);
        return core;
    }
    core.dll = dll;
    core.main_control_destroy = main_control_destroy;

    int adapter_count = 0;
    if (num_adapters_get(&adapter_count) != ADL_OK || adapter_count <= 0) {
        log_unavailable_once("ADL reported no adapters");
        return core;
    }

    std::vector<AdapterInfo> infos(static_cast<size_t>(adapter_count));
    std::memset(infos.data(), 0, infos.size() * sizeof(AdapterInfo));
    for (auto& info : infos) info.iSize = static_cast<int>(sizeof(AdapterInfo));
    if (adapter_info_get(infos.data(), static_cast<int>(infos.size() * sizeof(AdapterInfo))) != ADL_OK) {
        log_unavailable_once("ADL_Adapter_AdapterInfo_Get failed");
        return core;
    }

    core.candidates.reserve(infos.size());
    for (const auto& info : infos)
        core.candidates.push_back({info.iAdapterIndex, info.iBusNumber, info.iDeviceNumber, info.iFunctionNumber});
    core.query_pmlog = query_pmlog;
    core.available = true;
    return core;
}

struct AdlDeviceBinding {
    int adapter_index = -1;
    int pcie_bus = 0, pcie_device = 0, pcie_function = 0;
};

std::optional<AdlDeviceBinding> resolve_device_binding(cl_device_id device, const AdlCore& core) {
    ClDeviceTopologyAmd topology{};
    if (clGetDeviceInfo(device, CL_DEVICE_TOPOLOGY_AMD, sizeof(topology), &topology, nullptr) != CL_SUCCESS ||
        topology.raw.type != kClDeviceTopologyTypePcieAmd) {
        log_unavailable_once("this GPU doesn't expose AMD's PCI topology extension");
        return std::nullopt;
    }

    AdlDeviceBinding binding;
    binding.pcie_bus = topology.pcie.bus;
    binding.pcie_device = topology.pcie.device;
    binding.pcie_function = topology.pcie.function;

    static std::mutex pci_to_adapter_mutex;
    static std::vector<std::pair<std::tuple<int, int, int>, int>> pci_to_adapter;
    const auto key = std::make_tuple(binding.pcie_bus, binding.pcie_device, binding.pcie_function);
    std::lock_guard<std::mutex> lock(pci_to_adapter_mutex);
    for (const auto& [pos, adapter_index] : pci_to_adapter) {
        if (pos == key) {
            binding.adapter_index = adapter_index;
            return binding;
        }
    }

    const auto matched =
        find_matching_adapter_index(binding.pcie_bus, binding.pcie_device, binding.pcie_function, core.candidates);
    if (!matched) {
        log_unavailable_once("no ADL adapter matched this GPU's PCI location");
        return std::nullopt;
    }
    binding.adapter_index = *matched;
    pci_to_adapter.emplace_back(key, *matched);
    return binding;
}

int sensor_or_zero(const ADLPMLogDataOutput& output, int sensor_id) {
    if (sensor_id < 0 || sensor_id >= ADL_PMLOG_MAX_SENSORS) return 0;
    const ADLSingleSensorData& sensor = output.sensors[sensor_id];
    return sensor.supported ? sensor.value : 0;
}

}

std::optional<AmdGpuTelemetry> query_amd_gpu_telemetry(cl_device_id device) {
    static const AdlCore core = init_adl_core();
    if (!core.available) return std::nullopt;

    const auto binding = resolve_device_binding(device, core);
    if (!binding) return std::nullopt;

    ADLPMLogDataOutput output{};
    output.size = static_cast<int>(sizeof(output));
    {
        static std::mutex adl_call_mutex;
        std::lock_guard<std::mutex> lock(adl_call_mutex);
        if (core.query_pmlog(nullptr, binding->adapter_index, &output) != ADL_OK) return std::nullopt;
    }

    AmdGpuTelemetry telemetry;
    cl_uint cus = 0;
    if (clGetDeviceInfo(device, CL_DEVICE_MAX_COMPUTE_UNITS, sizeof(cus), &cus, nullptr) == CL_SUCCESS)
        telemetry.cus = static_cast<int>(cus);

    char pcie_buf[16];
    std::snprintf(pcie_buf, sizeof(pcie_buf), "%02x:%02x.%x", binding->pcie_bus, binding->pcie_device,
                  binding->pcie_function);
    telemetry.pcie = pcie_buf;

    telemetry.core_mhz = sensor_or_zero(output, ADL_PMLOG_CLK_GFXCLK);
    telemetry.soc_mhz = sensor_or_zero(output, ADL_PMLOG_CLK_SOCCLK);
    telemetry.mem_mhz = sensor_or_zero(output, ADL_PMLOG_CLK_MEMCLK);
    telemetry.temp_edge_c = sensor_or_zero(output, ADL_PMLOG_TEMPERATURE_EDGE);
    telemetry.temp_hotspot_c = sensor_or_zero(output, ADL_PMLOG_TEMPERATURE_HOTSPOT);
    telemetry.temp_mem_c = sensor_or_zero(output, ADL_PMLOG_TEMPERATURE_MEM);
    telemetry.fan_rpm = sensor_or_zero(output, ADL_PMLOG_FAN_RPM);
    telemetry.fan_pct = static_cast<double>(sensor_or_zero(output, ADL_PMLOG_FAN_PERCENTAGE));
    telemetry.vddc_mv = sensor_or_zero(output, ADL_PMLOG_GFX_VOLTAGE);
    telemetry.power_w = sensor_or_zero(output, ADL_PMLOG_BOARD_POWER);
    if (telemetry.power_w == 0) telemetry.power_w = sensor_or_zero(output, ADL_PMLOG_ASIC_POWER);

    return telemetry;
}

}

#elif !defined(FLOPPA_HAVE_AMD_HWMON)

namespace floppa {
std::optional<AmdGpuTelemetry> query_amd_gpu_telemetry(cl_device_id) { return std::nullopt; }
}

#endif
