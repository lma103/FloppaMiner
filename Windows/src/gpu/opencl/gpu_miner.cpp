#include "gpu_miner.hpp"
#include "device_queries.hpp"

#include <algorithm>
#include <cstddef>
#include <cstring>
#include <stdexcept>
#include <string>

#include "crypto/ethash_cache.hpp"
#include "crypto/etchash.hpp"
#include "kernel_source.hpp"
#include "gpu/progpow_codegen.hpp"
#include "gpu/search_validation.hpp"

namespace floppa {
namespace {

struct RawSearchResult {
    uint32_t gid;
    uint32_t mix[8];
};
struct RawSearchResults {
    RawSearchResult results[kMaxSearchResults];
    uint32_t count;
    uint32_t canary;
};

void check(cl_int err, const char* what) {
    if (err != CL_SUCCESS)
        throw std::runtime_error(std::string(what) + " failed with OpenCL error code " + std::to_string(err));
}

std::vector<cl_platform_id> get_platforms() {
    return opencl_detail::get_platforms();
}

std::vector<cl_device_id> get_devices(cl_platform_id platform) {
    return opencl_detail::get_devices(platform);
}

std::string get_device_name(cl_device_id device) {
    return opencl_detail::device_string(device, CL_DEVICE_NAME);
}

uint64_t big_endian_hi64(const Hash256& h) {
    uint64_t v = 0;
    for (int i = 0; i < 8; ++i) v = (v << 8) | static_cast<uint64_t>(h.bytes[i]);
    return v;
}

const uint32_t kZeroWord = 0;

struct ProgramGuard {
    cl_program value;
    explicit ProgramGuard(cl_program program) : value(program) {}
    ProgramGuard(const ProgramGuard&) = delete;
    ProgramGuard& operator=(const ProgramGuard&) = delete;
    ~ProgramGuard() { if (value) clReleaseProgram(value); }
    cl_program release() { const cl_program result = value; value = nullptr; return result; }
};

}

GpuMiner::GpuMiner(const GpuDeviceInfo& device) {
    const auto platforms = get_platforms();
    if (device.platform_index < 0 || static_cast<size_t>(device.platform_index) >= platforms.size())
        throw std::runtime_error("GpuMiner: OpenCL platform index out of range");
    const auto devices = get_devices(platforms[static_cast<size_t>(device.platform_index)]);
    if (device.device_index < 0 || static_cast<size_t>(device.device_index) >= devices.size())
        throw std::runtime_error("GpuMiner: OpenCL device index out of range");

    device_ = devices[static_cast<size_t>(device.device_index)];
    device_name_ = get_device_name(device_);

    try {
    cl_int err = CL_SUCCESS;
    context_ = clCreateContext(nullptr, 1, &device_, nullptr, nullptr, &err);
    check(err, "clCreateContext");
    queue_ = clCreateCommandQueue(context_, device_, 0, &err);
    check(err, "clCreateCommandQueue");

    header_buf_ = clCreateBuffer(context_, CL_MEM_READ_ONLY, 32, nullptr, &err);
    check(err, "clCreateBuffer (header)");
    results_buf_ = clCreateBuffer(context_, CL_MEM_READ_WRITE, sizeof(RawSearchResults), nullptr, &err);
    check(err, "clCreateBuffer (results)");
    const uint32_t canary = kSearchResultsCanary;
    check(clEnqueueWriteBuffer(queue_, results_buf_, CL_TRUE, offsetof(RawSearchResults, canary), sizeof(canary),
                               &canary, 0, nullptr, nullptr),
          "clEnqueueWriteBuffer (results canary)");
    } catch (...) {
        if (results_buf_) clReleaseMemObject(results_buf_);
        if (header_buf_) clReleaseMemObject(header_buf_);
        if (queue_) clReleaseCommandQueue(queue_);
        if (context_) clReleaseContext(context_);
        throw;
    }
}

GpuMiner::~GpuMiner() {
    if (precompile_thread_.joinable()) precompile_thread_.join();
    if (precompiled_program_) clReleaseProgram(precompiled_program_);

    if (kernel_) clReleaseKernel(kernel_);
    if (program_) clReleaseProgram(program_);
    if (results_buf_) clReleaseMemObject(results_buf_);
    if (header_buf_) clReleaseMemObject(header_buf_);
    if (queue_) clReleaseCommandQueue(queue_);
    if (context_) clReleaseContext(context_);
}

void GpuMiner::set_epoch(const EpochContext& epoch_context) {
    if (epoch_context.epoch_number == epoch_number_ && epoch_context.seed_epoch_number == seed_epoch_number_ &&
        epoch_context.full_dataset_num_items == static_cast<int>(dag_.full_dataset_num_items)) return;
    const int dataset_parents = is_progpow(algo_) ? kFullDatasetItemParents : kEthashDatasetParents;

    dag_ = GpuDag{};
    epoch_number_ = -1;
    seed_epoch_number_ = -1;
    dag_ = build_gpu_dag(context_, queue_, device_, epoch_context, dataset_parents);
    epoch_number_ = epoch_context.epoch_number;
    seed_epoch_number_ = epoch_context.seed_epoch_number;
}

cl_program GpuMiner::build_search_program(uint64_t period_seed) const {
    std::string source = opencl_search_kernel_preamble();
    source += generate_progpow_loop_program(period_seed);

    const char* source_ptr = source.c_str();
    cl_int err = CL_SUCCESS;
    cl_program program = clCreateProgramWithSource(context_, 1, &source_ptr, nullptr, &err);
    check(err, "clCreateProgramWithSource (search)");
    ProgramGuard program_guard(program);

    const char* build_options = algo_ == Algo::FiroPow      ? "-D FLOPPA_FIROPOW=1"
                                : algo_ == Algo::EvrProgPow ? "-D FLOPPA_EVRPROGPOW=1"
                                                            : nullptr;
    err = clBuildProgram(program, 1, &device_, build_options, nullptr, nullptr);
    if (err != CL_SUCCESS) {
        size_t log_size = 0;
        clGetProgramBuildInfo(program, device_, CL_PROGRAM_BUILD_LOG, 0, nullptr, &log_size);
        std::string log(log_size, '\0');
        if (log_size > 0)
            clGetProgramBuildInfo(program, device_, CL_PROGRAM_BUILD_LOG, log_size, log.data(), nullptr);
        throw std::runtime_error("Search kernel build failed for period " + std::to_string(period_seed) + ": " + log);
    }
    return program_guard.release();
}

void GpuMiner::adopt_search_program(cl_program program, uint64_t period_seed) {
    cl_int err = CL_SUCCESS;
    cl_kernel kernel = clCreateKernel(program, "progpow_search", &err);
    if (err != CL_SUCCESS) {
        clReleaseProgram(program);
        check(err, "clCreateKernel (progpow_search)");
    }

    if (kernel_) clReleaseKernel(kernel_);
    if (program_) clReleaseProgram(program_);
    program_ = program;
    kernel_ = kernel;
    period_seed_ = period_seed;
}

void GpuMiner::set_period(uint64_t period_seed) {
    if (!is_progpow(algo_)) throw std::logic_error("Etchash does not have ProgPoW periods");
    if (period_seed == period_seed_) return;

    if (precompile_thread_.joinable()) precompile_thread_.join();

    cl_program precompiled = nullptr;
    {
        std::lock_guard<std::mutex> lock(precompile_mutex_);
        if (precompiled_program_) {
            if (precompiled_period_ == period_seed) {
                precompiled = precompiled_program_;
            } else {
                clReleaseProgram(precompiled_program_);
            }
            precompiled_program_ = nullptr;
        }
    }

    if (precompiled) {
        adopt_search_program(precompiled, period_seed);
        return;
    }
    adopt_search_program(build_search_program(period_seed), period_seed);
}

void GpuMiner::precompile_period(uint64_t period_seed) {
    if (!is_progpow(algo_)) return;
    if (period_seed == period_seed_) return;
    if (precompile_thread_.joinable()) precompile_thread_.join();
    {
        std::lock_guard<std::mutex> lock(precompile_mutex_);
        if (precompiled_program_ && precompiled_period_ == period_seed) return;
    }
    try {
        precompile_thread_ = std::thread([this, period_seed] {
            try {
                ProgramGuard program(build_search_program(period_seed));
                std::lock_guard<std::mutex> lock(precompile_mutex_);
                if (precompiled_program_) clReleaseProgram(precompiled_program_);
                precompiled_program_ = program.release();
                precompiled_period_ = period_seed;
            } catch (...) {
            }
        });
    } catch (...) {
    }
}

void GpuMiner::compile_etchash_search_kernel() {
    const std::string source = opencl_etchash_search_kernel_source();
    const char* source_ptr = source.c_str();
    cl_int err = CL_SUCCESS;
    cl_program program = clCreateProgramWithSource(context_, 1, &source_ptr, nullptr, &err);
    check(err, "clCreateProgramWithSource (etchash search)");
    ProgramGuard program_guard(program);

    err = clBuildProgram(program, 1, &device_, nullptr, nullptr, nullptr);
    if (err != CL_SUCCESS) {
        size_t log_size = 0;
        clGetProgramBuildInfo(program, device_, CL_PROGRAM_BUILD_LOG, 0, nullptr, &log_size);
        std::string log(log_size, '\0');
        if (log_size > 0)
            clGetProgramBuildInfo(program, device_, CL_PROGRAM_BUILD_LOG, log_size, log.data(), nullptr);
        throw std::runtime_error("Etchash search kernel build failed: " + log);
    }

    cl_kernel kernel = clCreateKernel(program, "etchash_search", &err);
    if (err != CL_SUCCESS) {
        check(err, "clCreateKernel (etchash_search)");
    }

    if (kernel_) clReleaseKernel(kernel_);
    if (program_) clReleaseProgram(program_);
    program_ = program_guard.release();
    kernel_ = kernel;
}

void GpuMiner::set_algo(Algo algo) {
    const bool changed = algo != algo_ || !algo_selected_;
    if (changed && precompile_thread_.joinable()) precompile_thread_.join();
    algo_ = algo;
    algo_selected_ = true;
    if (!changed) {
        if (algo == Algo::Etchash && !etchash_kernel_ready_) {
            compile_etchash_search_kernel();
            etchash_kernel_ready_ = true;
        }
        return;
    }

    dag_ = GpuDag{};
    epoch_number_ = -1;
    seed_epoch_number_ = -1;

    if (precompile_thread_.joinable()) precompile_thread_.join();
    {
        std::lock_guard<std::mutex> lock(precompile_mutex_);
        if (precompiled_program_) {
            clReleaseProgram(precompiled_program_);
            precompiled_program_ = nullptr;
        }
        precompiled_period_ = ~0ull;
    }
    if (kernel_) clReleaseKernel(kernel_);
    if (program_) clReleaseProgram(program_);
    kernel_ = nullptr;
    program_ = nullptr;
    period_seed_ = ~0ull;
    etchash_kernel_ready_ = false;

    if (algo != Algo::Etchash) return;
    compile_etchash_search_kernel();
    etchash_kernel_ready_ = true;
}

std::vector<uint32_t> GpuMiner::read_dag_words(uint64_t word_offset, size_t count) const {
    if (dag_.buffer == nullptr) throw std::runtime_error("GpuMiner::read_dag_words called before set_epoch()");
    validate_gpu_read_range(dag_.size_bytes, word_offset, count);
    if (count == 0) return {};
    std::vector<uint32_t> out(count);
    check(clEnqueueReadBuffer(queue_, dag_.buffer, CL_TRUE, static_cast<size_t>(word_offset) * sizeof(uint32_t),
                               count * sizeof(uint32_t), out.data(), 0, nullptr, nullptr),
          "clEnqueueReadBuffer (read_dag_words)");
    return out;
}

std::vector<GpuSearchResult> GpuMiner::search(const Hash256& header_hash, const Hash256& boundary,
                                               uint64_t start_nonce, uint64_t batch_size) {
    if (!kernel_) throw std::runtime_error("GpuMiner::search called before set_period()/set_algo()");
    if (dag_.buffer == nullptr) throw std::runtime_error("GpuMiner::search called before set_epoch()");
    validate_gpu_search_range(start_nonce, batch_size);
    if (is_progpow(algo_) && batch_size % kProgpowGroupSize != 0)
        throw std::runtime_error("GpuMiner::search: batch_size must be a multiple of kProgpowGroupSize (" +
                                  std::to_string(kProgpowGroupSize) +
                                  ") -- the cooperative kernel needs a full lane-group per work-group");

    check(clEnqueueWriteBuffer(queue_, header_buf_, CL_TRUE, 0, 32, header_hash.bytes, 0, nullptr, nullptr),
          "clEnqueueWriteBuffer (header)");

    const size_t count_offset = offsetof(RawSearchResults, count);
    check(clEnqueueWriteBuffer(queue_, results_buf_, CL_FALSE, count_offset, sizeof(kZeroWord), &kZeroWord, 0, nullptr,
                               nullptr),
          "clEnqueueWriteBuffer (results.count reset)");

    const cl_ulong boundary_hi64 = big_endian_hi64(boundary);
    cl_mem dag_buffer = dag_.buffer;
    uint32_t dag_num_items = dag_.num_items_2048;

    check(clSetKernelArg(kernel_, 0, sizeof(cl_mem), &results_buf_), "clSetKernelArg(0, results)");
    check(clSetKernelArg(kernel_, 1, sizeof(cl_mem), &header_buf_), "clSetKernelArg(1, header)");
    check(clSetKernelArg(kernel_, 2, sizeof(cl_mem), &dag_buffer), "clSetKernelArg(2, dag)");
    check(clSetKernelArg(kernel_, 3, sizeof(uint32_t), &dag_num_items), "clSetKernelArg(3, dag_num_items)");
    check(clSetKernelArg(kernel_, 4, sizeof(cl_ulong), &start_nonce), "clSetKernelArg(4, start_nonce)");
    check(clSetKernelArg(kernel_, 5, sizeof(cl_ulong), &boundary_hi64), "clSetKernelArg(5, boundary_hi64)");
    if (algo_ == Algo::Etchash) {
        uint32_t full_dataset_num_items = dag_.full_dataset_num_items;
        check(clSetKernelArg(kernel_, 6, sizeof(uint32_t), &full_dataset_num_items),
              "clSetKernelArg(6, full_dataset_num_items)");
    }

    size_t global_size = static_cast<size_t>(batch_size);
    if (is_progpow(algo_)) {
        size_t local_size = static_cast<size_t>(kProgpowGroupSize);
        check(clEnqueueNDRangeKernel(queue_, kernel_, 1, nullptr, &global_size, &local_size, 0, nullptr, nullptr),
              "clEnqueueNDRangeKernel (progpow_search)");
    } else {
        check(clEnqueueNDRangeKernel(queue_, kernel_, 1, nullptr, &global_size, nullptr, 0, nullptr, nullptr),
              "clEnqueueNDRangeKernel (etchash_search)");
    }

    struct {
        uint32_t count;
        uint32_t canary;
    } tail{};
    static_assert(offsetof(RawSearchResults, canary) == offsetof(RawSearchResults, count) + sizeof(uint32_t),
                  "count and canary must be adjacent for the combined tail readback below");
    check(clEnqueueReadBuffer(queue_, results_buf_, CL_TRUE, offsetof(RawSearchResults, count), sizeof(tail), &tail, 0,
                              nullptr, nullptr),
          "clEnqueueReadBuffer (results tail)");

    if (tail.canary != kSearchResultsCanary)
        throw std::runtime_error("GPU results-buffer canary overwritten -- device-side memory corruption, "
                                 "discarding this batch's results");

    warn_if_search_results_overflowed(tail.count);
    std::vector<GpuSearchResult> out;
    const uint32_t found = (std::min)(tail.count, kMaxSearchResults);
    if (found == 0) return out;

    std::vector<RawSearchResult> raw(found);
    check(clEnqueueReadBuffer(queue_, results_buf_, CL_TRUE, 0, found * sizeof(RawSearchResult), raw.data(), 0,
                              nullptr, nullptr),
          "clEnqueueReadBuffer (results)");

    out.reserve(found);
    for (uint32_t i = 0; i < found; ++i) {
        if (raw[i].gid >= batch_size)
            throw std::runtime_error("GPU returned a candidate outside the dispatched nonce range");
        GpuSearchResult r;
        r.nonce = start_nonce + raw[i].gid;
        std::memcpy(r.mix_hash.words32, raw[i].mix, sizeof(r.mix_hash.words32));
        out.push_back(r);
    }
    return out;
}

}
