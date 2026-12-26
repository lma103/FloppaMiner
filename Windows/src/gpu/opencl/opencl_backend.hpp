#pragma once

#include <cstdint>
#include <vector>

#include "gpu/gpu_types.hpp"

namespace floppa {

std::vector<GpuDeviceInfo> enumerate_opencl_devices();

uint32_t run_opencl_fnv1a_selftest(const GpuDeviceInfo& device, uint32_t u, uint32_t v);

}
