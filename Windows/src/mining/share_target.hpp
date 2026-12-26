#pragma once

#include <cstring>

#include "crypto/keccak.hpp"

namespace floppa {

inline bool ethash_hash_meets_boundary(const Hash256& final_hash, const Hash256& boundary) {
    return std::memcmp(final_hash.bytes, boundary.bytes, sizeof(final_hash.bytes)) <= 0;
}

}
