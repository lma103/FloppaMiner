#pragma once

#include <array>
#include <cstdint>
#include <string>
#include <vector>

#include <nlohmann/json.hpp>

#include "crypto/uint256_be.hpp"
#include "net/pow_job.hpp"

namespace floppa {

constexpr size_t kBtcHeaderSize = 80;
constexpr size_t kBtcNonceOffset = 76;
constexpr size_t kBtcMaxCoinbasePart = 4096;
constexpr size_t kBtcMaxBranches = 32;
constexpr size_t kBtcMaxExtranonce2 = 8;

struct BtcSubscription {
    std::vector<uint8_t> extranonce1;
    size_t extranonce2_size = 4;
};

struct BtcTemplate {
    std::string job_id;
    std::array<uint8_t, 32> prevhash{};
    std::vector<uint8_t> coinbase1;
    std::vector<uint8_t> coinbase2;
    std::vector<std::array<uint8_t, 32>> branches;
    uint32_t version = 0;
    uint32_t nbits = 0;
    uint32_t ntime = 0;
    std::string ntime_text;
    bool clean = false;
};

class BtcHeaderSource final : public PowHeaderSource {
public:
    BtcHeaderSource(BtcTemplate tpl, BtcSubscription subscription) : template_(std::move(tpl)), subscription_(std::move(subscription)) {}
    void build(uint64_t extranonce2, uint8_t header[kBtcHeaderSize]) const override;

private:
    BtcTemplate template_;
    BtcSubscription subscription_;
};

std::vector<uint8_t> btc_extranonce2_bytes(uint64_t value, size_t size);

bool parse_btc_subscribe_result(const nlohmann::json& result, BtcSubscription& out, std::string& error);

bool parse_btc_notify(const nlohmann::json& params, BtcTemplate& out, std::string& error);

bool parse_btc_set_difficulty(const nlohmann::json& params, double& out);

bool parse_btc_set_extranonce(const nlohmann::json& params, BtcSubscription& out, std::string& error);

void btc_build_header(const BtcTemplate& tpl, const BtcSubscription& subscription, const std::vector<uint8_t>& extranonce2,
                      uint8_t header[kBtcHeaderSize]);

U256Be btc_share_target(double difficulty, unsigned diff1_extra_bits);

U256Be btc_require_zero_prefix(const U256Be& target, unsigned prefix_bytes);

std::string btc_subscribe_line(int request_id, const std::string& agent);
std::string btc_authorize_line(int request_id, const std::string& login, const std::string& password);
std::string btc_submit_line(int request_id, const std::string& worker, const PowJob& job, uint64_t nonce);

enum class BtcVerdict { Accepted, Rejected, Malformed };
BtcVerdict classify_btc_response(const nlohmann::json& message, std::string& reason);

}
