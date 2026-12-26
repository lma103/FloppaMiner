#pragma once

#include <cstdint>

#include "ethash_cache.hpp"
#include "keccak.hpp"

namespace floppa {

constexpr int kProgpowPeriodLength = 3;
constexpr int kProgpowEpochLength = 7500;
constexpr size_t kProgpowRegs = 32;
constexpr size_t kProgpowLanes = 16;
constexpr int kProgpowCacheAccesses = 11;
constexpr int kProgpowMathOperations = 18;

inline int progpow_epoch(int block_number) { return block_number / kProgpowEpochLength; }

constexpr int kFiropowPeriodLength = 1;
constexpr int kFiropowEpochLength = 1300;
constexpr int kFiropowMaxEpoch = 926;
constexpr int kFiropowTerminalEpoch = 650;
constexpr int kFiropowDatasetInitSize = (1 << 30) + (1 << 29);

inline int firopow_epoch(int block_number) {
    const int epoch = block_number / kFiropowEpochLength;
    return epoch > kFiropowMaxEpoch ? kFiropowTerminalEpoch : epoch;
}

constexpr int kEvrprogpowPeriodLength = 3;
constexpr int kEvrprogpowEpochLength = 12000;

inline int evrprogpow_epoch(int block_number) { return block_number / kEvrprogpowEpochLength; }

struct ProgpowResult {
    Hash256 final_hash;
    Hash256 mix_hash;
};

ProgpowResult progpow_hash(const EpochContext& context, int block_number,
                            const Hash256& header_hash, uint64_t nonce);

ProgpowResult progpow_hash_full(const EpochContext& context, int block_number,
                               const Hash256& header_hash, uint64_t nonce,
                               const std::vector<Hash512>& dataset);

ProgpowResult firopow_hash(const EpochContext& context, int block_number,
                           const Hash256& header_hash, uint64_t nonce);
ProgpowResult firopow_hash_full(const EpochContext& context, int block_number,
                                const Hash256& header_hash, uint64_t nonce,
                                const std::vector<Hash512>& dataset);

ProgpowResult evrprogpow_hash(const EpochContext& context, int block_number,
                              const Hash256& header_hash, uint64_t nonce);
ProgpowResult evrprogpow_hash_full(const EpochContext& context, int block_number,
                                   const Hash256& header_hash, uint64_t nonce,
                                   const std::vector<Hash512>& dataset);

}
