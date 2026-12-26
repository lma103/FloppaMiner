#include "gpu/opencl/kheavyhash_opencl.hpp"

#include <algorithm>
#include <cstring>
#include <stdexcept>

#include "gpu/opencl/device_queries.hpp"
#include "gpu/opencl/kheavyhash_kernel.hpp"
#include "gpu/search_validation.hpp"

namespace floppa {
namespace {

using opencl_detail::check;

std::string build_log(cl_program program, cl_device_id device) {
    size_t size = 0;
    clGetProgramBuildInfo(program, device, CL_PROGRAM_BUILD_LOG, 0, nullptr, &size);
    std::string log(size, '\0');
    if (size) clGetProgramBuildInfo(program, device, CL_PROGRAM_BUILD_LOG, size, log.data(), nullptr);
    return log;
}

}

struct KHeavyHashOpenclSearcher::Impl {
    cl_device_id device = nullptr;
    cl_context context = nullptr;
    cl_command_queue queue = nullptr;
    cl_program program = nullptr;
    cl_kernel search_kernel = nullptr;
    cl_kernel hash_kernel = nullptr;
    cl_mem pow_state = nullptr;
    cl_mem heavy_state = nullptr;
    cl_mem matrix = nullptr;
    cl_mem target = nullptr;
    cl_mem results = nullptr;
    std::string name;
    uint8_t blob[kKHeavyHashBlobSize] = {};
    bool has_job = false;

    ~Impl() {
        for (cl_mem mem : {pow_state, heavy_state, matrix, target, results})
            if (mem) clReleaseMemObject(mem);
        if (search_kernel) clReleaseKernel(search_kernel);
        if (hash_kernel) clReleaseKernel(hash_kernel);
        if (program) clReleaseProgram(program);
        if (queue) clReleaseCommandQueue(queue);
        if (context) clReleaseContext(context);
    }

    void load_job(const uint8_t new_blob[kKHeavyHashBlobSize]) {
        if (has_job && std::memcmp(blob, new_blob, kKHeavyHashBlobSize) == 0) return;
        KHeavyHashJob job;
        uint64_t timestamp = 0;
        for (int b = 7; b >= 0; --b) timestamp = (timestamp << 8) | new_blob[32 + b];
        kheavyhash_prepare(new_blob, timestamp, job);
        std::vector<uint8_t> cells(kKHeavyHashDim * kKHeavyHashDim);
        for (size_t r = 0; r < kKHeavyHashDim; ++r)
            for (size_t c = 0; c < kKHeavyHashDim; ++c) cells[r * kKHeavyHashDim + c] = static_cast<uint8_t>(job.matrix.cells[r][c]);
        check(clEnqueueWriteBuffer(queue, pow_state, CL_TRUE, 0, sizeof(job.pow_state), job.pow_state, 0, nullptr, nullptr),
              "clEnqueueWriteBuffer (kHeavyHash pow state)");
        check(clEnqueueWriteBuffer(queue, matrix, CL_TRUE, 0, cells.size(), cells.data(), 0, nullptr, nullptr),
              "clEnqueueWriteBuffer (kHeavyHash matrix)");
        std::memcpy(blob, new_blob, kKHeavyHashBlobSize);
        has_job = true;
    }
};

KHeavyHashOpenclSearcher::KHeavyHashOpenclSearcher(const GpuDeviceInfo& info) : impl_(new Impl()) {
    const auto platforms = opencl_detail::get_platforms();
    if (info.platform_index < 0 || static_cast<size_t>(info.platform_index) >= platforms.size())
        throw std::runtime_error("kHeavyHash OpenCL: platform index out of range");
    const auto devices = opencl_detail::get_devices(platforms[static_cast<size_t>(info.platform_index)]);
    if (info.device_index < 0 || static_cast<size_t>(info.device_index) >= devices.size())
        throw std::runtime_error("kHeavyHash OpenCL: device index out of range");
    Impl& d = *impl_;
    d.device = devices[static_cast<size_t>(info.device_index)];
    d.name = opencl_detail::device_string(d.device, CL_DEVICE_NAME);

    cl_int err = CL_SUCCESS;
    d.context = clCreateContext(nullptr, 1, &d.device, nullptr, nullptr, &err);
    check(err, "clCreateContext (kHeavyHash)");
    d.queue = clCreateCommandQueue(d.context, d.device, 0, &err);
    check(err, "clCreateCommandQueue (kHeavyHash)");
    const char* source = kKHeavyHashKernelSource;
    d.program = clCreateProgramWithSource(d.context, 1, &source, nullptr, &err);
    check(err, "clCreateProgramWithSource (kHeavyHash)");
    err = clBuildProgram(d.program, 1, &d.device, nullptr, nullptr, nullptr);
    if (err != CL_SUCCESS)
        throw std::runtime_error("kHeavyHash OpenCL kernel build failed (" + std::to_string(err) + "):\n" + build_log(d.program, d.device));
    d.search_kernel = clCreateKernel(d.program, "kheavyhash_search", &err);
    check(err, "clCreateKernel (kheavyhash_search)");
    d.hash_kernel = clCreateKernel(d.program, "kheavyhash_hashes", &err);
    check(err, "clCreateKernel (kheavyhash_hashes)");
    d.pow_state = clCreateBuffer(d.context, CL_MEM_READ_ONLY, 25 * sizeof(cl_ulong), nullptr, &err);
    check(err, "clCreateBuffer (kHeavyHash pow state)");
    d.heavy_state = clCreateBuffer(d.context, CL_MEM_READ_ONLY | CL_MEM_COPY_HOST_PTR, 25 * sizeof(cl_ulong),
                                   const_cast<uint64_t*>(kheavyhash_heavy_initial_state()), &err);
    check(err, "clCreateBuffer (kHeavyHash heavy state)");
    d.matrix = clCreateBuffer(d.context, CL_MEM_READ_ONLY, kKHeavyHashDim * kKHeavyHashDim, nullptr, &err);
    check(err, "clCreateBuffer (kHeavyHash matrix)");
    d.target = clCreateBuffer(d.context, CL_MEM_READ_ONLY, 4 * sizeof(cl_ulong), nullptr, &err);
    check(err, "clCreateBuffer (kHeavyHash target)");
    d.results = clCreateBuffer(d.context, CL_MEM_READ_WRITE, (kKHeavyHashResultSlots + 2) * sizeof(cl_uint), nullptr, &err);
    check(err, "clCreateBuffer (kHeavyHash results)");
}

KHeavyHashOpenclSearcher::~KHeavyHashOpenclSearcher() = default;

const std::string& KHeavyHashOpenclSearcher::device_name() const { return impl_->name; }
void* KHeavyHashOpenclSearcher::native_device_handle() const { return impl_->device; }

uint32_t KHeavyHashOpenclSearcher::search(const uint8_t blob[kKHeavyHashBlobSize], uint64_t base, uint32_t count,
                                          const uint8_t target_be[32], std::vector<uint64_t>& candidates) {
    Impl& d = *impl_;
    if (count == 0) return 0;
    validate_gpu_search_range(base, count);
    d.load_job(blob);
    cl_ulong target_words[4];
    for (int k = 0; k < 4; ++k) {
        uint64_t word = 0;
        for (int b = 0; b < 8; ++b) word = (word << 8) | target_be[8 * k + b];
        target_words[k] = word;
    }
    check(clEnqueueWriteBuffer(d.queue, d.target, CL_TRUE, 0, sizeof(target_words), target_words, 0, nullptr, nullptr),
          "clEnqueueWriteBuffer (kHeavyHash target)");
    std::vector<cl_uint> results(kKHeavyHashResultSlots + 2, 0);
    results[kKHeavyHashResultSlots + 1] = kKHeavyHashResultsCanary;
    const size_t results_bytes = results.size() * sizeof(cl_uint);
    check(clEnqueueWriteBuffer(d.queue, d.results, CL_TRUE, 0, results_bytes, results.data(), 0, nullptr, nullptr),
          "clEnqueueWriteBuffer (kHeavyHash results)");
    cl_ulong base_arg = base;
    cl_uint count_arg = count;
    check(clSetKernelArg(d.search_kernel, 0, sizeof(cl_mem), &d.results), "clSetKernelArg (results)");
    check(clSetKernelArg(d.search_kernel, 1, sizeof(cl_mem), &d.pow_state), "clSetKernelArg (pow state)");
    check(clSetKernelArg(d.search_kernel, 2, sizeof(cl_mem), &d.heavy_state), "clSetKernelArg (heavy state)");
    check(clSetKernelArg(d.search_kernel, 3, sizeof(cl_mem), &d.matrix), "clSetKernelArg (matrix)");
    check(clSetKernelArg(d.search_kernel, 4, sizeof(cl_mem), &d.target), "clSetKernelArg (target)");
    check(clSetKernelArg(d.search_kernel, 5, sizeof(cl_ulong), &base_arg), "clSetKernelArg (base)");
    check(clSetKernelArg(d.search_kernel, 6, sizeof(cl_uint), &count_arg), "clSetKernelArg (count)");
    size_t global = count;
    check(clEnqueueNDRangeKernel(d.queue, d.search_kernel, 1, nullptr, &global, nullptr, 0, nullptr, nullptr),
          "clEnqueueNDRangeKernel (kheavyhash_search)");
    check(clEnqueueReadBuffer(d.queue, d.results, CL_TRUE, 0, results_bytes, results.data(), 0, nullptr, nullptr),
          "clEnqueueReadBuffer (kHeavyHash results)");
    if (results[kKHeavyHashResultSlots + 1] != kKHeavyHashResultsCanary)
        throw std::runtime_error("kHeavyHash OpenCL: results buffer canary overwritten (kernel memory fault)");
    for (unsigned slot = 0; slot < kKHeavyHashResultSlots; ++slot) {
        const uint64_t value = results[1 + slot];
        if (value == 0) continue;
        const uint64_t gid = value - 1;
        if (gid < count && gid % kKHeavyHashResultSlots == slot) candidates.push_back(base + gid);
    }
    return results[0];
}

void KHeavyHashOpenclSearcher::hashes(const uint8_t blob[kKHeavyHashBlobSize], uint64_t base, uint32_t count,
                                      std::vector<uint8_t>& out) {
    Impl& d = *impl_;
    out.clear();
    if (count == 0) return;
    validate_gpu_search_range(base, count);
    d.load_job(blob);
    cl_int err = CL_SUCCESS;
    cl_mem buffer = clCreateBuffer(d.context, CL_MEM_WRITE_ONLY, static_cast<size_t>(count) * 32, nullptr, &err);
    check(err, "clCreateBuffer (kHeavyHash hashes)");
    struct Guard {
        cl_mem mem;
        ~Guard() { clReleaseMemObject(mem); }
    } guard{buffer};
    cl_ulong base_arg = base;
    cl_uint count_arg = count;
    check(clSetKernelArg(d.hash_kernel, 0, sizeof(cl_mem), &buffer), "clSetKernelArg (out)");
    check(clSetKernelArg(d.hash_kernel, 1, sizeof(cl_mem), &d.pow_state), "clSetKernelArg (pow state)");
    check(clSetKernelArg(d.hash_kernel, 2, sizeof(cl_mem), &d.heavy_state), "clSetKernelArg (heavy state)");
    check(clSetKernelArg(d.hash_kernel, 3, sizeof(cl_mem), &d.matrix), "clSetKernelArg (matrix)");
    check(clSetKernelArg(d.hash_kernel, 4, sizeof(cl_ulong), &base_arg), "clSetKernelArg (base)");
    check(clSetKernelArg(d.hash_kernel, 5, sizeof(cl_uint), &count_arg), "clSetKernelArg (count)");
    size_t global = count;
    check(clEnqueueNDRangeKernel(d.queue, d.hash_kernel, 1, nullptr, &global, nullptr, 0, nullptr, nullptr),
          "clEnqueueNDRangeKernel (kheavyhash_hashes)");
    out.resize(static_cast<size_t>(count) * 32);
    check(clEnqueueReadBuffer(d.queue, buffer, CL_TRUE, 0, out.size(), out.data(), 0, nullptr, nullptr),
          "clEnqueueReadBuffer (kHeavyHash hashes)");
}

}
