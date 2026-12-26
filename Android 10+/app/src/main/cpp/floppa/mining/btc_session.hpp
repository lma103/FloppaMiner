#pragma once

#include <atomic>
#include <string>
#include <vector>

#include "mining/session_stats.hpp"
#include "net/stratum_endpoint.hpp"

namespace floppa {

constexpr unsigned kBtcMaxThreads = 256;

struct BtcSessionConfig {
    std::string label = "cpu";
    std::vector<StratumEndpoint> endpoints;
    std::string login;
    std::string password;
    unsigned threads = 1;
    const std::atomic<unsigned>* active_threads = nullptr;
    bool background_priority = true;
    bool allow_hardware = true;
    SessionStats* stats = nullptr;
};

bool btc_sha256d_self_test(std::string& detail);

int run_btc_pool_session(const BtcSessionConfig& config, const std::atomic<bool>& stop);

}
