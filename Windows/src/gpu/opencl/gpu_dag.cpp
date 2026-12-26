#include "gpu_dag.hpp"

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <stdexcept>
#include <string>

#include "kernel_source.hpp"
#include "device_queries.hpp"
#include "util/cancellation.hpp"
#include "gpu/dag_validation.hpp"
#include "gpu/gpu_batch_policy.hpp"

namespace floppa {
namespace {

void check(cl_int err, const char* what) {
    if (err != CL_SUCCESS)
        throw std::runtime_error(std::string(what) + " failed with OpenCL error code " + std::to_string(err));
}

struct DagBuildResources {
    cl_program program = nullptr;
    cl_kernel kernel = nullptr;
    cl_mem light_cache_buf = nullptr;
    cl_mem dag_buf = nullptr;

    DagBuildResources() = default;
    DagBuildResources(const DagBuildResources&) = delete;
    DagBuildResources& operator=(const DagBuildResources&) = delete;

    ~DagBuildResources() {
        if (dag_buf) clReleaseMemObject(dag_buf);
        if (light_cache_buf) clReleaseMemObject(light_cache_buf);
        if (kernel) clReleaseKernel(kernel);
        if (program) clReleaseProgram(program);
    }

    cl_mem release_dag() {
        cl_mem out = dag_buf;
        dag_buf = nullptr;
        return out;
    }
};

}

std::string format_alloc_limit_message(const std::string& vendor, uint64_t needed_mib, uint64_t max_alloc_mib) {
    std::string msg = "DAG needs a " + std::to_string(needed_mib) +
                       " MiB single allocation, but this device's CL_DEVICE_MAX_MEM_ALLOC_SIZE is only " +
                       std::to_string(max_alloc_mib) + " MiB.";
    if (vendor.find("NVIDIA") != std::string::npos) {
        msg +=
            " This is a hard limit of NVIDIA's OpenCL driver (it caps a single allocation to roughly a quarter of "
            "total VRAM, and unlike AMD there is no documented environment variable to raise it) -- KawPow/"
            "Etchash's multi-GB DAG cannot fit in one OpenCL allocation on NVIDIA hardware this way. FloppaMiner's "
            "CUDA backend has no such cap and is normally selected automatically instead on NVIDIA hardware -- "
            "seeing this OpenCL error means either this build wasn't compiled with a CUDA Toolkit available "
            "(see FLOPPA_ENABLE_CUDA in CMakeLists.txt), or no working CUDA device was found on this machine at "
            "startup. Rebuilding with the CUDA Toolkit installed is the real fix.";
    } else if (vendor.find("Advanced Micro Devices") != std::string::npos || vendor.find("AMD") != std::string::npos) {
        msg +=
            " On AMD this limit is often raised via the GPU_MAX_ALLOC_PERCENT/GPU_SINGLE_ALLOC_PERCENT environment "
            "variables (set before launching, e.g. GPU_SINGLE_ALLOC_PERCENT=100).";
    } else {
        msg += " This device's OpenCL driver caps a single allocation below what the DAG needs, with no generic "
               "way to raise it known for this vendor (" +
               (vendor.empty() ? std::string("unreported") : vendor) + ").";
    }
    return msg;
}

GpuDag::~GpuDag() {
    if (buffer) clReleaseMemObject(buffer);
}

GpuDag::GpuDag(GpuDag&& other) noexcept
    : buffer(other.buffer),
      num_items_2048(other.num_items_2048),
      full_dataset_num_items(other.full_dataset_num_items),
      size_bytes(other.size_bytes) {
    other.buffer = nullptr;
}

GpuDag& GpuDag::operator=(GpuDag&& other) noexcept {
    if (this != &other) {
        if (buffer) clReleaseMemObject(buffer);
        buffer = other.buffer;
        num_items_2048 = other.num_items_2048;
        full_dataset_num_items = other.full_dataset_num_items;
        size_bytes = other.size_bytes;
        other.buffer = nullptr;
    }
    return *this;
}

GpuDag build_gpu_dag(cl_context context, cl_command_queue queue, cl_device_id device,
                      const EpochContext& epoch_context, int dataset_parents) {
    validate_gpu_dag_context(epoch_context, dataset_parents);
    cl_int err = CL_SUCCESS;

    const uint32_t light_cache_num_items = static_cast<uint32_t>(epoch_context.light_cache.size());
    const uint64_t light_cache_bytes = epoch_context.light_cache.size() * sizeof(Hash512);

    const uint64_t dag_sub_items_512 = static_cast<uint64_t>(epoch_context.full_dataset_num_items) * 2;
    const uint64_t dag_bytes = dag_sub_items_512 * 16 * sizeof(uint32_t);

    if (dag_sub_items_512 > static_cast<uint64_t>(UINT32_MAX)) {
        throw std::runtime_error("build_gpu_dag: DAG has " + std::to_string(dag_sub_items_512) +
                                  " nodes, past the 32-bit node index the dispatch uses");
    }

    cl_ulong max_alloc = 0;
    cl_ulong global_mem = 0;
    check(clGetDeviceInfo(device, CL_DEVICE_MAX_MEM_ALLOC_SIZE, sizeof(max_alloc), &max_alloc, nullptr),
          "clGetDeviceInfo (max allocation)");
    check(clGetDeviceInfo(device, CL_DEVICE_GLOBAL_MEM_SIZE, sizeof(global_mem), &global_mem, nullptr),
          "clGetDeviceInfo (global memory)");
    if (static_cast<cl_ulong>(dag_bytes) > max_alloc) {
        const std::string vendor = opencl_detail::device_string(device, CL_DEVICE_VENDOR);
        throw GpuAllocationLimitError(
            format_alloc_limit_message(vendor, dag_bytes / (1024 * 1024), max_alloc / (1024 * 1024)));
    }
    if (static_cast<cl_ulong>(dag_bytes + light_cache_bytes) > global_mem) {
        throw GpuAllocationLimitError("DAG (" + std::to_string(dag_bytes / (1024 * 1024)) +
                                       " MiB) does not fit in this device's " +
                                       std::to_string(global_mem / (1024 * 1024)) + " MiB of memory.");
    }

    DagBuildResources res;

    const std::string source_str = opencl_dag_kernel_source(dataset_parents);
    const char* source = source_str.c_str();
    res.program = clCreateProgramWithSource(context, 1, &source, nullptr, &err);
    check(err, "clCreateProgramWithSource (dag)");

    err = clBuildProgram(res.program, 1, &device, nullptr, nullptr, nullptr);
    if (err != CL_SUCCESS) {
        size_t log_size = 0;
        clGetProgramBuildInfo(res.program, device, CL_PROGRAM_BUILD_LOG, 0, nullptr, &log_size);
        std::string log(log_size, '\0');
        if (log_size > 0)
            clGetProgramBuildInfo(res.program, device, CL_PROGRAM_BUILD_LOG, log_size, log.data(), nullptr);
        throw std::runtime_error("DAG kernel build failed: " + log);
    }

    res.kernel = clCreateKernel(res.program, "generate_dag_item", &err);
    check(err, "clCreateKernel (generate_dag_item)");

    res.light_cache_buf =
        clCreateBuffer(context, CL_MEM_READ_ONLY | CL_MEM_COPY_HOST_PTR, static_cast<size_t>(light_cache_bytes),
                       const_cast<Hash512*>(epoch_context.light_cache.data()), &err);
    check(err, "clCreateBuffer (light_cache)");

    res.dag_buf = clCreateBuffer(context, CL_MEM_READ_WRITE, static_cast<size_t>(dag_bytes), nullptr, &err);
    check(err, "clCreateBuffer (dag)");

    check(clSetKernelArg(res.kernel, 1, sizeof(cl_mem), &res.light_cache_buf), "clSetKernelArg(1, light_cache)");
    check(clSetKernelArg(res.kernel, 2, sizeof(uint32_t), &light_cache_num_items),
          "clSetKernelArg(2, light_cache_num_items)");
    check(clSetKernelArg(res.kernel, 3, sizeof(cl_mem), &res.dag_buf), "clSetKernelArg(3, dag_out)");

    constexpr uint64_t kChunk = 2'000'000;
    uint64_t chunk = next_dag_dispatch_items(0, 0.0, kChunk);
    uint64_t start = 0;
    while (start < dag_sub_items_512) {
        if (cancellation_requested()) throw OperationCancelled("cancelled during GPU DAG build");
        const uint64_t this_chunk = dag_dispatch_count(chunk, dag_sub_items_512 - start);
        const uint32_t start_index = static_cast<uint32_t>(start);
        check(clSetKernelArg(res.kernel, 0, sizeof(uint32_t), &start_index), "clSetKernelArg(0, start_index)");

        const auto dispatched_at = std::chrono::steady_clock::now();
        size_t global_size = static_cast<size_t>(this_chunk);
        check(clEnqueueNDRangeKernel(queue, res.kernel, 1, nullptr, &global_size, nullptr, 0, nullptr, nullptr),
              "clEnqueueNDRangeKernel (generate_dag_item)");
        check(clFinish(queue), "clFinish (dag chunk)");
        const double seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - dispatched_at).count();
        chunk = next_dag_dispatch_items(this_chunk, seconds, kChunk);

        start += this_chunk;
    }

    GpuDag result;
    result.buffer = res.release_dag();
    result.num_items_2048 = static_cast<uint32_t>(epoch_context.full_dataset_num_items / 2);
    result.full_dataset_num_items = static_cast<uint32_t>(epoch_context.full_dataset_num_items);
    result.size_bytes = dag_bytes;
    return result;
}

}
