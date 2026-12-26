#pragma once

#include <cstddef>
#include <cstdint>
#include <vector>

namespace floppa {

enum class YespowerVersion { V0_5 = 5, V1_0 = 10 };

struct YespowerParams {
    YespowerVersion version = YespowerVersion::V1_0;
    uint32_t n = 2048;
    uint32_t r = 8;
    const uint8_t* pers = nullptr;
    size_t pers_size = 0;
    bool blake2b = false;
};

bool yespower_params_valid(const YespowerParams& params);

class YespowerHasher {
public:
    bool hash(const uint8_t* src, size_t src_size, const YespowerParams& params, uint8_t out[32]);

private:
    std::vector<uint32_t> v_;
    std::vector<uint32_t> b_;
    std::vector<uint32_t> x_;
    std::vector<uint32_t> s_;
};

}
