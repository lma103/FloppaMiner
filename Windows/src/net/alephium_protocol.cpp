#include "net/alephium_protocol.hpp"

#include <algorithm>
#include <cmath>

#include "crypto/alephium.hpp"
#include "crypto/hex.hpp"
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

bool group_of(const nlohmann::json& object, const char* key, uint8_t& out) {
    const auto it = object.find(key);
    if (it == object.end()) return false;
    int value = 0;
    if (!json_integer_in_range(*it, 0, static_cast<int>(kAlephiumGroups) - 1, value)) return false;
    out = static_cast<uint8_t>(value);
    return true;
}

}

bool parse_alephium_extranonce(const nlohmann::json& params, std::vector<uint8_t>& out, std::string& error) {
    if (!params.is_array() || params.empty() || !params[0].is_string()) {
        error = "extranonce is not [hex]";
        return false;
    }
    std::vector<uint8_t> bytes;
    if (!hex_to_vector(params[0].get<std::string>(), bytes) || bytes.size() > kAlephiumMaxExtranonceBytes) {
        error = "extranonce is not whole bytes of hex (at most 6)";
        return false;
    }
    out = std::move(bytes);
    return true;
}

bool parse_alephium_job(const nlohmann::json& object, PowJob& out, std::string& error) {
    if (!object.is_object()) {
        error = "job is not an object";
        return false;
    }
    PowJob job;
    const auto id = object.find("jobId");
    if (id == object.end() || !id->is_string() || id->get<std::string>().empty() ||
        id->get<std::string>().size() > kAlephiumMaxJobIdBytes) {
        error = "invalid job id";
        return false;
    }
    job.job_id = id->get<std::string>();
    if (!group_of(object, "fromGroup", job.chain_from) || !group_of(object, "toGroup", job.chain_to)) {
        error = "chain index is not two groups between 0 and 3";
        return false;
    }
    const auto header = object.find("headerBlob");
    if (header == object.end() || !header->is_string() || !hex_to_vector(header->get<std::string>(), job.blob) ||
        !alephium_header_blob_valid(job.blob.size())) {
        error = "header blob is not 40 to 1000 bytes of hex";
        return false;
    }
    const auto target = object.find("targetBlob");
    if (target == object.end() || !target->is_string()) {
        error = "target is missing";
        return false;
    }
    std::string target_hex = target->get<std::string>();
    if (target_hex.empty() || target_hex.size() > 64 || !is_hex_string(target_hex)) {
        error = "target is not up to 32 bytes of hex";
        return false;
    }
    if (target_hex.size() % 2 != 0) target_hex.insert(0, "0");
    target_hex.insert(0, 64 - target_hex.size(), '0');
    if (!hex_to_bytes(target_hex, job.target.data(), 32)) {
        error = "target hex does not parse";
        return false;
    }
    if (std::all_of(job.target.begin(), job.target.end(), [](uint8_t b) { return b == 0; })) {
        error = "all-zero target";
        return false;
    }
    const auto height = object.find("height");
    if (height != object.end() && !height->is_null()) {
        int value = 0;
        if (!json_integer_in_range(*height, 0, 2000000000, value)) {
            error = "height is out of range";
            return false;
        }
        job.height = static_cast<uint32_t>(value);
    }
    job.nonce_size = 8;
    job.clean_jobs = true;
    out = std::move(job);
    return true;
}

bool parse_alephium_set_difficulty(const nlohmann::json& params, double& out) {
    if (!params.is_array() || params.empty() || !params[0].is_number()) return false;
    const double value = params[0].get<double>();
    if (!std::isfinite(value) || value <= 0.0) return false;
    out = value;
    return true;
}

std::string alephium_subscribe_line(int request_id, const std::string& agent) {
    return nlohmann::json{{"id", request_id}, {"method", "mining.subscribe"}, {"params", nlohmann::json::array({agent})}}.dump();
}

std::string alephium_authorize_line(int request_id, const std::string& login, const std::string& password) {
    return nlohmann::json{{"id", request_id}, {"method", "mining.authorize"}, {"params", nlohmann::json::array({login, password})}}.dump();
}

std::string alephium_submit_line(int request_id, const std::string& worker, const PowJob& job, uint64_t nonce) {
    uint8_t nonce_bytes[kAlephiumNonceSize];
    alephium_nonce_from_number(nonce, nonce_bytes);
    return nlohmann::json{{"id", request_id},
                          {"method", "mining.submit"},
                          {"params",
                           {{"worker", worker},
                            {"jobId", job.job_id},
                            {"fromGroup", job.chain_from},
                            {"toGroup", job.chain_to},
                            {"nonce", to_hex(nonce_bytes, kAlephiumNonceSize)}}}}
        .dump();
}

AlephiumVerdict classify_alephium_response(const nlohmann::json& message, std::string& reason) {
    const auto error = message.find("error");
    if (error != message.end() && !error->is_null()) {
        reason = error->dump();
        return AlephiumVerdict::Rejected;
    }
    const auto result = message.find("result");
    if (result == message.end() || !result->is_boolean()) {
        reason = "no boolean result";
        return AlephiumVerdict::Malformed;
    }
    if (result->get<bool>()) return AlephiumVerdict::Accepted;
    reason = "result false";
    return AlephiumVerdict::Rejected;
}

}
