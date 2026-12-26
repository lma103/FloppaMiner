#pragma once

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

#include "crypto/ethash_cache.hpp"
#include "crypto/keccak.hpp"
#include "gpu_types.hpp"
#include "gpu_enumeration.hpp"

namespace floppa {

class IGpuMiner {
public:
    enum class Algo { KawPow, Etchash, FiroPow, EvrProgPow };
    static bool is_progpow(Algo algo) { return algo == Algo::KawPow || algo == Algo::FiroPow || algo == Algo::EvrProgPow; }

    virtual ~IGpuMiner() = default;

    virtual void set_epoch(const EpochContext& epoch_context) = 0;
    virtual void set_algo(Algo algo) = 0;
    virtual void set_period(uint64_t period_seed) = 0;
    virtual void precompile_period(uint64_t period_seed) = 0;
    virtual std::vector<GpuSearchResult> search(const Hash256& header_hash, const Hash256& boundary,
                                                 uint64_t start_nonce, uint64_t batch_size) = 0;

    virtual int current_epoch() const = 0;
    virtual uint64_t current_period() const = 0;
    virtual const char* device_name() const = 0;
};

inline bool gpu_backend_has_kernel(GpuBackend backend, IGpuMiner::Algo algo) {
    return backend != GpuBackend::Cuda || algo != IGpuMiner::Algo::EvrProgPow;
}

std::vector<GpuDeviceInfo> enumerate_gpu_devices(GpuBackendPreference preference = GpuBackendPreference::Auto,
                                                 bool cuda_serves_algorithm = true);

std::unique_ptr<IGpuMiner> create_gpu_miner(const GpuDeviceInfo& device);

std::vector<std::string> gpu_runtime_notes(GpuBackendPreference preference = GpuBackendPreference::Auto);

}
