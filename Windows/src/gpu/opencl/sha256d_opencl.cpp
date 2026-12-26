#include "gpu/opencl/sha256d_opencl.hpp"

#include <algorithm>
#include <cstring>
#include <stdexcept>

#include "gpu/opencl/device_queries.hpp"
#include "gpu/opencl/sha256d_kernel.hpp"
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

size_t round_up(size_t value, size_t multiple) { return (value + multiple - 1) / multiple * multiple; }

}

struct Sha256dOpenclSearcher::Impl {
    cl_device_id device = nullptr;
    cl_context context = nullptr;
    cl_command_queue queue = nullptr;
    cl_program program = nullptr;
    cl_kernel search_kernel = nullptr;
    cl_kernel hash_kernel = nullptr;
    cl_mem params = nullptr;
    cl_mem results = nullptr;
    std::string name;
    std::vector<cl_uint> results_host;

    ~Impl() {
        for (cl_mem mem : {params, results})
            if (mem) clReleaseMemObject(mem);
        if (search_kernel) clReleaseKernel(search_kernel);
        if (hash_kernel) clReleaseKernel(hash_kernel);
        if (program) clReleaseProgram(program);
        if (queue) clReleaseCommandQueue(queue);
        if (context) clReleaseContext(context);
    }

    void write_params(const Sha256dJob& job, const uint8_t target_be[32]) {
        cl_uint words[kSha256dParamWords];
        for (int i = 0; i < 8; ++i) words[i] = job.midstate[i];
        for (int i = 0; i < 3; ++i) words[8 + i] = job.tail[i];
        for (int k = 0; k < 8; ++k)
            words[11 + k] = static_cast<cl_uint>(target_be[4 * k]) << 24 | static_cast<cl_uint>(target_be[4 * k + 1]) << 16 |
                            static_cast<cl_uint>(target_be[4 * k + 2]) << 8 | target_be[4 * k + 3];
        check(clEnqueueWriteBuffer(queue, params, CL_TRUE, 0, sizeof(words), words, 0, nullptr, nullptr),
              "clEnqueueWriteBuffer (SHA-256d params)");
    }

    void launch(cl_kernel kernel, uint32_t count, const char* what) {
        const size_t local = kSha256dWorkgroup;
        const size_t global = round_up(count, local);
        check(clEnqueueNDRangeKernel(queue, kernel, 1, nullptr, &global, &local, 0, nullptr, nullptr), what);
    }
};

Sha256dOpenclSearcher::Sha256dOpenclSearcher(const GpuDeviceInfo& info) : impl_(new Impl()) {
    const auto platforms = opencl_detail::get_platforms();
    if (info.platform_index < 0 || static_cast<size_t>(info.platform_index) >= platforms.size())
        throw std::runtime_error("SHA-256d OpenCL: platform index out of range");
    const auto devices = opencl_detail::get_devices(platforms[static_cast<size_t>(info.platform_index)]);
    if (info.device_index < 0 || static_cast<size_t>(info.device_index) >= devices.size())
        throw std::runtime_error("SHA-256d OpenCL: device index out of range");
    Impl& d = *impl_;
    d.device = devices[static_cast<size_t>(info.device_index)];
    d.name = opencl_detail::device_string(d.device, CL_DEVICE_NAME);

    cl_int err = CL_SUCCESS;
    d.context = clCreateContext(nullptr, 1, &d.device, nullptr, nullptr, &err);
    check(err, "clCreateContext (SHA-256d)");
    d.queue = clCreateCommandQueue(d.context, d.device, 0, &err);
    check(err, "clCreateCommandQueue (SHA-256d)");
    const char* source = kSha256dKernelSource;
    d.program = clCreateProgramWithSource(d.context, 1, &source, nullptr, &err);
    check(err, "clCreateProgramWithSource (SHA-256d)");
    err = clBuildProgram(d.program, 1, &d.device, nullptr, nullptr, nullptr);
    if (err != CL_SUCCESS)
        throw std::runtime_error("SHA-256d OpenCL kernel build failed (" + std::to_string(err) + "):\n" + build_log(d.program, d.device));
    d.search_kernel = clCreateKernel(d.program, "sha256d_search", &err);
    check(err, "clCreateKernel (sha256d_search)");
    d.hash_kernel = clCreateKernel(d.program, "sha256d_hashes", &err);
    check(err, "clCreateKernel (sha256d_hashes)");
    d.params = clCreateBuffer(d.context, CL_MEM_READ_ONLY, kSha256dParamWords * sizeof(cl_uint), nullptr, &err);
    check(err, "clCreateBuffer (SHA-256d params)");
    d.results = clCreateBuffer(d.context, CL_MEM_READ_WRITE, (kSha256dResultSlots + 2) * sizeof(cl_uint), nullptr, &err);
    check(err, "clCreateBuffer (SHA-256d results)");
    d.results_host.assign(kSha256dResultSlots + 2, 0);
}

Sha256dOpenclSearcher::~Sha256dOpenclSearcher() = default;

const std::string& Sha256dOpenclSearcher::device_name() const { return impl_->name; }
void* Sha256dOpenclSearcher::native_device_handle() const { return impl_->device; }

uint32_t Sha256dOpenclSearcher::search(const Sha256dJob& job, const uint8_t target_be[32], uint32_t first, uint32_t count,
                                       std::vector<uint32_t>& nonces) {
    Impl& d = *impl_;
    if (count == 0) return 0;
    validate_gpu_search_range(first, count);
    if (static_cast<uint64_t>(first) + count > (uint64_t{1} << 32)) throw std::invalid_argument("SHA-256d GPU search crosses the 32-bit nonce space");
    d.write_params(job, target_be);
    std::fill(d.results_host.begin(), d.results_host.end(), 0u);
    d.results_host[kSha256dResultSlots + 1] = kSha256dResultsCanary;
    const size_t results_bytes = d.results_host.size() * sizeof(cl_uint);
    check(clEnqueueWriteBuffer(d.queue, d.results, CL_TRUE, 0, results_bytes, d.results_host.data(), 0, nullptr, nullptr),
          "clEnqueueWriteBuffer (SHA-256d results)");
    cl_uint first_arg = first;
    cl_uint count_arg = count;
    check(clSetKernelArg(d.search_kernel, 0, sizeof(cl_mem), &d.results), "clSetKernelArg (results)");
    check(clSetKernelArg(d.search_kernel, 1, sizeof(cl_mem), &d.params), "clSetKernelArg (params)");
    check(clSetKernelArg(d.search_kernel, 2, sizeof(cl_uint), &first_arg), "clSetKernelArg (first)");
    check(clSetKernelArg(d.search_kernel, 3, sizeof(cl_uint), &count_arg), "clSetKernelArg (count)");
    d.launch(d.search_kernel, count, "clEnqueueNDRangeKernel (sha256d_search)");
    check(clEnqueueReadBuffer(d.queue, d.results, CL_TRUE, 0, results_bytes, d.results_host.data(), 0, nullptr, nullptr),
          "clEnqueueReadBuffer (SHA-256d results)");
    if (d.results_host[kSha256dResultSlots + 1] != kSha256dResultsCanary)
        throw std::runtime_error("SHA-256d OpenCL: results buffer canary overwritten (kernel memory fault)");
    for (unsigned slot = 0; slot < kSha256dResultSlots; ++slot) {
        const uint64_t value = d.results_host[1 + slot];
        if (value == 0) continue;
        const uint64_t gid = value - 1;
        if (gid < count && gid % kSha256dResultSlots == slot) nonces.push_back(first + static_cast<uint32_t>(gid));
    }
    return d.results_host[0];
}

void Sha256dOpenclSearcher::hashes(const Sha256dJob& job, uint32_t first, uint32_t count, std::vector<uint8_t>& out) {
    Impl& d = *impl_;
    out.clear();
    if (count == 0) return;
    validate_gpu_search_range(first, count);
    uint8_t unused_target[32] = {};
    d.write_params(job, unused_target);
    cl_int err = CL_SUCCESS;
    cl_mem buffer = clCreateBuffer(d.context, CL_MEM_WRITE_ONLY, static_cast<size_t>(count) * 32, nullptr, &err);
    check(err, "clCreateBuffer (SHA-256d hashes)");
    struct Guard {
        cl_mem mem;
        ~Guard() { clReleaseMemObject(mem); }
    } guard{buffer};
    cl_uint first_arg = first;
    cl_uint count_arg = count;
    check(clSetKernelArg(d.hash_kernel, 0, sizeof(cl_mem), &buffer), "clSetKernelArg (out)");
    check(clSetKernelArg(d.hash_kernel, 1, sizeof(cl_mem), &d.params), "clSetKernelArg (params)");
    check(clSetKernelArg(d.hash_kernel, 2, sizeof(cl_uint), &first_arg), "clSetKernelArg (first)");
    check(clSetKernelArg(d.hash_kernel, 3, sizeof(cl_uint), &count_arg), "clSetKernelArg (count)");
    d.launch(d.hash_kernel, count, "clEnqueueNDRangeKernel (sha256d_hashes)");
    std::vector<cl_uint> words(static_cast<size_t>(count) * 8);
    check(clEnqueueReadBuffer(d.queue, buffer, CL_TRUE, 0, words.size() * sizeof(cl_uint), words.data(), 0, nullptr, nullptr),
          "clEnqueueReadBuffer (SHA-256d hashes)");
    out.resize(static_cast<size_t>(count) * 32);
    for (size_t i = 0; i < words.size(); ++i) {
        out[4 * i] = static_cast<uint8_t>(words[i] >> 24);
        out[4 * i + 1] = static_cast<uint8_t>(words[i] >> 16);
        out[4 * i + 2] = static_cast<uint8_t>(words[i] >> 8);
        out[4 * i + 3] = static_cast<uint8_t>(words[i]);
    }
}

}
