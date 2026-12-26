#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include <nlohmann/json.hpp>

#include "crypto/uint256_be.hpp"
#include "net/pow_job.hpp"

namespace floppa {

constexpr size_t kXelisMaxJobIdBytes = 128;
constexpr size_t kXelisWorkSize = 112;
constexpr size_t kXelisExtraNonceSize = 32;
constexpr size_t kXelisPublicKeySize = 32;
constexpr size_t kXelisNonceOffset = 40;
constexpr uint64_t kXelisMaxDifficulty = 1ull << 53;

struct XelisSession {
    std::vector<uint8_t> extranonce;
    std::vector<uint8_t> public_key;
};

bool parse_xelis_subscribe_result(const nlohmann::json& result, XelisSession& out, std::string& error);

bool parse_xelis_extranonce(const nlohmann::json& params, XelisSession& session, std::string& error);

bool parse_xelis_notify(const nlohmann::json& params, PowJob& out, std::string& error);

bool parse_xelis_set_difficulty(const nlohmann::json& params, uint64_t& out);

U256Be xelis_share_target(uint64_t difficulty);

void xelis_apply_session(PowJob& job, const XelisSession& session);

void xelis_write_nonce(const PowJob& job, uint64_t nonce, uint8_t work[kXelisWorkSize]);

std::string xelis_subscribe_line(int request_id, const std::string& agent);
std::string xelis_authorize_line(int request_id, const std::string& login, const std::string& password);
std::string xelis_submit_line(int request_id, const std::string& worker, const PowJob& job, uint64_t nonce);

enum class XelisVerdict { Accepted, Rejected, Malformed };
XelisVerdict classify_xelis_response(const nlohmann::json& message, std::string& reason);

}
