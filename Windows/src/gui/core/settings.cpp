#include "core/settings.hpp"

#include <nlohmann/json.hpp>

#include "core/paths.hpp"

namespace floppa::gui {
namespace {

using nlohmann::json;

void read_int(const json& j, const char* key, int& out, int lo, int hi, std::vector<std::string>& problems) {
    const auto it = j.find(key);
    if (it == j.end()) return;
    if (!it->is_number_integer() || it->get<long long>() < lo || it->get<long long>() > hi) {
        problems.push_back(std::string("Setting \"") + key + "\" is invalid; the default was kept.");
        return;
    }
    out = it->get<int>();
}

void read_bool(const json& j, const char* key, bool& out, std::vector<std::string>& problems) {
    const auto it = j.find(key);
    if (it == j.end()) return;
    if (!it->is_boolean()) {
        problems.push_back(std::string("Setting \"") + key + "\" is invalid; the default was kept.");
        return;
    }
    out = it->get<bool>();
}

void read_string(const json& j, const char* key, std::string& out, size_t max_len, std::vector<std::string>& problems) {
    const auto it = j.find(key);
    if (it == j.end()) return;
    if (!it->is_string() || it->get<std::string>().size() > max_len) {
        problems.push_back(std::string("Setting \"") + key + "\" is invalid; the default was kept.");
        return;
    }
    out = it->get<std::string>();
}

}

bool parse_settings(const std::string& text, AppSettings& out, std::vector<std::string>& problems) {
    const json j = json::parse(text, nullptr, false);
    if (j.is_discarded() || !j.is_object()) {
        problems.push_back("The settings file is damaged; default settings are used.");
        return false;
    }
    AppSettings s;
    std::string mode = s.ui_mode;
    read_string(j, "ui_mode", mode, 16, problems);
    if (mode == "simple" || mode == "advanced") s.ui_mode = mode;
    read_int(j, "refresh_ms", s.refresh_ms, 500, 5000, problems);
    read_int(j, "log_max_lines", s.log_max_lines, 200, 20000, problems);
    read_bool(j, "log_to_file", s.log_to_file, problems);
    read_bool(j, "check_updates", s.check_updates, problems);
    read_string(j, "update_url", s.update_url, 2048, problems);
    read_int(j, "update_interval_hours", s.update_interval_hours, 1, 720, problems);
    read_string(j, "ignored_version", s.ignored_version, 64, problems);
    if (j.contains("last_update_check") && j["last_update_check"].is_number_integer())
        s.last_update_check = j["last_update_check"].get<long long>();
    read_string(j, "last_profile", s.last_profile, 120, problems);
    {
        int scale = s.ui_scale_percent;
        read_int(j, "ui_scale_percent", scale, 0, 250, problems);
        if (scale == 0 || scale >= 80) s.ui_scale_percent = scale;
        else problems.push_back("Setting \"ui_scale_percent\" is invalid; the default was kept.");
    }
    read_int(j, "window_w", s.window_w, 640, 8000, problems);
    read_int(j, "window_h", s.window_h, 480, 8000, problems);
    read_bool(j, "measure_latency", s.measure_latency, problems);
    read_bool(j, "tester_market_data", s.tester_market_data, problems);
    read_bool(j, "tester_thorough", s.tester_thorough, problems);
    {
        std::string scope = s.tester_scope;
        read_string(j, "tester_scope", scope, 8, problems);
        if (scope == "both" || scope == "gpu" || scope == "cpu") s.tester_scope = scope;
    }
    read_string(j, "miner_path", s.miner_path, 1024, problems);
    if (j.contains("wallets") && j["wallets"].is_object()) {
        for (auto it = j["wallets"].begin(); it != j["wallets"].end(); ++it) {
            if (s.wallets.size() >= 32) break;
            if (it.value().is_string() && it.key().size() <= 16 && it.value().get<std::string>().size() <= 256)
                s.wallets[it.key()] = it.value().get<std::string>();
        }
    }
    out = s;
    return true;
}

std::string serialize_settings(const AppSettings& s) {
    json j;
    j["ui_mode"] = s.ui_mode;
    j["refresh_ms"] = s.refresh_ms;
    j["log_max_lines"] = s.log_max_lines;
    j["log_to_file"] = s.log_to_file;
    j["check_updates"] = s.check_updates;
    j["update_url"] = s.update_url;
    j["update_interval_hours"] = s.update_interval_hours;
    j["ignored_version"] = s.ignored_version;
    j["last_update_check"] = s.last_update_check;
    j["last_profile"] = s.last_profile;
    j["ui_scale_percent"] = s.ui_scale_percent;
    j["window_w"] = s.window_w;
    j["window_h"] = s.window_h;
    j["measure_latency"] = s.measure_latency;
    j["tester_market_data"] = s.tester_market_data;
    j["tester_thorough"] = s.tester_thorough;
    j["tester_scope"] = s.tester_scope;
    j["miner_path"] = s.miner_path;
    j["wallets"] = s.wallets;
    return j.dump(2) + "\n";
}

bool load_settings(const std::filesystem::path& path, AppSettings& out, std::vector<std::string>& problems) {
    std::error_code ec;
    if (!std::filesystem::exists(path, ec)) {
        out = AppSettings{};
        return true;
    }
    std::string text;
    std::string error;
    if (!read_text_file(path, text, 256 * 1024, error)) {
        problems.push_back(error);
        out = AppSettings{};
        return false;
    }
    if (!parse_settings(text, out, problems)) {
        out = AppSettings{};
        return false;
    }
    return true;
}

bool save_settings(const std::filesystem::path& path, const AppSettings& settings, std::string& error) {
    return write_text_file_atomic(path, serialize_settings(settings), error);
}

}
