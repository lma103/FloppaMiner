#pragma once

#include <limits>
#include <stdexcept>

#include "crypto/ethash_cache.hpp"

namespace floppa {

inline void validate_gpu_dag_context(const EpochContext& context, int dataset_parents) {
    if (dataset_parents != 256 && dataset_parents != 512)
        throw std::invalid_argument("GPU DAG parent count must be 256 or 512");
    if (context.epoch_number < 0 || context.light_cache.empty() ||
        context.light_cache.size() > (std::numeric_limits<uint32_t>::max)() / 16u)
        throw std::invalid_argument("GPU DAG requires a valid epoch and a nonempty addressable light cache");
    const int minimum_items = dataset_parents == 512 ? 128 : 1;
    if (context.full_dataset_num_items < minimum_items)
        throw std::invalid_argument("GPU DAG is too small for the selected algorithm");
}

}
