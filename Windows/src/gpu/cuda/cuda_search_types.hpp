#pragma once

#include <cstdint>

#include "gpu/gpu_types.hpp"

namespace floppa {

struct CudaSearchResult {
    uint32_t gid;
    uint32_t mix[8];
};

struct CudaSearchResults {
    CudaSearchResult results[kMaxSearchResults];
    uint32_t count;
    uint32_t canary;
};

}
