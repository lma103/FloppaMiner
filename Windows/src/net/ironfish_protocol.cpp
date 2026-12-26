#include "net/ironfish_protocol.hpp"

#include <limits>

#include "crypto/fishhash.hpp"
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

void split_ironfish_login(const std::string& login, std::string& address, std::string& name) {
    const size_t dot = login.find('.');
    if (dot == std::string::npos) {
        address = login;
        name.clear();
        return;
    }
    address = login.substr(0, dot);
    name = login.substr(dot + 1, kIronFishMaxNameBytes);
}

bool parse_ironfish_subscribed(const nlohmann::json& body, IronFishSubscription& out, std::string& error) {
    if (!body.is_object() || !body.contains("xn") || !body["xn"].is_string()) {
        error = "mining.subscribed body has no xn";
        return false;
    }
    const std::string xn = body["xn"].get<std::string>();
    if (xn.size() % 2 != 0 || xn.size() / 2 > kIronFishMaxXnBytes || !is_hex_string(xn)) {
        error = "xn is not whole bytes of hex (at most 7)";
        return false;
    }
    IronFishSubscription subscription;
    subscription.xn.resize(xn.size() / 2);
    if (!subscription.xn.empty() && !hex_to_bytes(xn, subscription.xn.data(), subscription.xn.size())) {
        error = "xn hex does not parse";
        return false;
    }
    if (body.contains("clientId")) {
        const auto& id = body["clientId"];
        if (id.is_number_unsigned()) subscription.client_id = id.get<uint64_t>();
        else if (id.is_number_integer() && id.get<int64_t>() >= 0) subscription.client_id = static_cast<uint64_t>(id.get<int64_t>());
    }
    out = std::move(subscription);
    return true;
}

bool parse_ironfish_set_target(const nlohmann::json& body, U256Be& out, std::string& error) {
    if (!body.is_object() || !body.contains("target") || !body["target"].is_string()) {
        error = "mining.set_target body has no target";
        return false;
    }
    const std::string target = body["target"].get<std::string>();
    U256Be parsed{};
    if (target.size() > 64 || !is_hex_string(target) || !hex_to_bytes_padded(target, parsed.data(), 32)) {
        error = "target is not at most 64 hex digits";
        return false;
    }
    bool zero = true;
    for (uint8_t b : parsed)
        if (b) { zero = false; break; }
    if (zero) {
        error = "all-zero target";
        return false;
    }
    out = parsed;
    return true;
}

bool parse_ironfish_notify(const nlohmann::json& body, PowJob& out, std::string& error) {
    if (!body.is_object() || !body.contains("miningRequestId") || !body.contains("header") || !body["header"].is_string()) {
        error = "mining.notify body needs miningRequestId and header";
        return false;
    }
    const auto& id = body["miningRequestId"];
    uint64_t request_id = 0;
    if (id.is_number_unsigned()) {
        request_id = id.get<uint64_t>();
    } else if (id.is_number_integer() && id.get<int64_t>() >= 0) {
        request_id = static_cast<uint64_t>(id.get<int64_t>());
    } else {
        error = "miningRequestId is not a non-negative integer";
        return false;
    }
    if (request_id > (std::numeric_limits<uint32_t>::max)()) {
        error = "miningRequestId out of range";
        return false;
    }
    PowJob job;
    job.job_id = std::to_string(request_id);
    job.blob.resize(kIronFishHeaderSize);
    if (!hex_to_bytes(body["header"].get<std::string>(), job.blob.data(), job.blob.size())) {
        error = "header is not 180 bytes of hex";
        return false;
    }
    out = std::move(job);
    return true;
}

std::string ironfish_subscribe_line(int request_id, const std::string& address, const std::string& name,
                                    const std::string& agent) {
    nlohmann::json body{{"version", kIronFishStratumVersion}, {"publicAddress", address}, {"agent", agent}};
    if (!name.empty()) body["name"] = name;
    return nlohmann::json{{"id", request_id}, {"method", "mining.subscribe"}, {"body", body}}.dump();
}

std::string ironfish_submit_line(int request_id, const PowJob& job, uint64_t randomness) {
    uint64_t mining_request_id = 0;
    parse_bounded_unsigned(job.job_id, (std::numeric_limits<uint32_t>::max)(), mining_request_id);
    return nlohmann::json{{"id", request_id},
                          {"method", "mining.submit"},
                          {"body", {{"miningRequestId", mining_request_id}, {"randomness", to_hex(randomness)}}}}
        .dump();
}

std::string describe_ironfish_disconnect(const nlohmann::json& body) {
    if (!body.is_object()) return "no reason given";
    std::string text;
    if (body.contains("reason") && body["reason"].is_string()) text += body["reason"].get<std::string>().substr(0, 100);
    if (body.contains("message") && body["message"].is_string()) text += (text.empty() ? "" : ": ") + body["message"].get<std::string>().substr(0, 200);
    if (body.contains("versionExpected") && body["versionExpected"].is_number_integer())
        text += " (pool expects stratum version " + std::to_string(body["versionExpected"].get<int64_t>()) + ")";
    if (body.contains("bannedUntil") && body["bannedUntil"].is_number()) text += " (banned until a time set by the pool)";
    return text.empty() ? "no reason given" : text;
}

IronFishVerdict classify_ironfish_submitted(const nlohmann::json& body, int& request_id, std::string& reason) {
    if (!body.is_object() || !body.contains("id") ||
        !json_integer_in_range(body["id"], 0, (std::numeric_limits<int>::max)(), request_id) || !body.contains("result") ||
        !body["result"].is_boolean()) {
        reason = "malformed mining.submitted";
        return IronFishVerdict::Malformed;
    }
    if (body["result"].get<bool>()) return IronFishVerdict::Accepted;
    reason = body.contains("message") && body["message"].is_string() ? body["message"].get<std::string>() : "result false";
    return IronFishVerdict::Rejected;
}

}
