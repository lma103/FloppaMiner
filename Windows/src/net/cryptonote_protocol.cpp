#include "net/cryptonote_protocol.hpp"

#include <cstring>
#include <limits>
#include <stdexcept>

#include "util/sanitize.hpp"

namespace floppa {
namespace {

int nibble(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

bool decode_hex(std::string_view hex, std::vector<uint8_t>& out) {
    if (hex.size() % 2 != 0) return false;
    out.resize(hex.size() / 2);
    for (size_t i = 0; i < out.size(); ++i) {
        const int hi = nibble(hex[2 * i]), lo = nibble(hex[2 * i + 1]);
        if (hi < 0 || lo < 0) return false;
        out[i] = static_cast<uint8_t>(hi << 4 | lo);
    }
    return true;
}

std::string encode_hex(const uint8_t* bytes, size_t size) {
    static const char digits[] = "0123456789abcdef";
    std::string out;
    out.reserve(size * 2);
    for (size_t i = 0; i < size; ++i) {
        out.push_back(digits[bytes[i] >> 4]);
        out.push_back(digits[bytes[i] & 15]);
    }
    return out;
}

bool read_varint(const std::vector<uint8_t>& data, size_t& pos, uint64_t& value) {
    value = 0;
    for (int shift = 0; shift < 64; shift += 7) {
        if (pos >= data.size()) return false;
        const uint8_t byte = data[pos++];
        const uint64_t bits = byte & 0x7f;
        if (shift == 63 && bits > 1) return false;
        value |= bits << shift;
        if ((byte & 0x80) == 0) return true;
    }
    return false;
}

bool string_field(const nlohmann::json& object, const char* key, size_t max_bytes, std::string& out) {
    const auto it = object.find(key);
    if (it == object.end() || !it->is_string()) return false;
    const auto& value = it->get_ref<const std::string&>();
    if (value.empty() || value.size() > max_bytes) return false;
    out = value;
    return true;
}

}

bool parse_cryptonote_target(std::string_view hex, uint64_t& out) {
    std::vector<uint8_t> raw;
    if ((hex.size() != 8 && hex.size() != 16) || !decode_hex(hex, raw)) return false;
    uint64_t target = 0;
    if (raw.size() == 4) {
        uint32_t compact = 0;
        for (int i = 3; i >= 0; --i) compact = (compact << 8) | raw[static_cast<size_t>(i)];
        if (compact == 0) return false;
        target = std::numeric_limits<uint64_t>::max() / (std::numeric_limits<uint32_t>::max() / compact);
    } else {
        for (int i = 7; i >= 0; --i) target = (target << 8) | raw[static_cast<size_t>(i)];
    }
    if (target == 0) return false;
    out = target;
    return true;
}

bool cryptonote_nonce_offset(const std::vector<uint8_t>& blob, size_t& out) {
    size_t pos = 0;
    uint64_t ignored = 0;
    for (int field = 0; field < 3; ++field)
        if (!read_varint(blob, pos, ignored)) return false;
    if (blob.size() < pos || blob.size() - pos < 32 + 4) return false;
    out = pos + 32;
    return true;
}

bool parse_cryptonote_job(const nlohmann::json& params, std::string_view expected_algorithm, CryptoNoteJob& out,
                          std::string& error) {
    if (!params.is_object()) { error = "job params are not an object"; return false; }
    CryptoNoteJob job;
    if (!string_field(params, "job_id", kCryptoNoteMaxJobIdBytes, job.job_id)) {
        error = "job_id missing, not a string, or longer than 256 bytes";
        return false;
    }

    const auto algo = params.find("algo");
    if (algo != params.end() && !algo->is_null()) {
        if (!algo->is_string() || algo->get_ref<const std::string&>() != expected_algorithm) {
            error = "job is for algorithm " + sanitize_for_console(algo->dump()) + ", not " + std::string(expected_algorithm);
            return false;
        }
    }

    std::string blob_hex;
    if (!string_field(params, "blob", kCryptoNoteMaxBlobBytes * 2, blob_hex) || !decode_hex(blob_hex, job.blob) ||
        job.blob.size() < kCryptoNoteMinBlobBytes) {
        error = "blob missing, not hex, or outside 76-512 bytes";
        return false;
    }
    if (!cryptonote_nonce_offset(job.blob, job.nonce_offset)) { error = "blob header is malformed"; return false; }

    std::string target_hex;
    if (!string_field(params, "target", 16, target_hex) || !parse_cryptonote_target(target_hex, job.target)) {
        error = "target missing, zero, or not 8/16 hex digits";
        return false;
    }

    std::string seed_hex;
    std::vector<uint8_t> seed;
    if (!string_field(params, "seed_hash", 64, seed_hex) || seed_hex.size() != 64 || !decode_hex(seed_hex, seed)) {
        error = "seed_hash missing or not 64 hex digits";
        return false;
    }
    std::memcpy(job.seed_hash.data(), seed.data(), 32);

    const auto height = params.find("height");
    if (height != params.end() && !height->is_null()) {
        const bool non_negative = height->is_number_unsigned() || (height->is_number_integer() && height->get<int64_t>() >= 0);
        if (!non_negative || height->get<uint64_t>() > kCryptoNoteMaxHeight) {
            error = "height is not a non-negative integer within range";
            return false;
        }
        job.has_height = true;
        job.height = height->get<uint64_t>();
    }

    for (int i = 3; i >= 0; --i) job.pool_nonce = (job.pool_nonce << 8) | job.blob[job.nonce_offset + static_cast<size_t>(i)];
    job.nicehash = job.pool_nonce != 0;
    out = std::move(job);
    return true;
}

bool cryptonote_hash_meets_target(const uint8_t hash[32], uint64_t target) {
    uint64_t value = 0;
    for (int i = 31; i >= 24; --i) value = (value << 8) | hash[i];
    return value < target;
}

bool cryptonote_same_nonce_space(const CryptoNoteJob& a, const CryptoNoteJob& b) {
    return a.blob == b.blob && a.nonce_offset == b.nonce_offset && a.nicehash == b.nicehash && a.seed_hash == b.seed_hash;
}

CryptoNoteNonceRange cryptonote_nonce_range(const CryptoNoteJob& job, unsigned agents, unsigned agent) {
    if (agents == 0 || agent >= agents) throw std::invalid_argument("nonce agent outside agent count");
    const uint64_t span = job.nicehash ? (1ull << 24) : (1ull << 32);
    const uint64_t base = job.nicehash ? (job.pool_nonce & 0xff000000u) : 0;
    const uint64_t slice = span / agents;
    if (slice == 0) throw std::invalid_argument("more nonce agents than nonces");
    CryptoNoteNonceRange range;
    range.first = static_cast<uint32_t>(base + slice * agent);
    const uint64_t count = agent + 1 == agents ? span - slice * agent : slice;
    range.count = static_cast<uint32_t>(count > 0xffffffffull ? 0xffffffffull : count);
    return range;
}

double cryptonote_hashes_per_share(uint64_t target) {
    if (target == 0) return std::numeric_limits<double>::infinity();
    return 18446744073709551616.0 / static_cast<double>(target);
}

void cryptonote_write_nonce(std::vector<uint8_t>& blob, size_t offset, uint32_t nonce) {
    if (offset > blob.size() || blob.size() - offset < 4) throw std::out_of_range("nonce offset outside blob");
    for (size_t i = 0; i < 4; ++i) blob[offset + i] = static_cast<uint8_t>(nonce >> (8 * i));
}

std::string cryptonote_login_line(int request_id, const std::string& login, const std::string& password,
                                  const std::string& agent, std::string_view algorithm) {
    nlohmann::json request;
    request["id"] = request_id;
    request["jsonrpc"] = "2.0";
    request["method"] = "login";
    request["params"] = {{"login", login}, {"pass", password}, {"agent", agent}, {"algo", {std::string(algorithm)}}};
    return request.dump();
}

std::string cryptonote_submit_line(int request_id, const std::string& rpc_id, const std::string& job_id, uint32_t nonce,
                                   const uint8_t hash[32]) {
    const uint8_t nonce_bytes[4] = {static_cast<uint8_t>(nonce), static_cast<uint8_t>(nonce >> 8),
                                    static_cast<uint8_t>(nonce >> 16), static_cast<uint8_t>(nonce >> 24)};
    nlohmann::json request;
    request["id"] = request_id;
    request["jsonrpc"] = "2.0";
    request["method"] = "submit";
    request["params"] = {{"id", rpc_id}, {"job_id", job_id}, {"nonce", encode_hex(nonce_bytes, 4)}, {"result", encode_hex(hash, 32)}};
    return request.dump();
}

std::string cryptonote_keepalive_line(int request_id, const std::string& rpc_id) {
    nlohmann::json request;
    request["id"] = request_id;
    request["jsonrpc"] = "2.0";
    request["method"] = "keepalived";
    request["params"] = {{"id", rpc_id}};
    return request.dump();
}

CryptoNoteVerdict classify_cryptonote_response(const nlohmann::json& message, std::string& reason) {
    reason.clear();
    if (!message.is_object()) return CryptoNoteVerdict::Malformed;
    const auto error = message.find("error");
    if (error != message.end() && !error->is_null()) {
        if (error->is_object() && error->contains("message") && (*error)["message"].is_string())
            reason = sanitize_for_console((*error)["message"].get<std::string>());
        else
            reason = sanitize_for_console(error->dump());
        return CryptoNoteVerdict::Rejected;
    }
    const auto result = message.find("result");
    if (result == message.end() || !result->is_object()) return CryptoNoteVerdict::Malformed;
    const auto status = result->find("status");
    if (status == result->end() || !status->is_string() || status->get_ref<const std::string&>() != "OK")
        return CryptoNoteVerdict::Malformed;
    return CryptoNoteVerdict::Accepted;
}

}
