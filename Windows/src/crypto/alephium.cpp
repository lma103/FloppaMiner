#include "alephium.hpp"

#include <cstring>

#include "blake3.hpp"

namespace floppa {

bool alephium_header_blob_valid(size_t size) {
    return size >= kAlephiumMinHeaderBlob && size <= kAlephiumMaxHeaderBlob &&
           size + kAlephiumNonceSize <= kBlake3MaxSingleChunk;
}

void alephium_hash(const uint8_t* header_blob, size_t blob_size, const uint8_t nonce[kAlephiumNonceSize], uint8_t out[32]) {
    uint8_t message[kBlake3MaxSingleChunk];
    std::memcpy(message, nonce, kAlephiumNonceSize);
    std::memcpy(message + kAlephiumNonceSize, header_blob, blob_size);
    uint8_t first[32];
    blake3_single_chunk(message, kAlephiumNonceSize + blob_size, first, 32);
    blake3_single_chunk(first, 32, out, 32);
}

unsigned alephium_chain_of_hash(const uint8_t hash[32]) {
    const unsigned big_index = (static_cast<unsigned>(hash[30]) << 8) | hash[31];
    return big_index % kAlephiumChains;
}

bool alephium_meets_target(const uint8_t hash[32], const uint8_t target_be[32]) { return std::memcmp(hash, target_be, 32) <= 0; }

void alephium_nonce_from_number(uint64_t number, uint8_t nonce[kAlephiumNonceSize]) {
    std::memset(nonce, 0, kAlephiumNonceSize);
    for (int b = 0; b < 8; ++b) nonce[b] = static_cast<uint8_t>(number >> (56 - 8 * b));
}

}
