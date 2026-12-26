#pragma once

#include <cstdint>

namespace floppa {

struct NonceRange {
    uint64_t base = 0;
    uint64_t size = 0;
};

inline uint64_t nonce_span_for_extranonce(int extranonce_bits) {
    if (extranonce_bits <= 0) return UINT64_MAX;
    if (extranonce_bits >= 64) return 1;
    return 1ull << (64 - extranonce_bits);
}

inline constexpr uint64_t kGpuSpanNumerator = 15;
inline constexpr uint64_t kGpuSpanDenominator = 16;

inline NonceRange nonce_range_for_agent(uint64_t extranonce_prefix, int extranonce_bits, unsigned gpu_count,
                                         unsigned cpu_count, unsigned agent_index) {
    NonceRange range;
    if (agent_index >= gpu_count + cpu_count) return range;

    const uint64_t span = nonce_span_for_extranonce(extranonce_bits);

    uint64_t gpu_span = 0;
    if (gpu_count > 0) gpu_span = cpu_count > 0 ? span / kGpuSpanDenominator * kGpuSpanNumerator : span;
    const uint64_t cpu_span = span - gpu_span;

    if (agent_index < gpu_count) {
        const uint64_t per_gpu = gpu_span / gpu_count;
        range.base = extranonce_prefix + per_gpu * agent_index;
        range.size = per_gpu;
    } else {
        const uint64_t per_cpu = cpu_span / cpu_count;
        const uint64_t cpu_index = agent_index - gpu_count;
        range.base = extranonce_prefix + gpu_span + per_cpu * cpu_index;
        range.size = per_cpu;
    }
    return range;
}

inline uint64_t wrap_nonce_to_range(uint64_t nonce, const NonceRange& range) {
    if (range.size == 0) return range.base;
    return (nonce - range.base >= range.size) ? range.base + (nonce - range.base) % range.size : nonce;
}

struct NonceDispatch {
    uint64_t start = 0;
    uint64_t batch = 0;
    bool exhausted = false;
};

inline NonceDispatch next_nonce_dispatch(uint64_t nonce, const NonceRange& range, uint64_t batch,
                                          uint64_t granularity) {
    NonceDispatch out;
    out.start = nonce;
    if (granularity == 0) granularity = 1;
    const uint64_t offset = nonce - range.base;
    if (range.size == 0 || offset >= range.size) {
        out.exhausted = true;
        return out;
    }
    const uint64_t remaining = range.size - offset;
    const uint64_t available = batch < remaining ? batch : remaining;
    out.batch = available / granularity * granularity;
    out.exhausted = out.batch == 0;
    return out;
}

}
