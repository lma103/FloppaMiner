#include "core/catalog.hpp"

#include <nlohmann/json.hpp>

#include "core/text.hpp"

namespace floppa::gui {
namespace {

struct Catalog {
    std::vector<CoinInfo> coins;
    std::vector<AlgoInfo> algorithms;
    std::vector<std::string> dual_pairs;
};

std::string string_or(const nlohmann::json& j, const char* key, const std::string& fallback = {}) {
    const auto it = j.find(key);
    return it != j.end() && it->is_string() ? it->get<std::string>() : fallback;
}

bool bool_or(const nlohmann::json& j, const char* key, bool fallback) {
    const auto it = j.find(key);
    return it != j.end() && it->is_boolean() ? it->get<bool>() : fallback;
}

int int_or(const nlohmann::json& j, const char* key, int fallback) {
    const auto it = j.find(key);
    return it != j.end() && it->is_number_integer() ? it->get<int>() : fallback;
}

Catalog load_catalog() {
    Catalog catalog;
    const auto root = nlohmann::json::parse(catalog_json_text(), nullptr, false);
    if (!root.is_object()) return catalog;
    if (root.contains("algorithms") && root["algorithms"].is_array()) {
        for (const auto& item : root["algorithms"]) {
            AlgoInfo algo;
            algo.id = string_or(item, "id");
            algo.name = string_or(item, "name", algo.id);
            algo.gpu = bool_or(item, "gpu", false);
            algo.cpu = bool_or(item, "cpu", false);
            if (item.contains("coins") && item["coins"].is_array())
                for (const auto& coin : item["coins"])
                    if (coin.is_string()) algo.coins.push_back(coin.get<std::string>());
            if (!algo.id.empty()) catalog.algorithms.push_back(std::move(algo));
        }
    }
    if (root.contains("coins") && root["coins"].is_array()) {
        for (const auto& item : root["coins"]) {
            CoinInfo coin;
            coin.symbol = string_or(item, "symbol");
            coin.name = string_or(item, "name", coin.symbol);
            coin.algo = string_or(item, "algo");
            coin.gpu = bool_or(item, "gpu", false);
            coin.cpu = bool_or(item, "cpu", false);
            coin.cpu_primary = bool_or(item, "cpu_primary", false);
            coin.worker_in_password = bool_or(item, "worker_in_password", false);
            coin.cpu_mode = string_or(item, "cpu_mode", "auto");
            coin.cpu_memory_limit = int_or(item, "cpu_memory_limit", 4096);
            coin.verified_on = string_or(item, "verified_on");
            coin.evidence = string_or(item, "evidence");
            coin.plaintext_reason = string_or(item, "plaintext_reason");
            if (item.contains("pools") && item["pools"].is_array()) {
                for (const auto& pool : item["pools"]) {
                    PoolInfo info;
                    info.name = string_or(pool, "name");
                    info.url = string_or(pool, "url");
                    if (!info.url.empty()) coin.pools.push_back(std::move(info));
                }
            }
            if (!coin.symbol.empty() && !coin.algo.empty()) catalog.coins.push_back(std::move(coin));
        }
    }
    if (root.contains("dual_pairs") && root["dual_pairs"].is_array())
        for (const auto& pair : root["dual_pairs"])
            if (pair.is_string()) catalog.dual_pairs.push_back(pair.get<std::string>());
    return catalog;
}

const Catalog& catalog() {
    static const Catalog instance = load_catalog();
    return instance;
}

}

const std::vector<CoinInfo>& catalog_coins() { return catalog().coins; }
const std::vector<AlgoInfo>& catalog_algorithms() { return catalog().algorithms; }
const std::vector<std::string>& catalog_dual_pairs() { return catalog().dual_pairs; }

const CoinInfo* find_coin(const std::string& symbol) {
    const std::string wanted = to_lower(symbol);
    for (const auto& coin : catalog().coins)
        if (to_lower(coin.symbol) == wanted) return &coin;
    return nullptr;
}

const AlgoInfo* find_algo(const std::string& id) {
    const std::string wanted = normalize_algo_id(id);
    for (const auto& algo : catalog().algorithms)
        if (algo.id == wanted) return &algo;
    return nullptr;
}

std::vector<const CoinInfo*> coins_for_algo(const std::string& algo) {
    std::vector<const CoinInfo*> result;
    const std::string wanted = normalize_algo_id(algo);
    for (const auto& coin : catalog().coins)
        if (coin.algo == wanted) result.push_back(&coin);
    return result;
}

std::string normalize_algo_id(const std::string& id) {
    std::string lowered = to_lower(trim(id));
    if (lowered == "rx/0") return "randomx";
    if (lowered == "verus") return "verushash";
    if (lowered == "autolykos") return "autolykos2";
    if (lowered == "sha256d") return "sha256";
    return lowered;
}

std::string algo_display_name(const std::string& id) {
    const AlgoInfo* algo = find_algo(id);
    return algo ? algo->name : id;
}

}
