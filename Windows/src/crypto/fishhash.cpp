#include "crypto/fishhash.hpp"

#include <cstring>
#include <algorithm>
#include <exception>
#include <mutex>
#include <new>
#include <stdexcept>
#include <thread>
#include <vector>

#include "crypto/blake3.hpp"
#include "mining/worker_group.hpp"
#include "util/cancellation.hpp"

namespace floppa {
namespace {

constexpr uint32_t kFnvPrime = 0x01000193;
constexpr int kLightCacheRounds = 3;
constexpr uint8_t kSeed[32] = {0xeb, 0x01, 0x63, 0xae, 0xf2, 0xab, 0x1c, 0x5a, 0x66, 0x31, 0x0c, 0x1c, 0x14, 0xd6, 0x0f, 0x42,
                               0x55, 0xa9, 0xb3, 0x9b, 0x0e, 0xdf, 0x26, 0x53, 0x98, 0x44, 0xf1, 0x17, 0xad, 0x67, 0x21, 0x19};

inline uint32_t fnv1(uint32_t u, uint32_t v) { return (u * kFnvPrime) ^ v; }

Hash1024 lookup(const FishHashContext& context, uint32_t index) {
    const Hash1024* dataset = context.dataset();
    return dataset ? dataset[index] : fishhash_dataset_item(context.light_cache(), index);
}

Hash512 item_half(const Hash512* cache, uint32_t seed) {
    Hash512 mix = cache[seed % kFishHashLightCacheItems];
    mix.words32[0] ^= seed;
    mix = keccak512(mix);
    for (uint32_t round = 0; round < kFishHashItemParents; ++round) {
        const uint32_t t = fnv1(seed ^ round, mix.words32[round % 16]);
        const Hash512& parent = cache[t % kFishHashLightCacheItems];
        for (int w = 0; w < 16; ++w) mix.words32[w] = fnv1(mix.words32[w], parent.words32[w]);
    }
    return keccak512(mix);
}

}

void fishhash_build_light_cache(Hash512* cache) {
    Hash512 item = keccak512(kSeed, sizeof(kSeed));
    cache[0] = item;
    for (uint32_t i = 1; i < kFishHashLightCacheItems; ++i) {
        item = keccak512(item);
        cache[i] = item;
        if ((i & 0xffff) == 0) throw_if_cancelled("FishHash light cache");
    }
    for (int q = 0; q < kLightCacheRounds; ++q) {
        for (uint32_t i = 0; i < kFishHashLightCacheItems; ++i) {
            const uint32_t v = cache[i].words32[0] % kFishHashLightCacheItems;
            const uint32_t w = (kFishHashLightCacheItems + i - 1) % kFishHashLightCacheItems;
            Hash512 x;
            for (int b = 0; b < 8; ++b) x.words64[b] = cache[v].words64[b] ^ cache[w].words64[b];
            cache[i] = keccak512(x);
            if ((i & 0xffff) == 0) throw_if_cancelled("FishHash light cache");
        }
    }
}

Hash1024 fishhash_dataset_item(const Hash512* light_cache, uint32_t index) {
    const uint32_t seed0 = index * 2;
    Hash1024 item;
    const Hash512 first = item_half(light_cache, seed0);
    const Hash512 second = item_half(light_cache, seed0 + 1);
    std::memcpy(item.bytes, first.bytes, 64);
    std::memcpy(item.bytes + 64, second.bytes, 64);
    return item;
}

static size_t dataset_item_count() { return static_cast<size_t>(kFishHashDatasetItems); }

std::shared_ptr<FishHashContext> FishHashContext::create() {
    std::shared_ptr<FishHashContext> context(new FishHashContext());
    context->cache_.reset(new Hash512[kFishHashLightCacheItems]);
    fishhash_build_light_cache(context->cache_.get());
    return context;
}

bool FishHashContext::build_full_dataset(unsigned threads, const std::atomic<bool>& stop) {
    if (full_ready_) return true;
    if (stop.load(std::memory_order_relaxed)) return false;
    threads = std::clamp(threads, 1u, 256u);
    if (sizeof(void*) < 8) throw std::runtime_error("the FishHash full dataset (4.6 GiB) needs a 64-bit build");
    std::unique_ptr<Hash1024[]> pending(new Hash1024[dataset_item_count()]);
    const Hash512* cache = cache_.get();
    Hash1024* dataset = pending.get();
    std::atomic<bool> halt{false};
    std::exception_ptr error;
    std::mutex error_mutex;
    const uint32_t per_thread = kFishHashDatasetItems / threads;
    {
        JoiningWorkers workers([&] { halt.store(true); });
        workers.reserve(threads);
        for (unsigned t = 0; t < threads; ++t) {
            const uint32_t begin = per_thread * t;
            const uint32_t end = t + 1 == threads ? kFishHashDatasetItems : begin + per_thread;
            workers.emplace_back([=, &stop, &halt, &error, &error_mutex] {
                try {
                    for (uint32_t i = begin; i < end; ++i) {
                        if ((i & 0x3ff) == 0) {
                            if (stop.load(std::memory_order_relaxed) || halt.load(std::memory_order_relaxed)) return;
                            throw_if_cancelled("FishHash dataset generation");
                        }
                        dataset[i] = fishhash_dataset_item(cache, i);
                    }
                } catch (...) {
                    halt.store(true);
                    std::lock_guard<std::mutex> lock(error_mutex);
                    if (!error) error = std::current_exception();
                }
            });
        }
        for (auto& worker : workers) worker.join();
    }
    if (error) std::rethrow_exception(error);
    if (stop.load(std::memory_order_relaxed)) return false;
    dataset_ = std::move(pending);
    full_ready_ = true;
    return true;
}

void FishHashContext::release_full_dataset() {
    full_ready_ = false;
    dataset_.reset();
}

void fishhash_hash(const FishHashContext& context, const uint8_t* header, size_t size, uint8_t out[32]) {
    Hash512 seed;
    blake3_single_chunk(header, size, seed.bytes, 64);

    Hash1024 mix;
    std::memcpy(mix.bytes, seed.bytes, 64);
    std::memcpy(mix.bytes + 64, seed.bytes, 64);
    for (uint32_t i = 0; i < kFishHashDatasetAccesses; ++i) {
        const Hash1024 fetch0 = lookup(context, mix.words32[0] % kFishHashDatasetItems);
        Hash1024 fetch1 = lookup(context, mix.words32[4] % kFishHashDatasetItems);
        Hash1024 fetch2 = lookup(context, mix.words32[8] % kFishHashDatasetItems);
        for (int j = 0; j < 32; ++j) {
            fetch1.words32[j] = fnv1(mix.words32[j], fetch1.words32[j]);
            fetch2.words32[j] = mix.words32[j] ^ fetch2.words32[j];
        }
        for (int j = 0; j < 16; ++j) mix.words64[j] = fetch0.words64[j] * fetch1.words64[j] + fetch2.words64[j];
    }
    Hash256 mix_hash;
    for (int i = 0; i < 32; i += 4)
        mix_hash.words32[i / 4] = fnv1(fnv1(fnv1(mix.words32[i], mix.words32[i + 1]), mix.words32[i + 2]), mix.words32[i + 3]);

    uint8_t final_data[96];
    std::memcpy(final_data, seed.bytes, 64);
    std::memcpy(final_data + 64, mix_hash.bytes, 32);
    blake3_single_chunk(final_data, sizeof(final_data), out, 32);
}

}
