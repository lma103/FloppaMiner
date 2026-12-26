#pragma once

#include <cstdint>
#include <vector>
#include <stdexcept>

#include "gpu/gpu_types.hpp"

namespace floppa {

inline int select_cuda_virtual_architecture(int device_architecture, const std::vector<int>& supported) {
    int chosen = 0;
    for (const int architecture : supported)
        if (architecture <= device_architecture && architecture > chosen) chosen = architecture;
    if (chosen == 0)
        throw std::runtime_error("NVRTC has no virtual architecture compatible with this CUDA device");
    return chosen;
}

std::vector<GpuDeviceInfo> enumerate_cuda_devices();

uint32_t run_cuda_fnv1a_selftest(const GpuDeviceInfo& device, uint32_t u, uint32_t v);

}
