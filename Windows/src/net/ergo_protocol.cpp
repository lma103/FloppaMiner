#include "net/ergo_protocol.hpp"

#include <cmath>

#include "crypto/autolykos.hpp"
#include "crypto/hex.hpp"
#include "net/bounded_json.hpp"

namespace floppa {
namespace {

bool is_hex_string(const std::string& text) {
    for (char c : text)
        if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F'))) return false;
    return true;
}

bool json_to_job_id(const nlohmann::json& value, std::string& out) {
    if (value.is_string()) {
        out = value.get<std::string>();
    } else if (value.is_number_unsigned()) {
        out = std::to_string(value.get<uint64_t>());
    } else if (value.is_number_integer() && value.get<int64_t>() >= 0) {
        out = std::to_string(value.get<int64_t>());
    } else {
        return false;
    }
    return !out.empty() && out.size() <= kErgoMaxJobIdBytes;
}

}

bool parse_ergo_subscribe_result(const nlohmann::json& result, ErgoSubscription& out, std::string& error) {
    if (!result.is_array() || result.size() < 2 || !result[1].is_string()) {
        error = "mining.subscribe result is not [subscriptions, extraNonce1, size]";
        return false;
    }
    const std::string hex = result[1].get<std::string>();
    if (hex.size() % 2 != 0 || hex.size() / 2 > kErgoMaxExtranonceBytes || !is_hex_string(hex)) {
        error = "extraNonce1 is not whole bytes of hex (at most 7)";
        return false;
    }
    std::vector<uint8_t> bytes(hex.size() / 2);
    if (!bytes.empty() && !hex_to_bytes(hex, bytes.data(), bytes.size())) {
        error = "extraNonce1 hex does not parse";
        return false;
    }
    if (result.size() >= 3 && !result[2].is_null()) {
        int size = 0;
        if (!json_integer_in_range(result[2], 1, 8, size) || bytes.size() + static_cast<size_t>(size) != 8) {
            error = "extraNonce1 and extraNonce2 sizes do not make an 8-byte nonce";
            return false;
        }
    }
    out.extranonce1 = std::move(bytes);
    return true;
}

bool parse_ergo_notify(const nlohmann::json& params, PowJob& out, std::string& error) {
    if (!params.is_array() || params.size() < 7) {
        error = "expected at least 7 params";
        return false;
    }
    PowJob job;
    if (!json_to_job_id(params[0], job.job_id)) {
        error = "invalid job id";
        return false;
    }
    uint64_t height = 0;
    if (params[1].is_number_unsigned()) {
        height = params[1].get<uint64_t>();
    } else if (params[1].is_number_integer()) {
        const int64_t signed_height = params[1].get<int64_t>();
        if (signed_height < 0) {
            error = "negative height";
            return false;
        }
        height = static_cast<uint64_t>(signed_height);
    } else if (params[1].is_string()) {
        if (!parse_bounded_unsigned(params[1].get<std::string>(), kErgoMaxSaneHeight, height)) {
            error = "invalid height string";
            return false;
        }
    } else {
        error = "invalid height type";
        return false;
    }
    if (height < kAutolykosV2Height || height > kErgoMaxSaneHeight) {
        error = "height outside Autolykos v2 range";
        return false;
    }
    job.height = static_cast<uint32_t>(height);

    if (!params[2].is_string()) {
        error = "msg is not a string";
        return false;
    }
    job.blob.resize(32);
    if (!hex_to_bytes(params[2].get<std::string>(), job.blob.data(), 32)) {
        error = "msg is not 32 bytes of hex";
        return false;
    }

    if (params[6].is_string()) {
        if (!parse_decimal_u256(params[6].get<std::string>(), job.target)) {
            error = "target b is not a decimal integer below 2^256";
            return false;
        }
    } else if (params[6].is_number_unsigned()) {
        if (!parse_decimal_u256(std::to_string(params[6].get<uint64_t>()), job.target)) {
            error = "invalid numeric target";
            return false;
        }
    } else {
        error = "target b missing";
        return false;
    }
    bool zero = true;
    for (uint8_t b : job.target)
        if (b) { zero = false; break; }
    if (zero) {
        error = "all-zero target";
        return false;
    }
    if (params.size() >= 9) {
        if (params[8].is_boolean()) job.clean_jobs = params[8].get<bool>();
        else if (params[8].is_string()) job.clean_jobs = params[8].get<std::string>() == "true";
    }
    out = std::move(job);
    return true;
}

bool parse_ergo_set_difficulty(const nlohmann::json& params, double& out) {
    if (!params.is_array() || params.empty() || !params[0].is_number()) return false;
    const double value = params[0].get<double>();
    if (!std::isfinite(value) || value <= 0.0) return false;
    out = value;
    return true;
}

std::string ergo_subscribe_line(int request_id, const std::string& agent) {
    return nlohmann::json{{"id", request_id}, {"method", "mining.subscribe"}, {"params", {agent}}}.dump();
}

std::string ergo_authorize_line(int request_id, const std::string& worker, const std::string& password) {
    return nlohmann::json{{"id", request_id}, {"method", "mining.authorize"}, {"params", {worker, password}}}.dump();
}

std::string ergo_submit_line(int request_id, const std::string& worker, const PowJob& job, uint64_t nonce) {
    const std::string nonce_hex = to_hex(nonce);
    const std::string extranonce2_hex = nonce_hex.substr(job.nonce_prefix.size() * 2);
    return nlohmann::json{{"id", request_id},
                          {"method", "mining.submit"},
                          {"params", {worker, job.job_id, extranonce2_hex, "undefined", nonce_hex}}}
        .dump();
}

ErgoVerdict classify_ergo_response(const nlohmann::json& message, std::string& reason) {
    const auto error = message.find("error");
    if (error != message.end() && !error->is_null()) {
        reason = error->dump();
        return ErgoVerdict::Rejected;
    }
    const auto result = message.find("result");
    if (result == message.end() || !result->is_boolean()) {
        reason = "no boolean result";
        return ErgoVerdict::Malformed;
    }
    if (result->get<bool>()) return ErgoVerdict::Accepted;
    reason = "result false";
    return ErgoVerdict::Rejected;
}

}
