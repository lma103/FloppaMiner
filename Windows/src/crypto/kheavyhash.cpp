#include "kheavyhash.hpp"

#include <cmath>
#include <cstring>

#include "keccak.hpp"

namespace floppa {
namespace {

constexpr uint64_t rotl64(uint64_t value, unsigned shift) { return (value << shift) | (value >> (64 - shift)); }

class Xoshiro256PlusPlus {
public:
    explicit Xoshiro256PlusPlus(const uint8_t seed[32]) {
        for (int i = 0; i < 4; ++i) {
            uint64_t word = 0;
            for (int b = 7; b >= 0; --b) word = (word << 8) | seed[8 * i + b];
            s_[i] = word;
        }
    }

    uint64_t next() {
        const uint64_t result = s_[0] + rotl64(s_[0] + s_[3], 23);
        const uint64_t t = s_[1] << 17;
        s_[2] ^= s_[0];
        s_[3] ^= s_[1];
        s_[1] ^= s_[2];
        s_[0] ^= s_[3];
        s_[2] ^= t;
        s_[3] = rotl64(s_[3], 45);
        return result;
    }

private:
    uint64_t s_[4];
};

void absorb_cshake_prefix(const char* customization, uint64_t state[25]) {
    const size_t name_size = std::strlen(customization);
    uint8_t block[136] = {};
    size_t pos = 0;
    block[pos++] = 0x01;
    block[pos++] = 0x88;
    block[pos++] = 0x01;
    block[pos++] = 0x00;
    block[pos++] = 0x01;
    block[pos++] = static_cast<uint8_t>(8 * name_size);
    std::memcpy(block + pos, customization, name_size);
    std::memset(state, 0, 25 * sizeof(uint64_t));
    for (size_t i = 0; i < 17; ++i) {
        uint64_t lane = 0;
        for (int b = 7; b >= 0; --b) lane = (lane << 8) | block[8 * i + static_cast<size_t>(b)];
        state[i] ^= lane;
    }
    keccakf1600(state);
}

struct InitialStates {
    uint64_t pow[25];
    uint64_t heavy[25];

    InitialStates() {
        absorb_cshake_prefix("ProofOfWorkHash", pow);
        pow[10] ^= 0x04ull;
        pow[16] ^= 0x8000000000000000ull;
        absorb_cshake_prefix("HeavyHash", heavy);
        heavy[4] ^= 0x04ull;
        heavy[16] ^= 0x8000000000000000ull;
    }
};

const InitialStates& initial_states() {
    static const InitialStates states;
    return states;
}

uint64_t load_le64(const uint8_t* bytes) {
    uint64_t value = 0;
    for (int b = 7; b >= 0; --b) value = (value << 8) | bytes[b];
    return value;
}

void store_le64(uint8_t* bytes, uint64_t value) {
    for (int b = 0; b < 8; ++b) bytes[b] = static_cast<uint8_t>(value >> (8 * b));
}

}

const uint64_t* kheavyhash_pow_initial_state() { return initial_states().pow; }
const uint64_t* kheavyhash_heavy_initial_state() { return initial_states().heavy; }

int kheavyhash_matrix_rank(const KHeavyHashMatrix& matrix) {
    constexpr double kEps = 1e-9;
    double work[kKHeavyHashDim][kKHeavyHashDim];
    for (size_t r = 0; r < kKHeavyHashDim; ++r)
        for (size_t c = 0; c < kKHeavyHashDim; ++c) work[r][c] = static_cast<double>(matrix.cells[r][c]);
    int rank = 0;
    bool row_selected[kKHeavyHashDim] = {};
    for (size_t i = 0; i < kKHeavyHashDim; ++i) {
        size_t j = 0;
        while (j < kKHeavyHashDim) {
            if (!row_selected[j] && std::fabs(work[j][i]) > kEps) break;
            ++j;
        }
        if (j == kKHeavyHashDim) continue;
        ++rank;
        row_selected[j] = true;
        for (size_t p = i + 1; p < kKHeavyHashDim; ++p) work[j][p] /= work[j][i];
        for (size_t k = 0; k < kKHeavyHashDim; ++k) {
            if (k == j || !(std::fabs(work[k][i]) > kEps)) continue;
            for (size_t p = i + 1; p < kKHeavyHashDim; ++p) work[k][p] -= work[j][p] * work[k][i];
        }
    }
    return rank;
}

void kheavyhash_generate_matrix(const uint8_t pre_pow_hash[32], KHeavyHashMatrix& out) {
    Xoshiro256PlusPlus generator(pre_pow_hash);
    for (;;) {
        for (size_t row = 0; row < kKHeavyHashDim; ++row) {
            uint64_t value = 0;
            for (size_t col = 0; col < kKHeavyHashDim; ++col) {
                const size_t shift = col % 16;
                if (shift == 0) value = generator.next();
                out.cells[row][col] = static_cast<uint16_t>((value >> (4 * shift)) & 0x0F);
            }
        }
        if (kheavyhash_matrix_rank(out) == static_cast<int>(kKHeavyHashDim)) return;
    }
}

void kheavyhash_heavy_hash(const KHeavyHashMatrix& matrix, const uint8_t input[32], uint8_t out[32]) {
    uint8_t vec[64];
    for (size_t i = 0; i < 32; ++i) {
        vec[2 * i] = input[i] >> 4;
        vec[2 * i + 1] = input[i] & 0x0F;
    }
    uint8_t product[32];
    for (size_t i = 0; i < 32; ++i) {
        uint16_t sum1 = 0;
        uint16_t sum2 = 0;
        for (size_t j = 0; j < 64; ++j) {
            sum1 = static_cast<uint16_t>(sum1 + matrix.cells[2 * i][j] * vec[j]);
            sum2 = static_cast<uint16_t>(sum2 + matrix.cells[2 * i + 1][j] * vec[j]);
        }
        product[i] = static_cast<uint8_t>((((sum1 >> 10) << 4) | (sum2 >> 10)) ^ input[i]);
    }
    uint64_t state[25];
    std::memcpy(state, kheavyhash_heavy_initial_state(), sizeof(state));
    for (size_t i = 0; i < 4; ++i) state[i] ^= load_le64(product + 8 * i);
    keccakf1600(state);
    for (size_t i = 0; i < 4; ++i) store_le64(out + 8 * i, state[i]);
}

void kheavyhash_prepare(const uint8_t pre_pow_hash[32], uint64_t timestamp, KHeavyHashJob& out) {
    kheavyhash_generate_matrix(pre_pow_hash, out.matrix);
    std::memcpy(out.pow_state, kheavyhash_pow_initial_state(), sizeof(out.pow_state));
    for (size_t i = 0; i < 4; ++i) out.pow_state[i] ^= load_le64(pre_pow_hash + 8 * i);
    out.pow_state[4] ^= timestamp;
}

void kheavyhash_pow(const KHeavyHashJob& job, uint64_t nonce, uint8_t out[32]) {
    uint64_t state[25];
    std::memcpy(state, job.pow_state, sizeof(state));
    state[9] ^= nonce;
    keccakf1600(state);
    uint8_t hash[32];
    for (size_t i = 0; i < 4; ++i) store_le64(hash + 8 * i, state[i]);
    kheavyhash_heavy_hash(job.matrix, hash, out);
}

bool kheavyhash_meets_target(const uint8_t pow_le[32], const uint8_t target_be[32]) {
    for (int i = 0; i < 32; ++i) {
        const uint8_t value = pow_le[31 - i];
        if (value != target_be[i]) return value < target_be[i];
    }
    return true;
}

}
