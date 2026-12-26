#pragma once

#include <cstdint>
#include <stdexcept>
#include <string>

#ifndef CL_TARGET_OPENCL_VERSION
#define CL_TARGET_OPENCL_VERSION 120
#endif
#include <CL/cl.h>

#include "crypto/ethash_cache.hpp"
#include "gpu/gpu_errors.hpp"

namespace floppa {

struct GpuDag {
    cl_mem buffer = nullptr;
    uint32_t num_items_2048 = 0;
    uint32_t full_dataset_num_items = 0;
    uint64_t size_bytes = 0;

    GpuDag() = default;
    ~GpuDag();
    GpuDag(const GpuDag&) = delete;
    GpuDag& operator=(const GpuDag&) = delete;
    GpuDag(GpuDag&& other) noexcept;
    GpuDag& operator=(GpuDag&& other) noexcept;
};

std::string format_alloc_limit_message(const std::string& vendor, uint64_t needed_mib, uint64_t max_alloc_mib);

GpuDag build_gpu_dag(cl_context context, cl_command_queue queue, cl_device_id device,
                      const EpochContext& epoch_context, int dataset_parents = 512);

}
