#include "gpu/opencl/nexapow_opencl.hpp"

#include <algorithm>
#include <chrono>
#include <cstring>
#include <mutex>
#include <stdexcept>
#include <thread>

#include "crypto/nexapow.hpp"
#include "crypto/secp256k1_schnorr.hpp"
#include "gpu/opencl/device_queries.hpp"
#include "gpu/search_validation.hpp"
#include "gpu/opencl/nexapow_kernel.hpp"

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

const std::vector<uint64_t>& g_table(double& seconds) {
    static std::once_flag once;
    static std::vector<uint64_t> table;
    static double build_seconds = 0.0;
    std::call_once(once, [] {
        const auto started = std::chrono::steady_clock::now();
        table.resize(kSecp256k1GTableWords);
        const unsigned threads = std::thread::hardware_concurrency();
        secp256k1_build_g_table(table.data(), threads ? threads : 1);
        build_seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - started).count();
    });
    seconds = build_seconds;
    return table;
}

}

struct NexaPowOpenclSearcher::Impl {
    cl_device_id device = nullptr;
    cl_context context = nullptr;
    cl_command_queue queue = nullptr;
    cl_program program = nullptr;
    cl_kernel search_kernel = nullptr;
    cl_kernel debug_kernel = nullptr;
    cl_mem table = nullptr;
    cl_mem params = nullptr;
    cl_mem results = nullptr;
    std::string name;
    double table_seconds = 0.0;

    ~Impl() {
        if (table) clReleaseMemObject(table);
        if (params) clReleaseMemObject(params);
        if (results) clReleaseMemObject(results);
        if (search_kernel) clReleaseKernel(search_kernel);
        if (debug_kernel) clReleaseKernel(debug_kernel);
        if (program) clReleaseProgram(program);
        if (queue) clReleaseCommandQueue(queue);
        if (context) clReleaseContext(context);
    }
};

NexaPowOpenclSearcher::NexaPowOpenclSearcher(const GpuDeviceInfo& info) : impl_(new Impl()) {
    const auto platforms = opencl_detail::get_platforms();
    if (info.platform_index < 0 || static_cast<size_t>(info.platform_index) >= platforms.size())
        throw std::runtime_error("NexaPoW OpenCL: platform index out of range");
    const auto devices = opencl_detail::get_devices(platforms[static_cast<size_t>(info.platform_index)]);
    if (info.device_index < 0 || static_cast<size_t>(info.device_index) >= devices.size())
        throw std::runtime_error("NexaPoW OpenCL: device index out of range");
    Impl& d = *impl_;
    d.device = devices[static_cast<size_t>(info.device_index)];
    d.name = opencl_detail::device_string(d.device, CL_DEVICE_NAME);

    const std::vector<uint64_t>& table = g_table(d.table_seconds);

    cl_int err = CL_SUCCESS;
    d.context = clCreateContext(nullptr, 1, &d.device, nullptr, nullptr, &err);
    check(err, "clCreateContext (NexaPoW)");
    d.queue = clCreateCommandQueue(d.context, d.device, 0, &err);
    check(err, "clCreateCommandQueue (NexaPoW)");
    const char* source = kNexaPowKernelSource;
    d.program = clCreateProgramWithSource(d.context, 1, &source, nullptr, &err);
    check(err, "clCreateProgramWithSource (NexaPoW)");
    err = clBuildProgram(d.program, 1, &d.device, nullptr, nullptr, nullptr);
    if (err != CL_SUCCESS)
        throw std::runtime_error("NexaPoW OpenCL kernel build failed (" + std::to_string(err) + "):\n" + build_log(d.program, d.device));
    d.search_kernel = clCreateKernel(d.program, "nexapow_search", &err);
    check(err, "clCreateKernel (nexapow_search)");
    d.debug_kernel = clCreateKernel(d.program, "nexapow_debug", &err);
    check(err, "clCreateKernel (nexapow_debug)");
    d.table = clCreateBuffer(d.context, CL_MEM_READ_ONLY | CL_MEM_COPY_HOST_PTR, table.size() * sizeof(cl_ulong),
                             const_cast<uint64_t*>(table.data()), &err);
    check(err, "clCreateBuffer (NexaPoW table)");
    d.params = clCreateBuffer(d.context, CL_MEM_READ_ONLY, 96, nullptr, &err);
    check(err, "clCreateBuffer (NexaPoW params)");
    d.results = clCreateBuffer(d.context, CL_MEM_READ_WRITE, (kNexaPowResultSlots + 2) * sizeof(cl_uint), nullptr, &err);
    check(err, "clCreateBuffer (NexaPoW results)");
}

NexaPowOpenclSearcher::~NexaPowOpenclSearcher() = default;

const std::string& NexaPowOpenclSearcher::device_name() const { return impl_->name; }
void* NexaPowOpenclSearcher::native_device_handle() const { return impl_->device; }
double NexaPowOpenclSearcher::table_build_seconds() const { return impl_->table_seconds; }

namespace {

void write_params(cl_command_queue queue, cl_mem params, const uint8_t* commitment, const uint8_t* prefix, size_t prefix_len,
                  size_t nonce_size, const uint8_t* target_le) {
    if (nonce_size > kNexaMaxNonceSize || prefix_len > nonce_size || prefix_len > 16 || nonce_size - prefix_len > 8)
        throw std::runtime_error("NexaPoW OpenCL: unsupported nonce layout");
    uint8_t bytes[96] = {};
    if (commitment) std::memcpy(bytes, commitment, 32);
    bytes[32] = static_cast<uint8_t>(nonce_size);
    bytes[33] = static_cast<uint8_t>(prefix_len);
    if (prefix_len) std::memcpy(bytes + 34, prefix, prefix_len);
    if (target_le) std::memcpy(bytes + 64, target_le, 32);
    check(clEnqueueWriteBuffer(queue, params, CL_TRUE, 0, sizeof(bytes), bytes, 0, nullptr, nullptr),
          "clEnqueueWriteBuffer (NexaPoW params)");
}

}

uint32_t NexaPowOpenclSearcher::search(const uint8_t commitment[32], const uint8_t* prefix, size_t prefix_len, size_t nonce_size,
                                       uint64_t base, uint32_t count, const uint8_t target_le[32],
                                       std::vector<uint64_t>& candidates) {
    Impl& d = *impl_;
    if (count == 0) return 0;
    validate_gpu_search_range(base, count);
    write_params(d.queue, d.params, commitment, prefix, prefix_len, nonce_size, target_le);
    std::vector<cl_uint> results(kNexaPowResultSlots + 2, 0);
    results[kNexaPowResultSlots + 1] = kNexaPowResultsCanary;
    const size_t results_bytes = results.size() * sizeof(cl_uint);
    check(clEnqueueWriteBuffer(d.queue, d.results, CL_TRUE, 0, results_bytes, results.data(), 0, nullptr, nullptr),
          "clEnqueueWriteBuffer (NexaPoW results)");
    cl_ulong base_arg = base;
    cl_uint count_arg = count;
    check(clSetKernelArg(d.search_kernel, 0, sizeof(cl_mem), &d.results), "clSetKernelArg (results)");
    check(clSetKernelArg(d.search_kernel, 1, sizeof(cl_mem), &d.params), "clSetKernelArg (params)");
    check(clSetKernelArg(d.search_kernel, 2, sizeof(cl_mem), &d.table), "clSetKernelArg (table)");
    check(clSetKernelArg(d.search_kernel, 3, sizeof(cl_ulong), &base_arg), "clSetKernelArg (base)");
    check(clSetKernelArg(d.search_kernel, 4, sizeof(cl_uint), &count_arg), "clSetKernelArg (count)");
    size_t global = count;
    check(clEnqueueNDRangeKernel(d.queue, d.search_kernel, 1, nullptr, &global, nullptr, 0, nullptr, nullptr),
          "clEnqueueNDRangeKernel (nexapow_search)");
    check(clEnqueueReadBuffer(d.queue, d.results, CL_TRUE, 0, results_bytes, results.data(), 0, nullptr, nullptr),
          "clEnqueueReadBuffer (NexaPoW results)");
    if (results[kNexaPowResultSlots + 1] != kNexaPowResultsCanary)
        throw std::runtime_error("NexaPoW OpenCL: results buffer canary overwritten (kernel memory fault)");
    for (unsigned slot = 0; slot < kNexaPowResultSlots; ++slot) {
        const uint64_t value = results[1 + slot];
        if (value == 0) continue;
        const uint64_t gid = value - 1;
        if (gid < count && gid % kNexaPowResultSlots == slot) candidates.push_back(base + gid);
    }
    return results[0];
}

void NexaPowOpenclSearcher::debug(DebugOp op, std::vector<uint64_t>& io, const uint8_t commitment[32], const uint8_t* prefix,
                                  size_t prefix_len, size_t nonce_size) {
    Impl& d = *impl_;
    if (io.empty() || io.size() % 16 != 0) throw std::runtime_error("NexaPoW debug: io must hold 16 limbs per item");
    const uint8_t zero_target[32] = {};
    write_params(d.queue, d.params, commitment, prefix, prefix_len, nonce_size, zero_target);
    cl_int err = CL_SUCCESS;
    cl_mem buffer = clCreateBuffer(d.context, CL_MEM_READ_WRITE | CL_MEM_COPY_HOST_PTR, io.size() * sizeof(cl_ulong), io.data(), &err);
    check(err, "clCreateBuffer (NexaPoW debug)");
    struct Guard {
        cl_mem mem;
        ~Guard() { clReleaseMemObject(mem); }
    } guard{buffer};
    cl_uint op_arg = static_cast<cl_uint>(op);
    cl_uint count_arg = static_cast<cl_uint>(io.size() / 16);
    check(clSetKernelArg(d.debug_kernel, 0, sizeof(cl_mem), &buffer), "clSetKernelArg (io)");
    check(clSetKernelArg(d.debug_kernel, 1, sizeof(cl_mem), &d.params), "clSetKernelArg (params)");
    check(clSetKernelArg(d.debug_kernel, 2, sizeof(cl_mem), &d.table), "clSetKernelArg (table)");
    check(clSetKernelArg(d.debug_kernel, 3, sizeof(cl_uint), &op_arg), "clSetKernelArg (op)");
    check(clSetKernelArg(d.debug_kernel, 4, sizeof(cl_uint), &count_arg), "clSetKernelArg (count)");
    size_t global = io.size() / 16;
    check(clEnqueueNDRangeKernel(d.queue, d.debug_kernel, 1, nullptr, &global, nullptr, 0, nullptr, nullptr),
          "clEnqueueNDRangeKernel (nexapow_debug)");
    check(clEnqueueReadBuffer(d.queue, buffer, CL_TRUE, 0, io.size() * sizeof(cl_ulong), io.data(), 0, nullptr, nullptr),
          "clEnqueueReadBuffer (NexaPoW debug)");
}

}
