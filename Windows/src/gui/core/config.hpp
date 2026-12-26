#pragma once

#include <set>
#include <string>
#include <vector>

#include <nlohmann/json.hpp>

namespace floppa::gui {

enum class DeviceMode { Gpu, Cpu, Both, Dual };
enum class LoginStyle { WalletDotWorker, WalletWithWorkerPassword, WalletOnly };
enum class Severity { Warning, Error };

struct Issue {
    Severity severity = Severity::Error;
    std::string field;
    std::string message;
};

struct SessionConfig {
    std::string coin;
    std::string algo;
    std::vector<std::string> pools;
    std::string wallet;
    std::string worker;
    std::string password = "x";
    LoginStyle login_style = LoginStyle::WalletDotWorker;
};

struct MinerConfig {
    DeviceMode mode = DeviceMode::Gpu;
    SessionConfig main;
    SessionConfig cpu_session;
    std::string backend = "auto";
    std::string gpu_devices = "all";
    int intensity = 80;
    int cpu_intensity = 80;
    bool force_tls = false;
    std::string tls_client_cert;
    std::string tls_client_key;
    std::string solo_url;
    int temp_limit = 85;
    int temp_limit_hotspot = 100;
    int temp_limit_mem = 105;
    int temp_shutdown_margin = 8;
    bool errorping = false;
    int cpu_threads = 0;
    int cpu_reserve_threads = 2;
    std::string cpu_mode = "recommended";
    int cpu_memory_limit = 0;
    std::string cpu_affinity = "none";
    std::string cpu_tune = "off";
    bool save_password = false;
};

struct Capabilities {
    bool known = false;
    std::set<std::string> gpu_algos;
    std::set<std::string> cpu_algos;
    bool tls_built = true;
    bool windows = false;
    int logical_cores = 0;
};

struct BuildOptions {
    std::string config_path;
};

struct BuildResult {
    bool ok = false;
    std::vector<std::string> args;
    std::vector<Issue> issues;
};

constexpr int kDefaultIntensity = 80;
constexpr int kMinFullRandomxMib = 2336;

std::string device_mode_name(DeviceMode mode);
bool parse_device_mode(const std::string& text, DeviceMode& out);
std::string login_style_name(LoginStyle style);
bool parse_login_style(const std::string& text, LoginStyle& out);

bool algo_supports_gpu(const std::string& algo, const Capabilities& caps);
bool algo_supports_cpu(const std::string& algo, const Capabilities& caps);
const SessionConfig& cpu_side_session(const MinerConfig& config);
bool uses_gpu(const MinerConfig& config);
bool uses_cpu(const MinerConfig& config);
std::string effective_cpu_mode(const MinerConfig& config);
int effective_cpu_memory_limit(const MinerConfig& config);
int threads_for_intensity(int logical_cores, int intensity_percent);

void apply_coin(SessionConfig& session, const std::string& symbol, size_t preferred_pool = 0);
MinerConfig default_config();

bool valid_pool_url(const std::string& url, std::string* reason = nullptr);
bool valid_solo_url(const std::string& url, std::string* reason = nullptr);
bool plaintext_pool(const std::string& url);
std::string login_for(const SessionConfig& session);
std::string password_for(const SessionConfig& session);

std::vector<Issue> validate_wallet(const std::string& symbol, const std::string& wallet);
std::vector<Issue> validate_config(const MinerConfig& config, const Capabilities& caps);
bool has_errors(const std::vector<Issue>& issues);
std::string first_error(const std::vector<Issue>& issues);

BuildResult build_arguments(const MinerConfig& config, const Capabilities& caps, const BuildOptions& options);
std::string describe_command(const std::string& executable, const std::vector<std::string>& args, bool mask_secrets);

nlohmann::json config_to_json(const MinerConfig& config, bool include_password);
bool config_from_json(const nlohmann::json& json, MinerConfig& out, std::vector<std::string>& problems);

}
