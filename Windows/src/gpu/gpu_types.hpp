#pragma once

#include <atomic>
#include <cstdint>
#include <cstdio>
#include <string>

#include "crypto/keccak.hpp"

namespace floppa {

enum class GpuBackend { OpenCL, Cuda };

#ifndef FLOPPA_PROGPOW_GROUP_SIZE
#define FLOPPA_PROGPOW_GROUP_SIZE 256
#endif
inline constexpr uint32_t kProgpowGroupSize = FLOPPA_PROGPOW_GROUP_SIZE;
static_assert(kProgpowGroupSize >= 16 && kProgpowGroupSize <= 1024,
              "kProgpowGroupSize must be between 16 and 1024");
static_assert(kProgpowGroupSize % 16 == 0,
              "kProgpowGroupSize must be a multiple of PROGPOW_LANES (16): each group of 16 work-items cooperates "
              "on one hash, so a work-group has to hold a whole number of them");

inline constexpr uint32_t kMaxSearchResults = 2 * kProgpowGroupSize;

static_assert(kMaxSearchResults >= 2 * kProgpowGroupSize,
              "kMaxSearchResults must comfortably exceed kProgpowGroupSize -- a whole work-group can pass the "
              "kernel's pre-filter at once");

inline constexpr uint32_t kSearchResultsCanary = 0x5AFEC0DEu;

inline void warn_if_search_results_overflowed(uint32_t raw_count) {
    if (raw_count <= kMaxSearchResults) return;
    static std::atomic<bool> logged{false};
    if (logged.exchange(true, std::memory_order_relaxed)) return;
    std::fprintf(stderr,
                 "Warning: GPU search results buffer overflowed (%u candidates in one batch, only %u kept) -- some "
                 "candidates this batch were silently dropped. This message prints only once; if it happens with a "
                 "real mining boundary (not --benchmark-only/self-test, which deliberately use a loose one), it "
                 "means potential shares were lost.\n",
                 raw_count, kMaxSearchResults);
}

struct GpuSearchResult {
    uint64_t nonce;
    Hash256 mix_hash;
};

struct GpuDeviceInfo {
    GpuBackend backend;
    std::string platform_name;
    std::string device_name;
    int platform_index = 0;
    int device_index = 0;
    std::string physical_id;
    int compute_capability = 0;
};

}
