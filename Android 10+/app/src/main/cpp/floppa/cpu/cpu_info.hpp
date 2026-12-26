#pragma once

#include <string>

namespace floppa {

struct CpuFeatures {
    bool aes = false;
    bool avx2 = false;
    bool ssse3 = false;
    bool asimd = false;
    bool arm_aes = false;
    bool pmull = false;
    bool sha1 = false;
    bool sha2 = false;
};

struct CpuInfo {
    CpuFeatures features;
    unsigned logical_cores = 1;
    unsigned fast_cores = 0;
    std::string architecture;
};

CpuInfo detect_cpu();
std::string describe_cpu(const CpuInfo& info);

}
