#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include <nlohmann/json.hpp>

#include "net/pow_job.hpp"

namespace floppa {

constexpr int kIronFishStratumVersion = 3;
constexpr size_t kIronFishMaxXnBytes = 7;
constexpr size_t kIronFishMaxNameBytes = 64;

struct IronFishSubscription {
    uint64_t client_id = 0;
    std::vector<uint8_t> xn;
};

void split_ironfish_login(const std::string& login, std::string& address, std::string& name);

bool parse_ironfish_subscribed(const nlohmann::json& body, IronFishSubscription& out, std::string& error);
bool parse_ironfish_set_target(const nlohmann::json& body, U256Be& out, std::string& error);
bool parse_ironfish_notify(const nlohmann::json& body, PowJob& out, std::string& error);

std::string ironfish_subscribe_line(int request_id, const std::string& address, const std::string& name,
                                    const std::string& agent);
std::string ironfish_submit_line(int request_id, const PowJob& job, uint64_t randomness);

std::string describe_ironfish_disconnect(const nlohmann::json& body);

enum class IronFishVerdict { Accepted, Rejected, Malformed };
IronFishVerdict classify_ironfish_submitted(const nlohmann::json& body, int& request_id, std::string& reason);

}
