#include "crypto/nexapow.hpp"

#include <cstring>

#include "crypto/secp256k1_schnorr.hpp"
#include "crypto/sha256.hpp"

namespace floppa {

bool nexapow_hash(const uint8_t commitment[32], const uint8_t* nonce, size_t nonce_size, uint8_t pow_hash[32],
                  NexaPowTrace* trace) {
    if (nonce_size > kNexaMaxNonceSize) return false;
    uint8_t buffer[32 + 1 + kNexaMaxNonceSize];
    std::memcpy(buffer, commitment, 32);
    buffer[32] = static_cast<uint8_t>(nonce_size);
    if (nonce_size) std::memcpy(buffer + 33, nonce, nonce_size);
    uint8_t mining_hash[32];
    sha256d(buffer, 33 + nonce_size, mining_hash);
    uint8_t h1[32];
    sha256(mining_hash, 32, h1);
    uint8_t signature[64];
    if (!secp256k1_schnorr_sign_nexa(mining_hash, h1, signature)) return false;
    sha256(signature, 64, pow_hash);
    if (trace) {
        std::memcpy(trace->mining_hash, mining_hash, 32);
        std::memcpy(trace->h1, h1, 32);
        std::memcpy(trace->signature, signature, 64);
    }
    return true;
}

}
