#pragma once

#include <filesystem>
#include <map>
#include <string>
#include <vector>

namespace floppa::gui {

struct AppSettings {
    std::string ui_mode = "simple";
    int refresh_ms = 1000;
    int log_max_lines = 3000;
    bool log_to_file = false;
    bool check_updates = false;
    std::string update_url;
    int update_interval_hours = 24;
    std::string ignored_version;
    long long last_update_check = 0;
    std::string last_profile;
    int ui_scale_percent = 0;
    int window_w = 1120;
    int window_h = 740;
    bool measure_latency = true;
    bool tester_market_data = true;
    bool tester_thorough = false;
    std::string tester_scope = "both";
    std::string miner_path;
    std::map<std::string, std::string> wallets;
};

bool parse_settings(const std::string& text, AppSettings& out, std::vector<std::string>& problems);
std::string serialize_settings(const AppSettings& settings);
bool load_settings(const std::filesystem::path& path, AppSettings& out, std::vector<std::string>& problems);
bool save_settings(const std::filesystem::path& path, const AppSettings& settings, std::string& error);

}
