#pragma once

#include <cstddef>
#include <cstdint>
#include <vector>

namespace floppa {

constexpr size_t kSha256dHeaderSize = 80;
constexpr size_t kSha256dNonceOffset = 76;

struct Sha256dJob {
    uint32_t midstate[8];
    uint32_t tail[3];
};

void sha256d_prepare(const uint8_t header[kSha256dHeaderSize], Sha256dJob& out);

uint32_t sha256d_top_word(const Sha256dJob& job, uint32_t nonce);
void sha256d_hash(const Sha256dJob& job, uint32_t nonce, uint8_t out[32]);

bool sha256d_hardware_available();
void sha256d_set_hardware_allowed(bool allowed);
const char* sha256d_scan_implementation();

void sha256d_scan_scalar(const Sha256dJob& job, uint32_t first, uint32_t count, uint32_t top_limit, std::vector<uint32_t>& hits);
void sha256d_scan_hardware(const Sha256dJob& job, uint32_t first, uint32_t count, uint32_t top_limit, std::vector<uint32_t>& hits);
void sha256d_scan(const Sha256dJob& job, uint32_t first, uint32_t count, uint32_t top_limit, std::vector<uint32_t>& hits);

inline uint32_t sha256d_target_top_word(const uint8_t target_be[32]) {
    return static_cast<uint32_t>(target_be[0]) << 24 | static_cast<uint32_t>(target_be[1]) << 16 |
           static_cast<uint32_t>(target_be[2]) << 8 | static_cast<uint32_t>(target_be[3]);
}

}
