#pragma once

#include <cstddef>
#include <cstdint>

namespace floppa {

constexpr size_t kNexaMaxNonceSize = 16;

struct NexaPowTrace {
    uint8_t mining_hash[32];
    uint8_t h1[32];
    uint8_t signature[64];
};

bool nexapow_hash(const uint8_t commitment[32], const uint8_t* nonce, size_t nonce_size, uint8_t pow_hash[32],
                  NexaPowTrace* trace = nullptr);

inline bool nexapow_meets_target_le(const uint8_t hash[32], const uint8_t target_le[32]) {
    for (int i = 31; i >= 0; --i) {
        if (hash[i] != target_le[i]) return hash[i] < target_le[i];
    }
    return true;
}

}
