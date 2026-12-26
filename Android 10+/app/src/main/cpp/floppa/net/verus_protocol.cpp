#include "net/verus_protocol.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <limits>

#include "crypto/hex.hpp"

namespace floppa {
namespace {

bool is_hex(std::string_view text) {
    return std::all_of(text.begin(), text.end(), [](char c) {
        return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F');
    });
}

bool fixed_hex_field(const nlohmann::json& value, size_t bytes, uint8_t* out) {
    if (!value.is_string()) return false;
    const std::string& text = value.get_ref<const std::string&>();
    return text.size() == bytes * 2 && hex_to_bytes(text, out, bytes);
}

constexpr size_t kNonceSpaceOffset = kVerusSolutionSize - kVerusNonceSpaceSize;

}

bool parse_verus_target(std::string_view hex, std::array<uint8_t, 32>& out) {
    if (hex.size() != 64 || !is_hex(hex)) return false;
    std::array<uint8_t, 32> parsed{};
    if (!hex_to_bytes(std::string(hex), parsed.data(), parsed.size())) return false;
    if (std::all_of(parsed.begin(), parsed.end(), [](uint8_t b) { return b == 0; })) return false;
    out = parsed;
    return true;
}

bool parse_verus_extranonce(const nlohmann::json& result, std::vector<uint8_t>& out) {
    if (!result.is_array()) return false;
    if (result.size() < 2 || result[1].is_null()) {
        out.clear();
        return true;
    }
    if (!result[1].is_string()) return false;
    const std::string& text = result[1].get_ref<const std::string&>();
    if (text.size() % 2 != 0 || text.size() > 2 * kVerusMaxExtranonceBytes || !is_hex(text)) return false;
    std::vector<uint8_t> bytes(text.size() / 2);
    if (!bytes.empty() && !hex_to_bytes(text, bytes.data(), bytes.size())) return false;
    out = std::move(bytes);
    return true;
}

uint32_t verus_solution_version(const VerusJob& job) {
    return static_cast<uint32_t>(job.solution[0]) | (static_cast<uint32_t>(job.solution[1]) << 8) |
           (static_cast<uint32_t>(job.solution[2]) << 16) | (static_cast<uint32_t>(job.solution[3]) << 24);
}

bool parse_verus_notify(const nlohmann::json& params, VerusJob& out, std::string& error) {
    if (!params.is_array() || params.size() < 9) {
        error = "mining.notify needs 9 parameters (job, version, previous block, merkle root, sapling root, time, "
                "bits, clean_jobs, solution template)";
        return false;
    }
    VerusJob job;
    if (!params[0].is_string() || params[0].get_ref<const std::string&>().empty() ||
        params[0].get_ref<const std::string&>().size() > kVerusMaxJobIdBytes) {
        error = "invalid job id";
        return false;
    }
    job.job_id = params[0].get<std::string>();
    uint8_t* header = job.header.data();
    if (!fixed_hex_field(params[1], 4, header)) return error = "invalid version", false;
    if (!fixed_hex_field(params[2], 32, header + 4)) return error = "invalid previous block hash", false;
    if (!fixed_hex_field(params[3], 32, header + 36)) return error = "invalid merkle root", false;
    if (!fixed_hex_field(params[4], 32, header + 68)) return error = "invalid final sapling root", false;
    if (!fixed_hex_field(params[5], 4, header + 100)) return error = "invalid time", false;
    if (!fixed_hex_field(params[6], 4, header + 104)) return error = "invalid bits", false;
    if (!params[7].is_boolean()) return error = "invalid clean_jobs flag", false;
    job.clean_jobs = params[7].get<bool>();
    job.time_hex = to_hex(header + 100, 4);

    if (!params[8].is_string()) return error = "missing solution template", false;
    const std::string& solution = params[8].get_ref<const std::string&>();
    if (solution.size() < 8 || solution.size() % 2 != 0 || solution.size() > 2 * kVerusSolutionSize || !is_hex(solution))
        return error = "invalid solution template", false;
    if (!hex_to_bytes(solution, job.solution.data(), solution.size() / 2)) return error = "invalid solution template", false;
    if (std::any_of(job.solution.begin() + kNonceSpaceOffset, job.solution.end(), [](uint8_t b) { return b != 0; }))
        return error = "solution template overlaps the 15-byte nonce space", false;
    const uint32_t version = verus_solution_version(job);
    if (version < kVerusMinSolutionVersion || version > kVerusMaxSolutionVersion) {
        error = "solution version " + std::to_string(version) + " is not a VerusHash 2.2 version (" +
                std::to_string(kVerusMinSolutionVersion) + "-" + std::to_string(kVerusMaxSolutionVersion) + ")";
        return false;
    }
    out = std::move(job);
    return true;
}

bool verus_same_search_space(const VerusJob& a, const VerusJob& b) {
    return a.job_id == b.job_id && verus_same_nonce_space(a, b) && a.source_generation == b.source_generation;
}

bool verus_same_nonce_space(const VerusJob& a, const VerusJob& b) {
    return a.header == b.header && a.solution == b.solution && a.extranonce == b.extranonce;
}

void verus_write_nonce_space(const VerusJob& job, uint32_t session_salt, uint8_t agent, uint64_t counter,
                             uint8_t out[kVerusNonceSpaceSize]) {
    std::memset(out, 0, kVerusNonceSpaceSize);
    const size_t n = (std::min)(job.extranonce.size(), kVerusMaxExtranonceBytes);
    if (n != 0) std::memcpy(out, job.extranonce.data(), n);
    for (size_t i = n; i < 7; ++i) out[i] = static_cast<uint8_t>(session_salt >> (8 * ((i - n) % 4)));
    out[7] = agent;
    for (size_t i = 0; i < 7; ++i) out[8 + i] = static_cast<uint8_t>(counter >> (8 * i));
}

void verus_build_work(const VerusJob& job, const uint8_t nonce_space[kVerusNonceSpaceSize],
                      uint8_t out[kVerusHashedSize]) {
    std::memcpy(out, job.header.data(), kVerusHeaderSize);
    std::memset(out + 108, 0, 32);
    const size_t n = (std::min)(job.extranonce.size(), kVerusMaxExtranonceBytes);
    if (n != 0) std::memcpy(out + 108, job.extranonce.data(), n);
    out[kVerusHeaderSize] = 0xfd;
    out[kVerusHeaderSize + 1] = 0x40;
    out[kVerusHeaderSize + 2] = 0x05;
    std::memcpy(out + kVerusHeaderSize + 3, job.solution.data(), kVerusSolutionSize);
    std::memcpy(out + kVerusHashedSize - kVerusNonceSpaceSize, nonce_space, kVerusNonceSpaceSize);
    verus_clear_non_canonical(out, kVerusHashedSize);
}

bool verus_hash_meets_target(const std::array<uint8_t, 32>& hash, const std::array<uint8_t, 32>& target) {
    for (size_t i = 0; i < 32; ++i) {
        const uint8_t h = hash[31 - i];
        if (h != target[i]) return h < target[i];
    }
    return true;
}

double verus_hashes_per_share(const std::array<uint8_t, 32>& target) {
    double value = 0;
    for (uint8_t b : target) value = value * 256.0 + b;
    if (value <= 0) return std::numeric_limits<double>::infinity();
    return std::ldexp(1.0, 256) / value;
}

std::string verus_subscribe_line(int request_id, const std::string& agent) {
    return nlohmann::json{{"id", request_id}, {"method", "mining.subscribe"}, {"params", nlohmann::json::array({agent})}}.dump();
}

std::string verus_authorize_line(int request_id, const std::string& worker, const std::string& password) {
    return nlohmann::json{{"id", request_id}, {"method", "mining.authorize"},
                          {"params", nlohmann::json::array({worker, password})}}
        .dump();
}

std::string verus_submit_line(int request_id, const std::string& worker, const VerusJob& job,
                              const uint8_t nonce_space[kVerusNonceSpaceSize]) {
    std::array<uint8_t, 3 + kVerusSolutionSize> solution{};
    solution[0] = 0xfd;
    solution[1] = 0x40;
    solution[2] = 0x05;
    std::memcpy(solution.data() + 3, job.solution.data(), kVerusSolutionSize);
    std::memcpy(solution.data() + solution.size() - kVerusNonceSpaceSize, nonce_space, kVerusNonceSpaceSize);
    const size_t n = (std::min)(job.extranonce.size(), kVerusMaxExtranonceBytes);
    const std::array<uint8_t, 32> zero{};
    return nlohmann::json{{"id", request_id},
                          {"method", "mining.submit"},
                          {"params", nlohmann::json::array({worker, job.job_id, job.time_hex, to_hex(zero.data(), 32 - n),
                                                            to_hex(solution.data(), solution.size())})}}
        .dump();
}

VerusVerdict classify_verus_response(const nlohmann::json& message, std::string& reason) {
    if (!message.is_object()) return VerusVerdict::Malformed;
    const auto error = message.find("error");
    if (error != message.end() && !error->is_null()) {
        reason = error->dump();
        if (reason.size() > 200) reason.resize(200);
        return VerusVerdict::Rejected;
    }
    const auto result = message.find("result");
    if (result == message.end() || !result->is_boolean()) return VerusVerdict::Malformed;
    if (result->get<bool>()) return VerusVerdict::Accepted;
    reason = "result false";
    return VerusVerdict::Rejected;
}

}
