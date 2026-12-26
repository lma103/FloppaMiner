#include "gpu/opencl/autolykos_opencl.hpp"

#include <algorithm>
#include <chrono>
#include <cstring>
#include <stdexcept>

#include "crypto/autolykos.hpp"
#include "gpu/opencl/autolykos_kernel.hpp"
#include "gpu/gpu_batch_policy.hpp"
#include "gpu/opencl/device_queries.hpp"
#include "gpu/search_validation.hpp"
#include "util/cancellation.hpp"

namespace floppa {
namespace {

using opencl_detail::check;

constexpr uint32_t kTableChunk = 1u << 20;
constexpr uint64_t kVramReserveBytes = 256ull << 20;

std::string build_log(cl_program program, cl_device_id device) {
    size_t size = 0;
    clGetProgramBuildInfo(program, device, CL_PROGRAM_BUILD_LOG, 0, nullptr, &size);
    std::string log(size, '\0');
    if (size) clGetProgramBuildInfo(program, device, CL_PROGRAM_BUILD_LOG, size, log.data(), nullptr);
    return log;
}

uint64_t load_le64(const uint8_t* p) {
    uint64_t v = 0;
    for (int i = 7; i >= 0; --i) v = (v << 8) | p[i];
    return v;
}

}

struct AutolykosOpenclSearcher::Impl {
    cl_device_id device = nullptr;
    cl_context context = nullptr;
    cl_command_queue queue = nullptr;
    cl_program program = nullptr;
    cl_kernel table_kernel = nullptr;
    cl_kernel search_kernel = nullptr;
    cl_mem table = nullptr;
    cl_mem params = nullptr;
    cl_mem results = nullptr;
    uint64_t table_capacity_bytes = 0;
    uint32_t height = 0;
    uint32_t n = 0;
    bool table_ready = false;
    std::string name;
    uint64_t global_mem = 0;
    uint64_t max_alloc = 0;
    double table_seconds = 0.0;

    ~Impl() {
        if (table) clReleaseMemObject(table);
        if (params) clReleaseMemObject(params);
        if (results) clReleaseMemObject(results);
        if (table_kernel) clReleaseKernel(table_kernel);
        if (search_kernel) clReleaseKernel(search_kernel);
        if (program) clReleaseProgram(program);
        if (queue) clReleaseCommandQueue(queue);
        if (context) clReleaseContext(context);
    }
};

AutolykosOpenclSearcher::AutolykosOpenclSearcher(const GpuDeviceInfo& info) : impl_(new Impl()) {
    const auto platforms = opencl_detail::get_platforms();
    if (info.platform_index < 0 || static_cast<size_t>(info.platform_index) >= platforms.size())
        throw std::runtime_error("Autolykos OpenCL: platform index out of range");
    const auto devices = opencl_detail::get_devices(platforms[static_cast<size_t>(info.platform_index)]);
    if (info.device_index < 0 || static_cast<size_t>(info.device_index) >= devices.size())
        throw std::runtime_error("Autolykos OpenCL: device index out of range");
    Impl& d = *impl_;
    d.device = devices[static_cast<size_t>(info.device_index)];
    d.name = opencl_detail::device_string(d.device, CL_DEVICE_NAME);
    cl_ulong value = 0;
    check(clGetDeviceInfo(d.device, CL_DEVICE_GLOBAL_MEM_SIZE, sizeof(value), &value, nullptr), "clGetDeviceInfo (global memory)");
    d.global_mem = value;
    check(clGetDeviceInfo(d.device, CL_DEVICE_MAX_MEM_ALLOC_SIZE, sizeof(value), &value, nullptr), "clGetDeviceInfo (max allocation)");
    d.max_alloc = value;

    cl_int err = CL_SUCCESS;
    d.context = clCreateContext(nullptr, 1, &d.device, nullptr, nullptr, &err);
    check(err, "clCreateContext (Autolykos)");
    d.queue = clCreateCommandQueue(d.context, d.device, 0, &err);
    check(err, "clCreateCommandQueue (Autolykos)");
    const char* source = kAutolykosKernelSource;
    d.program = clCreateProgramWithSource(d.context, 1, &source, nullptr, &err);
    check(err, "clCreateProgramWithSource (Autolykos)");
    err = clBuildProgram(d.program, 1, &d.device, nullptr, nullptr, nullptr);
    if (err != CL_SUCCESS)
        throw std::runtime_error("Autolykos OpenCL kernel build failed (" + std::to_string(err) + "):\n" + build_log(d.program, d.device));
    d.table_kernel = clCreateKernel(d.program, "autolykos_table", &err);
    check(err, "clCreateKernel (autolykos_table)");
    d.search_kernel = clCreateKernel(d.program, "autolykos_search", &err);
    check(err, "clCreateKernel (autolykos_search)");
    d.params = clCreateBuffer(d.context, CL_MEM_READ_ONLY, 8 * sizeof(cl_ulong), nullptr, &err);
    check(err, "clCreateBuffer (Autolykos params)");
    d.results = clCreateBuffer(d.context, CL_MEM_READ_WRITE, (kAutolykosResultSlots + 2) * sizeof(cl_uint), nullptr, &err);
    check(err, "clCreateBuffer (Autolykos results)");
}

AutolykosOpenclSearcher::~AutolykosOpenclSearcher() = default;

const std::string& AutolykosOpenclSearcher::device_name() const { return impl_->name; }
uint64_t AutolykosOpenclSearcher::global_memory_bytes() const { return impl_->global_mem; }
uint64_t AutolykosOpenclSearcher::max_allocation_bytes() const { return impl_->max_alloc; }
void* AutolykosOpenclSearcher::native_device_handle() const { return impl_->device; }
uint32_t AutolykosOpenclSearcher::prepared_height() const { return impl_->table_ready ? impl_->height : 0; }
double AutolykosOpenclSearcher::last_table_build_seconds() const { return impl_->table_seconds; }

uint64_t AutolykosOpenclSearcher::table_bytes_for_height(uint32_t height) {
    return static_cast<uint64_t>(autolykos_n(height)) * 32ull;
}

bool AutolykosOpenclSearcher::prepare(uint32_t height, const std::atomic<bool>& stop) {
    Impl& d = *impl_;
    if (d.table_ready && d.height == height) return true;
    if (height < kAutolykosV2Height) throw std::runtime_error("Autolykos v2 starts at height 417792");
    const uint32_t n = autolykos_n(height);
    const uint64_t bytes = static_cast<uint64_t>(n) * 32ull;
    if (bytes > d.max_alloc)
        throw std::runtime_error("Autolykos table needs a " + std::to_string(bytes >> 20) +
                                 " MiB allocation; this device allows " + std::to_string(d.max_alloc >> 20) + " MiB");
    if (bytes + kVramReserveBytes > d.global_mem)
        throw std::runtime_error("Autolykos table (" + std::to_string(bytes >> 20) + " MiB) does not fit in " +
                                 std::to_string(d.global_mem >> 20) + " MiB of device memory");
    d.table_ready = false;
    if (d.table_capacity_bytes != bytes) {
        if (d.table) clReleaseMemObject(d.table);
        d.table = nullptr;
        d.table_capacity_bytes = 0;
        cl_int err = CL_SUCCESS;
        d.table = clCreateBuffer(d.context, CL_MEM_READ_WRITE, static_cast<size_t>(bytes), nullptr, &err);
        check(err, "clCreateBuffer (Autolykos table)");
        d.table_capacity_bytes = bytes;
    }
    const auto started = std::chrono::steady_clock::now();
    check(clSetKernelArg(d.table_kernel, 0, sizeof(cl_mem), &d.table), "clSetKernelArg (table)");
    cl_uint height_arg = height;
    check(clSetKernelArg(d.table_kernel, 2, sizeof(cl_uint), &height_arg), "clSetKernelArg (height)");
    for (uint32_t start = 0; start < n; start += (std::min)(kTableChunk, n - start)) {
        if (stop.load(std::memory_order_relaxed) || cancellation_requested()) return false;
        const uint32_t count = (std::min)(kTableChunk, n - start);
        cl_uint start_arg = start;
        cl_uint count_arg = count;
        check(clSetKernelArg(d.table_kernel, 1, sizeof(cl_uint), &start_arg), "clSetKernelArg (start)");
        check(clSetKernelArg(d.table_kernel, 3, sizeof(cl_uint), &count_arg), "clSetKernelArg (count)");
        size_t global = aligned_global_size(count);
        check(clEnqueueNDRangeKernel(d.queue, d.table_kernel, 1, nullptr, &global, nullptr, 0, nullptr, nullptr),
              "clEnqueueNDRangeKernel (autolykos_table)");
        check(clFinish(d.queue), "clFinish (autolykos_table)");
    }
    d.table_seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - started).count();
    d.height = height;
    d.n = n;
    d.table_ready = true;
    return true;
}

uint32_t AutolykosOpenclSearcher::search(const uint8_t msg[32], uint64_t base_nonce, uint32_t count, const U256Be& target,
                                         std::vector<uint64_t>& candidates) {
    Impl& d = *impl_;
    if (!d.table_ready) throw std::runtime_error("Autolykos OpenCL: search before the table was built");
    if (count == 0) return 0;
    validate_gpu_search_range(base_nonce, count);
    cl_ulong params[8];
    for (int i = 0; i < 4; ++i) params[i] = load_le64(msg + 8 * i);
    for (int limb = 0; limb < 4; ++limb) {
        uint64_t v = 0;
        for (int b = 0; b < 8; ++b) v = (v << 8) | target[static_cast<size_t>(24 - 8 * limb + b)];
        params[4 + limb] = v;
    }
    std::vector<cl_uint> results(kAutolykosResultSlots + 2, 0);
    results[kAutolykosResultSlots + 1] = kAutolykosResultsCanary;
    check(clEnqueueWriteBuffer(d.queue, d.params, CL_TRUE, 0, sizeof(params), params, 0, nullptr, nullptr),
          "clEnqueueWriteBuffer (Autolykos params)");
    const size_t results_bytes = results.size() * sizeof(cl_uint);
    check(clEnqueueWriteBuffer(d.queue, d.results, CL_TRUE, 0, results_bytes, results.data(), 0, nullptr, nullptr),
          "clEnqueueWriteBuffer (Autolykos results)");
    cl_ulong base_arg = base_nonce;
    cl_uint n_arg = d.n;
    cl_uint count_arg = count;
    check(clSetKernelArg(d.search_kernel, 0, sizeof(cl_mem), &d.results), "clSetKernelArg (results)");
    check(clSetKernelArg(d.search_kernel, 1, sizeof(cl_mem), &d.params), "clSetKernelArg (params)");
    check(clSetKernelArg(d.search_kernel, 2, sizeof(cl_mem), &d.table), "clSetKernelArg (table)");
    check(clSetKernelArg(d.search_kernel, 3, sizeof(cl_ulong), &base_arg), "clSetKernelArg (base nonce)");
    check(clSetKernelArg(d.search_kernel, 4, sizeof(cl_uint), &n_arg), "clSetKernelArg (n)");
    check(clSetKernelArg(d.search_kernel, 5, sizeof(cl_uint), &count_arg), "clSetKernelArg (count)");
    size_t global = count;
    check(clEnqueueNDRangeKernel(d.queue, d.search_kernel, 1, nullptr, &global, nullptr, 0, nullptr, nullptr),
          "clEnqueueNDRangeKernel (autolykos_search)");
    check(clEnqueueReadBuffer(d.queue, d.results, CL_TRUE, 0, results_bytes, results.data(), 0, nullptr, nullptr),
          "clEnqueueReadBuffer (Autolykos results)");
    if (results[kAutolykosResultSlots + 1] != kAutolykosResultsCanary)
        throw std::runtime_error("Autolykos OpenCL: results buffer canary overwritten (kernel memory fault)");
    for (unsigned slot = 0; slot < kAutolykosResultSlots; ++slot) {
        const uint64_t value = results[1 + slot];
        if (value == 0) continue;
        const uint64_t gid = value - 1;
        if (gid < count && gid % kAutolykosResultSlots == slot) candidates.push_back(base_nonce + gid);
    }
    return results[0];
}

void AutolykosOpenclSearcher::read_element(uint32_t index, uint8_t out[32]) {
    Impl& d = *impl_;
    if (!d.table_ready || index >= d.n) throw std::runtime_error("Autolykos OpenCL: element index out of range");
    cl_ulong limbs[4];
    check(clEnqueueReadBuffer(d.queue, d.table, CL_TRUE, static_cast<size_t>(index) * 32, sizeof(limbs), limbs, 0, nullptr,
                              nullptr),
          "clEnqueueReadBuffer (Autolykos element)");
    for (int limb = 0; limb < 4; ++limb)
        for (int b = 0; b < 8; ++b) out[24 - 8 * limb + b] = static_cast<uint8_t>(limbs[limb] >> (56 - 8 * b));
}

}
