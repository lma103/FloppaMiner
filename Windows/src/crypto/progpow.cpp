#include "progpow.hpp"

#include <algorithm>
#include <array>
#include <cstring>
#include <stdexcept>

#include "bit_ops.hpp"
#include "kiss99.hpp"

namespace floppa {
namespace {

constexpr uint32_t kRavencoinKawpow[15] = {
    0x00000072, 0x00000041, 0x00000056, 0x00000045, 0x0000004E, 0x00000043, 0x0000004F,
    0x00000049, 0x0000004E, 0x0000004B, 0x00000041, 0x00000057, 0x00000050, 0x0000004F,
    0x00000057,
};

constexpr uint32_t kEvrmoreEvrprogpow[15] = {
    0x00000045, 0x00000056, 0x00000052, 0x0000004D, 0x0000004F, 0x00000052, 0x00000045,
    0x0000002D, 0x00000050, 0x00000052, 0x0000004F, 0x00000047, 0x00000050, 0x0000004F,
    0x00000057,
};

using MixArray = std::array<std::array<uint32_t, kProgpowRegs>, kProgpowLanes>;

uint32_t random_math(uint32_t a, uint32_t b, uint32_t selector) {
    switch (selector % 11) {
        case 0: return a + b;
        case 1: return a * b;
        case 2: return mul_hi32(a, b);
        case 3: return std::min(a, b);
        case 4: return rotl32(a, b);
        case 5: return rotr32(a, b);
        case 6: return a & b;
        case 7: return a | b;
        case 8: return a ^ b;
        case 9: return clz32(a) + clz32(b);
        default: return popcount32(a) + popcount32(b);
    }
}

void random_merge(uint32_t& a, uint32_t b, uint32_t selector) {
    const uint32_t x = (selector >> 16) % 31 + 1;
    switch (selector % 4) {
        case 0: a = (a * 33) + b; break;
        case 1: a = (a ^ b) * 33; break;
        case 2: a = rotl32(a, x) ^ b; break;
        default: a = rotr32(a, x) ^ b; break;
    }
}

class MixRngState {
public:
    MixRngState(uint32_t seed_lo, uint32_t seed_hi) {
        const uint32_t z = fnv1a(fnv_offset_basis, seed_lo);
        const uint32_t w = fnv1a(z, seed_hi);
        const uint32_t jsr = fnv1a(w, seed_lo);
        const uint32_t jcong = fnv1a(jsr, seed_hi);
        rng_ = Kiss99(z, w, jsr, jcong);

        for (uint32_t i = 0; i < kProgpowRegs; ++i) {
            dst_seq_[i] = i;
            src_seq_[i] = i;
        }
        for (uint32_t i = static_cast<uint32_t>(kProgpowRegs); i > 1; --i) {
            std::swap(dst_seq_[i - 1], dst_seq_[rng_() % i]);
            std::swap(src_seq_[i - 1], src_seq_[rng_() % i]);
        }
    }

    uint32_t next_dst() { return dst_seq_[(dst_counter_++) % kProgpowRegs]; }
    uint32_t next_src() { return src_seq_[(src_counter_++) % kProgpowRegs]; }
    uint32_t rng() { return rng_(); }

private:
    Kiss99 rng_;
    size_t dst_counter_ = 0;
    size_t src_counter_ = 0;
    std::array<uint32_t, kProgpowRegs> dst_seq_{};
    std::array<uint32_t, kProgpowRegs> src_seq_{};
};

MixArray init_mix(uint32_t seed_lo, uint32_t seed_hi) {
    const uint32_t z = fnv1a(fnv_offset_basis, seed_lo);
    const uint32_t w = fnv1a(z, seed_hi);

    MixArray mix;
    for (size_t l = 0; l < kProgpowLanes; ++l) {
        const uint32_t jsr = fnv1a(w, static_cast<uint32_t>(l));
        const uint32_t jcong = fnv1a(jsr, static_cast<uint32_t>(l));
        Kiss99 rng(z, w, jsr, jcong);
        for (auto& reg : mix[l]) reg = rng();
    }
    return mix;
}

void round(const EpochContext& context, uint32_t r, MixArray& mix, MixRngState state, const Hash512* dataset) {
    const uint32_t num_items = static_cast<uint32_t>(context.full_dataset_num_items / 2);
    const uint32_t item_index = mix[r % kProgpowLanes][0] % num_items;
    Hash2048 item;
    if (dataset) std::memcpy(item.words32, dataset + static_cast<size_t>(item_index) * 4, sizeof(item));
    else item = calculate_dataset_item_2048(context, item_index);

    constexpr size_t num_words_per_lane = sizeof(Hash2048) / (sizeof(uint32_t) * kProgpowLanes);
    constexpr int max_ops =
        kProgpowCacheAccesses > kProgpowMathOperations ? kProgpowCacheAccesses : kProgpowMathOperations;

    for (int i = 0; i < max_ops; ++i) {
        if (i < kProgpowCacheAccesses) {
            const uint32_t src = state.next_src();
            const uint32_t dst = state.next_dst();
            const uint32_t sel = state.rng();
            for (size_t l = 0; l < kProgpowLanes; ++l) {
                const size_t offset = mix[l][src] % context.l1_cache.size();
                random_merge(mix[l][dst], context.l1_cache[offset], sel);
            }
        }
        if (i < kProgpowMathOperations) {
            const uint32_t src_rnd =
                state.rng() % (static_cast<uint32_t>(kProgpowRegs) * (static_cast<uint32_t>(kProgpowRegs) - 1));
            const uint32_t src1 = src_rnd % static_cast<uint32_t>(kProgpowRegs);
            uint32_t src2 = src_rnd / static_cast<uint32_t>(kProgpowRegs);
            if (src2 >= src1) ++src2;
            const uint32_t sel1 = state.rng();
            const uint32_t dst = state.next_dst();
            const uint32_t sel2 = state.rng();
            for (size_t l = 0; l < kProgpowLanes; ++l) {
                const uint32_t data = random_math(mix[l][src1], mix[l][src2], sel1);
                random_merge(mix[l][dst], data, sel2);
            }
        }
    }

    uint32_t dsts[num_words_per_lane];
    uint32_t sels[num_words_per_lane];
    for (size_t i = 0; i < num_words_per_lane; ++i) {
        dsts[i] = i == 0 ? 0 : state.next_dst();
        sels[i] = state.rng();
    }
    for (size_t l = 0; l < kProgpowLanes; ++l) {
        const size_t offset = ((l ^ r) % kProgpowLanes) * num_words_per_lane;
        for (size_t i = 0; i < num_words_per_lane; ++i)
            random_merge(mix[l][dsts[i]], item.words32[offset + i], sels[i]);
    }
}

struct ProgpowVariant {
    int period_length;
    const uint32_t* padding;
};
constexpr ProgpowVariant kKawpowVariant{kProgpowPeriodLength, kRavencoinKawpow};
constexpr ProgpowVariant kFiropowVariant{kFiropowPeriodLength, nullptr};
constexpr ProgpowVariant kEvrprogpowVariant{kEvrprogpowPeriodLength, kEvrmoreEvrprogpow};

Hash256 hash_mix(const EpochContext& context, int block_number, int period_length, uint32_t seed_lo, uint32_t seed_hi,
                 const Hash512* dataset) {
    MixArray mix = init_mix(seed_lo, seed_hi);

    const uint64_t number =
        block_number <= 0 ? 0u : static_cast<uint64_t>(block_number) / static_cast<uint64_t>(period_length);
    MixRngState state{static_cast<uint32_t>(number), static_cast<uint32_t>(number >> 32)};

    for (uint32_t i = 0; i < 64; ++i)
        round(context, i, mix, state, dataset);

    uint32_t lane_hash[kProgpowLanes];
    for (size_t l = 0; l < kProgpowLanes; ++l) {
        lane_hash[l] = fnv_offset_basis;
        for (size_t i = 0; i < kProgpowRegs; ++i)
            lane_hash[l] = fnv1a(lane_hash[l], mix[l][i]);
    }

    Hash256 mix_hash;
    for (auto& w : mix_hash.words32) w = fnv_offset_basis;
    for (size_t l = 0; l < kProgpowLanes; ++l)
        mix_hash.words32[l % 8] = fnv1a(mix_hash.words32[l % 8], lane_hash[l]);
    return mix_hash;
}

}

static ProgpowResult progpow_hash_impl(const ProgpowVariant& variant, const EpochContext& context, int block_number,
                                      const Hash256& header_hash, uint64_t nonce, const Hash512* dataset) {
    uint32_t seed_state[8];
    {
        uint32_t state[25] = {};
        for (int i = 0; i < 8; ++i) state[i] = header_hash.words32[i];
        state[8] = static_cast<uint32_t>(nonce);
        state[9] = static_cast<uint32_t>(nonce >> 32);
        if (variant.padding) {
            for (int i = 10; i < 25; ++i) state[i] = variant.padding[i - 10];
        } else {
            state[10] = 0x00000001;
            state[18] = 0x80008081;
        }

        keccakf800(state);
        std::memcpy(seed_state, state, sizeof(seed_state));
    }

    const Hash256 mix_hash =
        hash_mix(context, block_number, variant.period_length, seed_state[0], seed_state[1], dataset);

    uint32_t state[25] = {};
    std::memcpy(state, seed_state, sizeof(seed_state));
    for (int i = 8; i < 16; ++i) state[i] = mix_hash.words32[i - 8];
    if (variant.padding) {
        for (int i = 16; i < 25; ++i) state[i] = variant.padding[i - 16];
    } else {
        state[17] = 0x00000001;
        state[24] = 0x80008081;
    }
    keccakf800(state);

    ProgpowResult result;
    std::memcpy(result.final_hash.words32, state, sizeof(result.final_hash.words32));
    result.mix_hash = mix_hash;
    return result;
}

ProgpowResult progpow_hash(const EpochContext& context, int block_number, const Hash256& header_hash, uint64_t nonce) {
    if (context.full_dataset_num_items < 2 || context.light_cache.empty() || context.l1_cache.empty())
        throw std::invalid_argument("KawPow requires a complete epoch context");
    return progpow_hash_impl(kKawpowVariant, context, block_number, header_hash, nonce, nullptr);
}

ProgpowResult progpow_hash_full(const EpochContext& context, int block_number, const Hash256& header_hash,
                               uint64_t nonce, const std::vector<Hash512>& dataset) {
    if (context.full_dataset_num_items < 2 || context.l1_cache.empty() || dataset.size() != static_cast<size_t>(context.full_dataset_num_items) * 2)
        throw std::invalid_argument("KawPow dataset size does not match epoch");
    return progpow_hash_impl(kKawpowVariant, context, block_number, header_hash, nonce, dataset.data());
}

ProgpowResult firopow_hash(const EpochContext& context, int block_number, const Hash256& header_hash, uint64_t nonce) {
    if (context.full_dataset_num_items < 2 || context.light_cache.empty() || context.l1_cache.empty())
        throw std::invalid_argument("FiroPoW requires a complete epoch context");
    return progpow_hash_impl(kFiropowVariant, context, block_number, header_hash, nonce, nullptr);
}

ProgpowResult firopow_hash_full(const EpochContext& context, int block_number, const Hash256& header_hash,
                                uint64_t nonce, const std::vector<Hash512>& dataset) {
    if (context.full_dataset_num_items < 2 || context.l1_cache.empty() ||
        dataset.size() != static_cast<size_t>(context.full_dataset_num_items) * 2)
        throw std::invalid_argument("FiroPoW dataset size does not match epoch");
    return progpow_hash_impl(kFiropowVariant, context, block_number, header_hash, nonce, dataset.data());
}

ProgpowResult evrprogpow_hash(const EpochContext& context, int block_number, const Hash256& header_hash, uint64_t nonce) {
    if (context.full_dataset_num_items < 2 || context.light_cache.empty() || context.l1_cache.empty())
        throw std::invalid_argument("EvrProgPoW requires a complete epoch context");
    return progpow_hash_impl(kEvrprogpowVariant, context, block_number, header_hash, nonce, nullptr);
}

ProgpowResult evrprogpow_hash_full(const EpochContext& context, int block_number, const Hash256& header_hash,
                                   uint64_t nonce, const std::vector<Hash512>& dataset) {
    if (context.full_dataset_num_items < 2 || context.l1_cache.empty() ||
        dataset.size() != static_cast<size_t>(context.full_dataset_num_items) * 2)
        throw std::invalid_argument("EvrProgPoW dataset size does not match epoch");
    return progpow_hash_impl(kEvrprogpowVariant, context, block_number, header_hash, nonce, dataset.data());
}

}
