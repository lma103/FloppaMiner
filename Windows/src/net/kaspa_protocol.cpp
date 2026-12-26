#include "net/kaspa_protocol.hpp"

#include <cmath>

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
    return !out.empty() && out.size() <= kKaspaMaxJobIdBytes;
}

bool hex_to_vector(const std::string& hex, std::vector<uint8_t>& out) {
    if (hex.size() % 2 != 0 || !is_hex_string(hex)) return false;
    std::vector<uint8_t> bytes(hex.size() / 2);
    if (!bytes.empty() && !hex_to_bytes(hex, bytes.data(), bytes.size())) return false;
    out = std::move(bytes);
    return true;
}

void put_le64(std::vector<uint8_t>& out, size_t offset, uint64_t value) {
    for (size_t b = 0; b < 8; ++b) out[offset + b] = static_cast<uint8_t>(value >> (8 * b));
}

bool json_to_u64(const nlohmann::json& value, uint64_t& out) {
    if (value.is_number_unsigned()) {
        out = value.get<uint64_t>();
        return true;
    }
    if (value.is_number_integer() && value.get<int64_t>() >= 0) {
        out = static_cast<uint64_t>(value.get<int64_t>());
        return true;
    }
    return false;
}

}

bool parse_kaspa_extranonce(const nlohmann::json& params, std::vector<uint8_t>& out, std::string& error) {
    if (!params.is_array() || params.empty() || !params[0].is_string()) {
        error = "extranonce is not [hex, size]";
        return false;
    }
    std::vector<uint8_t> bytes;
    if (!hex_to_vector(params[0].get<std::string>(), bytes) || bytes.size() > kKaspaMaxExtranonceBytes) {
        error = "extranonce is not whole bytes of hex (at most 6)";
        return false;
    }
    if (params.size() >= 2 && !params[1].is_null()) {
        int size = 0;
        const bool in_range = json_integer_in_range(params[1], 0, 8, size);
        if (!in_range || (static_cast<size_t>(size) != bytes.size() && static_cast<size_t>(size) + bytes.size() != 8)) {
            error = "extranonce size does not fit an 8-byte nonce";
            return false;
        }
    }
    out = std::move(bytes);
    return true;
}

bool parse_kaspa_subscribe_result(const nlohmann::json& result, KaspaSubscription& out, std::string& error) {
    out.extranonce.clear();
    if (result.is_boolean()) return true;
    if (!result.is_array()) {
        error = "mining.subscribe result is neither a boolean nor an array";
        return false;
    }
    if (result.size() >= 2 && result[1].is_string()) {
        const std::string text = result[1].get<std::string>();
        std::vector<uint8_t> bytes;
        if (!text.empty() && text.size() <= 2 * kKaspaMaxExtranonceBytes && hex_to_vector(text, bytes))
            out.extranonce = std::move(bytes);
    }
    return true;
}

bool parse_kaspa_notify(const nlohmann::json& params, PowJob& out, std::string& error) {
    if (!params.is_array() || params.size() < 2) {
        error = "expected at least 2 params";
        return false;
    }
    PowJob job;
    if (!json_to_job_id(params[0], job.job_id)) {
        error = "invalid job id";
        return false;
    }
    job.blob.assign(kKaspaBlobSize, 0);
    if (params[1].is_array()) {
        if (params[1].size() != 4 || params.size() < 3) {
            error = "header words are not four integers followed by a timestamp";
            return false;
        }
        for (size_t i = 0; i < 4; ++i) {
            uint64_t word = 0;
            if (!json_to_u64(params[1][i], word)) {
                error = "header word is not an unsigned integer";
                return false;
            }
            put_le64(job.blob, 8 * i, word);
        }
        uint64_t timestamp = 0;
        if (!json_to_u64(params[2], timestamp)) {
            error = "timestamp is not an unsigned integer";
            return false;
        }
        put_le64(job.blob, 32, timestamp);
    } else if (params[1].is_string()) {
        const std::string hex = params[1].get<std::string>();
        std::vector<uint8_t> bytes;
        if (!hex_to_vector(hex, bytes)) {
            error = "header is not hex";
            return false;
        }
        if (bytes.size() == kKaspaBlobSize) {
            job.blob = std::move(bytes);
        } else if (bytes.size() == 32 && params.size() >= 3) {
            uint64_t timestamp = 0;
            if (!json_to_u64(params[2], timestamp)) {
                error = "timestamp is not an unsigned integer";
                return false;
            }
            std::copy(bytes.begin(), bytes.end(), job.blob.begin());
            put_le64(job.blob, 32, timestamp);
        } else {
            error = "header is neither 40 bytes nor 32 bytes plus a timestamp";
            return false;
        }
    } else {
        error = "unsupported header encoding";
        return false;
    }
    job.nonce_size = 8;
    job.clean_jobs = true;
    out = std::move(job);
    return true;
}

bool parse_kaspa_set_difficulty(const nlohmann::json& params, double& out) {
    if (!params.is_array() || params.empty() || !params[0].is_number()) return false;
    const double value = params[0].get<double>();
    if (!std::isfinite(value) || value <= 0.0) return false;
    out = value;
    return true;
}

U256Be kaspa_share_target(double difficulty) {
    U256Be base{};
    for (size_t i = 4; i < base.size(); ++i) base[i] = 0xff;
    if (!std::isfinite(difficulty) || difficulty <= 0.0) return U256Be{};
    if (difficulty == 1.0) return base;
    return u256_be_scale(base, 1.0 / difficulty);
}

std::string kaspa_subscribe_line(int request_id, const std::string& agent) {
    return nlohmann::json{{"id", request_id}, {"method", "mining.subscribe"}, {"params", {agent}}}.dump();
}

std::string kaspa_authorize_line(int request_id, const std::string& worker, const std::string& password) {
    return nlohmann::json{{"id", request_id}, {"method", "mining.authorize"}, {"params", {worker, password}}}.dump();
}

std::string kaspa_submit_line(int request_id, const std::string& worker, const PowJob& job, uint64_t nonce, KaspaNonceForm form) {
    const std::string nonce_hex = to_hex(nonce);
    const std::string submitted = form == KaspaNonceForm::Whole ? nonce_hex : nonce_hex.substr(job.nonce_prefix.size() * 2);
    return nlohmann::json{{"id", request_id}, {"method", "mining.submit"}, {"params", {worker, job.job_id, submitted}}}.dump();
}

KaspaVerdict classify_kaspa_response(const nlohmann::json& message, std::string& reason) {
    const auto error = message.find("error");
    if (error != message.end() && !error->is_null()) {
        reason = error->dump();
        return KaspaVerdict::Rejected;
    }
    const auto result = message.find("result");
    if (result == message.end() || !result->is_boolean()) {
        reason = "no boolean result";
        return KaspaVerdict::Malformed;
    }
    if (result->get<bool>()) return KaspaVerdict::Accepted;
    reason = "result false";
    return KaspaVerdict::Rejected;
}

}
