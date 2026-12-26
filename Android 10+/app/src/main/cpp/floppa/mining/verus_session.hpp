#pragma once

#include <atomic>
#include <string>
#include <vector>

#include "mining/session_stats.hpp"
#include "net/stratum_endpoint.hpp"

namespace floppa {

struct VerusSessionConfig {
    std::string label = "cpu";
    std::vector<StratumEndpoint> endpoints;
    std::string login;
    std::string password;
    unsigned threads = 1;
    const std::atomic<unsigned>* active_threads = nullptr;
    bool background_priority = true;
    SessionStats* stats = nullptr;
};

int run_verus_pool_session(const VerusSessionConfig& config, const std::atomic<bool>& stop);

}
