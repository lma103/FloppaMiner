#include "net/nexa_protocol.hpp"

#include <algorithm>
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

}

bool parse_nexa_extranonce(const nlohmann::json& hex_value, const nlohmann::json& size_value, NexaSubscription& out,
                           std::string& error) {
    if (!hex_value.is_string()) {
        error = "extranonce1 is not a string";
        return false;
    }
    const std::string hex = hex_value.get<std::string>();
    if (hex.size() % 2 != 0 || hex.size() / 2 > 15 || !is_hex_string(hex)) {
        error = "extranonce1 is not whole bytes of hex (at most 15)";
        return false;
    }
    std::vector<uint8_t> bytes(hex.size() / 2);
    if (!bytes.empty() && !hex_to_bytes(hex, bytes.data(), bytes.size())) {
        error = "extranonce1 hex does not parse";
        return false;
    }
    int size = 0;
    if (!json_integer_in_range(size_value, 1, 8, size)) {
        error = "extranonce2 size is not 1..8";
        return false;
    }
    const size_t total = bytes.size() + static_cast<size_t>(size);
    if (total < 8 || total > 16) {
        error = "extranonce1 and extranonce2 do not make an 8..16-byte nonce";
        return false;
    }
    out.extranonce1 = std::move(bytes);
    out.nonce_size = static_cast<uint8_t>(total);
    return true;
}

bool parse_nexa_subscribe_result(const nlohmann::json& result, NexaSubscription& out, std::string& error) {
    if (!result.is_array() || result.size() < 3) {
        error = "mining.subscribe result is not [subscriptions, extranonce1, extranonce2_size]";
        return false;
    }
    return parse_nexa_extranonce(result[1], result[2], out, error);
}

bool parse_nexa_notify(const nlohmann::json& params, PowJob& out, std::string& error) {
    if (!params.is_array() || params.size() < 3) {
        error = "expected at least 3 params";
        return false;
    }
    PowJob job;
    if (params[0].is_string()) {
        job.job_id = params[0].get<std::string>();
    } else if (params[0].is_number_unsigned()) {
        job.job_id = std::to_string(params[0].get<uint64_t>());
    }
    if (job.job_id.empty() || job.job_id.size() > kNexaMaxJobIdBytes) {
        error = "invalid job id";
        return false;
    }
    if (!params[1].is_string() || params[1].get_ref<const std::string&>().size() != 64) {
        error = "header commitment is not 64 hex digits";
        return false;
    }
    job.blob.resize(32);
    if (!hex_to_bytes(params[1].get<std::string>(), job.blob.data(), 32)) {
        error = "header commitment hex does not parse";
        return false;
    }
    std::reverse(job.blob.begin(), job.blob.end());

    if (params[2].is_number()) {
        int height = 0;
        if (!json_integer_in_range(params[2], 1, 100000000, height)) {
            error = "invalid height";
            return false;
        }
        job.height = static_cast<uint32_t>(height);
    } else if (params[2].is_string()) {
        if (params.size() >= 4) {
            if (!params[3].is_string()) {
                error = "time is not a string";
                return false;
            }
            const std::string time = params[3].get<std::string>();
            if (time.size() != 16 || !is_hex_string(time)) {
                error = "time is not 16 hex digits";
                return false;
            }
            job.time_hex = time;
        }
        if (params.size() >= 5) {
            if (params[4].is_boolean()) job.clean_jobs = params[4].get<bool>();
            else if (params[4].is_string()) job.clean_jobs = params[4].get<std::string>() == "true";
        }
    } else {
        error = "third param is neither height nor nbits";
        return false;
    }
    out = std::move(job);
    return true;
}

bool parse_nexa_set_difficulty(const nlohmann::json& params, double& out) {
    if (!params.is_array() || params.empty() || !params[0].is_number()) return false;
    const double value = params[0].get<double>();
    if (!std::isfinite(value) || value <= 0.0) return false;
    out = value;
    return true;
}

U256Be nexa_target_for_difficulty(double difficulty) {
    U256Be diff1{};
    diff1[4] = 0xff;
    diff1[5] = 0xff;
    if (!(difficulty > 0.0)) return diff1;
    return u256_be_scale(diff1, 1.0 / difficulty);
}

std::string nexa_subscribe_line(int request_id, const std::string& agent) {
    return nlohmann::json{{"id", request_id}, {"method", "mining.subscribe"}, {"params", {agent}}}.dump();
}

std::string nexa_authorize_line(int request_id, const std::string& worker, const std::string& password) {
    return nlohmann::json{{"id", request_id}, {"method", "mining.authorize"}, {"params", {worker, password}}}.dump();
}

std::string nexa_submit_line(int request_id, const std::string& worker, const PowJob& job, uint64_t nonce) {
    uint8_t bytes[16];
    pow_nonce_bytes(job, nonce, bytes);
    const std::string nonce_hex = to_hex(bytes, job.nonce_size);

    if (job.time_hex.empty()) {
        return nlohmann::json{{"id", request_id},
                              {"method", "mining.submit"},
                              {"params", {worker, job.job_id, nonce_hex, "undefined", nonce_hex}}}
            .dump();
    }

    return nlohmann::json{{"id", request_id},
                          {"method", "mining.submit"},
                          {"params", {worker, job.job_id, nonce_hex, job.time_hex}}}
        .dump();
}

NexaVerdict classify_nexa_response(const nlohmann::json& message, std::string& reason) {
    const auto error = message.find("error");
    if (error != message.end() && !error->is_null()) {
        reason = error->dump();
        return NexaVerdict::Rejected;
    }
    const auto result = message.find("result");
    if (result == message.end() || !result->is_boolean()) {
        reason = "no boolean result";
        return NexaVerdict::Malformed;
    }
    if (result->get<bool>()) return NexaVerdict::Accepted;
    reason = "result false";
    return NexaVerdict::Rejected;
}

}
