#include "gpu/opencl/alephium_opencl.hpp"

#include <algorithm>
#include <cstring>
#include <stdexcept>

#include "crypto/alephium.hpp"
#include "gpu/opencl/alephium_kernel.hpp"
#include "gpu/opencl/device_queries.hpp"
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

struct AlephiumOpenclSearcher::Impl {
    cl_device_id device = nullptr;
    cl_context context = nullptr;
    cl_command_queue queue = nullptr;
    cl_program program = nullptr;
    cl_kernel search_kernel = nullptr;
    cl_kernel hash_kernel = nullptr;
    cl_mem message = nullptr;
    cl_mem target = nullptr;
    cl_mem results = nullptr;
    std::string name;
    std::vector<uint8_t> blob;
    cl_uint message_len = 0;
    cl_uint block_count = 0;

    ~Impl() {
        for (cl_mem mem : {message, target, results})
            if (mem) clReleaseMemObject(mem);
        if (search_kernel) clReleaseKernel(search_kernel);
        if (hash_kernel) clReleaseKernel(hash_kernel);
        if (program) clReleaseProgram(program);
        if (queue) clReleaseCommandQueue(queue);
        if (context) clReleaseContext(context);
    }

    void load_job(const uint8_t* header_blob, size_t blob_size) {
        if (!alephium_header_blob_valid(blob_size)) throw std::runtime_error("Alephium OpenCL: unsupported header blob size");
        if (blob.size() == blob_size && std::memcmp(blob.data(), header_blob, blob_size) == 0) return;
        const size_t length = kAlephiumNonceSize + blob_size;
        const size_t blocks = (length + 63) / 64;
        std::vector<uint8_t> bytes(blocks * 64, 0);
        std::memcpy(bytes.data() + kAlephiumNonceSize, header_blob, blob_size);
        std::vector<cl_uint> words(kAlephiumMaxBlocks * 16, 0);
        for (size_t i = 0; i < blocks * 16; ++i)
            words[i] = static_cast<cl_uint>(bytes[4 * i]) | static_cast<cl_uint>(bytes[4 * i + 1]) << 8 |
                       static_cast<cl_uint>(bytes[4 * i + 2]) << 16 | static_cast<cl_uint>(bytes[4 * i + 3]) << 24;
        check(clEnqueueWriteBuffer(queue, message, CL_TRUE, 0, words.size() * sizeof(cl_uint), words.data(), 0, nullptr, nullptr),
              "clEnqueueWriteBuffer (Alephium message)");
        blob.assign(header_blob, header_blob + blob_size);
        message_len = static_cast<cl_uint>(length);
        block_count = static_cast<cl_uint>(blocks);
    }
};

AlephiumOpenclSearcher::AlephiumOpenclSearcher(const GpuDeviceInfo& info) : impl_(new Impl()) {
    const auto platforms = opencl_detail::get_platforms();
    if (info.platform_index < 0 || static_cast<size_t>(info.platform_index) >= platforms.size())
        throw std::runtime_error("Alephium OpenCL: platform index out of range");
    const auto devices = opencl_detail::get_devices(platforms[static_cast<size_t>(info.platform_index)]);
    if (info.device_index < 0 || static_cast<size_t>(info.device_index) >= devices.size())
        throw std::runtime_error("Alephium OpenCL: device index out of range");
    Impl& d = *impl_;
    d.device = devices[static_cast<size_t>(info.device_index)];
    d.name = opencl_detail::device_string(d.device, CL_DEVICE_NAME);

    cl_int err = CL_SUCCESS;
    d.context = clCreateContext(nullptr, 1, &d.device, nullptr, nullptr, &err);
    check(err, "clCreateContext (Alephium)");
    d.queue = clCreateCommandQueue(d.context, d.device, 0, &err);
    check(err, "clCreateCommandQueue (Alephium)");
    const char* source = kAlephiumKernelSource;
    d.program = clCreateProgramWithSource(d.context, 1, &source, nullptr, &err);
    check(err, "clCreateProgramWithSource (Alephium)");
    err = clBuildProgram(d.program, 1, &d.device, nullptr, nullptr, nullptr);
    if (err != CL_SUCCESS)
        throw std::runtime_error("Alephium OpenCL kernel build failed (" + std::to_string(err) + "):\n" + build_log(d.program, d.device));
    d.search_kernel = clCreateKernel(d.program, "alephium_search", &err);
    check(err, "clCreateKernel (alephium_search)");
    d.hash_kernel = clCreateKernel(d.program, "alephium_hashes", &err);
    check(err, "clCreateKernel (alephium_hashes)");
    d.message = clCreateBuffer(d.context, CL_MEM_READ_ONLY, kAlephiumMaxBlocks * 16 * sizeof(cl_uint), nullptr, &err);
    check(err, "clCreateBuffer (Alephium message)");
    d.target = clCreateBuffer(d.context, CL_MEM_READ_ONLY, 4 * sizeof(cl_ulong), nullptr, &err);
    check(err, "clCreateBuffer (Alephium target)");
    d.results = clCreateBuffer(d.context, CL_MEM_READ_WRITE, (kAlephiumResultSlots + 2) * sizeof(cl_uint), nullptr, &err);
    check(err, "clCreateBuffer (Alephium results)");
}

AlephiumOpenclSearcher::~AlephiumOpenclSearcher() = default;

const std::string& AlephiumOpenclSearcher::device_name() const { return impl_->name; }
void* AlephiumOpenclSearcher::native_device_handle() const { return impl_->device; }

uint32_t AlephiumOpenclSearcher::search(const uint8_t* header_blob, size_t blob_size, unsigned chain, const uint8_t target_be[32],
                                        uint64_t base, uint32_t count, std::vector<uint64_t>& candidates) {
    Impl& d = *impl_;
    if (count == 0) return 0;
    if (chain >= kAlephiumChains) throw std::runtime_error("Alephium OpenCL: chain index out of range");
    validate_gpu_search_range(base, count);
    d.load_job(header_blob, blob_size);
    cl_ulong target_words[4];
    for (int k = 0; k < 4; ++k) {
        uint64_t word = 0;
        for (int b = 0; b < 8; ++b) word = (word << 8) | target_be[8 * k + b];
        target_words[k] = word;
    }
    check(clEnqueueWriteBuffer(d.queue, d.target, CL_TRUE, 0, sizeof(target_words), target_words, 0, nullptr, nullptr),
          "clEnqueueWriteBuffer (Alephium target)");
    std::vector<cl_uint> results(kAlephiumResultSlots + 2, 0);
    results[kAlephiumResultSlots + 1] = kAlephiumResultsCanary;
    const size_t results_bytes = results.size() * sizeof(cl_uint);
    check(clEnqueueWriteBuffer(d.queue, d.results, CL_TRUE, 0, results_bytes, results.data(), 0, nullptr, nullptr),
          "clEnqueueWriteBuffer (Alephium results)");
    cl_ulong base_arg = base;
    cl_uint count_arg = count;
    cl_uint chain_arg = chain;
    check(clSetKernelArg(d.search_kernel, 0, sizeof(cl_mem), &d.results), "clSetKernelArg (results)");
    check(clSetKernelArg(d.search_kernel, 1, sizeof(cl_mem), &d.message), "clSetKernelArg (message)");
    check(clSetKernelArg(d.search_kernel, 2, sizeof(cl_uint), &d.message_len), "clSetKernelArg (length)");
    check(clSetKernelArg(d.search_kernel, 3, sizeof(cl_uint), &d.block_count), "clSetKernelArg (blocks)");
    check(clSetKernelArg(d.search_kernel, 4, sizeof(cl_mem), &d.target), "clSetKernelArg (target)");
    check(clSetKernelArg(d.search_kernel, 5, sizeof(cl_uint), &chain_arg), "clSetKernelArg (chain)");
    check(clSetKernelArg(d.search_kernel, 6, sizeof(cl_ulong), &base_arg), "clSetKernelArg (base)");
    check(clSetKernelArg(d.search_kernel, 7, sizeof(cl_uint), &count_arg), "clSetKernelArg (count)");
    size_t global = count;
    check(clEnqueueNDRangeKernel(d.queue, d.search_kernel, 1, nullptr, &global, nullptr, 0, nullptr, nullptr),
          "clEnqueueNDRangeKernel (alephium_search)");
    check(clEnqueueReadBuffer(d.queue, d.results, CL_TRUE, 0, results_bytes, results.data(), 0, nullptr, nullptr),
          "clEnqueueReadBuffer (Alephium results)");
    if (results[kAlephiumResultSlots + 1] != kAlephiumResultsCanary)
        throw std::runtime_error("Alephium OpenCL: results buffer canary overwritten (kernel memory fault)");
    for (unsigned slot = 0; slot < kAlephiumResultSlots; ++slot) {
        const uint64_t value = results[1 + slot];
        if (value == 0) continue;
        const uint64_t gid = value - 1;
        if (gid < count && gid % kAlephiumResultSlots == slot) candidates.push_back(base + gid);
    }
    return results[0];
}

void AlephiumOpenclSearcher::hashes(const uint8_t* header_blob, size_t blob_size, uint64_t base, uint32_t count,
                                    std::vector<uint8_t>& out) {
    Impl& d = *impl_;
    out.clear();
    if (count == 0) return;
    validate_gpu_search_range(base, count);
    d.load_job(header_blob, blob_size);
    cl_int err = CL_SUCCESS;
    cl_mem buffer = clCreateBuffer(d.context, CL_MEM_WRITE_ONLY, static_cast<size_t>(count) * 32, nullptr, &err);
    check(err, "clCreateBuffer (Alephium hashes)");
    struct Guard {
        cl_mem mem;
        ~Guard() { clReleaseMemObject(mem); }
    } guard{buffer};
    cl_ulong base_arg = base;
    cl_uint count_arg = count;
    check(clSetKernelArg(d.hash_kernel, 0, sizeof(cl_mem), &buffer), "clSetKernelArg (out)");
    check(clSetKernelArg(d.hash_kernel, 1, sizeof(cl_mem), &d.message), "clSetKernelArg (message)");
    check(clSetKernelArg(d.hash_kernel, 2, sizeof(cl_uint), &d.message_len), "clSetKernelArg (length)");
    check(clSetKernelArg(d.hash_kernel, 3, sizeof(cl_uint), &d.block_count), "clSetKernelArg (blocks)");
    check(clSetKernelArg(d.hash_kernel, 4, sizeof(cl_ulong), &base_arg), "clSetKernelArg (base)");
    check(clSetKernelArg(d.hash_kernel, 5, sizeof(cl_uint), &count_arg), "clSetKernelArg (count)");
    size_t global = count;
    check(clEnqueueNDRangeKernel(d.queue, d.hash_kernel, 1, nullptr, &global, nullptr, 0, nullptr, nullptr),
          "clEnqueueNDRangeKernel (alephium_hashes)");
    out.resize(static_cast<size_t>(count) * 32);
    check(clEnqueueReadBuffer(d.queue, buffer, CL_TRUE, 0, out.size(), out.data(), 0, nullptr, nullptr),
          "clEnqueueReadBuffer (Alephium hashes)");
}

}
