#include "etchash.hpp"

#include <cstring>
#include <stdexcept>

#include "bit_ops.hpp"

namespace floppa {
namespace {

constexpr int kEtchashMixWords = 32;
constexpr int kEtchashAccesses = 64;

}

static ProgpowResult etchash_hash_impl(const EpochContext& context, const Hash256& header_hash, uint64_t nonce,
                                      const Hash512* dataset) {
    uint8_t seed_input[40];
    std::memcpy(seed_input, header_hash.bytes, 32);
    for (int i = 0; i < 8; ++i) seed_input[32 + i] = static_cast<uint8_t>(nonce >> (8 * i));
    const Hash512 seed = keccak512(seed_input, sizeof(seed_input));

    uint32_t mix[kEtchashMixWords];
    for (int i = 0; i < 16; ++i) {
        mix[i] = seed.words32[i];
        mix[16 + i] = seed.words32[i];
    }

    const uint32_t num_items = static_cast<uint32_t>(context.full_dataset_num_items);
    for (uint32_t i = 0; i < static_cast<uint32_t>(kEtchashAccesses); ++i) {
        const uint32_t p = (fnv1(i ^ seed.words32[0], mix[i % kEtchashMixWords]) % num_items) * 2;
        const Hash512 item0 = dataset ? dataset[p] : calculate_dataset_item_512(context, static_cast<int64_t>(p), kEthashDatasetParents);
        const Hash512 item1 = dataset ? dataset[static_cast<size_t>(p) + 1] : calculate_dataset_item_512(context, static_cast<int64_t>(p) + 1, kEthashDatasetParents);
        for (int w = 0; w < 16; ++w) {
            mix[w] = fnv1(mix[w], item0.words32[w]);
            mix[16 + w] = fnv1(mix[16 + w], item1.words32[w]);
        }
    }

    ProgpowResult result;
    for (int i = 0; i < 8; ++i) {
        result.mix_hash.words32[i] =
            fnv1(fnv1(fnv1(mix[4 * i], mix[4 * i + 1]), mix[4 * i + 2]), mix[4 * i + 3]);
    }

    uint8_t final_input[96];
    std::memcpy(final_input, seed.bytes, 64);
    std::memcpy(final_input + 64, result.mix_hash.bytes, 32);
    result.final_hash = keccak256(final_input, sizeof(final_input));

    return result;
}

ProgpowResult etchash_hash(const EpochContext& context, const Hash256& header_hash, uint64_t nonce) {
    if (context.full_dataset_num_items < 1 || context.light_cache.empty())
        throw std::invalid_argument("Etchash requires a complete epoch context");
    return etchash_hash_impl(context, header_hash, nonce, nullptr);
}

ProgpowResult etchash_hash_full(const EpochContext& context, const Hash256& header_hash, uint64_t nonce,
                               const std::vector<Hash512>& dataset) {
    if (context.full_dataset_num_items < 1 || dataset.size() != static_cast<size_t>(context.full_dataset_num_items) * 2)
        throw std::invalid_argument("Etchash dataset size does not match epoch");
    return etchash_hash_impl(context, header_hash, nonce, dataset.data());
}

}
