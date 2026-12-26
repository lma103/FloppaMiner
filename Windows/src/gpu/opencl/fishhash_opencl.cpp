#include "gpu/opencl/fishhash_opencl.hpp"

#include <algorithm>
#include <chrono>
#include <cstring>
#include <stdexcept>

#include "crypto/blake3.hpp"
#include "gpu/gpu_batch_policy.hpp"
#include "gpu/opencl/device_queries.hpp"
#include "gpu/search_validation.hpp"
#include "gpu/opencl/fishhash_kernel.hpp"
#include "util/cancellation.hpp"

namespace floppa {
namespace {

using opencl_detail::check;

constexpr uint32_t kDatasetChunk = 1u << 17;
constexpr uint64_t kVramReserveBytes = 256ull << 20;

std::string build_log(cl_program program, cl_device_id device) {
    size_t size = 0;
    clGetProgramBuildInfo(program, device, CL_PROGRAM_BUILD_LOG, 0, nullptr, &size);
    std::string log(size, '\0');
    if (size) clGetProgramBuildInfo(program, device, CL_PROGRAM_BUILD_LOG, size, log.data(), nullptr);
    return log;
}

uint32_t load_le32(const uint8_t* p) {
    return static_cast<uint32_t>(p[0]) | static_cast<uint32_t>(p[1]) << 8 | static_cast<uint32_t>(p[2]) << 16 |
           static_cast<uint32_t>(p[3]) << 24;
}

}

struct FishHashOpenclSearcher::Impl {
    cl_device_id device = nullptr;
    cl_context context = nullptr;
    cl_command_queue queue = nullptr;
    cl_program program = nullptr;
    cl_kernel dataset_kernel = nullptr;
    cl_kernel search_kernel = nullptr;
    cl_mem dataset = nullptr;
    cl_mem params = nullptr;
    cl_mem results = nullptr;
    bool ready = false;
    std::string name;
    uint64_t global_mem = 0;
    uint64_t max_alloc = 0;
    double dataset_seconds = 0.0;

    ~Impl() {
        if (dataset) clReleaseMemObject(dataset);
        if (params) clReleaseMemObject(params);
        if (results) clReleaseMemObject(results);
        if (dataset_kernel) clReleaseKernel(dataset_kernel);
        if (search_kernel) clReleaseKernel(search_kernel);
        if (program) clReleaseProgram(program);
        if (queue) clReleaseCommandQueue(queue);
        if (context) clReleaseContext(context);
    }
};

FishHashOpenclSearcher::FishHashOpenclSearcher(const GpuDeviceInfo& info) : impl_(new Impl()) {
    const auto platforms = opencl_detail::get_platforms();
    if (info.platform_index < 0 || static_cast<size_t>(info.platform_index) >= platforms.size())
        throw std::runtime_error("FishHash OpenCL: platform index out of range");
    const auto devices = opencl_detail::get_devices(platforms[static_cast<size_t>(info.platform_index)]);
    if (info.device_index < 0 || static_cast<size_t>(info.device_index) >= devices.size())
        throw std::runtime_error("FishHash OpenCL: device index out of range");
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
    check(err, "clCreateContext (FishHash)");
    d.queue = clCreateCommandQueue(d.context, d.device, 0, &err);
    check(err, "clCreateCommandQueue (FishHash)");
    const char* source = kFishHashKernelSource;
    d.program = clCreateProgramWithSource(d.context, 1, &source, nullptr, &err);
    check(err, "clCreateProgramWithSource (FishHash)");
    err = clBuildProgram(d.program, 1, &d.device, nullptr, nullptr, nullptr);
    if (err != CL_SUCCESS)
        throw std::runtime_error("FishHash OpenCL kernel build failed (" + std::to_string(err) + "):\n" + build_log(d.program, d.device));
    d.dataset_kernel = clCreateKernel(d.program, "fishhash_dataset", &err);
    check(err, "clCreateKernel (fishhash_dataset)");
    d.search_kernel = clCreateKernel(d.program, "fishhash_search", &err);
    check(err, "clCreateKernel (fishhash_search)");
    d.params = clCreateBuffer(d.context, CL_MEM_READ_ONLY, 32 * sizeof(cl_uint), nullptr, &err);
    check(err, "clCreateBuffer (FishHash params)");
    d.results = clCreateBuffer(d.context, CL_MEM_READ_WRITE, (kFishHashResultSlots + 2) * sizeof(cl_uint), nullptr, &err);
    check(err, "clCreateBuffer (FishHash results)");
}

FishHashOpenclSearcher::~FishHashOpenclSearcher() = default;

const std::string& FishHashOpenclSearcher::device_name() const { return impl_->name; }
uint64_t FishHashOpenclSearcher::global_memory_bytes() const { return impl_->global_mem; }
uint64_t FishHashOpenclSearcher::max_allocation_bytes() const { return impl_->max_alloc; }
void* FishHashOpenclSearcher::native_device_handle() const { return impl_->device; }
bool FishHashOpenclSearcher::ready() const { return impl_->ready; }
double FishHashOpenclSearcher::last_dataset_build_seconds() const { return impl_->dataset_seconds; }

bool FishHashOpenclSearcher::prepare(const FishHashContext& light, const std::atomic<bool>& stop) {
    Impl& d = *impl_;
    if (d.ready) return true;
    const uint64_t cache_bytes = static_cast<uint64_t>(kFishHashLightCacheItems) * 64ull;
    const uint64_t bytes = dataset_bytes();
    if (bytes > d.max_alloc)
        throw std::runtime_error("FishHash dataset needs a " + std::to_string(bytes >> 20) +
                                 " MiB allocation; this device allows " + std::to_string(d.max_alloc >> 20) + " MiB");
    if (bytes + cache_bytes + kVramReserveBytes > d.global_mem)
        throw std::runtime_error("FishHash dataset (" + std::to_string(bytes >> 20) + " MiB) does not fit in " +
                                 std::to_string(d.global_mem >> 20) + " MiB of device memory");
    cl_int err = CL_SUCCESS;
    if (!d.dataset) {
        d.dataset = clCreateBuffer(d.context, CL_MEM_READ_WRITE, static_cast<size_t>(bytes), nullptr, &err);
        check(err, "clCreateBuffer (FishHash dataset)");
    }
    cl_mem cache = clCreateBuffer(d.context, CL_MEM_READ_ONLY | CL_MEM_COPY_HOST_PTR, static_cast<size_t>(cache_bytes),
                                  const_cast<Hash512*>(light.light_cache()), &err);
    check(err, "clCreateBuffer (FishHash light cache)");
    struct CacheGuard {
        cl_mem mem;
        ~CacheGuard() { clReleaseMemObject(mem); }
    } cache_guard{cache};

    const auto started = std::chrono::steady_clock::now();
    check(clSetKernelArg(d.dataset_kernel, 0, sizeof(cl_mem), &d.dataset), "clSetKernelArg (dataset)");
    check(clSetKernelArg(d.dataset_kernel, 1, sizeof(cl_mem), &cache), "clSetKernelArg (cache)");
    for (uint32_t start = 0; start < kFishHashDatasetItems;) {
        if (stop.load(std::memory_order_relaxed) || cancellation_requested()) return false;
        const uint32_t count = (std::min)(kDatasetChunk, kFishHashDatasetItems - start);
        cl_uint start_arg = start;
        cl_uint count_arg = count;
        check(clSetKernelArg(d.dataset_kernel, 2, sizeof(cl_uint), &start_arg), "clSetKernelArg (start)");
        check(clSetKernelArg(d.dataset_kernel, 3, sizeof(cl_uint), &count_arg), "clSetKernelArg (count)");
        size_t global = aligned_global_size(count);
        check(clEnqueueNDRangeKernel(d.queue, d.dataset_kernel, 1, nullptr, &global, nullptr, 0, nullptr, nullptr),
              "clEnqueueNDRangeKernel (fishhash_dataset)");
        check(clFinish(d.queue), "clFinish (fishhash_dataset)");
        start += count;
    }
    d.dataset_seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - started).count();
    d.ready = true;
    return true;
}

uint32_t FishHashOpenclSearcher::search(const uint8_t header[kIronFishHeaderSize], uint64_t base_nonce, uint32_t count,
                                        const U256Be& target, std::vector<uint64_t>& candidates) {
    Impl& d = *impl_;
    if (!d.ready) throw std::runtime_error("FishHash OpenCL: search before the dataset was built");
    if (count == 0) return 0;
    validate_gpu_search_range(base_nonce, count);

    constexpr uint32_t kIv[8] = {0x6A09E667, 0xBB67AE85, 0x3C6EF372, 0xA54FF53A,
                                 0x510E527F, 0x9B05688C, 0x1F83D9AB, 0x5BE0CD19};
    uint32_t state[16];
    blake3_compress(kIv, header, 64, 0, 1, state);
    uint32_t cv[8];
    std::memcpy(cv, state, sizeof(cv));
    blake3_compress(cv, header + 64, 64, 0, 0, state);
    std::memcpy(cv, state, sizeof(cv));

    cl_uint params[32] = {};
    for (int i = 0; i < 8; ++i) params[i] = cv[i];
    uint8_t block[64] = {};
    std::memcpy(block, header + 128, kIronFishHeaderSize - 128);
    for (int i = 0; i < 16; ++i) params[8 + i] = load_le32(block + 4 * i);
    for (int limb = 0; limb < 4; ++limb) {
        uint64_t v = 0;
        for (int b = 0; b < 8; ++b) v = (v << 8) | target[static_cast<size_t>(24 - 8 * limb + b)];
        params[24 + 2 * limb] = static_cast<cl_uint>(v);
        params[25 + 2 * limb] = static_cast<cl_uint>(v >> 32);
    }

    std::vector<cl_uint> results(kFishHashResultSlots + 2, 0);
    results[kFishHashResultSlots + 1] = kFishHashResultsCanary;
    const size_t results_bytes = results.size() * sizeof(cl_uint);
    check(clEnqueueWriteBuffer(d.queue, d.params, CL_TRUE, 0, sizeof(params), params, 0, nullptr, nullptr),
          "clEnqueueWriteBuffer (FishHash params)");
    check(clEnqueueWriteBuffer(d.queue, d.results, CL_TRUE, 0, results_bytes, results.data(), 0, nullptr, nullptr),
          "clEnqueueWriteBuffer (FishHash results)");
    cl_ulong base_arg = base_nonce;
    cl_uint count_arg = count;
    check(clSetKernelArg(d.search_kernel, 0, sizeof(cl_mem), &d.results), "clSetKernelArg (results)");
    check(clSetKernelArg(d.search_kernel, 1, sizeof(cl_mem), &d.params), "clSetKernelArg (params)");
    check(clSetKernelArg(d.search_kernel, 2, sizeof(cl_mem), &d.dataset), "clSetKernelArg (dataset)");
    check(clSetKernelArg(d.search_kernel, 3, sizeof(cl_ulong), &base_arg), "clSetKernelArg (base nonce)");
    check(clSetKernelArg(d.search_kernel, 4, sizeof(cl_uint), &count_arg), "clSetKernelArg (count)");
    size_t global = count;
    check(clEnqueueNDRangeKernel(d.queue, d.search_kernel, 1, nullptr, &global, nullptr, 0, nullptr, nullptr),
          "clEnqueueNDRangeKernel (fishhash_search)");
    check(clEnqueueReadBuffer(d.queue, d.results, CL_TRUE, 0, results_bytes, results.data(), 0, nullptr, nullptr),
          "clEnqueueReadBuffer (FishHash results)");
    if (results[kFishHashResultSlots + 1] != kFishHashResultsCanary)
        throw std::runtime_error("FishHash OpenCL: results buffer canary overwritten (kernel memory fault)");
    for (unsigned slot = 0; slot < kFishHashResultSlots; ++slot) {
        const uint64_t value = results[1 + slot];
        if (value == 0) continue;
        const uint64_t gid = value - 1;
        if (gid < count && gid % kFishHashResultSlots == slot) candidates.push_back(base_nonce + gid);
    }
    return results[0];
}

void FishHashOpenclSearcher::read_item(uint32_t index, Hash1024& out) {
    Impl& d = *impl_;
    if (!d.ready || index >= kFishHashDatasetItems) throw std::runtime_error("FishHash OpenCL: item index out of range");
    check(clEnqueueReadBuffer(d.queue, d.dataset, CL_TRUE, static_cast<size_t>(index) * 128, 128, out.bytes, 0, nullptr, nullptr),
          "clEnqueueReadBuffer (FishHash item)");
}

}
