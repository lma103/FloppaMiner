#include "crypto/autolykos.hpp"

#include <cstring>

#include "crypto/blake2b.hpp"

namespace floppa {
namespace {

struct MConstant {
    uint8_t bytes[kAutolykosMSize];
    MConstant() {
        for (uint64_t i = 0; i < 1024; ++i)
            for (int b = 0; b < 8; ++b) bytes[8 * i + b] = static_cast<uint8_t>(i >> (56 - 8 * b));
    }
};

const MConstant& m_constant() {
    static const MConstant instance;
    return instance;
}

inline void put_be32(uint8_t* out, uint32_t value) {
    out[0] = static_cast<uint8_t>(value >> 24);
    out[1] = static_cast<uint8_t>(value >> 16);
    out[2] = static_cast<uint8_t>(value >> 8);
    out[3] = static_cast<uint8_t>(value);
}

inline uint32_t get_be32(const uint8_t* p) {
    return static_cast<uint32_t>(p[0]) << 24 | static_cast<uint32_t>(p[1]) << 16 | static_cast<uint32_t>(p[2]) << 8 | p[3];
}

void hash_index_height_m(uint32_t index, uint32_t height, uint8_t out[32]) {
    uint8_t prefix[8];
    put_be32(prefix, index);
    put_be32(prefix + 4, height);
    Blake2bState state;
    blake2b_init(state, 32);
    blake2b_update(state, prefix, sizeof(prefix));
    blake2b_update(state, autolykos_m(), kAutolykosMSize);
    blake2b_final(state, out);
}

struct ScratchContext {
    uint32_t height;
};

void scratch_lookup(void* context, uint32_t index, uint8_t out[32]) {
    autolykos_element(index, static_cast<ScratchContext*>(context)->height, out);
}

}

uint32_t autolykos_n(uint32_t height) {
    constexpr uint32_t base = 1u << 26;
    if (height > kAutolykosNIncreaseMaxHeight) height = kAutolykosNIncreaseMaxHeight;
    if (height < kAutolykosNIncreaseStart) return base;
    const uint32_t iterations = (height - kAutolykosNIncreaseStart) / kAutolykosNIncreasePeriod + 1;
    uint64_t step = base;
    for (uint32_t i = 0; i < iterations; ++i) step = step / 100 * 105;
    return static_cast<uint32_t>(step);
}

const uint8_t* autolykos_m() { return m_constant().bytes; }

void autolykos_element(uint32_t index, uint32_t height, uint8_t out[32]) {
    hash_index_height_m(index, height, out);
    out[0] = 0;
}

uint32_t autolykos_first_index(const uint8_t msg[32], const uint8_t nonce_be[8], uint32_t n) {
    uint8_t buffer[40];
    std::memcpy(buffer, msg, 32);
    std::memcpy(buffer + 32, nonce_be, 8);
    uint8_t hash[32];
    blake2b(hash, 32, buffer, sizeof(buffer));
    uint64_t prei8 = 0;
    for (int i = 24; i < 32; ++i) prei8 = (prei8 << 8) | hash[i];
    return static_cast<uint32_t>(prei8 % n);
}

void autolykos_hit_with_lookup(const uint8_t msg[32], const uint8_t nonce_be[8], uint32_t height,
                               AutolykosElementLookup lookup, void* context, uint8_t hit[32]) {
    const uint32_t n = autolykos_n(height);
    const uint32_t i = autolykos_first_index(msg, nonce_be, n);

    uint8_t e[32];
    lookup(context, i, e);

    uint8_t seed[71];
    std::memcpy(seed, e + 1, 31);
    std::memcpy(seed + 31, msg, 32);
    std::memcpy(seed + 63, nonce_be, 8);
    uint8_t seed_hash[32];
    blake2b(seed_hash, 32, seed, sizeof(seed));
    uint8_t extended[35];
    std::memcpy(extended, seed_hash, 32);
    std::memcpy(extended + 32, seed_hash, 3);

    uint8_t sum[32] = {};
    for (uint32_t k = 0; k < kAutolykosK; ++k) {
        const uint32_t index = get_be32(extended + k) % n;
        uint8_t element[32];
        lookup(context, index, element);
        unsigned carry = 0;
        for (int b = 31; b >= 0; --b) {
            const unsigned total = static_cast<unsigned>(sum[b]) + element[b] + carry;
            sum[b] = static_cast<uint8_t>(total);
            carry = total >> 8;
        }
    }
    blake2b(hit, 32, sum, sizeof(sum));
}

void autolykos_hit(const uint8_t msg[32], const uint8_t nonce_be[8], uint32_t height, uint8_t hit[32]) {
    ScratchContext context{height};
    autolykos_hit_with_lookup(msg, nonce_be, height, &scratch_lookup, &context, hit);
}

}
