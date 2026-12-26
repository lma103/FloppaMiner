#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include <nlohmann/json.hpp>

#include "net/pow_job.hpp"

namespace floppa {

constexpr size_t kAlephiumMaxJobIdBytes = 128;
constexpr size_t kAlephiumMaxExtranonceBytes = 6;

bool parse_alephium_extranonce(const nlohmann::json& params, std::vector<uint8_t>& out, std::string& error);

bool parse_alephium_job(const nlohmann::json& job_object, PowJob& out, std::string& error);

bool parse_alephium_set_difficulty(const nlohmann::json& params, double& out);

std::string alephium_subscribe_line(int request_id, const std::string& agent);
std::string alephium_authorize_line(int request_id, const std::string& login, const std::string& password);
std::string alephium_submit_line(int request_id, const std::string& worker, const PowJob& job, uint64_t nonce);

enum class AlephiumVerdict { Accepted, Rejected, Malformed };
AlephiumVerdict classify_alephium_response(const nlohmann::json& message, std::string& reason);

}
