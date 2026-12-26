#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include <nlohmann/json.hpp>

#include "crypto/uint256_be.hpp"
#include "net/pow_job.hpp"

namespace floppa {

constexpr size_t kKaspaMaxJobIdBytes = 128;
constexpr size_t kKaspaMaxExtranonceBytes = 6;
constexpr size_t kKaspaBlobSize = 40;

struct KaspaSubscription {
    std::vector<uint8_t> extranonce;
};

bool parse_kaspa_subscribe_result(const nlohmann::json& result, KaspaSubscription& out, std::string& error);

bool parse_kaspa_extranonce(const nlohmann::json& params, std::vector<uint8_t>& out, std::string& error);

bool parse_kaspa_notify(const nlohmann::json& params, PowJob& out, std::string& error);

bool parse_kaspa_set_difficulty(const nlohmann::json& params, double& out);

U256Be kaspa_share_target(double difficulty);

std::string kaspa_subscribe_line(int request_id, const std::string& agent);
std::string kaspa_authorize_line(int request_id, const std::string& worker, const std::string& password);
enum class KaspaNonceForm { Whole, AfterExtranonce };

std::string kaspa_submit_line(int request_id, const std::string& worker, const PowJob& job, uint64_t nonce,
                              KaspaNonceForm form = KaspaNonceForm::Whole);

enum class KaspaVerdict { Accepted, Rejected, Malformed };
KaspaVerdict classify_kaspa_response(const nlohmann::json& message, std::string& reason);

}
