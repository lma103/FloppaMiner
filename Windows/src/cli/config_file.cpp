#include "config_file.hpp"

#include <cstdio>
#include <fstream>
#include <stdexcept>

#include <nlohmann/json.hpp>

#include "util/console_color.hpp"
#include "net/bounded_json.hpp"

#if defined(_WIN32)
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#else
#include <climits>
#include <cstdlib>
#include <initializer_list>
#include <string>
#include <system_error>
#include <unistd.h>
#endif

namespace floppa {

std::filesystem::path executable_directory(const char* argv0) {
#if defined(_WIN32)
    std::wstring buf(32768, L'\0');
    const DWORD len = GetModuleFileNameW(nullptr, buf.data(), static_cast<DWORD>(buf.size()));
    if (len > 0 && len < buf.size()) {
        buf.resize(len);
        return std::filesystem::path(buf).parent_path();
    }
#else
    char buf[PATH_MAX];
    const ssize_t len = readlink("/proc/self/exe", buf, sizeof(buf) - 1);
    if (len > 0) {
        const std::string path(buf, static_cast<size_t>(len));
        const auto slash = path.find_last_of('/');
        if (slash != std::string::npos) return path.substr(0, slash);
    }
#endif
    if (argv0) {
        const std::string path(argv0);
        const auto slash = path.find_last_of("\\/");
        if (slash != std::string::npos) return path.substr(0, slash);
    }
    return "";
}

#if !defined(_WIN32)
bool is_system_install_directory(const std::filesystem::path& directory) {
    const std::string text = directory.generic_string();
    for (const char* root : {"/usr", "/opt", "/bin", "/sbin"}) {
        const std::string prefix(root);
        if (text == prefix || text.rfind(prefix + "/", 0) == 0) return true;
    }
    return false;
}

std::filesystem::path user_config_path() {
    const char* xdg = std::getenv("XDG_CONFIG_HOME");
    if (xdg && *xdg == '/') return std::filesystem::path(xdg) / "floppaminer" / "config.json";
    const char* home = std::getenv("HOME");
    if (home && *home == '/') return std::filesystem::path(home) / ".config" / "floppaminer" / "config.json";
    return {};
}
#endif

std::filesystem::path default_config_path(const char* argv0) {
    const auto dir = executable_directory(argv0);
    if (dir.empty()) return "config.json";
#if !defined(_WIN32)
    const auto beside = dir / "config.json";
    std::error_code ec;
    if (std::filesystem::exists(beside, ec)) return beside;
    const auto user = user_config_path();
    if (!user.empty() && (std::filesystem::exists(user, ec) || is_system_install_directory(dir) ||
                          access(dir.c_str(), W_OK) != 0))
        return user;
    return beside;
#else
    return dir / "config.json";
#endif
}

std::optional<std::string> find_config_path_override(int argc, char** argv) {
    constexpr const char* kEqualsPrefix = "--config=";
    std::optional<std::string> selected;
    for (int i = 1; i < argc; ++i) {
        const std::string arg = argv[i];
        if (arg == "--config" && i + 1 < argc) selected = std::string(argv[++i]);
        else if (arg.rfind(kEqualsPrefix, 0) == 0) selected = arg.substr(std::string(kEqualsPrefix).size());
        else if (cli_flag_takes_value(arg) && i + 1 < argc) ++i;
    }
    return selected;
}

CliOptions load_config_defaults(const std::filesystem::path& path, bool required) {
    CliOptions opts;
    try {
        std::ifstream file(path, std::ios::binary);
        if (!file.is_open()) {
            std::error_code error;
            if (!required && !std::filesystem::exists(path, error) && !error) return opts;
            throw std::runtime_error("cannot open configuration");
        }
        std::string input(1024 * 1024 + 1, '\0');
        file.read(input.data(), static_cast<std::streamsize>(input.size()));
        if (file.bad()) throw std::runtime_error("cannot read configuration");
        input.resize(static_cast<size_t>(file.gcount()));
        const auto j = parse_network_json(input);
        if (!j.is_object()) throw std::runtime_error("configuration must be an object");

        if (j.contains("pools")) {
            if (!j.at("pools").is_array()) throw std::runtime_error("pools must be an array");
            if (j.at("pools").size() > 64) throw std::runtime_error("too many pools");
            for (const auto& item : j.at("pools")) {
                PoolEndpoint endpoint;
                endpoint.url = item.get<std::string>();
                opts.pools.push_back(endpoint);
            }
        } else if (j.contains("pool_url")) {
            PoolEndpoint endpoint;
            endpoint.url = j.at("pool_url").get<std::string>();
            opts.pools.push_back(endpoint);
        }
        if (j.contains("wallet")) opts.wallet = j.at("wallet").get<std::string>();
        if (j.contains("password")) opts.password = j.at("password").get<std::string>();

        if (j.contains("algo")) {
            const std::string algo = j.at("algo").get<std::string>();
            const auto* entry = find_algorithm(algo);
            if (!entry) throw std::runtime_error("unsupported configuration algorithm");
            opts.algo = entry->metadata.legacy_id;
        }
        if (j.contains("device")) {
            const std::string dev = j.at("device").get<std::string>();
            if (dev == "gpu") opts.device = Device::Gpu;
            else if (dev == "cpu") opts.device = Device::Cpu;
            else if (dev == "both") opts.device = Device::Both;
            else throw std::runtime_error("invalid configuration device");
        }
        if (j.contains("backend")) {
            const auto backend = j.at("backend").get<std::string>();
            if (backend == "auto") opts.backend = Backend::Auto;
            else if (backend == "cuda") opts.backend = Backend::Cuda;
            else if (backend == "opencl") opts.backend = Backend::OpenCl;
            else throw std::runtime_error("invalid backend");
        }
        if (j.contains("gpu_devices")) opts.gpu_devices = j.at("gpu_devices").get<std::string>();
        if (j.contains("cpu_mode")) {
            const auto mode = j.at("cpu_mode").get<std::string>();
            if (mode == "auto") opts.cpu_mode = CpuMode::Auto;
            else if (mode == "light") opts.cpu_mode = CpuMode::Light;
            else if (mode == "full") opts.cpu_mode = CpuMode::Full;
            else throw std::runtime_error("invalid CPU mode");
        }
        if (j.contains("cpu_affinity") && !parse_cpu_affinity(j.at("cpu_affinity").get<std::string>(), opts.cpu_affinity))
            throw std::runtime_error("invalid CPU affinity");
        if (j.contains("cpu_tune") && !parse_cpu_tune_mode(j.at("cpu_tune").get<std::string>(), opts.cpu_tune))
            throw std::runtime_error("invalid CPU tuning mode");
        if (j.contains("cpu_algo") || j.contains("cpu_pools") || j.contains("cpu_wallet") || j.contains("cpu_password")) {
            if (!j.contains("cpu_algo")) throw std::runtime_error("cpu_pools/cpu_wallet/cpu_password require cpu_algo");
            CpuSessionOptions session;
            const auto* entry = find_algorithm(j.at("cpu_algo").get<std::string>());
            if (!entry) throw std::runtime_error("unsupported configuration cpu_algo");
            session.algo = entry->metadata.legacy_id;
            if (j.contains("cpu_pools")) {
                const auto& pools = j.at("cpu_pools");
                if (!pools.is_array() || pools.size() > 64) throw std::runtime_error("cpu_pools must be an array of at most 64 URLs");
                for (const auto& item : pools) {
                    PoolEndpoint endpoint;
                    endpoint.url = item.get<std::string>();
                    session.pools.push_back(endpoint);
                }
            }
            if (j.contains("cpu_wallet")) session.wallet = j.at("cpu_wallet").get<std::string>();
            if (j.contains("cpu_password")) session.password = j.at("cpu_password").get<std::string>();
            opts.cpu_session = session;
        }
        const auto load_bounded = [&j](const char* key, int lo, int hi, int& out) {
            if (!j.contains(key)) return;
            int value = 0;
            if (json_integer_in_range(j.at(key), lo, hi, value)) {
                out = value;
                return;
            }
            std::fprintf(stderr,
                          "%sWarning: config.json field \"%s\" is not an integer in range %d-%d -- "
                          "ignoring it and using %d%s\n",
                          kAnsiRed, key, lo, hi, out, kAnsiReset);
        };
        load_bounded("intensity", 1, 100, opts.intensity);
        load_bounded("temp_limit", 30, 125, opts.temp_limit_edge_c);
        load_bounded("temp_limit_hotspot", 30, 125, opts.temp_limit_hotspot_c);
        load_bounded("temp_limit_mem", 30, 125, opts.temp_limit_mem_c);
        load_bounded("temp_shutdown_margin", 1, 40, opts.temp_shutdown_margin_c);
        if (j.contains("cpu_threads") && j.at("cpu_threads") == "auto") opts.cpu_threads = 0;
        else load_bounded("cpu_threads", 1, 1024, opts.cpu_threads);
        load_bounded("cpu_reserve_threads", 0, 1024, opts.cpu_reserve_threads);
        load_bounded("cpu_memory_limit", 64, 1048576, opts.cpu_memory_limit_mib);
        load_bounded("min_share_zero_bytes", 0, 32, opts.min_share_zero_bytes);
        if (j.contains("cpu_temp_limit") && j.at("cpu_temp_limit").is_string() && j.at("cpu_temp_limit") == "auto")
            opts.cpu_temp_limit_c = -1;
        else
            load_bounded("cpu_temp_limit", 0, 125, opts.cpu_temp_limit_c);
        load_bounded("benchmark_runs", 1, 20, opts.benchmark_runs);
        load_bounded("benchmark_seconds", 1, 300, opts.benchmark_seconds);
        load_bounded("benchmark_warmup", 0, 60, opts.benchmark_warmup);
        if (j.contains("solo")) opts.solo_url = j.at("solo").get<std::string>();
        if (j.contains("tls")) opts.use_tls = j.at("tls").get<bool>();
        if (j.contains("benchmark_only")) opts.benchmark_only = j.at("benchmark_only").get<bool>();
    } catch (const std::exception&) {
        std::fprintf(stderr, "%sError: invalid configuration; mining disabled until corrected%s\n", kAnsiRed, kAnsiReset);
        CliOptions invalid;
        invalid.config_error = "missing, unreadable, or invalid configuration file (type, algorithm, structure, or size); correct the file";
        return invalid;
    }

    return opts;
}

}
