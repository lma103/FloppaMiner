#pragma once

#include <cstdint>

#include "ethash_cache.hpp"
#include "progpow.hpp"

namespace floppa {

constexpr int kEtchashEpochLength = 60000;
constexpr int kEthashEpochLength = 30000;

constexpr int kEthashDatasetParents = 256;

inline int etchash_epoch(int block_number) { return block_number / kEtchashEpochLength; }
inline int ethash_epoch(int block_number) { return block_number / kEthashEpochLength; }

ProgpowResult etchash_hash(const EpochContext& context, const Hash256& header_hash, uint64_t nonce);
ProgpowResult etchash_hash_full(const EpochContext& context, const Hash256& header_hash, uint64_t nonce,
                               const std::vector<Hash512>& dataset);

}
