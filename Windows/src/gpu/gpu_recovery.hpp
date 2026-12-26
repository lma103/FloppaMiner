#pragma once

#include <algorithm>
#include <cstddef>
#include <optional>
#include <vector>

#include "gpu_types.hpp"

namespace floppa {

inline bool same_gpu_device(const GpuDeviceInfo& a, const GpuDeviceInfo& b) {
    if (!a.physical_id.empty() && !b.physical_id.empty()) return a.physical_id == b.physical_id;
    return a.backend == b.backend && a.device_name == b.device_name && a.platform_name == b.platform_name &&
           a.platform_index == b.platform_index && a.device_index == b.device_index;
}

inline std::optional<size_t> select_recovery_device(const std::vector<GpuDeviceInfo>& devices,
                                                     const GpuDeviceInfo& original,
                                                     const std::vector<GpuDeviceInfo>& in_use = {}) {
    const auto is_free = [&in_use, &devices](size_t i) {
        return std::none_of(in_use.begin(), in_use.end(),
                            [&devices, i](const GpuDeviceInfo& used) { return same_gpu_device(devices[i], used); });
    };
    const auto same_identity = [&original](const GpuDeviceInfo& d) {
        return d.backend == original.backend && d.device_name == original.device_name &&
               d.platform_name == original.platform_name;
    };

    if (!original.physical_id.empty()) {
        for (size_t i = 0; i < devices.size(); ++i)
            if (is_free(i) && devices[i].backend == original.backend &&
                devices[i].physical_id == original.physical_id) return i;
        return std::nullopt;
    }

    for (size_t i = 0; i < devices.size(); ++i) {
        if (!is_free(i)) continue;
        const GpuDeviceInfo& d = devices[i];
        if (same_identity(d) && d.device_index == original.device_index &&
            d.platform_index == original.platform_index) {
            return i;
        }
    }

    for (size_t i = 0; i < devices.size(); ++i) {
        if (!is_free(i)) continue;
        if (same_identity(devices[i])) return i;
    }

    return std::nullopt;
}

}
