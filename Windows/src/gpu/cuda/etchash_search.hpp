#pragma once

#include <cstdint>

#include "cuda_search_types.hpp"

namespace floppa {

inline constexpr int kEtchashBlockSize = 256;

void launch_etchash_search(uint64_t global_size, CudaSearchResults* out, const uint32_t* header,
                            const uint32_t* dag, uint32_t dag_num_items_2048, uint64_t start_nonce,
                            uint64_t boundary_hi64, uint32_t full_dataset_num_items);

}
