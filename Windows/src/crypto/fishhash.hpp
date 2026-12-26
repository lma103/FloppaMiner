#pragma once

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <memory>

#include "crypto/keccak.hpp"

namespace floppa {

constexpr uint32_t kFishHashLightCacheItems = 1179641;
constexpr uint32_t kFishHashDatasetItems = 37748717;
constexpr uint32_t kFishHashItemParents = 512;
constexpr uint32_t kFishHashDatasetAccesses = 32;
constexpr size_t kIronFishHeaderSize = 180;
constexpr size_t kIronFishRandomnessOffset = 172;

union Hash1024 {
    uint64_t words64[16];
    uint32_t words32[32];
    uint8_t bytes[128];
};

class FishHashContext {
public:
    static std::shared_ptr<FishHashContext> create();

    const Hash512* light_cache() const { return cache_.get(); }
    const Hash1024* dataset() const { return full_ready_ ? dataset_.get() : nullptr; }

    bool build_full_dataset(unsigned threads, const std::atomic<bool>& stop);
    void release_full_dataset();

private:
    FishHashContext() = default;
    std::unique_ptr<Hash512[]> cache_;
    std::unique_ptr<Hash1024[]> dataset_;
    bool full_ready_ = false;
};

void fishhash_build_light_cache(Hash512* cache);
Hash1024 fishhash_dataset_item(const Hash512* light_cache, uint32_t index);

void fishhash_hash(const FishHashContext& context, const uint8_t* header, size_t size, uint8_t out[32]);

inline bool fishhash_meets_target(const uint8_t hash[32], const uint8_t target[32]) {
    for (int i = 0; i < 32; ++i) {
        if (hash[i] != target[i]) return hash[i] < target[i];
    }
    return true;
}

}
