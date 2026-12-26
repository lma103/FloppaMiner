#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>

namespace floppa {

inline constexpr double kFullIntensityBatchSeconds = 0.080;
inline constexpr uint64_t kFullIntensityBatchGrowth = 4;

inline uint64_t full_intensity_gpu_batch(uint64_t dispatched_batch, double busy_seconds, uint64_t floor_batch,
                                         uint64_t group) {
    if (group == 0 || floor_batch < group) return floor_batch;
    if (dispatched_batch == 0 || !(busy_seconds > 0.0)) return floor_batch;
    const double ceiling = static_cast<double>(floor_batch * kFullIntensityBatchGrowth);
    double wanted = static_cast<double>(dispatched_batch) / busy_seconds * kFullIntensityBatchSeconds;
    wanted = (std::min)(wanted, static_cast<double>(dispatched_batch) * 2.0);
    wanted = std::clamp(wanted, static_cast<double>(floor_batch), ceiling);
    const uint64_t rounded = static_cast<uint64_t>(wanted) / group * group;
    return (std::max)(rounded, floor_batch / group * group);
}

inline constexpr double kDagDispatchTargetSeconds = 0.100;
inline constexpr uint64_t kDagDispatchFirstItems = uint64_t{1} << 16;
inline constexpr uint64_t kDagDispatchMinItems = uint64_t{1} << 12;
inline constexpr uint64_t kDagDispatchAlignment = 256;

inline uint64_t next_dag_dispatch_items(uint64_t dispatched_items, double busy_seconds, uint64_t max_items) {
    if (max_items == 0) return 0;
    const uint64_t floor_items = (std::min)(kDagDispatchMinItems, max_items);
    if (dispatched_items == 0) return (std::min)(kDagDispatchFirstItems, max_items);
    uint64_t items = 0;
    if (!(busy_seconds > 0.0)) {
        items = std::clamp(dispatched_items * 2, floor_items, max_items);
    } else {
        double wanted = static_cast<double>(dispatched_items) / busy_seconds * kDagDispatchTargetSeconds;
        wanted = (std::min)(wanted, static_cast<double>(dispatched_items) * 2.0);
        wanted = std::clamp(wanted, static_cast<double>(floor_items), static_cast<double>(max_items));
        items = static_cast<uint64_t>(wanted);
    }
    return items >= kDagDispatchAlignment ? items / kDagDispatchAlignment * kDagDispatchAlignment : items;
}

inline uint64_t dag_dispatch_count(uint64_t wanted, uint64_t remaining) {
    const uint64_t count = (std::min)(wanted, remaining);
    if (count == remaining && remaining > kDagDispatchAlignment && remaining % kDagDispatchAlignment != 0)
        return remaining - remaining % kDagDispatchAlignment;
    return count;
}

inline size_t aligned_global_size(uint64_t count) {
    return static_cast<size_t>((count + kDagDispatchAlignment - 1) / kDagDispatchAlignment * kDagDispatchAlignment);
}

}
