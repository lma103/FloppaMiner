#pragma once

#include <string>
#include <vector>

namespace floppa::gui {

struct PoolInfo {
    std::string name;
    std::string url;
};

struct CoinInfo {
    std::string symbol;
    std::string name;
    std::string algo;
    bool gpu = false;
    bool cpu = false;
    bool cpu_primary = false;
    bool worker_in_password = false;
    std::string cpu_mode = "auto";
    int cpu_memory_limit = 4096;
    std::string verified_on;
    std::string evidence;
    std::string plaintext_reason;
    std::vector<PoolInfo> pools;
};

struct AlgoInfo {
    std::string id;
    std::string name;
    bool gpu = false;
    bool cpu = false;
    std::vector<std::string> coins;
};

const std::vector<CoinInfo>& catalog_coins();
const std::vector<AlgoInfo>& catalog_algorithms();
const std::vector<std::string>& catalog_dual_pairs();

const CoinInfo* find_coin(const std::string& symbol);
const AlgoInfo* find_algo(const std::string& id);
std::vector<const CoinInfo*> coins_for_algo(const std::string& algo);

std::string algo_display_name(const std::string& id);
std::string normalize_algo_id(const std::string& id);

const char* catalog_json_text();

}
