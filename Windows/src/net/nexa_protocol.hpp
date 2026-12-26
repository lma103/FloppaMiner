#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include <nlohmann/json.hpp>

#include "net/pow_job.hpp"

namespace floppa {

constexpr size_t kNexaMaxJobIdBytes = 128;

struct NexaSubscription {
    std::vector<uint8_t> extranonce1;
    uint8_t nonce_size = 16;
};

bool parse_nexa_extranonce(const nlohmann::json& hex, const nlohmann::json& size, NexaSubscription& out, std::string& error);
bool parse_nexa_subscribe_result(const nlohmann::json& result, NexaSubscription& out, std::string& error);
bool parse_nexa_notify(const nlohmann::json& params, PowJob& out, std::string& error);
bool parse_nexa_set_difficulty(const nlohmann::json& params, double& out);

U256Be nexa_target_for_difficulty(double difficulty);

std::string nexa_subscribe_line(int request_id, const std::string& agent);
std::string nexa_authorize_line(int request_id, const std::string& worker, const std::string& password);
std::string nexa_submit_line(int request_id, const std::string& worker, const PowJob& job, uint64_t nonce);

enum class NexaVerdict { Accepted, Rejected, Malformed };
NexaVerdict classify_nexa_response(const nlohmann::json& message, std::string& reason);

}
