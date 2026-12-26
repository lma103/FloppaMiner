#pragma once

#include <cstddef>
#include <cstdint>

namespace floppa {

union Hash256 {
    uint64_t words64[4];
    uint32_t words32[8];
    uint8_t bytes[32];
};

union Hash512 {
    uint64_t words64[8];
    uint32_t words32[16];
    uint8_t bytes[64];
};

#if defined(__BYTE_ORDER__) && defined(__ORDER_LITTLE_ENDIAN__)
static_assert(__BYTE_ORDER__ == __ORDER_LITTLE_ENDIAN__,
              "Hash256/Hash512's words32/words64 union members assume little-endian byte order -- this compiler "
              "reports a different one");
#elif !defined(_WIN32)
#error "Cannot verify little-endian byte order on this compiler/platform -- Hash256/Hash512's union views require it"
#endif

inline bool operator==(const Hash256& a, const Hash256& b) {
    for (int i = 0; i < 4; ++i)
        if (a.words64[i] != b.words64[i]) return false;
    return true;
}

void keccakf1600(uint64_t state[25]);

void keccakf800(uint32_t state[25]);

Hash256 keccak256(const uint8_t* data, size_t size);
Hash512 keccak512(const uint8_t* data, size_t size);

inline Hash256 keccak256(const Hash256& h) { return keccak256(h.bytes, sizeof(h.bytes)); }
inline Hash512 keccak512(const Hash256& h) { return keccak512(h.bytes, sizeof(h.bytes)); }
inline Hash512 keccak512(const Hash512& h) { return keccak512(h.bytes, sizeof(h.bytes)); }

}
