#pragma once

#include <cstdint>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#ifndef CL_TARGET_OPENCL_VERSION
#define CL_TARGET_OPENCL_VERSION 120
#endif
#include <CL/cl.h>

#include "crypto/keccak.hpp"
#include "gpu/gpu_miner_interface.hpp"
#include "gpu/gpu_types.hpp"
#include "gpu_dag.hpp"

namespace floppa {

class GpuMiner : public IGpuMiner {
public:
    using Algo = IGpuMiner::Algo;

    explicit GpuMiner(const GpuDeviceInfo& device);
    ~GpuMiner() override;
    GpuMiner(const GpuMiner&) = delete;
    GpuMiner& operator=(const GpuMiner&) = delete;

    void set_epoch(const EpochContext& epoch_context) override;

    void set_algo(Algo algo) override;

    void set_period(uint64_t period_seed) override;

    void precompile_period(uint64_t period_seed) override;

    std::vector<GpuSearchResult> search(const Hash256& header_hash, const Hash256& boundary, uint64_t start_nonce,
                                         uint64_t batch_size) override;

    int current_epoch() const override { return epoch_number_; }
    uint64_t current_period() const override { return period_seed_; }
    const char* device_name() const override { return device_name_.c_str(); }
    cl_device_id device_handle() const { return device_; }

    std::vector<uint32_t> read_dag_words(uint64_t word_offset, size_t count) const;

private:
    cl_program build_search_program(uint64_t period_seed) const;
    void adopt_search_program(cl_program program, uint64_t period_seed);
    void compile_etchash_search_kernel();

    std::string device_name_;
    cl_device_id device_ = nullptr;
    cl_context context_ = nullptr;
    cl_command_queue queue_ = nullptr;

    GpuDag dag_;
    int epoch_number_ = -1;
    int seed_epoch_number_ = -1;

    cl_program program_ = nullptr;
    cl_kernel kernel_ = nullptr;
    uint64_t period_seed_ = ~0ull;

    std::thread precompile_thread_;
    std::mutex precompile_mutex_;
    cl_program precompiled_program_ = nullptr;
    uint64_t precompiled_period_ = ~0ull;

    Algo algo_ = Algo::KawPow;
    bool algo_selected_ = false;
    bool etchash_kernel_ready_ = false;

    cl_mem header_buf_ = nullptr;
    cl_mem results_buf_ = nullptr;
};

}
