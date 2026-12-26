#pragma once

#include <cstddef>
#include <cstdint>

namespace floppa {

constexpr size_t kAlephiumNonceSize = 24;
constexpr size_t kAlephiumMinHeaderBlob = 40;
constexpr size_t kAlephiumMaxHeaderBlob = 1000;
constexpr unsigned kAlephiumGroups = 4;
constexpr unsigned kAlephiumChains = kAlephiumGroups * kAlephiumGroups;

bool alephium_header_blob_valid(size_t size);

void alephium_hash(const uint8_t* header_blob, size_t blob_size, const uint8_t nonce[kAlephiumNonceSize], uint8_t out[32]);

unsigned alephium_chain_of_hash(const uint8_t hash[32]);

bool alephium_meets_target(const uint8_t hash[32], const uint8_t target_be[32]);

void alephium_nonce_from_number(uint64_t number, uint8_t nonce[kAlephiumNonceSize]);

}
