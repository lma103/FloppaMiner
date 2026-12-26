#pragma once

#include <cstddef>
#include <cstdint>
#include <vector>

namespace floppa {

constexpr uint32_t kScryptMaxMemory = 256u << 20;

bool scrypt_params_valid(uint32_t n, uint32_t r, uint32_t p);

class ScryptHasher {
public:
    bool hash(const uint8_t* password, size_t password_size, const uint8_t* salt, size_t salt_size, uint32_t n, uint32_t r, uint32_t p,
              uint8_t* out, size_t out_size);

private:
    std::vector<uint32_t> v_;
    std::vector<uint32_t> x_;
    std::vector<uint32_t> y_;
    std::vector<uint8_t> b_;
};

}
