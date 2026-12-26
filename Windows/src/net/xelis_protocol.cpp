#include "net/xelis_protocol.hpp"

#include <algorithm>
#include <cstring>

#include "crypto/hex.hpp"
#include "net/bounded_json.hpp"

namespace floppa {
namespace {

bool is_hex_string(const std::string& text) {
    for (char c : text)
        if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F'))) return false;
    return true;
}

bool hex_bytes_exact(const nlohmann::json& value, size_t size, std::vector<uint8_t>& out) {
    if (!value.is_string()) return false;
    const std::string hex = value.get<std::string>();
    if (hex.size() != size * 2 || !is_hex_string(hex)) return false;
    std::vector<uint8_t> bytes(size);
    if (!hex_to_bytes(hex, bytes.data(), size)) return false;
    out = std::move(bytes);
    return true;
}

bool is_v3_algorithm(const std::string& name) { return name == "xel/v3" || name == "xel/2"; }

}

bool parse_xelis_subscribe_result(const nlohmann::json& result, XelisSession& out, std::string& error) {
    if (!result.is_array() || result.size() < 4) {
        error = "mining.subscribe result is not [session, extranonce, size, public key]";
        return false;
    }
    XelisSession session;
    if (!hex_bytes_exact(result[1], kXelisExtraNonceSize, session.extranonce)) {
        error = "extranonce is not 32 bytes of hex";
        return false;
    }
    int size = 0;
    if (!json_integer_in_range(result[2], 1, 64, size) || static_cast<size_t>(size) != kXelisExtraNonceSize) {
        error = "extranonce size is not 32";
        return false;
    }
    if (!hex_bytes_exact(result[3], kXelisPublicKeySize, session.public_key)) {
        error = "public key is not 32 bytes of hex";
        return false;
    }
    out = std::move(session);
    return true;
}

bool parse_xelis_extranonce(const nlohmann::json& params, XelisSession& session, std::string& error) {
    if (!params.is_array() || params.empty()) {
        error = "set_extranonce is not [extranonce, size, public key]";
        return false;
    }
    XelisSession updated = session;
    if (!hex_bytes_exact(params[0], kXelisExtraNonceSize, updated.extranonce)) {
        error = "extranonce is not 32 bytes of hex";
        return false;
    }
    if (params.size() >= 2 && !params[1].is_null()) {
        int size = 0;
        if (!json_integer_in_range(params[1], 1, 64, size) || static_cast<size_t>(size) != kXelisExtraNonceSize) {
            error = "extranonce size is not 32";
            return false;
        }
    }
    if (params.size() >= 3 && !params[2].is_null() && !hex_bytes_exact(params[2], kXelisPublicKeySize, updated.public_key)) {
        error = "public key is not 32 bytes of hex";
        return false;
    }
    session = std::move(updated);
    return true;
}

bool parse_xelis_notify(const nlohmann::json& params, PowJob& out, std::string& error) {
    if (!params.is_array() || params.size() < 4) {
        error = "expected [job, timestamp, work hash, algorithm, clean]";
        return false;
    }
    if (!params[0].is_string() || params[0].get<std::string>().empty() ||
        params[0].get<std::string>().size() > kXelisMaxJobIdBytes) {
        error = "invalid job id";
        return false;
    }
    if (!params[3].is_string() || !is_v3_algorithm(params[3].get<std::string>())) {
        error = "job announces an algorithm other than xel/v3";
        return false;
    }
    if (!params[1].is_string() || params[1].get<std::string>().empty() || params[1].get<std::string>().size() > 16) {
        error = "timestamp is not up to 16 hex digits";
        return false;
    }
    uint64_t timestamp = 0;
    if (!parse_bounded_unsigned(params[1].get<std::string>(), ~0ull, timestamp, 16)) {
        error = "timestamp is not hex";
        return false;
    }
    std::vector<uint8_t> work_hash;
    if (!hex_bytes_exact(params[2], 32, work_hash)) {
        error = "work hash is not 32 bytes of hex";
        return false;
    }
    PowJob job;
    job.job_id = params[0].get<std::string>();
    job.blob.assign(kXelisWorkSize, 0);
    std::copy(work_hash.begin(), work_hash.end(), job.blob.begin());
    for (int b = 0; b < 8; ++b) job.blob[32 + static_cast<size_t>(b)] = static_cast<uint8_t>(timestamp >> (56 - 8 * b));
    job.nonce_size = 8;
    if (params.size() >= 5 && params[4].is_boolean()) job.clean_jobs = params[4].get<bool>();
    out = std::move(job);
    return true;
}

bool parse_xelis_set_difficulty(const nlohmann::json& params, uint64_t& out) {
    if (!params.is_array() || params.empty()) return false;
    uint64_t value = 0;
    if (params[0].is_number_unsigned()) {
        value = params[0].get<uint64_t>();
    } else if (params[0].is_number_integer() && params[0].get<int64_t>() > 0) {
        value = static_cast<uint64_t>(params[0].get<int64_t>());
    } else {
        return false;
    }
    if (value == 0 || value > kXelisMaxDifficulty) return false;
    out = value;
    return true;
}

U256Be xelis_share_target(uint64_t difficulty) {
    U256Be target{};
    if (difficulty == 0 || difficulty > kXelisMaxDifficulty) return target;
    uint64_t remainder = 0;
    for (size_t i = 0; i < target.size(); ++i) {
        const uint64_t current = (remainder << 8) | 0xff;
        target[i] = static_cast<uint8_t>(current / difficulty);
        remainder = current % difficulty;
    }
    return target;
}

void xelis_apply_session(PowJob& job, const XelisSession& session) {
    if (job.blob.size() != kXelisWorkSize || session.extranonce.size() != kXelisExtraNonceSize ||
        session.public_key.size() != kXelisPublicKeySize)
        return;
    std::copy(session.extranonce.begin(), session.extranonce.end(), job.blob.begin() + 48);
    std::copy(session.public_key.begin(), session.public_key.end(), job.blob.begin() + 80);
}

void xelis_write_nonce(const PowJob& job, uint64_t nonce, uint8_t work[kXelisWorkSize]) {
    std::memcpy(work, job.blob.data(), kXelisWorkSize);
    for (int b = 0; b < 8; ++b) work[kXelisNonceOffset + static_cast<size_t>(b)] = static_cast<uint8_t>(nonce >> (56 - 8 * b));
}

std::string xelis_subscribe_line(int request_id, const std::string& agent) {
    return nlohmann::json{{"id", request_id}, {"method", "mining.subscribe"}, {"params", nlohmann::json::array({agent, nlohmann::json::array({"xel/v3"})})}}.dump();
}

std::string xelis_authorize_line(int request_id, const std::string& login, const std::string& password) {
    return nlohmann::json{{"id", request_id}, {"method", "mining.authorize"}, {"params", nlohmann::json::array({login, password})}}.dump();
}

std::string xelis_submit_line(int request_id, const std::string& worker, const PowJob& job, uint64_t nonce) {
    return nlohmann::json{{"id", request_id}, {"method", "mining.submit"}, {"params", nlohmann::json::array({worker, job.job_id, to_hex(nonce)})}}.dump();
}

XelisVerdict classify_xelis_response(const nlohmann::json& message, std::string& reason) {
    const auto error = message.find("error");
    if (error != message.end() && !error->is_null()) {
        reason = error->dump();
        return XelisVerdict::Rejected;
    }
    const auto result = message.find("result");
    if (result == message.end() || !result->is_boolean()) {
        reason = "no boolean result";
        return XelisVerdict::Malformed;
    }
    if (result->get<bool>()) return XelisVerdict::Accepted;
    reason = "result false";
    return XelisVerdict::Rejected;
}

}
