#pragma once

#include <cstdint>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include <cuda.h>

#include "crypto/keccak.hpp"
#include "cuda_dag.hpp"
#include "gpu/gpu_miner_interface.hpp"
#include "gpu/gpu_types.hpp"

namespace floppa {

class CudaMiner : public IGpuMiner {
public:
    using Algo = IGpuMiner::Algo;

    explicit CudaMiner(const GpuDeviceInfo& device);
    ~CudaMiner() override;
    CudaMiner(const CudaMiner&) = delete;
    CudaMiner& operator=(const CudaMiner&) = delete;

    void set_epoch(const EpochContext& epoch_context) override;

    void set_algo(Algo algo) override;

    void set_period(uint64_t period_seed) override;

    void precompile_period(uint64_t period_seed) override;

    std::vector<GpuSearchResult> search(const Hash256& header_hash, const Hash256& boundary, uint64_t start_nonce,
                                         uint64_t batch_size) override;

    int current_epoch() const override { return epoch_number_; }
    uint64_t current_period() const override { return period_seed_; }
    const char* device_name() const override { return device_name_.c_str(); }

    std::vector<uint32_t> read_dag_words(uint64_t word_offset, size_t count) const;

private:
    struct CompiledModule {
        CUmodule module = nullptr;
        CUfunction function = nullptr;
        int device_index = -1;

        CompiledModule() = default;
        ~CompiledModule();
        CompiledModule(const CompiledModule&) = delete;
        CompiledModule& operator=(const CompiledModule&) = delete;
        CompiledModule(CompiledModule&& other) noexcept;
        CompiledModule& operator=(CompiledModule&& other) noexcept;

        void reset();
    };

    CompiledModule build_search_module(uint64_t period_seed) const;
    void adopt_search_module(CompiledModule module, uint64_t period_seed);

    int device_index_ = -1;
    std::string device_name_;

    CudaDag dag_;
    int epoch_number_ = -1;
    int seed_epoch_number_ = -1;

    CompiledModule live_module_;
    uint64_t period_seed_ = ~0ull;

    std::thread precompile_thread_;
    std::mutex precompile_mutex_;
    CompiledModule precompiled_module_;
    uint64_t precompiled_period_ = ~0ull;

    Algo algo_ = Algo::KawPow;

    void* header_buf_ = nullptr;
    void* results_buf_ = nullptr;
};

}
