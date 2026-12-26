#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

#include <nlohmann/json.hpp>

namespace floppa {

constexpr size_t kCryptoNoteMinBlobBytes = 76;
constexpr size_t kCryptoNoteMaxBlobBytes = 512;
constexpr size_t kCryptoNoteMaxJobIdBytes = 256;
constexpr size_t kCryptoNoteMaxRpcIdBytes = 256;
constexpr uint64_t kCryptoNoteMaxHeight = 1ull << 32;

struct CryptoNoteJob {
    std::string job_id;
    std::vector<uint8_t> blob;
    size_t nonce_offset = 0;
    uint64_t target = 0;
    bool has_height = false;
    uint64_t height = 0;
    std::array<uint8_t, 32> seed_hash{};
    bool nicehash = false;
    uint32_t pool_nonce = 0;
    uint64_t sequence = 0;
    uint64_t source_generation = 0;
};

bool parse_cryptonote_target(std::string_view hex, uint64_t& out);
bool cryptonote_nonce_offset(const std::vector<uint8_t>& blob, size_t& out);
bool parse_cryptonote_job(const nlohmann::json& params, std::string_view expected_algorithm, CryptoNoteJob& out,
                          std::string& error);

bool cryptonote_hash_meets_target(const uint8_t hash[32], uint64_t target);

bool cryptonote_same_nonce_space(const CryptoNoteJob& a, const CryptoNoteJob& b);

struct CryptoNoteNonceRange {
    uint32_t first = 0;
    uint32_t count = 1;
};
CryptoNoteNonceRange cryptonote_nonce_range(const CryptoNoteJob& job, unsigned agents, unsigned agent);
double cryptonote_hashes_per_share(uint64_t target);
void cryptonote_write_nonce(std::vector<uint8_t>& blob, size_t offset, uint32_t nonce);

std::string cryptonote_login_line(int request_id, const std::string& login, const std::string& password,
                                  const std::string& agent, std::string_view algorithm);
std::string cryptonote_submit_line(int request_id, const std::string& rpc_id, const std::string& job_id, uint32_t nonce,
                                   const uint8_t hash[32]);
std::string cryptonote_keepalive_line(int request_id, const std::string& rpc_id);

enum class CryptoNoteVerdict { Accepted, Rejected, Malformed };
CryptoNoteVerdict classify_cryptonote_response(const nlohmann::json& message, std::string& reason);

}
