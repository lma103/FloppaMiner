#pragma once

#include <cstddef>
#include <cstdint>
#include <vector>

namespace floppa {

constexpr uint32_t kArgon2Version10 = 0x10;
constexpr uint32_t kArgon2Version13 = 0x13;
constexpr uint32_t kArgon2dMaxMemoryKib = 262144;

struct Argon2dParams {
    uint32_t iterations = 1;
    uint32_t memory_kib = 32;
    uint32_t lanes = 1;
    uint32_t version = kArgon2Version13;
};

bool argon2d_params_valid(const Argon2dParams& params, size_t tag_size);

class Argon2dHasher {
public:
    bool hash(const uint8_t* password, size_t password_size, const uint8_t* salt, size_t salt_size, const Argon2dParams& params,
              uint8_t* out, size_t out_size, const uint8_t* secret = nullptr, size_t secret_size = 0, const uint8_t* ad = nullptr,
              size_t ad_size = 0);

private:
    std::vector<uint64_t> memory_;
};

}
