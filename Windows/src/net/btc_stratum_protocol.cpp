#include "net/btc_stratum_protocol.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>

#include "crypto/hex.hpp"
#include "crypto/sha256.hpp"
#include "net/bounded_json.hpp"

namespace floppa {
namespace {

bool is_hex_string(const std::string& text) {
    for (char c : text)
        if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F'))) return false;
    return true;
}

bool hex_to_vector(const std::string& hex, std::vector<uint8_t>& out) {
    if (hex.size() % 2 != 0 || !is_hex_string(hex)) return false;
    std::vector<uint8_t> bytes(hex.size() / 2);
    if (!bytes.empty() && !hex_to_bytes(hex, bytes.data(), bytes.size())) return false;
    out = std::move(bytes);
    return true;
}

bool hex_u32(const nlohmann::json& value, uint32_t& out, std::string* text = nullptr) {
    if (!value.is_string()) return false;
    const std::string hex = value.get<std::string>();
    if (hex.size() != 8 || !is_hex_string(hex)) return false;
    uint8_t bytes[4];
    if (!hex_to_bytes(hex, bytes, 4)) return false;
    out = (static_cast<uint32_t>(bytes[0]) << 24) | (static_cast<uint32_t>(bytes[1]) << 16) | (static_cast<uint32_t>(bytes[2]) << 8) |
          bytes[3];
    if (text) *text = hex;
    return true;
}

void put_le32(uint8_t* out, uint32_t value) {
    for (int b = 0; b < 4; ++b) out[b] = static_cast<uint8_t>(value >> (8 * b));
}

}

bool parse_btc_subscribe_result(const nlohmann::json& result, BtcSubscription& out, std::string& error) {
    if (!result.is_array() || result.size() < 3 || !result[1].is_string()) {
        error = "mining.subscribe result is not [subscriptions, extranonce1, extranonce2 size]";
        return false;
    }
    BtcSubscription parsed;
    if (!hex_to_vector(result[1].get<std::string>(), parsed.extranonce1) || parsed.extranonce1.size() > kBtcMaxExtranonce2) {
        error = "extranonce1 is not up to 8 bytes of hex";
        return false;
    }
    int size = 0;
    if (!json_integer_in_range(result[2], 1, static_cast<int>(kBtcMaxExtranonce2), size)) {
        error = "extranonce2 size is not between 1 and 8";
        return false;
    }
    parsed.extranonce2_size = static_cast<size_t>(size);
    out = std::move(parsed);
    return true;
}

bool parse_btc_set_extranonce(const nlohmann::json& params, BtcSubscription& out, std::string& error) {
    if (!params.is_array() || params.size() < 2 || !params[0].is_string()) {
        error = "set_extranonce is not [extranonce1, extranonce2 size]";
        return false;
    }
    BtcSubscription parsed;
    if (!hex_to_vector(params[0].get<std::string>(), parsed.extranonce1) || parsed.extranonce1.size() > kBtcMaxExtranonce2) {
        error = "extranonce1 is not up to 8 bytes of hex";
        return false;
    }
    int size = 0;
    if (!json_integer_in_range(params[1], 1, static_cast<int>(kBtcMaxExtranonce2), size)) {
        error = "extranonce2 size is not between 1 and 8";
        return false;
    }
    parsed.extranonce2_size = static_cast<size_t>(size);
    out = std::move(parsed);
    return true;
}

bool parse_btc_notify(const nlohmann::json& params, BtcTemplate& out, std::string& error) {
    if (!params.is_array() || params.size() < 8) {
        error = "expected [job, prevhash, coinbase1, coinbase2, branches, version, nbits, ntime, clean]";
        return false;
    }
    BtcTemplate tpl;
    if (!params[0].is_string() || params[0].get<std::string>().empty() || params[0].get<std::string>().size() > 128) {
        error = "invalid job id";
        return false;
    }
    tpl.job_id = params[0].get<std::string>();
    std::vector<uint8_t> prevhash;
    if (!params[1].is_string() || !hex_to_vector(params[1].get<std::string>(), prevhash) || prevhash.size() != 32) {
        error = "previous hash is not 32 bytes of hex";
        return false;
    }
    std::copy(prevhash.begin(), prevhash.end(), tpl.prevhash.begin());
    if (!params[2].is_string() || !hex_to_vector(params[2].get<std::string>(), tpl.coinbase1) || tpl.coinbase1.empty() ||
        tpl.coinbase1.size() > kBtcMaxCoinbasePart) {
        error = "coinbase part 1 is not hex";
        return false;
    }
    if (!params[3].is_string() || !hex_to_vector(params[3].get<std::string>(), tpl.coinbase2) ||
        tpl.coinbase2.size() > kBtcMaxCoinbasePart) {
        error = "coinbase part 2 is not hex";
        return false;
    }
    if (!params[4].is_array() || params[4].size() > kBtcMaxBranches) {
        error = "merkle branch is not a short list";
        return false;
    }
    for (const auto& entry : params[4]) {
        std::vector<uint8_t> branch;
        if (!entry.is_string() || !hex_to_vector(entry.get<std::string>(), branch) || branch.size() != 32) {
            error = "merkle branch entry is not 32 bytes of hex";
            return false;
        }
        std::array<uint8_t, 32> item{};
        std::copy(branch.begin(), branch.end(), item.begin());
        tpl.branches.push_back(item);
    }
    if (!hex_u32(params[5], tpl.version) || !hex_u32(params[6], tpl.nbits) || !hex_u32(params[7], tpl.ntime, &tpl.ntime_text)) {
        error = "version, nbits or ntime is not 8 hex digits";
        return false;
    }
    if (params.size() >= 9 && params[8].is_boolean()) tpl.clean = params[8].get<bool>();
    out = std::move(tpl);
    return true;
}

bool parse_btc_set_difficulty(const nlohmann::json& params, double& out) {
    if (!params.is_array() || params.empty() || !params[0].is_number()) return false;
    const double value = params[0].get<double>();
    if (!std::isfinite(value) || value <= 0.0 || value > 1e18) return false;
    out = value;
    return true;
}

void btc_build_header(const BtcTemplate& tpl, const BtcSubscription& subscription, const std::vector<uint8_t>& extranonce2,
                      uint8_t header[kBtcHeaderSize]) {
    std::vector<uint8_t> coinbase;
    coinbase.reserve(tpl.coinbase1.size() + subscription.extranonce1.size() + extranonce2.size() + tpl.coinbase2.size());
    coinbase.insert(coinbase.end(), tpl.coinbase1.begin(), tpl.coinbase1.end());
    coinbase.insert(coinbase.end(), subscription.extranonce1.begin(), subscription.extranonce1.end());
    coinbase.insert(coinbase.end(), extranonce2.begin(), extranonce2.end());
    coinbase.insert(coinbase.end(), tpl.coinbase2.begin(), tpl.coinbase2.end());
    uint8_t root[32];
    sha256d(coinbase.data(), coinbase.size(), root);
    for (const auto& branch : tpl.branches) {
        uint8_t pair[64];
        std::memcpy(pair, root, 32);
        std::memcpy(pair + 32, branch.data(), 32);
        sha256d(pair, sizeof(pair), root);
    }
    std::memset(header, 0, kBtcHeaderSize);
    put_le32(header, tpl.version);
    for (size_t word = 0; word < 8; ++word)
        for (size_t b = 0; b < 4; ++b) header[4 + 4 * word + b] = tpl.prevhash[4 * word + (3 - b)];
    std::memcpy(header + 36, root, 32);
    put_le32(header + 68, tpl.ntime);
    put_le32(header + 72, tpl.nbits);
}

std::vector<uint8_t> btc_extranonce2_bytes(uint64_t value, size_t size) {
    std::vector<uint8_t> out(size, 0);
    for (size_t i = 0; i < size && i < 8; ++i) out[size - 1 - i] = static_cast<uint8_t>(value >> (8 * i));
    return out;
}

void BtcHeaderSource::build(uint64_t extranonce2, uint8_t header[kBtcHeaderSize]) const {
    btc_build_header(template_, subscription_, btc_extranonce2_bytes(extranonce2, subscription_.extranonce2_size), header);
}

U256Be btc_share_target(double difficulty, unsigned diff1_extra_bits) {
    U256Be diff1{};
    diff1[4] = 0xff;
    diff1[5] = 0xff;
    if (!std::isfinite(difficulty) || difficulty <= 0.0 || diff1_extra_bits > 32) return U256Be{};
    return u256_be_scale(diff1, std::ldexp(1.0, static_cast<int>(diff1_extra_bits)) / difficulty);
}

U256Be btc_require_zero_prefix(const U256Be& target, unsigned prefix_bytes) {
    if (prefix_bytes > target.size()) prefix_bytes = static_cast<unsigned>(target.size());
    bool clear = true;
    for (unsigned i = 0; i < prefix_bytes; ++i) clear = clear && target[i] == 0;
    if (clear) return target;
    U256Be out;
    out.fill(0xff);
    for (unsigned i = 0; i < prefix_bytes; ++i) out[i] = 0;
    return out;
}

std::string btc_subscribe_line(int request_id, const std::string& agent) {
    return nlohmann::json{{"id", request_id}, {"method", "mining.subscribe"}, {"params", nlohmann::json::array({agent})}}.dump();
}

std::string btc_authorize_line(int request_id, const std::string& login, const std::string& password) {
    return nlohmann::json{{"id", request_id}, {"method", "mining.authorize"}, {"params", nlohmann::json::array({login, password})}}.dump();
}

std::string btc_submit_line(int request_id, const std::string& worker, const PowJob& job, uint64_t nonce) {
    uint8_t bytes[4];
    for (int b = 0; b < 4; ++b) bytes[b] = static_cast<uint8_t>(nonce >> (24 - 8 * b));
    const size_t extranonce2_size = job.extra_hex.size() / 2;
    const std::vector<uint8_t> extranonce2 = btc_extranonce2_bytes(nonce >> 32, extranonce2_size);
    return nlohmann::json{{"id", request_id},
                          {"method", "mining.submit"},
                          {"params", nlohmann::json::array({worker, job.job_id, to_hex(extranonce2.data(), extranonce2.size()), job.time_hex,
                                                            to_hex(bytes, 4)})}}
        .dump();
}

BtcVerdict classify_btc_response(const nlohmann::json& message, std::string& reason) {
    const auto error = message.find("error");
    if (error != message.end() && !error->is_null()) {
        reason = error->dump();
        return BtcVerdict::Rejected;
    }
    const auto result = message.find("result");
    if (result == message.end() || !result->is_boolean()) {
        reason = "no boolean result";
        return BtcVerdict::Malformed;
    }
    if (result->get<bool>()) return BtcVerdict::Accepted;
    reason = "result false";
    return BtcVerdict::Rejected;
}

}
