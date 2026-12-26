#pragma once

#include <cstdint>
#include <vector>

#include "keccak.hpp"

namespace floppa {

constexpr int kLightCacheInitSize = 1 << 24;
constexpr int kLightCacheGrowth = 1 << 17;
constexpr int kLightCacheRounds = 3;
constexpr int kFullDatasetInitSize = 1 << 30;
constexpr int kFullDatasetGrowth = 1 << 23;
constexpr int kFullDatasetItemParents = 512;

struct Hash2048 {
    uint32_t words32[64];
};

Hash256 calculate_epoch_seed(int epoch_number);
int calculate_light_cache_num_items(int epoch_number);
int calculate_full_dataset_num_items(int epoch_number, int full_dataset_init_size = kFullDatasetInitSize);

int resolve_epoch_from_seed_hash(const Hash256& seed_hash, int max_epoch = 2048);

struct EpochContext {
    int epoch_number = 0;
    int seed_epoch_number = 0;
    std::vector<Hash512> light_cache;
    int full_dataset_num_items = 0;
    std::vector<uint32_t> l1_cache;
};

EpochContext build_epoch_context(int epoch_number, int seed_epoch_number = -1,
                                 int full_dataset_init_size = kFullDatasetInitSize);

Hash512 calculate_dataset_item_512(const EpochContext& context, int64_t index,
                                    int num_parents = kFullDatasetItemParents);

Hash2048 calculate_dataset_item_2048(const EpochContext& context, uint32_t index);

}
