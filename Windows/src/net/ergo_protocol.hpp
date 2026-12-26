#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include <nlohmann/json.hpp>

#include "net/pow_job.hpp"

namespace floppa {

constexpr size_t kErgoMaxJobIdBytes = 128;
constexpr size_t kErgoMaxExtranonceBytes = 7;
constexpr uint32_t kErgoMaxSaneHeight = 100000000;

struct ErgoSubscription {
    std::vector<uint8_t> extranonce1;
};

bool parse_ergo_subscribe_result(const nlohmann::json& result, ErgoSubscription& out, std::string& error);

bool parse_ergo_notify(const nlohmann::json& params, PowJob& out, std::string& error);

bool parse_ergo_set_difficulty(const nlohmann::json& params, double& out);

std::string ergo_subscribe_line(int request_id, const std::string& agent);
std::string ergo_authorize_line(int request_id, const std::string& worker, const std::string& password);
std::string ergo_submit_line(int request_id, const std::string& worker, const PowJob& job, uint64_t nonce);

enum class ErgoVerdict { Accepted, Rejected, Malformed };
ErgoVerdict classify_ergo_response(const nlohmann::json& message, std::string& reason);

}
