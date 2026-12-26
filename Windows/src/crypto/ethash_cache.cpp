#include "ethash_cache.hpp"

#include <cstring>
#include <stdexcept>
#include <string>

#include "bit_ops.hpp"
#include "primes.hpp"
#include "util/cancellation.hpp"

namespace floppa {
namespace {

Hash512 fnv1_hash512(const Hash512& a, const Hash512& b) {
    Hash512 r;
    for (int i = 0; i < 16; ++i)
        r.words32[i] = fnv1(a.words32[i], b.words32[i]);
    return r;
}

Hash512 xor_hash512(const Hash512& a, const Hash512& b) {
    Hash512 r;
    for (int i = 0; i < 8; ++i)
        r.words64[i] = a.words64[i] ^ b.words64[i];
    return r;
}

constexpr int kCancellationCheckInterval = 4096;

void build_light_cache(std::vector<Hash512>& cache, const Hash256& seed) {
    const int num_items = static_cast<int>(cache.size());

    cache[0] = keccak512(seed);
    for (int i = 1; i < num_items; ++i) {
        if (i % kCancellationCheckInterval == 0) throw_if_cancelled("light cache build");
        cache[i] = keccak512(cache[i - 1]);
    }

    for (int round = 0; round < kLightCacheRounds; ++round) {
        for (int i = 0; i < num_items; ++i) {
            if (i % kCancellationCheckInterval == 0) throw_if_cancelled("light cache build");
            const uint32_t v = cache[i].words32[0] % static_cast<uint32_t>(num_items);
            const uint32_t w = static_cast<uint32_t>(num_items + i - 1) % static_cast<uint32_t>(num_items);
            cache[i] = keccak512(xor_hash512(cache[v], cache[w]));
        }
    }
}

}

Hash512 calculate_dataset_item_512(const EpochContext& context, int64_t index, int num_parents) {
    const int num_cache_items = static_cast<int>(context.light_cache.size());
    const uint32_t seed = static_cast<uint32_t>(index);

    Hash512 mix = context.light_cache[static_cast<size_t>(index % num_cache_items)];
    mix.words32[0] ^= seed;
    mix = keccak512(mix);

    for (uint32_t round = 0; round < static_cast<uint32_t>(num_parents); ++round) {
        const uint32_t t = fnv1(seed ^ round, mix.words32[round % 16]);
        const int64_t parent_index = t % static_cast<uint32_t>(num_cache_items);
        mix = fnv1_hash512(mix, context.light_cache[static_cast<size_t>(parent_index)]);
    }

    return keccak512(mix);
}

Hash256 calculate_epoch_seed(int epoch_number) {
    Hash256 seed{};
    for (int i = 0; i < epoch_number; ++i) {
        if (i % kCancellationCheckInterval == 0) throw_if_cancelled("epoch seed computation");
        seed = keccak256(seed);
    }
    return seed;
}

int resolve_epoch_from_seed_hash(const Hash256& seed_hash, int max_epoch) {
    Hash256 seed{};
    if (seed == seed_hash) return 0;
    for (int epoch = 1; epoch <= max_epoch; ++epoch) {
        seed = keccak256(seed);
        if (seed == seed_hash) return epoch;
    }
    return -1;
}

int calculate_light_cache_num_items(int epoch_number) {
    constexpr int item_size = sizeof(Hash512);
    constexpr int num_items_init = kLightCacheInitSize / item_size;
    constexpr int num_items_growth = kLightCacheGrowth / item_size;
    return find_largest_prime(num_items_init + epoch_number * num_items_growth);
}

int calculate_full_dataset_num_items(int epoch_number, int full_dataset_init_size) {
    constexpr int item_size = 128;
    const int num_items_init = full_dataset_init_size / item_size;
    constexpr int num_items_growth = kFullDatasetGrowth / item_size;
    return find_largest_prime(num_items_init + epoch_number * num_items_growth);
}

Hash2048 calculate_dataset_item_2048(const EpochContext& context, uint32_t index) {
    Hash2048 out;
    for (int sub = 0; sub < 4; ++sub) {
        const Hash512 item = calculate_dataset_item_512(context, int64_t(index) * 4 + sub);
        std::memcpy(&out.words32[sub * 16], item.words32, sizeof(item.words32));
    }
    return out;
}

constexpr int kMaxSupportedEpoch = 20000;
constexpr size_t kMaxLightCacheBytes = 512ull * 1024 * 1024;

EpochContext build_epoch_context(int epoch_number, int seed_epoch_number, int full_dataset_init_size) {
    if (full_dataset_init_size != kFullDatasetInitSize && full_dataset_init_size != kFullDatasetInitSize + (1 << 29))
        throw std::invalid_argument("build_epoch_context: unsupported full dataset init size");
    if (epoch_number < 0 || epoch_number > kMaxSupportedEpoch) {
        throw std::runtime_error("build_epoch_context: epoch " + std::to_string(epoch_number) +
                                  " is out of the supported range (0.." + std::to_string(kMaxSupportedEpoch) + ")");
    }

    if (seed_epoch_number == -1) seed_epoch_number = epoch_number;
    if (seed_epoch_number < 0 || seed_epoch_number > 2 * kMaxSupportedEpoch)
        throw std::runtime_error("build_epoch_context: seed epoch out of supported range");

    const int light_cache_num_items = calculate_light_cache_num_items(epoch_number);
    const size_t light_cache_bytes = static_cast<size_t>(light_cache_num_items) * sizeof(Hash512);
    if (light_cache_bytes > kMaxLightCacheBytes) {
        throw std::runtime_error("build_epoch_context: epoch " + std::to_string(epoch_number) + "'s light cache (" +
                                  std::to_string(light_cache_bytes / (1024 * 1024)) +
                                  " MiB) exceeds the supported limit (" +
                                  std::to_string(kMaxLightCacheBytes / (1024 * 1024)) + " MiB)");
    }

    EpochContext context;
    context.epoch_number = epoch_number;
    context.seed_epoch_number = seed_epoch_number;

    const Hash256 seed = calculate_epoch_seed(seed_epoch_number);
    context.light_cache.resize(static_cast<size_t>(light_cache_num_items));
    build_light_cache(context.light_cache, seed);

    context.full_dataset_num_items = calculate_full_dataset_num_items(epoch_number, full_dataset_init_size);

    constexpr size_t l1_cache_bytes = 16 * 1024;
    constexpr size_t l1_cache_items = l1_cache_bytes / sizeof(Hash2048);
    context.l1_cache.resize(l1_cache_bytes / sizeof(uint32_t));
    for (uint32_t i = 0; i < l1_cache_items; ++i) {
        throw_if_cancelled("l1 cache build");
        const Hash2048 item = calculate_dataset_item_2048(context, i);
        std::memcpy(&context.l1_cache[static_cast<size_t>(i) * 64], item.words32, sizeof(item.words32));
    }

    return context;
}

}
