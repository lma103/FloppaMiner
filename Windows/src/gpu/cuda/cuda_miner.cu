#include "cuda_miner.hpp"

#include <cuda_runtime.h>
#include <nvrtc.h>

#include <algorithm>
#include <cstddef>
#include <cstring>
#include <stdexcept>
#include <string>

#if defined(_WIN32) && defined(FLOPPA_NVRTC_DLL_NAME)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

#include "crypto/ethash_cache.hpp"
#include "crypto/etchash.hpp"
#include "cuda_search_preamble.hpp"
#include "cuda_backend.hpp"
#include "cuda_search_types.hpp"
#include "etchash_search.hpp"
#include "gpu/progpow_codegen.hpp"
#include "gpu/search_validation.hpp"

namespace floppa {
namespace {

void check(cudaError_t err, const char* what) {
    if (err != cudaSuccess) throw std::runtime_error(std::string(what) + " failed: " + cudaGetErrorString(err));
}

void check_cu(CUresult err, const char* what) {
    if (err != CUDA_SUCCESS) {
        const char* msg = nullptr;
        cuGetErrorString(err, &msg);
        throw std::runtime_error(std::string(what) + " failed: " + (msg ? msg : "unknown CUDA driver error"));
    }
}

void check_nvrtc(nvrtcResult err, const char* what) {
    if (err != NVRTC_SUCCESS) throw std::runtime_error(std::string(what) + " failed: " + nvrtcGetErrorString(err));
}

uint64_t big_endian_hi64(const Hash256& h) {
    uint64_t v = 0;
    for (int i = 0; i < 8; ++i) v = (v << 8) | static_cast<uint64_t>(h.bytes[i]);
    return v;
}

}

void CudaMiner::CompiledModule::reset() {
    if (!module) {
        function = nullptr;
        device_index = -1;
        return;
    }
    int previous = -1;
    const bool saved = cudaGetDevice(&previous) == cudaSuccess;
    if (device_index >= 0) cudaSetDevice(device_index);
    cuModuleUnload(module);
    if (saved && previous >= 0 && previous != device_index) cudaSetDevice(previous);
    module = nullptr;
    function = nullptr;
    device_index = -1;
}

CudaMiner::CompiledModule::~CompiledModule() { reset(); }

CudaMiner::CompiledModule::CompiledModule(CompiledModule&& other) noexcept
    : module(other.module), function(other.function), device_index(other.device_index) {
    other.module = nullptr;
    other.function = nullptr;
    other.device_index = -1;
}

CudaMiner::CompiledModule& CudaMiner::CompiledModule::operator=(CompiledModule&& other) noexcept {
    if (this != &other) {
        reset();
        module = other.module;
        function = other.function;
        device_index = other.device_index;
        other.module = nullptr;
        other.function = nullptr;
        other.device_index = -1;
    }
    return *this;
}

CudaMiner::CudaMiner(const GpuDeviceInfo& device) : device_index_(device.device_index) {
    check(cudaSetDevice(device_index_), "cudaSetDevice");

    if (cudaSetDeviceFlags(cudaDeviceScheduleBlockingSync) != cudaSuccess) {
        cudaGetLastError();
    }

    check_cu(cuInit(0), "cuInit");

    cudaDeviceProp props{};
    check(cudaGetDeviceProperties(&props, device_index_), "cudaGetDeviceProperties");
    device_name_ = props.name;

    try {
    check(cudaMalloc(&header_buf_, 32), "cudaMalloc(header)");
    check(cudaMalloc(&results_buf_, sizeof(CudaSearchResults)), "cudaMalloc(results)");
    const uint32_t canary = kSearchResultsCanary;
    check(cudaMemcpy(static_cast<char*>(results_buf_) + offsetof(CudaSearchResults, canary), &canary, sizeof(canary),
                     cudaMemcpyHostToDevice),
          "cudaMemcpy(results canary)");
    } catch (...) {
        if (results_buf_) cudaFree(results_buf_);
        if (header_buf_) cudaFree(header_buf_);
        throw;
    }
}

CudaMiner::~CudaMiner() {
    if (precompile_thread_.joinable()) precompile_thread_.join();

    cudaSetDevice(device_index_);
    if (results_buf_) cudaFree(results_buf_);
    if (header_buf_) cudaFree(header_buf_);
}

void CudaMiner::set_epoch(const EpochContext& epoch_context) {
    if (epoch_context.epoch_number == epoch_number_ && epoch_context.seed_epoch_number == seed_epoch_number_ &&
        epoch_context.full_dataset_num_items == static_cast<int>(dag_.full_dataset_num_items)) return;
    const int dataset_parents = is_progpow(algo_) ? kFullDatasetItemParents : kEthashDatasetParents;

    dag_ = CudaDag{};
    epoch_number_ = -1;
    seed_epoch_number_ = -1;
    dag_ = build_cuda_dag(device_index_, epoch_context, dataset_parents);
    epoch_number_ = epoch_context.epoch_number;
    seed_epoch_number_ = epoch_context.seed_epoch_number;
}

void CudaMiner::set_algo(Algo algo) {
    if (!gpu_backend_has_kernel(GpuBackend::Cuda, algo))
        throw std::runtime_error("EvrProgPoW has no CUDA kernel; select an OpenCL device (--backend opencl)");
    if (algo == algo_) return;
    if (precompile_thread_.joinable()) precompile_thread_.join();
    dag_ = CudaDag{};
    epoch_number_ = -1;
    seed_epoch_number_ = -1;
    algo_ = algo;
    if (precompile_thread_.joinable()) precompile_thread_.join();
    {
        std::lock_guard<std::mutex> lock(precompile_mutex_);
        precompiled_module_.reset();
        precompiled_period_ = ~0ull;
    }
    live_module_.reset();
    period_seed_ = ~0ull;
}

namespace {

#if defined(FLOPPA_NVRTC_DLL_NAME)
#define FLOPPA_NVRTC_DLL_NAME_TEXT FLOPPA_NVRTC_DLL_NAME
#else
#define FLOPPA_NVRTC_DLL_NAME_TEXT "nvrtc64_*_0.dll"
#endif

void ensure_nvrtc_available() {
#if defined(_WIN32)
    static const bool available = []() {
#if defined(FLOPPA_NVRTC_DLL_NAME)
        static const HMODULE compiler = LoadLibraryA(FLOPPA_NVRTC_DLL_NAME);
        if (!compiler || !GetProcAddress(compiler, "nvrtcVersion")) return false;
#endif
        int major = 0, minor = 0;
        return nvrtcVersion(&major, &minor) == NVRTC_SUCCESS;
    }();
    if (!available) {
        throw std::runtime_error(
            "the CUDA runtime compiler (NVRTC) was not found. KawPow needs it to build its per-period search "
            "kernel. For safety this miner loads DLLs only from its own folder and System32, so installing the "
            "CUDA Toolkit is not enough: place " FLOPPA_NVRTC_DLL_NAME_TEXT " and nvrtc-builtins64_*.dll from "
            "the CUDA Toolkit next to floppaminer.exe (release packages already include them).");
    }
#endif
}

}

CudaMiner::CompiledModule CudaMiner::build_search_module(uint64_t period_seed) const {
    ensure_nvrtc_available();
    check(cudaSetDevice(device_index_), "cudaSetDevice (build_search_module)");

    std::string source = cuda_search_kernel_preamble();
    source += generate_progpow_loop_program(period_seed, ProgpowDialect::Cuda);

    nvrtcProgram prog = nullptr;
    check_nvrtc(nvrtcCreateProgram(&prog, source.c_str(), "progpow_search.cu", 0, nullptr, nullptr),
                "nvrtcCreateProgram");

    struct NvrtcProgramGuard {
        nvrtcProgram prog;
        ~NvrtcProgramGuard() {
            if (prog) nvrtcDestroyProgram(&prog);
        }
    } prog_guard{prog};

    cudaDeviceProp props{};
    check(cudaGetDeviceProperties(&props, device_index_), "cudaGetDeviceProperties (build_search_module)");
    int virtual_architecture = props.major * 10 + props.minor;
#if CUDART_VERSION >= 11020
    int architecture_count = 0;
    check_nvrtc(nvrtcGetNumSupportedArchs(&architecture_count), "nvrtcGetNumSupportedArchs");
    if (architecture_count <= 0 || architecture_count > 1024)
        throw std::runtime_error("NVRTC returned an invalid supported architecture count");
    std::vector<int> supported(static_cast<size_t>(architecture_count));
    check_nvrtc(nvrtcGetSupportedArchs(supported.data()), "nvrtcGetSupportedArchs");
    virtual_architecture = select_cuda_virtual_architecture(virtual_architecture, supported);
#endif
    const std::string arch_opt = "--gpu-architecture=compute_" + std::to_string(virtual_architecture);
    const char* opts[] = {arch_opt.c_str(), "-DFLOPPA_FIROPOW=1"};
    const int num_opts = algo_ == Algo::FiroPow ? 2 : 1;

    const nvrtcResult compile_result = nvrtcCompileProgram(prog, num_opts, opts);
    if (compile_result != NVRTC_SUCCESS) {
        size_t log_size = 0;
        nvrtcGetProgramLogSize(prog, &log_size);
        std::string log(log_size, '\0');
        if (log_size > 0) nvrtcGetProgramLog(prog, log.data());
        throw std::runtime_error("KawPow NVRTC compile failed (period " + std::to_string(period_seed) + "): " + log);
    }

    size_t ptx_size = 0;
    check_nvrtc(nvrtcGetPTXSize(prog, &ptx_size), "nvrtcGetPTXSize");
    std::string ptx(ptx_size, '\0');
    check_nvrtc(nvrtcGetPTX(prog, ptx.data()), "nvrtcGetPTX");

    CompiledModule result;
    check_cu(cuModuleLoadDataEx(&result.module, ptx.c_str(), 0, nullptr, nullptr), "cuModuleLoadDataEx");
    result.device_index = device_index_;
    const CUresult func_result = cuModuleGetFunction(&result.function, result.module, "progpow_search");
    if (func_result != CUDA_SUCCESS) {
        result.reset();
        check_cu(func_result, "cuModuleGetFunction(progpow_search)");
    }
    return result;
}

void CudaMiner::adopt_search_module(CompiledModule module, uint64_t period_seed) {
    live_module_ = std::move(module);
    period_seed_ = period_seed;
}

void CudaMiner::set_period(uint64_t period_seed) {
    if (!is_progpow(algo_)) throw std::logic_error("Etchash does not have ProgPoW periods");
    if (period_seed == period_seed_) return;

    if (precompile_thread_.joinable()) precompile_thread_.join();

    CompiledModule precompiled;
    bool have_precompiled = false;
    {
        std::lock_guard<std::mutex> lock(precompile_mutex_);
        if (precompiled_module_.function && precompiled_period_ == period_seed) {
            precompiled = std::move(precompiled_module_);
            have_precompiled = true;
        }
        precompiled_module_.reset();
        precompiled_period_ = ~0ull;
    }

    if (have_precompiled) {
        adopt_search_module(std::move(precompiled), period_seed);
        return;
    }
    adopt_search_module(build_search_module(period_seed), period_seed);
}

void CudaMiner::precompile_period(uint64_t period_seed) {
    if (!is_progpow(algo_)) return;
    if (period_seed == period_seed_) return;
    if (precompile_thread_.joinable()) precompile_thread_.join();
    {
        std::lock_guard<std::mutex> lock(precompile_mutex_);
        if (precompiled_module_.function && precompiled_period_ == period_seed) return;
    }
    try {
        precompile_thread_ = std::thread([this, period_seed] {
            try {
                CompiledModule built = build_search_module(period_seed);
                std::lock_guard<std::mutex> lock(precompile_mutex_);
                precompiled_module_ = std::move(built);
                precompiled_period_ = period_seed;
            } catch (...) {
            }
        });
    } catch (...) {
    }
}

std::vector<uint32_t> CudaMiner::read_dag_words(uint64_t word_offset, size_t count) const {
    return read_cuda_dag_words(dag_, word_offset, count);
}

std::vector<GpuSearchResult> CudaMiner::search(const Hash256& header_hash, const Hash256& boundary,
                                                uint64_t start_nonce, uint64_t batch_size) {
    if (dag_.buffer == nullptr) throw std::runtime_error("CudaMiner::search called before set_epoch()");
    validate_gpu_search_range(start_nonce, batch_size);
    if (is_progpow(algo_) && batch_size % kProgpowGroupSize != 0)
        throw std::runtime_error("CudaMiner::search: batch_size must be a multiple of kProgpowGroupSize (" +
                                  std::to_string(kProgpowGroupSize) +
                                  ") -- the cooperative kernel needs a full lane-group per block");
    if (is_progpow(algo_) && !live_module_.function)
        throw std::runtime_error("CudaMiner::search called before set_period()");

    check(cudaSetDevice(device_index_), "cudaSetDevice (search)");
    check(cudaMemcpy(header_buf_, header_hash.bytes, 32, cudaMemcpyHostToDevice), "cudaMemcpy(header)");

    const uint32_t zero = 0;
    check(cudaMemcpy(static_cast<char*>(results_buf_) + offsetof(CudaSearchResults, count), &zero, sizeof(zero),
                      cudaMemcpyHostToDevice),
          "cudaMemcpy(reset count)");

    uint64_t boundary_hi64 = big_endian_hi64(boundary);
    uint32_t dag_num_items_2048 = dag_.num_items_2048;

    if (is_progpow(algo_)) {
        void* out_ptr = results_buf_;
        void* header_ptr = header_buf_;
        void* dag_ptr = dag_.buffer;
        uint64_t start_nonce_arg = start_nonce;
        void* args[] = {&out_ptr, &header_ptr, &dag_ptr, &dag_num_items_2048, &start_nonce_arg, &boundary_hi64};

        const unsigned int blocks = static_cast<unsigned int>(batch_size / kProgpowGroupSize);
        check_cu(cuLaunchKernel(live_module_.function, blocks, 1, 1, kProgpowGroupSize, 1, 1, 0, nullptr, args,
                                 nullptr),
                 "cuLaunchKernel(progpow_search)");
        check(cudaDeviceSynchronize(), "cudaDeviceSynchronize (KawPow search)");
    } else {
        launch_etchash_search(batch_size, static_cast<CudaSearchResults*>(results_buf_),
                               static_cast<const uint32_t*>(header_buf_), static_cast<const uint32_t*>(dag_.buffer),
                               dag_num_items_2048, start_nonce, boundary_hi64, dag_.full_dataset_num_items);
    }

    struct {
        uint32_t count;
        uint32_t canary;
    } tail{};
    static_assert(offsetof(CudaSearchResults, canary) == offsetof(CudaSearchResults, count) + sizeof(uint32_t),
                  "count and canary must be adjacent for the combined tail readback below");
    check(cudaMemcpy(&tail, static_cast<const char*>(results_buf_) + offsetof(CudaSearchResults, count), sizeof(tail),
                     cudaMemcpyDeviceToHost),
          "cudaMemcpy(results tail)");

    if (tail.canary != kSearchResultsCanary)
        throw std::runtime_error("GPU results-buffer canary overwritten -- device-side memory corruption, "
                                 "discarding this batch's results");

    warn_if_search_results_overflowed(tail.count);
    std::vector<GpuSearchResult> out;
    const uint32_t found = (std::min)(tail.count, kMaxSearchResults);
    if (found == 0) return out;

    std::vector<CudaSearchResult> raw(found);
    check(cudaMemcpy(raw.data(), results_buf_, found * sizeof(CudaSearchResult), cudaMemcpyDeviceToHost),
          "cudaMemcpy(results)");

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
