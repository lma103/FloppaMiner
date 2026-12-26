#pragma once

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

#include "crypto/uint256_be.hpp"

namespace floppa {

struct PowHeaderSource {
    virtual ~PowHeaderSource() = default;
    virtual void build(uint64_t extranonce2, uint8_t header[80]) const = 0;
};

struct PowJob {
    std::string job_id;
    std::vector<uint8_t> blob;
    uint32_t height = 0;
    U256Be target{};
    std::vector<uint8_t> nonce_prefix;
    uint8_t nonce_size = 8;
    std::string time_hex;
    std::string extra_hex;
    uint8_t chain_from = 0;
    uint8_t chain_to = 0;
    bool clean_jobs = false;
    uint64_t sequence = 0;
    uint64_t source_generation = 0;
    bool paused = false;
    std::shared_ptr<const PowHeaderSource> header_source;
};

inline bool pow_same_search_space(const PowJob& a, const PowJob& b) {
    return a.job_id == b.job_id && a.blob == b.blob && a.height == b.height && a.nonce_prefix == b.nonce_prefix &&
           a.nonce_size == b.nonce_size && a.time_hex == b.time_hex && a.extra_hex == b.extra_hex && a.chain_from == b.chain_from && a.chain_to == b.chain_to &&
           a.source_generation == b.source_generation &&
           a.paused == b.paused;
}

inline bool pow_nonce_layout_valid(const PowJob& job) {
    return job.nonce_size >= 8 && job.nonce_size <= 16 && job.nonce_prefix.size() < job.nonce_size &&
           job.nonce_size - job.nonce_prefix.size() <= 8;
}

inline unsigned pow_counter_bits(const PowJob& job) {
    if (!pow_nonce_layout_valid(job)) return 0;
    return static_cast<unsigned>(8 * (job.nonce_size - job.nonce_prefix.size()));
}

inline uint64_t pow_counter_mask(const PowJob& job) {
    const unsigned bits = pow_counter_bits(job);
    return bits >= 64 ? ~0ULL : ((1ULL << bits) - 1);
}

inline uint64_t pow_nonce_from_counter(const PowJob& job, uint64_t counter) {
    if (!pow_nonce_layout_valid(job)) return 0;
    const uint64_t mask = pow_counter_mask(job);
    if (job.nonce_size > 8) return counter & mask;
    uint64_t prefix = 0;
    for (uint8_t b : job.nonce_prefix) prefix = (prefix << 8) | b;
    const unsigned bits = pow_counter_bits(job);
    return (bits == 64 ? 0 : (prefix << bits)) | (counter & mask);
}

inline bool pow_nonce_has_prefix(const PowJob& job, uint64_t nonce) {
    if (!pow_nonce_layout_valid(job)) return false;
    if (job.nonce_size > 8) return (nonce & ~pow_counter_mask(job)) == 0;
    for (size_t i = 0; i < job.nonce_prefix.size(); ++i)
        if (static_cast<uint8_t>(nonce >> (56 - 8 * i)) != job.nonce_prefix[i]) return false;
    return true;
}

inline void pow_nonce_bytes(const PowJob& job, uint64_t nonce, uint8_t* out) {
    const size_t prefix = job.nonce_prefix.size();
    for (size_t i = 0; i < prefix; ++i) out[i] = job.nonce_prefix[i];
    const size_t rest = job.nonce_size - prefix;
    for (size_t i = 0; i < rest; ++i) out[prefix + i] = static_cast<uint8_t>(nonce >> (8 * (rest - 1 - i)));
}

inline bool pow_same_nonce_space(const PowJob& a, const PowJob& b) {
    return a.blob == b.blob && a.height == b.height && a.nonce_prefix == b.nonce_prefix && a.nonce_size == b.nonce_size &&
           a.time_hex == b.time_hex && a.extra_hex == b.extra_hex && a.chain_from == b.chain_from && a.chain_to == b.chain_to;
}

class PowNonceCursor {
public:
    PowNonceCursor(unsigned device_index, unsigned device_bits, uint64_t start)
        : device_index_(device_index), device_bits_(device_bits), counter_(start) {}

    bool next(const PowJob& job, uint32_t want, uint64_t& base, uint32_t& count) {
        const unsigned counter_bits = pow_counter_bits(job);
        if (want == 0 || device_bits_ >= 32 || counter_bits <= device_bits_ || (device_index_ >> device_bits_) != 0)
            return false;
        const unsigned local_bits = counter_bits - device_bits_;
        const uint64_t mask = local_bits >= 64 ? ~0ULL : (uint64_t{1} << local_bits) - 1;
        if (!has_space_ || !pow_same_nonce_space(space_, job)) {
            space_ = job;
            has_space_ = true;
            covered_ = 0;
        }
        uint64_t n = want;
        if (local_bits < 64) {
            const uint64_t left = mask + 1 - covered_;
            if (left == 0) return false;
            if (left < n) n = left;
        }
        const uint64_t within = counter_ & mask;
        const uint64_t after = mask - within;
        if (after < n - 1) n = after + 1;
        const uint64_t high = device_bits_ == 0 ? 0 : (uint64_t{device_index_} << local_bits);
        base = pow_nonce_from_counter(job, high | within);
        count = static_cast<uint32_t>(n);
        counter_ = (within + n) & mask;
        covered_ += n;
        return true;
    }

private:
    unsigned device_index_;
    unsigned device_bits_;
    uint64_t counter_;
    PowJob space_;
    bool has_space_ = false;
    uint64_t covered_ = 0;
};

}
