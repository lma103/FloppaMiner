#pragma once

#include <algorithm>
#include <vector>

#include "gpu_types.hpp"

namespace floppa {

enum class GpuBackendPreference { Auto, Cuda, OpenCl };

inline bool cuda_device_has_kernels(const GpuDeviceInfo& device, int oldest_kernel_arch) {
    return device.backend != GpuBackend::Cuda || oldest_kernel_arch <= 0 || device.compute_capability <= 0 ||
           device.compute_capability >= oldest_kernel_arch;
}

inline std::vector<GpuDeviceInfo> combine_gpu_devices(const std::vector<GpuDeviceInfo>& opencl,
                                                     const std::vector<GpuDeviceInfo>& all_cuda,
                                                     GpuBackendPreference preference, int oldest_kernel_arch = 0,
                                                     bool cuda_serves_algorithm = true) {
    std::vector<GpuDeviceInfo> cuda;
    for (const auto& device : all_cuda)
        if (cuda_device_has_kernels(device, oldest_kernel_arch)) cuda.push_back(device);
    if (preference == GpuBackendPreference::Cuda) return cuda;
    if (preference == GpuBackendPreference::OpenCl) return opencl;
    if (!cuda_serves_algorithm && !opencl.empty()) return opencl;
    std::vector<GpuDeviceInfo> result;
    for (const auto& device : opencl) {
        const bool in_cuda = !device.physical_id.empty() &&
            std::any_of(cuda.begin(), cuda.end(), [&device](const GpuDeviceInfo& other) {
                return device.physical_id == other.physical_id;
            });
        if (!in_cuda) result.push_back(device);
    }
    result.insert(result.end(), cuda.begin(), cuda.end());
    return result;
}

}
