#include "core/config.hpp"

#include <algorithm>
#include <cctype>
#include <initializer_list>

#include "core/catalog.hpp"
#include "core/text.hpp"

namespace floppa::gui {
namespace {

constexpr size_t kMaxPools = 64;
constexpr size_t kMaxFieldBytes = 256;

std::string to_upper_symbol(const std::string& text) {
    std::string out(text);
    std::transform(out.begin(), out.end(), out.begin(), [](unsigned char c) { return static_cast<char>(std::toupper(c)); });
    return out;
}

bool has_control_or_space(const std::string& text) {
    return std::any_of(text.begin(), text.end(), [](unsigned char c) { return c <= 32 || c == 127; });
}

bool all_digits(const std::string& text) {
    return !text.empty() && std::all_of(text.begin(), text.end(), [](unsigned char c) { return std::isdigit(c) != 0; });
}

bool all_hex(const std::string& text) {
    return !text.empty() && std::all_of(text.begin(), text.end(), [](unsigned char c) { return std::isxdigit(c) != 0; });
}

bool all_base58(const std::string& text) {
    static const std::string alphabet = "123456789ABCDEFGHJKLMNPQRSTUVWXYZabcdefghijkmnopqrstuvwxyz";
    return !text.empty() && std::all_of(text.begin(), text.end(), [](unsigned char c) {
        return alphabet.find(static_cast<char>(c)) != std::string::npos;
    });
}

void add_issue(std::vector<Issue>& issues, Severity severity, const std::string& field, const std::string& message) {
    issues.push_back({severity, field, message});
}

bool in_set(const std::string& value, std::initializer_list<const char*> allowed) {
    for (const char* item : allowed)
        if (value == item) return true;
    return false;
}

std::string suffix_for(bool cpu_side) { return cpu_side ? "_cpu" : ""; }

bool is_windows_host(const Capabilities& caps) { return caps.windows; }

void validate_session(const SessionConfig& session, bool cpu_side, bool solo, std::vector<Issue>& issues) {
    const std::string suffix = suffix_for(cpu_side);
    const std::string who = cpu_side ? "CPU session: " : "";
    if (!solo) {
        if (session.pools.empty()) {
            add_issue(issues, Severity::Error, "pools" + suffix, who + "Add at least one mining pool.");
        } else if (session.pools.size() > kMaxPools) {
            add_issue(issues, Severity::Error, "pools" + suffix, who + "At most 64 pools are allowed.");
        }
        for (const auto& pool : session.pools) {
            std::string reason;
            if (!valid_pool_url(pool, &reason))
                add_issue(issues, Severity::Error, "pools" + suffix, who + "Pool \"" + sanitize_line(pool, 80) + "\": " + reason);
        }
        for (const auto& pool : session.pools) {
            if (plaintext_pool(pool)) {
                add_issue(issues, Severity::Warning, "pools" + suffix,
                          who + "A pool uses stratum+tcp: your address and the jobs travel unencrypted.");
                break;
            }
        }
        for (size_t i = 0; i < session.pools.size(); ++i)
            for (size_t j = i + 1; j < session.pools.size(); ++j)
                if (session.pools[i] == session.pools[j]) {
                    add_issue(issues, Severity::Warning, "pools" + suffix, who + "The same pool is listed twice.");
                    i = session.pools.size();
                    break;
                }
        for (const auto& issue : validate_wallet(session.coin, session.wallet)) {
            Issue copy = issue;
            copy.field = "wallet" + suffix;
            copy.message = who + copy.message;
            issues.push_back(copy);
        }
        if (!session.worker.empty()) {
            const bool ok = session.worker.size() <= 32 &&
                            std::all_of(session.worker.begin(), session.worker.end(), [](unsigned char c) {
                                return std::isalnum(c) || c == '_' || c == '-';
                            });
            if (!ok)
                add_issue(issues, Severity::Error, "worker" + suffix,
                          who + "The worker name may only contain letters, digits, '-' and '_' (at most 32 characters).");
        }
        if (login_for(session).size() > kMaxFieldBytes)
            add_issue(issues, Severity::Error, "wallet" + suffix, who + "Wallet and worker are too long (256 bytes at most).");
        if (session.password.size() > kMaxFieldBytes)
            add_issue(issues, Severity::Error, "password" + suffix, who + "The pool password is too long (256 bytes at most).");
        if (std::any_of(session.password.begin(), session.password.end(), [](unsigned char c) { return c < 32 || c == 127; }))
            add_issue(issues, Severity::Error, "password" + suffix, who + "The pool password contains control characters.");
    }
}

}

std::string device_mode_name(DeviceMode mode) {
    switch (mode) {
        case DeviceMode::Gpu: return "gpu";
        case DeviceMode::Cpu: return "cpu";
        case DeviceMode::Both: return "both";
        case DeviceMode::Dual: return "dual";
    }
    return "gpu";
}

bool parse_device_mode(const std::string& text, DeviceMode& out) {
    if (text == "gpu") out = DeviceMode::Gpu;
    else if (text == "cpu") out = DeviceMode::Cpu;
    else if (text == "both") out = DeviceMode::Both;
    else if (text == "dual") out = DeviceMode::Dual;
    else return false;
    return true;
}

std::string login_style_name(LoginStyle style) {
    switch (style) {
        case LoginStyle::WalletDotWorker: return "wallet.worker";
        case LoginStyle::WalletWithWorkerPassword: return "wallet+worker-as-password";
        case LoginStyle::WalletOnly: return "wallet-only";
    }
    return "wallet.worker";
}

bool parse_login_style(const std::string& text, LoginStyle& out) {
    if (text == "wallet.worker") out = LoginStyle::WalletDotWorker;
    else if (text == "wallet+worker-as-password") out = LoginStyle::WalletWithWorkerPassword;
    else if (text == "wallet-only") out = LoginStyle::WalletOnly;
    else return false;
    return true;
}

bool algo_supports_gpu(const std::string& algo, const Capabilities& caps) {
    const std::string id = normalize_algo_id(algo);
    if (caps.known) return caps.gpu_algos.count(id) != 0;
    const AlgoInfo* info = find_algo(id);
    return info && info->gpu;
}

bool algo_supports_cpu(const std::string& algo, const Capabilities& caps) {
    const std::string id = normalize_algo_id(algo);
    if (caps.known) return caps.cpu_algos.count(id) != 0;
    const AlgoInfo* info = find_algo(id);
    return info && info->cpu;
}

const SessionConfig& cpu_side_session(const MinerConfig& config) {
    return config.mode == DeviceMode::Dual ? config.cpu_session : config.main;
}

bool uses_gpu(const MinerConfig& config) { return config.mode != DeviceMode::Cpu; }
bool uses_cpu(const MinerConfig& config) { return config.mode != DeviceMode::Gpu; }

std::string effective_cpu_mode(const MinerConfig& config) {
    if (config.cpu_mode != "recommended") return config.cpu_mode;
    const CoinInfo* coin = find_coin(cpu_side_session(config).coin);
    return coin ? coin->cpu_mode : "auto";
}

int effective_cpu_memory_limit(const MinerConfig& config) {
    if (config.cpu_memory_limit > 0) return config.cpu_memory_limit;
    const CoinInfo* coin = find_coin(cpu_side_session(config).coin);
    return coin ? coin->cpu_memory_limit : 4096;
}

int threads_for_intensity(int logical_cores, int intensity_percent) {
    if (logical_cores <= 0) return 0;
    const int percent = std::clamp(intensity_percent, 1, 100);
    return std::clamp((logical_cores * percent + 50) / 100, 1, logical_cores);
}

void apply_coin(SessionConfig& session, const std::string& symbol, size_t preferred_pool) {
    const CoinInfo* coin = find_coin(symbol);
    if (!coin) return;
    session.coin = coin->symbol;
    session.algo = coin->algo;
    session.pools.clear();
    if (!coin->pools.empty()) {
        const size_t first = std::min(preferred_pool, coin->pools.size() - 1);
        session.pools.push_back(coin->pools[first].url);
        for (size_t i = 0; i < coin->pools.size(); ++i)
            if (i != first) session.pools.push_back(coin->pools[i].url);
    }
    session.login_style = coin->worker_in_password ? LoginStyle::WalletWithWorkerPassword : LoginStyle::WalletDotWorker;
    session.password = "x";
}

MinerConfig default_config() {
    MinerConfig config;
    apply_coin(config.main, "RVN");
    config.main.worker = "FloppaMiner";
    config.cpu_session.worker = "FloppaMiner";
    apply_coin(config.cpu_session, "XMR");
    return config;
}

bool valid_pool_url(const std::string& url, std::string* reason) {
    const auto fail = [&](const char* text) {
        if (reason) *reason = text;
        return false;
    };
    if (url.empty()) return fail("the URL is empty.");
    if (url.size() > 2048) return fail("the URL is too long.");
    if (has_control_or_space(url)) return fail("the URL contains spaces or control characters.");
    std::string rest;
    for (const char* prefix : {"stratum+tcp://", "stratum+ssl://", "stratum+tls://"}) {
        if (starts_with(url, prefix)) {
            rest = url.substr(std::string(prefix).size());
            break;
        }
    }
    if (rest.empty()) return fail("it must start with stratum+tcp://, stratum+ssl:// or stratum+tls://.");
    const auto colon = rest.rfind(':');
    if (colon == std::string::npos || colon == 0 || colon + 1 >= rest.size()) return fail("the port is missing (host:port).");
    std::string host = rest.substr(0, colon);
    const std::string port_text = rest.substr(colon + 1);
    if (host.find_first_of("@/\\?#") != std::string::npos) return fail("credentials, paths and queries are not allowed in a pool URL.");
    if (host.size() >= 2 && host.front() == '[' && host.back() == ']') host = host.substr(1, host.size() - 2);
    else if (host.find_first_of(":[]") != std::string::npos) return fail("the host name is malformed.");
    if (host.empty()) return fail("the host name is empty.");
    if (!all_digits(port_text)) return fail("the port must be a number.");
    int port = 0;
    if (!parse_int(port_text, port) || port < 1 || port > 65535) return fail("the port must be between 1 and 65535.");
    return true;
}

namespace {

size_t userinfo_at(const std::string& url) {
    const auto scheme = url.find("://");
    if (scheme == std::string::npos) return std::string::npos;
    const size_t begin = scheme + 3;
    const auto slash = url.find('/', begin);
    const size_t end = slash == std::string::npos ? url.size() : slash;
    if (end <= begin) return std::string::npos;
    const auto at = url.rfind('@', end - 1);
    if (at == std::string::npos || at < begin) return std::string::npos;
    return at;
}

}

bool valid_solo_url(const std::string& url, std::string* reason) {
    const auto fail = [&](const char* text) {
        if (reason) *reason = text;
        return false;
    };
    if (url.empty()) return fail("the node URL is empty.");
    if (url.size() > 2048) return fail("the node URL is too long.");
    if (has_control_or_space(url)) return fail("the node URL contains spaces or control characters.");
    std::string rest;
    if (starts_with(url, "http://")) rest = url.substr(7);
    else if (starts_with(url, "https://")) rest = url.substr(8);
    else return fail("it must start with http:// or https://.");
    const auto slash = rest.find('/');
    const std::string authority = slash == std::string::npos ? rest : rest.substr(0, slash);
    const auto at = authority.rfind('@');
    const std::string hostport = at == std::string::npos ? authority : authority.substr(at + 1);
    if (hostport.empty() || hostport == ":") return fail("the node host is missing.");
    return true;
}

bool plaintext_pool(const std::string& url) { return starts_with(url, "stratum+tcp://"); }

std::string login_for(const SessionConfig& session) {
    if (session.login_style == LoginStyle::WalletDotWorker && !session.worker.empty())
        return session.wallet + "." + session.worker;
    return session.wallet;
}

std::string password_for(const SessionConfig& session) {
    if (session.login_style == LoginStyle::WalletWithWorkerPassword && !session.worker.empty()) return session.worker;
    return session.password.empty() ? "x" : session.password;
}

std::vector<Issue> validate_wallet(const std::string& symbol, const std::string& wallet) {
    std::vector<Issue> issues;
    const auto error = [&](const std::string& text) { add_issue(issues, Severity::Error, "wallet", text); };
    const auto warn = [&](const std::string& text) { add_issue(issues, Severity::Warning, "wallet", text); };
    if (wallet.empty()) {
        error("Enter the wallet address where your rewards will be sent.");
        return issues;
    }
    if (wallet.size() > kMaxFieldBytes) {
        error("The wallet address is too long (256 bytes at most).");
        return issues;
    }
    if (starts_with(wallet, "--")) {
        error("That is not a wallet address.");
        return issues;
    }
    if (has_control_or_space(wallet)) {
        const size_t words = split(trim(wallet), ' ').size();
        if (words >= 12)
            error("That looks like a recovery phrase. Never enter it here: use your public wallet address.");
        else
            error("The wallet address must not contain spaces.");
        return issues;
    }
    const std::string coin = to_upper_symbol(symbol);
    if (wallet.find('.') != std::string::npos)
        warn("The address contains a '.'. Set the worker name in the Worker field instead of adding it to the address.");
    if (all_hex(wallet) && wallet.size() == 64 && coin != "IRON") {
        error("That looks like a private key. Never enter it here: use your public wallet address.");
        return issues;
    }
    if (coin == "ETC") {
        if (!(wallet.size() == 42 && starts_with(wallet, "0x") && all_hex(wallet.substr(2))))
            error("Ethereum Classic addresses start with 0x followed by 40 hexadecimal characters.");
    } else if (coin == "RVN") {
        if (!(wallet.size() == 34 && (wallet[0] == 'R' || wallet[0] == 'r') && all_base58(wallet)))
            error("Ravencoin addresses have 34 characters and start with R.");
    } else if (coin == "XMR") {
        const bool standard = wallet.size() == 95 && (wallet[0] == '4' || wallet[0] == '8');
        const bool integrated = wallet.size() == 106 && wallet[0] == '4';
        if (!((standard || integrated) && all_base58(wallet)))
            error("Monero addresses have 95 characters and start with 4 (or 8 for a subaddress).");
    } else if (coin == "ZEPH") {
        if (!starts_with(wallet, "ZEPH") || !all_base58(wallet))
            warn("Zephyr addresses normally start with ZEPH. Double-check the address.");
    } else if (coin == "VRSC") {
        if (!(wallet.size() == 34 && (wallet[0] == 'R' || wallet[0] == 'i') && all_base58(wallet)))
            warn("Verus addresses normally have 34 characters and start with R or i. Double-check the address.");
    } else if (coin == "ERG") {
        if (wallet[0] != '9' || !all_base58(wallet))
            warn("Ergo addresses normally start with 9. Double-check the address.");
    } else if (coin == "IRON") {
        if (!(wallet.size() == 64 && all_hex(wallet)))
            warn("Iron Fish public addresses normally have 64 hexadecimal characters. Double-check the address.");
    }
    return issues;
}

bool has_errors(const std::vector<Issue>& issues) {
    return std::any_of(issues.begin(), issues.end(), [](const Issue& i) { return i.severity == Severity::Error; });
}

std::string first_error(const std::vector<Issue>& issues) {
    for (const auto& issue : issues)
        if (issue.severity == Severity::Error) return issue.message;
    return {};
}

std::vector<Issue> validate_config(const MinerConfig& config, const Capabilities& caps) {
    std::vector<Issue> issues;
    const bool solo = !config.solo_url.empty();
    const std::string main_algo = normalize_algo_id(config.main.algo);

    if (main_algo.empty()) {
        add_issue(issues, Severity::Error, "algo", "Choose an algorithm.");
    } else if (!caps.known && !find_algo(main_algo)) {
        add_issue(issues, Severity::Error, "algo", "Unknown algorithm \"" + sanitize_line(config.main.algo, 40) + "\".");
    } else if (caps.known && !caps.gpu_algos.count(main_algo) && !caps.cpu_algos.count(main_algo)) {
        add_issue(issues, Severity::Error, "algo", algo_display_name(main_algo) + " is not available in this miner build.");
    } else {
        const bool gpu_ok = algo_supports_gpu(main_algo, caps);
        const bool cpu_ok = algo_supports_cpu(main_algo, caps);
        const std::string name = algo_display_name(main_algo);
        switch (config.mode) {
            case DeviceMode::Gpu:
            case DeviceMode::Dual:
                if (!gpu_ok) add_issue(issues, Severity::Error, "algo", name + " cannot be mined on a GPU. Choose CPU mining or another algorithm.");
                break;
            case DeviceMode::Cpu:
                if (!cpu_ok) add_issue(issues, Severity::Error, "algo", name + " cannot be mined on a CPU. Choose GPU mining or another algorithm.");
                break;
            case DeviceMode::Both:
                if (!gpu_ok || !cpu_ok) add_issue(issues, Severity::Error, "algo", name + " cannot be mined on CPU and GPU at the same time.");
                break;
        }
    }

    if (config.mode == DeviceMode::Dual) {
        const std::string cpu_algo = normalize_algo_id(config.cpu_session.algo);
        if (cpu_algo.empty()) {
            add_issue(issues, Severity::Error, "algo_cpu", "Choose the algorithm for the CPU session.");
        } else if (!algo_supports_cpu(cpu_algo, caps)) {
            add_issue(issues, Severity::Error, "algo_cpu", algo_display_name(cpu_algo) + " cannot be mined on a CPU.");
        }
        if (solo) add_issue(issues, Severity::Error, "solo", "Solo mining cannot be combined with a second CPU session.");
    }

    if (solo) {
        if (main_algo != "etchash")
            add_issue(issues, Severity::Error, "solo", "Solo mining is only available for Etchash (Ethereum Classic).");
        std::string reason;
        if (!valid_solo_url(config.solo_url, &reason))
            add_issue(issues, Severity::Error, "solo", "Solo node URL: " + reason);
        add_issue(issues, Severity::Warning, "solo",
                  "Solo mining pays only if you find a whole block, which can take months or years with one GPU.");
    }

    validate_session(config.main, false, solo, issues);
    if (config.mode == DeviceMode::Dual) validate_session(config.cpu_session, true, false, issues);

    if (config.intensity < 1 || config.intensity > 100)
        add_issue(issues, Severity::Error, "intensity", "Intensity must be between 1 and 100.");
    if (config.cpu_intensity < 1 || config.cpu_intensity > 100)
        add_issue(issues, Severity::Error, "cpu_intensity", "CPU intensity must be between 1 and 100.");
    if (!in_set(config.backend, {"auto", "cuda", "opencl"}))
        add_issue(issues, Severity::Error, "backend", "The GPU backend must be auto, cuda or opencl.");
    {
        const std::string& devices = config.gpu_devices;
        bool ok = devices == "all";
        if (!ok && !devices.empty()) {
            ok = true;
            for (const auto& part : split(devices, ',')) {
                int index = 0;
                if (!all_digits(part) || !parse_int(part, index) || index < 0 || index > 1023) ok = false;
            }
        }
        if (!ok) add_issue(issues, Severity::Error, "gpu_devices", "GPU devices must be \"all\" or a list of device numbers such as 0,1.");
    }
    if (config.temp_limit < 30 || config.temp_limit > 125 || config.temp_limit_hotspot < 30 || config.temp_limit_hotspot > 125 ||
        config.temp_limit_mem < 30 || config.temp_limit_mem > 125)
        add_issue(issues, Severity::Error, "temp_limit", "Temperature limits must be between 30 and 125 degrees Celsius.");
    if (config.temp_shutdown_margin < 1 || config.temp_shutdown_margin > 40)
        add_issue(issues, Severity::Error, "temp_limit", "The shutdown margin must be between 1 and 40 degrees.");
    if (config.cpu_threads < 0 || config.cpu_threads > 1024)
        add_issue(issues, Severity::Error, "cpu_threads", "CPU threads must be Auto or a number between 1 and 1024.");
    if (config.cpu_reserve_threads < 0 || config.cpu_reserve_threads > 1024)
        add_issue(issues, Severity::Error, "cpu_reserve_threads", "Reserved threads must be between 0 and 1024.");
    if (!in_set(config.cpu_mode, {"recommended", "auto", "light", "full"}))
        add_issue(issues, Severity::Error, "cpu_mode", "The CPU memory mode must be auto, light or full.");
    if (config.cpu_memory_limit != 0 && (config.cpu_memory_limit < 64 || config.cpu_memory_limit > 1048576))
        add_issue(issues, Severity::Error, "cpu_memory_limit", "The CPU memory limit must be between 64 and 1048576 MiB.");
    if (!in_set(config.cpu_affinity, {"none", "physical", "all"}))
        add_issue(issues, Severity::Error, "cpu_affinity", "CPU affinity must be none, physical or all.");
    if (!in_set(config.cpu_tune, {"off", "performance", "balanced", "efficiency"}))
        add_issue(issues, Severity::Error, "cpu_tune", "CPU tuning must be off, performance, balanced or efficiency.");

    if (uses_cpu(config)) {
        if (config.cpu_tune != "off") {
            if (config.cpu_threads != 0 || config.cpu_affinity != "none")
                add_issue(issues, Severity::Error, "cpu_tune",
                          "CPU tuning chooses the thread count and affinity itself. Set threads to Auto and affinity to none, or turn tuning off.");
            if (normalize_algo_id(cpu_side_session(config).algo) != "randomx")
                add_issue(issues, Severity::Error, "cpu_tune", "CPU tuning is only available for RandomX.");
        }
        const std::string cpu_algo = normalize_algo_id(cpu_side_session(config).algo);
        if (cpu_algo == "randomx" && effective_cpu_mode(config) == "full" && effective_cpu_memory_limit(config) < kMinFullRandomxMib)
            add_issue(issues, Severity::Warning, "cpu_memory_limit",
                      "RandomX full mode needs at least 2336 MiB. Raise the memory limit or use light mode.");
    }

    if (config.tls_client_cert.empty() != config.tls_client_key.empty())
        add_issue(issues, Severity::Error, "tls_client", "The TLS client certificate and key must be given together.");
    for (const std::string* path : {&config.tls_client_cert, &config.tls_client_key})
        if (std::any_of(path->begin(), path->end(), [](unsigned char c) { return c < 32 || c == 127; }))
            add_issue(issues, Severity::Error, "tls_client", "The TLS client file path contains control characters.");

    if (config.force_tls && !caps.tls_built && caps.known)
        add_issue(issues, Severity::Error, "tls", "This miner build has no TLS support. Use stratum+tcp pools or install a build with TLS.");
    if (caps.known && !caps.tls_built) {
        const auto needs_tls = [](const SessionConfig& s) {
            return !s.pools.empty() && std::all_of(s.pools.begin(), s.pools.end(), [](const std::string& p) { return !plaintext_pool(p); });
        };
        if (!solo && needs_tls(config.main))
            add_issue(issues, Severity::Error, "pools", "This miner build has no TLS support, but every pool needs it.");
    }
    return issues;
}

BuildResult build_arguments(const MinerConfig& config, const Capabilities& caps, const BuildOptions& options) {
    BuildResult result;
    result.issues = validate_config(config, caps);
    if (has_errors(result.issues)) return result;

    auto& args = result.args;
    const auto add = [&](const std::string& flag, const std::string& value) { args.push_back(flag + "=" + value); };
    const bool solo = !config.solo_url.empty();
    const bool dual = config.mode == DeviceMode::Dual;
    const bool gpu = uses_gpu(config);
    const bool cpu = uses_cpu(config);

    if (!options.config_path.empty()) add("--config", options.config_path);

    const auto add_cpu_flags = [&]() {
        if (config.cpu_tune == "off") {
            const int scaled = (dual && config.cpu_threads == 0 && config.cpu_intensity != kDefaultIntensity)
                                   ? threads_for_intensity(caps.logical_cores, config.cpu_intensity)
                                   : 0;
            if (scaled > 0) add("--cpu-threads", std::to_string(scaled));
            else add("--cpu-threads", config.cpu_threads == 0 ? "auto" : std::to_string(config.cpu_threads));
        }
        add("--cpu-reserve-threads", std::to_string(config.cpu_reserve_threads));
        add("--cpu-mode", effective_cpu_mode(config));
        add("--cpu-memory-limit", std::to_string(effective_cpu_memory_limit(config)));
        if (config.cpu_tune != "off") add("--cpu-tune", config.cpu_tune);
        else if (config.cpu_affinity != "none") add("--cpu-affinity", config.cpu_affinity);
    };

    if (dual) {
        add("--gpu-algo", normalize_algo_id(config.main.algo));
        add("--device", "gpu");
        add("--backend", config.backend);
        add("--gpu-intensity", std::to_string(config.intensity));
        if (config.gpu_devices != "all") add("--gpu-devices", config.gpu_devices);
        for (const auto& pool : config.main.pools) add("--gpu-url", pool);
        add("--gpu-user", login_for(config.main));
        add("--gpu-pass", password_for(config.main));
        add("--cpu-algo", normalize_algo_id(config.cpu_session.algo));
        add_cpu_flags();
        for (const auto& pool : config.cpu_session.pools) add("--cpu-url", pool);
        add("--cpu-user", login_for(config.cpu_session));
        add("--cpu-pass", password_for(config.cpu_session));
    } else {
        add("--algo", normalize_algo_id(config.main.algo));
        add("--device", device_mode_name(config.mode));
        if (gpu) {
            add("--backend", config.backend);
            add("--intensity", std::to_string(config.intensity));
            if (config.gpu_devices != "all") add("--gpu-devices", config.gpu_devices);
        }
        if (cpu) {
            add_cpu_flags();
            if (!gpu && config.cpu_threads == 0 && config.cpu_tune == "off") add("--intensity", std::to_string(config.intensity));
        }
        if (solo) {
            add("--solo", config.solo_url);
        } else {
            for (const auto& pool : config.main.pools) add("--url", pool);
            add("--user", login_for(config.main));
            add("--pass", password_for(config.main));
        }
    }

    if (config.force_tls) args.push_back("--tls");
    if (!config.tls_client_cert.empty()) {
        add("--tls-client-cert", config.tls_client_cert);
        add("--tls-client-key", config.tls_client_key);
    }
    if (gpu) {
        if (config.temp_limit != 85) add("--temp-limit", std::to_string(config.temp_limit));
        if (config.temp_limit_hotspot != 100) add("--temp-limit-hotspot", std::to_string(config.temp_limit_hotspot));
        if (config.temp_limit_mem != 105) add("--temp-limit-mem", std::to_string(config.temp_limit_mem));
        if (config.temp_shutdown_margin != 8) add("--temp-shutdown-margin", std::to_string(config.temp_shutdown_margin));
    }
    if (config.errorping && is_windows_host(caps)) args.push_back("--errorping");
    result.ok = true;
    return result;
}

std::string describe_command(const std::string& executable, const std::vector<std::string>& args, bool mask_secrets) {
    const auto quote = [](const std::string& text) {
        const bool plain = !text.empty() && std::none_of(text.begin(), text.end(), [](unsigned char c) {
            return c <= 32 || c == '"' || c == '\'' || c == '&' || c == '|' || c == '<' || c == '>' || c == '^' || c == '%' || c == '$' || c == ';' || c == '`';
        });
        if (plain) return text;
        std::string out = "\"";
        for (char c : text) {
            if (c == '"') out += "\\\"";
            else out.push_back(c);
        }
        out += "\"";
        return out;
    };
    std::string out = quote(executable);
    for (const auto& arg : args) {
        std::string shown = arg;
        if (mask_secrets) {
            const auto eq = arg.find('=');
            if (eq != std::string::npos) {
                const std::string flag = arg.substr(0, eq);
                const std::string value = arg.substr(eq + 1);
                if (flag == "--user" || flag == "--gpu-user" || flag == "--cpu-user") shown = flag + "=" + mask_middle(value);
                else if (flag == "--pass" || flag == "--gpu-pass" || flag == "--cpu-pass") shown = flag + "=" + (value == "x" ? value : "****");
                else if (flag == "--solo") {
                    const auto at = userinfo_at(value);
                    if (at != std::string::npos) shown = flag + "=" + value.substr(0, value.find("://") + 3) + "****@" + value.substr(at + 1);
                }
            }
        }
        out += " ";
        out += quote(shown);
    }
    return out;
}

namespace {

using nlohmann::json;

std::string without_url_credentials(const std::string& url) {
    const auto at = userinfo_at(url);
    if (at == std::string::npos) return url;
    return url.substr(0, url.find("://") + 3) + url.substr(at + 1);
}

json session_to_json(const SessionConfig& s, bool include_password) {
    json j;
    j["coin"] = s.coin;
    j["algo"] = s.algo;
    j["pools"] = s.pools;
    j["wallet"] = s.wallet;
    j["worker"] = s.worker;
    j["login_style"] = login_style_name(s.login_style);
    if (include_password) j["password"] = s.password;
    return j;
}

void read_string(const json& j, const char* key, std::string& out, size_t max_len, std::vector<std::string>& problems) {
    const auto it = j.find(key);
    if (it == j.end()) return;
    if (!it->is_string()) {
        problems.push_back(std::string("\"") + key + "\" must be text; the default was kept.");
        return;
    }
    const std::string value = it->get<std::string>();
    if (value.size() > max_len) {
        problems.push_back(std::string("\"") + key + "\" is too long; the default was kept.");
        return;
    }
    out = value;
}

void read_int(const json& j, const char* key, int& out, int lo, int hi, std::vector<std::string>& problems) {
    const auto it = j.find(key);
    if (it == j.end()) return;
    if (!it->is_number_integer()) {
        problems.push_back(std::string("\"") + key + "\" must be a whole number; the default was kept.");
        return;
    }
    const long long value = it->get<long long>();
    if (value < lo || value > hi) {
        problems.push_back(std::string("\"") + key + "\" is outside " + std::to_string(lo) + "-" + std::to_string(hi) + "; the default was kept.");
        return;
    }
    out = static_cast<int>(value);
}

void read_bool(const json& j, const char* key, bool& out, std::vector<std::string>& problems) {
    const auto it = j.find(key);
    if (it == j.end()) return;
    if (!it->is_boolean()) {
        problems.push_back(std::string("\"") + key + "\" must be true or false; the default was kept.");
        return;
    }
    out = it->get<bool>();
}

void read_choice(const json& j, const char* key, std::string& out, std::initializer_list<const char*> allowed, std::vector<std::string>& problems) {
    std::string value = out;
    read_string(j, key, value, 64, problems);
    if (in_set(value, allowed)) {
        out = value;
        return;
    }
    problems.push_back(std::string("\"") + key + "\" has an unsupported value; the default was kept.");
}

void session_from_json(const json& j, SessionConfig& s, std::vector<std::string>& problems) {
    if (!j.is_object()) {
        problems.push_back("A session block is not an object; defaults were kept.");
        return;
    }
    read_string(j, "coin", s.coin, 16, problems);
    read_string(j, "algo", s.algo, 32, problems);
    read_string(j, "wallet", s.wallet, kMaxFieldBytes, problems);
    read_string(j, "worker", s.worker, 64, problems);
    read_string(j, "password", s.password, kMaxFieldBytes, problems);
    std::string style = login_style_name(s.login_style);
    read_string(j, "login_style", style, 40, problems);
    LoginStyle parsed = s.login_style;
    if (parse_login_style(style, parsed)) s.login_style = parsed;
    else problems.push_back("\"login_style\" has an unsupported value; the default was kept.");
    const auto pools = j.find("pools");
    if (pools != j.end()) {
        if (!pools->is_array() || pools->size() > kMaxPools) {
            problems.push_back("\"pools\" must be a list of at most 64 URLs; the default was kept.");
        } else {
            std::vector<std::string> list;
            for (const auto& item : *pools) {
                if (item.is_string() && item.get<std::string>().size() <= 2048) list.push_back(item.get<std::string>());
                else problems.push_back("A pool entry was ignored because it is not valid text.");
            }
            s.pools = list;
        }
    }
}

}

json config_to_json(const MinerConfig& c, bool include_password) {
    json j;
    j["mode"] = device_mode_name(c.mode);
    j["main"] = session_to_json(c.main, include_password);
    j["cpu_session"] = session_to_json(c.cpu_session, include_password);
    j["backend"] = c.backend;
    j["gpu_devices"] = c.gpu_devices;
    j["intensity"] = c.intensity;
    j["cpu_intensity"] = c.cpu_intensity;
    j["force_tls"] = c.force_tls;
    j["tls_client_cert"] = c.tls_client_cert;
    j["tls_client_key"] = c.tls_client_key;
    j["solo_url"] = include_password ? c.solo_url : without_url_credentials(c.solo_url);
    j["temp_limit"] = c.temp_limit;
    j["temp_limit_hotspot"] = c.temp_limit_hotspot;
    j["temp_limit_mem"] = c.temp_limit_mem;
    j["temp_shutdown_margin"] = c.temp_shutdown_margin;
    j["errorping"] = c.errorping;
    j["cpu_threads"] = c.cpu_threads;
    j["cpu_reserve_threads"] = c.cpu_reserve_threads;
    j["cpu_mode"] = c.cpu_mode;
    j["cpu_memory_limit"] = c.cpu_memory_limit;
    j["cpu_affinity"] = c.cpu_affinity;
    j["cpu_tune"] = c.cpu_tune;
    j["save_password"] = c.save_password;
    return j;
}

bool config_from_json(const json& j, MinerConfig& out, std::vector<std::string>& problems) {
    if (!j.is_object()) {
        problems.push_back("The configuration is not an object.");
        return false;
    }
    MinerConfig c = default_config();
    std::string mode = device_mode_name(c.mode);
    read_string(j, "mode", mode, 16, problems);
    DeviceMode parsed_mode = c.mode;
    if (parse_device_mode(mode, parsed_mode)) c.mode = parsed_mode;
    else problems.push_back("\"mode\" has an unsupported value; the default was kept.");
    if (j.contains("main")) session_from_json(j["main"], c.main, problems);
    if (j.contains("cpu_session")) session_from_json(j["cpu_session"], c.cpu_session, problems);
    read_choice(j, "backend", c.backend, {"auto", "cuda", "opencl"}, problems);
    read_string(j, "gpu_devices", c.gpu_devices, 64, problems);
    read_int(j, "intensity", c.intensity, 1, 100, problems);
    read_int(j, "cpu_intensity", c.cpu_intensity, 1, 100, problems);
    read_bool(j, "force_tls", c.force_tls, problems);
    read_string(j, "tls_client_cert", c.tls_client_cert, 1024, problems);
    read_string(j, "tls_client_key", c.tls_client_key, 1024, problems);
    read_string(j, "solo_url", c.solo_url, 2048, problems);
    read_int(j, "temp_limit", c.temp_limit, 30, 125, problems);
    read_int(j, "temp_limit_hotspot", c.temp_limit_hotspot, 30, 125, problems);
    read_int(j, "temp_limit_mem", c.temp_limit_mem, 30, 125, problems);
    read_int(j, "temp_shutdown_margin", c.temp_shutdown_margin, 1, 40, problems);
    read_bool(j, "errorping", c.errorping, problems);
    read_int(j, "cpu_threads", c.cpu_threads, 0, 1024, problems);
    read_int(j, "cpu_reserve_threads", c.cpu_reserve_threads, 0, 1024, problems);
    read_choice(j, "cpu_mode", c.cpu_mode, {"recommended", "auto", "light", "full"}, problems);
    {
        int limit = c.cpu_memory_limit;
        read_int(j, "cpu_memory_limit", limit, 0, 1048576, problems);
        if (limit == 0 || limit >= 64) c.cpu_memory_limit = limit;
        else problems.push_back("\"cpu_memory_limit\" is below 64; the default was kept.");
    }
    read_choice(j, "cpu_affinity", c.cpu_affinity, {"none", "physical", "all"}, problems);
    read_choice(j, "cpu_tune", c.cpu_tune, {"off", "performance", "balanced", "efficiency"}, problems);
    read_bool(j, "save_password", c.save_password, problems);
    out = c;
    return true;
}

}
