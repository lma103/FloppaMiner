#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <vector>

#include "cpu/cpu_info.hpp"

struct randomx_cache;
struct randomx_dataset;
struct randomx_vm;

namespace floppa {

using RandomxHash = std::array<uint8_t, 32>;

struct RandomxOptions {
    bool full_dataset = true;
    bool jit = true;
    bool hardware_aes = true;
    bool secure_jit = true;
    bool large_pages = true;
    unsigned init_threads = 1;
    uint64_t memory_budget_bytes = 0;
};

struct RandomxRuntimeFlags {
    int cache_flags = 0;
    int vm_flags = 0;
    bool full_dataset = false;
    bool jit = false;
    bool hardware_aes = false;
    bool secure_jit = false;
    bool large_pages = false;
    const char* argon2 = "portable";
    std::string describe() const;
};

int randomx_library_recommended_flags();
bool randomx_host_uses_x86_feature_gate();

RandomxRuntimeFlags choose_randomx_flags(const CpuFeatures& features, bool x86_feature_gate,
                                         const RandomxOptions& options, int library_recommended_flags);

uint64_t randomx_required_bytes(bool full_dataset);

struct RandomxCacheDeleter { void operator()(randomx_cache* cache) const; };
struct RandomxDatasetDeleter { void operator()(randomx_dataset* dataset) const; };
struct RandomxVmDeleter { void operator()(randomx_vm* vm) const; };

class RandomxContext {
public:
    using Progress = std::function<void(uint64_t done, uint64_t total)>;
    RandomxContext(const uint8_t* key, size_t key_size, const RandomxRuntimeFlags& flags,
                   const RandomxOptions& options, Progress progress = {});
    RandomxContext(const RandomxContext&) = delete;
    RandomxContext& operator=(const RandomxContext&) = delete;

    const std::vector<uint8_t>& key() const { return key_; }
    bool full_dataset() const { return dataset_ != nullptr; }
    bool large_pages() const { return large_pages_; }
    std::string large_pages_status() const;
    uint64_t memory_bytes() const;

private:
    friend class RandomxVm;
    std::vector<uint8_t> key_;
    std::unique_ptr<randomx_cache, RandomxCacheDeleter> cache_;
    std::unique_ptr<randomx_dataset, RandomxDatasetDeleter> dataset_;
    bool large_pages_ = false;
    bool large_pages_requested_ = false;
    std::string transparent_huge_pages_;
};

std::string large_pages_failure_reason();

std::string parse_transparent_huge_pages_mode(const std::string& sysfs_text);

class RandomxVm {
public:
    RandomxVm(const RandomxContext& context, const RandomxRuntimeFlags& flags, bool force_light = false);
    RandomxHash hash(const uint8_t* input, size_t size);
    void begin(const uint8_t* input, size_t size);
    RandomxHash next(const uint8_t* next_input, size_t size);
    bool light() const { return light_; }

private:
    std::unique_ptr<randomx_vm, RandomxVmDeleter> vm_;
    bool light_ = false;
};

bool randomx_self_test(const RandomxRuntimeFlags& flags, std::string& detail);

}
