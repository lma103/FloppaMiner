#pragma once

#include <cstddef>
#include <cstdint>

namespace floppa {

constexpr size_t kKHeavyHashDim = 64;
constexpr size_t kKHeavyHashBlobSize = 40;

struct KHeavyHashMatrix {
    uint16_t cells[kKHeavyHashDim][kKHeavyHashDim];
};

struct KHeavyHashJob {
    KHeavyHashMatrix matrix;
    uint64_t pow_state[25];
};

void kheavyhash_generate_matrix(const uint8_t pre_pow_hash[32], KHeavyHashMatrix& out);
int kheavyhash_matrix_rank(const KHeavyHashMatrix& matrix);
void kheavyhash_heavy_hash(const KHeavyHashMatrix& matrix, const uint8_t input[32], uint8_t out[32]);

void kheavyhash_prepare(const uint8_t pre_pow_hash[32], uint64_t timestamp, KHeavyHashJob& out);
void kheavyhash_pow(const KHeavyHashJob& job, uint64_t nonce, uint8_t out[32]);

bool kheavyhash_meets_target(const uint8_t pow_le[32], const uint8_t target_be[32]);

const uint64_t* kheavyhash_pow_initial_state();
const uint64_t* kheavyhash_heavy_initial_state();

}
