#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

#include <nlohmann/json.hpp>

#include "crypto/verushash.hpp"

namespace floppa {

constexpr size_t kVerusMaxJobIdBytes = 128;
constexpr size_t kVerusMaxExtranonceBytes = 7;
constexpr uint32_t kVerusMinSolutionVersion = 4;
constexpr uint32_t kVerusMaxSolutionVersion = 8;
constexpr size_t kVerusMaxThreads = 256;

struct VerusJob {
    std::string job_id;
    std::array<uint8_t, kVerusHeaderSize> header{};
    std::array<uint8_t, kVerusSolutionSize> solution{};
    std::string time_hex;
    bool clean_jobs = false;
    std::vector<uint8_t> extranonce;
    std::array<uint8_t, 32> target{};
    uint64_t sequence = 0;
    uint64_t source_generation = 0;
};

bool parse_verus_target(std::string_view hex, std::array<uint8_t, 32>& out);
bool parse_verus_extranonce(const nlohmann::json& subscribe_result, std::vector<uint8_t>& out);
bool parse_verus_notify(const nlohmann::json& params, VerusJob& out, std::string& error);
uint32_t verus_solution_version(const VerusJob& job);

bool verus_same_search_space(const VerusJob& a, const VerusJob& b);

bool verus_same_nonce_space(const VerusJob& a, const VerusJob& b);

void verus_write_nonce_space(const VerusJob& job, uint32_t session_salt, uint8_t agent, uint64_t counter,
                             uint8_t out[kVerusNonceSpaceSize]);

void verus_build_work(const VerusJob& job, const uint8_t nonce_space[kVerusNonceSpaceSize],
                      uint8_t out[kVerusHashedSize]);

bool verus_hash_meets_target(const std::array<uint8_t, 32>& hash, const std::array<uint8_t, 32>& target);
double verus_hashes_per_share(const std::array<uint8_t, 32>& target);

std::string verus_subscribe_line(int request_id, const std::string& agent);
std::string verus_authorize_line(int request_id, const std::string& worker, const std::string& password);
std::string verus_submit_line(int request_id, const std::string& worker, const VerusJob& job,
                              const uint8_t nonce_space[kVerusNonceSpaceSize]);

enum class VerusVerdict { Accepted, Rejected, Malformed };
VerusVerdict classify_verus_response(const nlohmann::json& message, std::string& reason);

}
