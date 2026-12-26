#include "cli_options.hpp"

#include <algorithm>
#include <cctype>
#include <cstring>
#include <utility>
#include <vector>

namespace floppa {
namespace {

std::string to_lower(std::string s) {
    std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return s;
}

bool parse_int(const std::string& s, int& out) {
    if (s.empty()) return false;
    size_t pos = 0;
    try {
        out = std::stoi(s, &pos);
    } catch (...) {
        return false;
    }
    return pos == s.size();
}

bool parse_stratum_url(const std::string& url, std::string& out_host, uint16_t& out_port,
                        bool& out_url_implies_tls) {
    if (url.size() > 2048 || std::any_of(url.begin(), url.end(), [](unsigned char c) { return c <= 32 || c == 127; })) return false;
    constexpr const char* kTcpPrefix = "stratum+tcp://";
    constexpr const char* kSslPrefix = "stratum+ssl://";
    constexpr const char* kTlsPrefix = "stratum+tls://";
    std::string rest;
    if (url.rfind(kTcpPrefix, 0) == 0) {
        rest = url.substr(std::string(kTcpPrefix).size());
        out_url_implies_tls = false;
    } else if (url.rfind(kSslPrefix, 0) == 0) {
        rest = url.substr(std::string(kSslPrefix).size());
        out_url_implies_tls = true;
    } else if (url.rfind(kTlsPrefix, 0) == 0) {
        rest = url.substr(std::string(kTlsPrefix).size());
        out_url_implies_tls = true;
    } else {
        return false;
    }
    const auto colon = rest.rfind(':');
    if (colon == std::string::npos || colon == 0 || colon + 1 >= rest.size()) return false;
    std::string host = rest.substr(0, colon);
    if (host.find_first_of("@/\\?#") != std::string::npos) return false;
    const std::string port_str = rest.substr(colon + 1);
    if (host.size() >= 2 && host.front() == '[' && host.back() == ']') {
        host = host.substr(1, host.size() - 2);
    } else if (host.find_first_of(":[]") != std::string::npos) return false;
    if (host.empty() || port_str.empty()) return false;
    if (!std::all_of(port_str.begin(), port_str.end(), [](unsigned char c) { return std::isdigit(c) != 0; }))
        return false;

    int port_value = 0;
    if (!parse_int(port_str, port_value) || port_value < 1 || port_value > 65535) return false;

    out_host = host;
    out_port = static_cast<uint16_t>(port_value);
    return true;
}

std::string long_flag_alias(const std::string& name) {
    if (name == "--algo") return "-a";
    if (name == "--url") return "-o";
    if (name == "--user") return "-u";
    if (name == "--pass") return "-p";
    return name;
}

bool flag_takes_value(const std::string& flag) {
    return flag == "-a" || flag == "--algo" || flag == "-o" || flag == "--url" || flag == "-u" ||
           flag == "--user" || flag == "-p" || flag == "--pass" || flag == "--device" || flag == "--gpu-devices" ||
           flag == "--intensity" || flag == "--config" || flag == "--tls-client-cert" ||
           flag == "--tls-client-key" || flag == "--temp-limit" || flag == "--temp-limit-hotspot" ||
           flag == "--temp-limit-mem" || flag == "--temp-shutdown-margin" || flag == "--solo" ||
           flag == "--backend" || flag == "--cpu-mode" || flag == "--cpu-threads" ||
           flag == "--cpu-reserve-threads" || flag == "--cpu-memory-limit" || flag == "--cpu-temp-limit" ||
           flag == "--benchmark" ||
           flag == "--benchmark-runs" || flag == "--benchmark-seconds" || flag == "--benchmark-warmup" ||
           flag == "--cpu-algo" || flag == "--cpu-url" || flag == "--cpu-user" || flag == "--cpu-pass" ||
           flag == "--gpu-algo" || flag == "--gpu-url" || flag == "--gpu-user" || flag == "--gpu-pass" ||
           flag == "--gpu-intensity" || flag == "--gpu-backend" || flag == "--cpu-affinity" || flag == "--cpu-tune" ||
           flag == "--min-share-zero-bytes";
}

std::vector<std::string> expand_equals_syntax(int argc, char** argv) {
    std::vector<std::string> out;
    out.reserve(static_cast<size_t>(argc));
    bool next_is_value = false;
    for (int i = 1; i < argc; ++i) {
        const std::string arg = argv[i];
        if (next_is_value) {
            out.push_back(arg);
            next_is_value = false;
            continue;
        }
        const auto eq = arg.find('=');
        if (arg.rfind("--", 0) == 0 && eq != std::string::npos) {
            out.push_back(long_flag_alias(arg.substr(0, eq)));
            out.push_back(arg.substr(eq + 1));
        } else {
            out.push_back(arg);
            if (flag_takes_value(arg)) next_is_value = true;
        }
    }
    return out;
}

}

bool cli_flag_takes_value(const std::string& flag) { return flag_takes_value(flag); }

TlsReach tls_reach(const std::vector<PoolEndpoint>& pools, bool tls_built) {
    if (tls_built || pools.empty()) return TlsReach::Usable;
    const auto need = std::count_if(pools.begin(), pools.end(), [](const PoolEndpoint& pool) { return pool.use_tls; });
    if (need == 0) return TlsReach::Usable;
    return static_cast<size_t>(need) == pools.size() ? TlsReach::AllNeedTls : TlsReach::SomeNeedTls;
}

#if defined(_WIN32)
#define FLOPPA_USAGE_EXE "floppaminer.exe"
#define FLOPPA_USAGE_TUNE_CACHE "%LOCALAPPDATA%\\FloppaMiner\\cpu-tuning.json"
#define FLOPPA_USAGE_THERMAL_SCOPE "AMD + Windows only"
#define FLOPPA_USAGE_HWINFO_SCOPE "Windows + AMD only"
#else
#define FLOPPA_USAGE_EXE "floppaminer"
#define FLOPPA_USAGE_TUNE_CACHE "$XDG_CACHE_HOME/floppaminer/cpu-tuning.json"
#define FLOPPA_USAGE_THERMAL_SCOPE "AMD GPUs only"
#define FLOPPA_USAGE_HWINFO_SCOPE "AMD only (amdgpu hwmon)"
#endif

std::string usage_text() {
    return
        "FloppaMiner - KawPow / FiroPoW / Etchash (GPU and CPU), Autolykos v2, FishHash and\n"
        "NexaPoW (GPU), RandomX and VerusHash (CPU) miner\n"
        "\n"
        "Usage:\n"
        "  " FLOPPA_USAGE_EXE " -a kawpow -o stratum+tcp://<pool>:<port> -u <wallet.worker> -p <pass>\n"
        "                  [--device gpu|cpu|both] [--intensity 1-100] [--tls]\n"
        "\n"
        "  Every flag below also accepts a \"--long=value\" form, e.g.:\n"
        "  " FLOPPA_USAGE_EXE " --algo=kawpow --url=stratum+tcp://<pool>:<port> --user=<wallet.worker>\n"
        "                  --pass=<pass> --intensity=100\n"
        "  (--long=value and -x value are two syntaxes for the exact same options --\n"
        "  --algo/--url/--user/--pass are the long form of -a/-o/-u/-p; --device and\n"
        "  --intensity already had no short form. Mix and match freely.)\n"
        "\n"
        "Options:\n"
        "  --backend <mode>   auto (default), cuda, opencl. Explicit backend never silently falls back.\n"
        "  --cpu-threads <n>  auto (default) or 1-1024; clamped to usable CPUs minus reserve.\n"
        "  --cpu-reserve-threads <n>  0-1024, default 2; reserve capacity for OS/network/GPU.\n"
        "  --cpu-mode <mode>  auto (default), light or full. auto selects full memory for randomx\n"
        "                     when --cpu-memory-limit covers its 2336 MiB, and light otherwise;\n"
        "                     kawpow/etchash stay light unless full is requested.\n"
        "  --cpu-memory-limit <MiB>  64-1048576, default 4096; hard dataset allocation budget.\n"
        "                     --cpu-mode auto also stays light when the system has too little free\n"
        "                     memory for the full dataset, whatever this limit says.\n"
        "  --min-share-zero-bytes <n>  0-32, default 2. Bitcoin-style CPU algorithms (yespower, yescrypt,\n"
        "                     scrypt, sha512256d, power2b, argon2d): only hashes with this many leading zero\n"
        "                     bytes are submitted, whatever difficulty the pool announces (yiimp-style pools\n"
        "                     reject anything above 2^240 even for a difficulty below 1). 0 submits every hash\n"
        "                     under the announced target; use it on a pool that honours fractional difficulty.\n"
        "  --cpu-temp-limit <c>  auto (default), 0 or 30-125. Stops the miner cleanly when a CPU\n"
        "                     temperature sensor (Linux sysfs, read-only) reaches this value. auto is\n"
        "                     90 on ARM64 systems with 8 or fewer logical CPUs and off elsewhere;\n"
        "                     0 is off. Without a readable sensor the limit cannot be enforced and\n"
        "                     the miner says so at startup.\n"
        "  --cpu-affinity <mode>  none (default, OS scheduling), physical (one thread per core\n"
        "                     first, then SMT siblings) or all (siblings adjacent). randomx and verushash.\n"
        "  --cpu-tune <mode>  off (default), performance, balanced or efficiency. randomx only:\n"
        "                     measures thread counts x affinity once per CPU/miner version and\n"
        "                     remembers the choice (" FLOPPA_USAGE_TUNE_CACHE ").\n"
        "                     With --benchmark it always measures again. Not combinable with\n"
        "                     --cpu-threads or --cpu-affinity.\n"
        "  --list-algorithms  List compiled algorithm implementations and exit.\n"
        "  --list-devices     Detect CPU and selected GPU backend devices, then exit.\n"
        "  --validate-config Validate options without hardware, networking, or mining.\n"
        "  --benchmark <algo> Local benchmark, no pool. Also --benchmark-all.\n"
        "  --benchmark-runs <n>  1-20, default 3.\n"
        "  --benchmark-seconds <n>  1-300 per run, default 5.\n"
        "  --benchmark-warmup <n>  0-60 seconds, default 2.\n"
        "  -a, --algo=<algo>       Mining algorithm: kawpow (default; also Neoxa), firopow (Firo), evrprogpow (Evrmore, alias evr, OpenCL), etchash,\n"
        "                     ethash (original 30,000-block epochs, e.g. EthereumPoW),\n"
        "                     autolykos2 (Ergo, alias autolykos), fishhash (Iron Fish), nexapow (Nexa),\n"
        "                     kheavyhash (Kaspa, alias kaspa), alephium (alias alph), randomx (Monero\n"
        "                     rx/0, alias rx/0; also Zephyr), verushash (VRSC, alias verus) or xelishash\n"
        "                     (Xelis, alias xelis), yespower, yespowerr16, yespowerr8, yescrypt, yescryptr8,\n"
        "                     yescryptr16, yescryptr32, yespowersugar, yespowerurx, scrypt, sha256\n"
        "                     (alias sha256d), sha512256d, power2b, argon2d500, argon2d1000, argon2d4096\n"
        "                     or argon2d16000; randomx, verushash, xelishash, scrypt, sha512256d,\n"
        "                     power2b, the argon2d variants and the yespower and yescrypt variants are CPU only,\n"
        "                     autolykos2, fishhash, nexapow, kheavyhash and alephium GPU only, sha256 runs on the\n"
        "                     CPU and on the GPU (OpenCL, CUDA); see --list-algorithms.\n"
        "  -o, --url=<url>        Pool URL, e.g. stratum+tcp://pool.woolypooly.com:55555\n"
        "                     or stratum+ssl://<pool>:<port> (stratum+tls:// is the same) for an\n"
        "                     encrypted connection.\n"
        "                     Repeatable: -o pool1 -o pool2 ... adds backup pools --\n"
        "                     the miner fails over to the next one in the list after\n"
        "                     repeated reconnect failures on the current one.\n"
        "  -u, --user=<wallet.worker>  Wallet address (optionally \".workername\")\n"
        "  -p, --pass=<pass>       Pool password (default: x)\n"
        "  --gpu-algo, --gpu-url, --gpu-user, --gpu-pass, --gpu-intensity, --gpu-backend\n"
        "                     The same as -a, -o, -u, -p, --intensity and --backend, naming the GPU\n"
        "                     session explicitly. Requires --device gpu (the default); do not\n"
        "                     mix both spellings in one command.\n"
        "  --cpu-algo <algo>  Runs a second, independent CPU mining session next to the GPU\n"
        "                     session in this same process, e.g. --gpu-algo=kawpow ...\n"
        "                     --cpu-algo=randomx. It has its own pools, wallet, jobs, statistics\n"
        "                     and failover. --cpu-threads, --cpu-reserve-threads, --cpu-mode and\n"
        "                     --cpu-memory-limit apply to it.\n"
        "  --cpu-url <url>    Pool for the CPU session; repeat for failover pools.\n"
        "  --cpu-user <wallet.worker>  Wallet for the CPU session.\n"
        "  --cpu-pass <pass>  Pool password for the CPU session (default: x).\n"
        "  --device <mode>    gpu (default), cpu, or both (mines on both devices at\n"
        "                     once against the same job). GPU mining picks OpenCL or CUDA\n"
        "                     automatically per physical device, or uses --backend.\n"
        "                     CPU light mode is reference hashing. CPU full mode shares\n"
        "                     a materialized DAG between workers; memory budget is explicit.\n"
        "                     gpu/both mine concurrently on every detected GPU by default --\n"
        "                     see --gpu-devices to use only some of them.\n"
        "  --gpu-devices <list>  Which detected GPU(s) --device gpu/both actually mine on:\n"
        "                     \"all\" (default), or a comma-separated list of 0-based device\n"
        "                     indices (e.g. \"0,2\") matching the numbering printed at\n"
        "                     startup -- use this to exclude a display/iGPU from a\n"
        "                     multi-GPU machine instead of mining on every detected device.\n"
        "  --intensity <n>    1-100. For --device gpu (default device), throttles how much\n"
        "                     of each GPU batch is used; for --device cpu, approximate CPU\n"
        "                     load. Default: 80.\n"
        "  --tls              Force a TLS-encrypted connection to the pool. Also enabled\n"
        "                     automatically for a stratum+ssl:// or stratum+tls:// URL or port 443.\n"
        "  --tls-client-cert <pem>  Optional client certificate presented during the\n"
        "                     TLS handshake (mutual TLS). Requires --tls-client-key.\n"
        "                     No public pool needs this; only for private pools behind\n"
        "                     a client-cert-requiring proxy.\n"
        "  --tls-client-key <pem>   Private key matching --tls-client-cert.\n"
        "  --benchmark-only   With --device cpu, skip the pool connection and just run\n"
        "                     the local hashing self-test/benchmark (no network).\n"
        "  --errorping        Play the Windows system alert sound on GPU/CPU errors\n"
        "                     during mining (no-op on non-Windows builds). Off by\n"
        "                     default.\n"
        "  --solo <node-url>  SOLO MINING: mine against your own node instead of a pool.\n"
        "                     No pool, no fee, and the entire block reward if you find one --\n"
        "                     but with one GPU that is a lottery, not an income (expect months\n"
        "                     to years between blocks). Etchash only for now.\n"
        "                     e.g. --solo http://127.0.0.1:8545\n"
        "                     The node must have mining enabled and expose the 'eth' RPC\n"
        "                     module. Credentials, if it needs them, go in the URL:\n"
        "                     http://user:pass@127.0.0.1:8545\n"
        "                     -o/--url is not used in this mode; -u/--user is not either,\n"
        "                     since the block pays whatever address the node itself is\n"
        "                     configured to mine to.\n"
        "  --temp-limit <c>   GPU edge-temperature limit in Celsius (default 85). At or above\n"
        "                     it the card is throttled; --temp-shutdown-margin degrees past\n"
        "                     it, the card is taken out of service. " FLOPPA_USAGE_THERMAL_SCOPE " --\n"
        "                     the miner says so at startup when no sensors are readable.\n"
        "  --temp-limit-hotspot <c>  Junction/hotspot limit (default 100). This is the sensor\n"
        "                     that actually reflects silicon temperature; it typically runs\n"
        "                     15-25C above edge.\n"
        "  --temp-limit-mem <c>  Memory-junction limit (default 105). GDDR6/HBM degrades fast\n"
        "                     past this, and it is the reading that catches a failing\n"
        "                     thermal pad, which no core sensor shows.\n"
        "  --temp-shutdown-margin <c>  How far past a limit stops being throttling and\n"
        "                     becomes a shutdown of that card (default 8).\n"
        "  --hwinfo           Adds a periodic AMD-GPU hardware line to the status output\n"
        "                     (temps, clocks, fan, voltage, power). " FLOPPA_USAGE_HWINFO_SCOPE " --\n"
        "                     gracefully unavailable elsewhere. On by default already;\n"
        "                     passing this explicitly has no additional effect.\n"
        "  --config <path>    Load defaults from this file instead of config.json next\n"
        "                     to the exe (see below). Only changes which file is\n"
        "                     loaded -- every option above can still override it.\n"
        "  -h, --help         Show this help\n"
        "\n"
        "config.json (optional): a JSON file next to the exe (resolved from the exe's\n"
        "own directory, not the current working directory -- use --config to point at\n"
        "a different file explicitly) supplying defaults for any of the options above\n"
        "(keys: pool_url, wallet, password, algo, device, intensity, tls,\n"
        "benchmark_only) -- any argument on the command line still overrides the\n"
        "matching value from the file. \"pools\": [\"url1\", \"url2\", ...] is also accepted\n"
        "in place of the singular \"pool_url\" for a backup pool list.\n";
}

ParseResult parse_cli(int argc, char** argv, CliOptions defaults) {
    CliOptions opts = std::move(defaults);
    if (argc < 1 || argc > 4096 || !argv) return {std::nullopt, "invalid argument count"};
    size_t total_bytes = 0;
    for (int i = 1; i < argc; ++i) {
        if (!argv[i]) return {std::nullopt, "null argument"};
        const size_t size = std::strlen(argv[i]);
        if (size > 16384 || (total_bytes += size) > 1024 * 1024)
            return {std::nullopt, "command line exceeds size limit"};
    }

    const std::vector<std::string> args = expand_equals_syntax(argc, argv);

    bool help_value = false;
    for (const auto& arg : args) {
        if (help_value) { help_value = false; continue; }
        if (arg == "-h" || arg == "--help") {
            opts.help = true;
            return {opts, ""};
        }
        help_value = flag_takes_value(arg);
    }

    auto need_value = [&](size_t& i, const std::string& flag, std::string& error) -> const char* {
        if (i + 1 >= args.size()) {
            error = "missing value for " + flag;
            return nullptr;
        }
        return args[++i].c_str();
    };

    if (!opts.config_error.empty()) return {std::nullopt, opts.config_error};

    std::string error;
    bool has_wallet = !opts.wallet.empty();
    bool explicit_tls_flag = false;
    bool cli_provided_pools = false;
    bool gpu_session_spelling = false;
    bool plain_session_spelling = false;
    const auto note_primary_spelling = [&](const std::string& flag) {
        (flag.rfind("--gpu-", 0) == 0 ? gpu_session_spelling : plain_session_spelling) = true;
    };
    CpuSessionOptions cpu_session = opts.cpu_session.value_or(CpuSessionOptions{});
    bool has_cpu_session = opts.cpu_session.has_value();
    bool cpu_session_flags = false;
    bool cli_provided_cpu_pools = false;

    for (size_t i = 0; i < args.size(); ++i) {
        const std::string& arg = args[i];

        if (arg == "-a" || arg == "--algo" || arg == "--benchmark" || arg == "--gpu-algo") {
            const char* v = need_value(i, arg, error);
            if (!v) return {std::nullopt, error};
            const std::string algo = to_lower(v);
            const auto* entry = find_algorithm(algo);
            if (!entry) return {std::nullopt, "unsupported algorithm \"" + algo + "\" (see --list-algorithms)"};
            opts.algo = entry->metadata.legacy_id;
            if (arg == "--benchmark") opts.benchmark_only = true;
            else note_primary_spelling(arg);
        } else if (arg == "--cpu-algo") {
            const char* v = need_value(i, arg, error);
            if (!v) return {std::nullopt, error};
            const std::string algo = to_lower(v);
            const auto* entry = find_algorithm(algo);
            if (!entry) return {std::nullopt, "unsupported --cpu-algo \"" + algo + "\" (see --list-algorithms)"};
            cpu_session.algo = entry->metadata.legacy_id;
            has_cpu_session = true;
        } else if (arg == "--cpu-url" || arg == "--cpu-user" || arg == "--cpu-pass") {
            const char* v = need_value(i, arg, error);
            if (!v) return {std::nullopt, error};
            cpu_session_flags = true;
            if (arg == "--cpu-url") {
                if (!cli_provided_cpu_pools) {
                    cpu_session.pools.clear();
                    cli_provided_cpu_pools = true;
                }
                PoolEndpoint endpoint;
                endpoint.url = v;
                cpu_session.pools.push_back(endpoint);
            } else if (arg == "--cpu-user") {
                cpu_session.wallet = v;
            } else {
                cpu_session.password = v;
            }
        } else if (arg == "--backend" || arg == "--gpu-backend" || arg == "--cpu-mode") {
            const char* v = need_value(i, arg, error);
            if (!v) return {std::nullopt, error};
            const std::string mode = to_lower(v);
            if (arg == "--backend" || arg == "--gpu-backend") {
                if (arg == "--gpu-backend") note_primary_spelling(arg);
                if (mode == "auto") opts.backend = Backend::Auto;
                else if (mode == "cuda") opts.backend = Backend::Cuda;
                else if (mode == "opencl") opts.backend = Backend::OpenCl;
                else return {std::nullopt, arg + " expects auto, cuda, or opencl"};
            } else {
                if (mode == "auto") opts.cpu_mode = CpuMode::Auto;
                else if (mode == "light") opts.cpu_mode = CpuMode::Light;
                else if (mode == "full") opts.cpu_mode = CpuMode::Full;
                else return {std::nullopt, "--cpu-mode expects auto, light, or full"};
            }
        } else if (arg == "--cpu-affinity") {
            const char* v = need_value(i, arg, error);
            if (!v) return {std::nullopt, error};
            if (!parse_cpu_affinity(to_lower(v), opts.cpu_affinity))
                return {std::nullopt, "--cpu-affinity expects none, physical, or all"};
        } else if (arg == "--cpu-temp-limit") {
            const char* v = need_value(i, arg, error);
            if (!v) return {std::nullopt, error};
            if (to_lower(v) == "auto") {
                opts.cpu_temp_limit_c = -1;
                continue;
            }
            int value = 0;
            if (!parse_int(v, value) || value < 0 || value > 125)
                return {std::nullopt, "--cpu-temp-limit must be auto or an integer between 0 and 125 (degrees Celsius, 0 = off)"};
            opts.cpu_temp_limit_c = value;
        } else if (arg == "--cpu-tune") {
            const char* v = need_value(i, arg, error);
            if (!v) return {std::nullopt, error};
            if (!parse_cpu_tune_mode(to_lower(v), opts.cpu_tune))
                return {std::nullopt, "--cpu-tune expects off, performance, balanced, or efficiency"};
        } else if (arg == "--cpu-threads" || arg == "--cpu-reserve-threads" || arg == "--cpu-memory-limit" ||
                   arg == "--min-share-zero-bytes" || arg == "--benchmark-runs" || arg == "--benchmark-seconds" ||
                   arg == "--benchmark-warmup") {
            const char* v = need_value(i, arg, error);
            if (!v) return {std::nullopt, error};
            if (arg == "--cpu-threads" && std::string(v) == "auto") { opts.cpu_threads = 0; continue; }
            int lo = 1, hi = 1024, value = 0;
            if (arg == "--cpu-reserve-threads") lo = 0;
            if (arg == "--min-share-zero-bytes") { lo = 0; hi = 32; }
            if (arg == "--cpu-memory-limit") { lo = 64; hi = 1048576; }
            if (arg == "--benchmark-runs") hi = 20;
            if (arg == "--benchmark-seconds") hi = 300;
            if (arg == "--benchmark-warmup") { lo = 0; hi = 60; }
            if (!parse_int(v, value) || value < lo || value > hi)
                return {std::nullopt, arg + " must be an integer between " + std::to_string(lo) + " and " + std::to_string(hi)};
            if (arg == "--cpu-threads") opts.cpu_threads = value;
            else if (arg == "--cpu-reserve-threads") opts.cpu_reserve_threads = value;
            else if (arg == "--cpu-memory-limit") opts.cpu_memory_limit_mib = value;
            else if (arg == "--min-share-zero-bytes") opts.min_share_zero_bytes = value;
            else if (arg == "--benchmark-runs") opts.benchmark_runs = value;
            else if (arg == "--benchmark-seconds") opts.benchmark_seconds = value;
            else opts.benchmark_warmup = value;
        } else if (arg == "--list-algorithms") {
            opts.list_algorithms = true;
        } else if (arg == "--list-devices") {
            opts.list_devices = true;
        } else if (arg == "--validate-config") {
            opts.validate_config = true;
        } else if (arg == "--benchmark-all") {
            opts.benchmark_all = true;
            opts.benchmark_only = true;
        } else if (arg == "-o" || arg == "--url" || arg == "--gpu-url") {
            const char* v = need_value(i, arg, error);
            if (!v) return {std::nullopt, error};
            note_primary_spelling(arg);
            if (!cli_provided_pools) {
                opts.pools.clear();
                cli_provided_pools = true;
            }
            PoolEndpoint endpoint;
            endpoint.url = v;
            opts.pools.push_back(endpoint);
        } else if (arg == "-u" || arg == "--user" || arg == "--gpu-user") {
            const char* v = need_value(i, arg, error);
            if (!v) return {std::nullopt, error};
            note_primary_spelling(arg);
            opts.wallet = v;
            has_wallet = true;
        } else if (arg == "-p" || arg == "--pass" || arg == "--gpu-pass") {
            const char* v = need_value(i, arg, error);
            if (!v) return {std::nullopt, error};
            note_primary_spelling(arg);
            opts.password = v;
        } else if (arg == "--device") {
            const char* v = need_value(i, arg, error);
            if (!v) return {std::nullopt, error};
            const std::string dev = to_lower(v);
            if (dev == "gpu") opts.device = Device::Gpu;
            else if (dev == "cpu") opts.device = Device::Cpu;
            else if (dev == "both") opts.device = Device::Both;
            else return {std::nullopt, "invalid --device value \"" + dev + "\" (expected gpu, cpu, or both)"};
        } else if (arg == "--gpu-devices") {
            const char* v = need_value(i, arg, error);
            if (!v) return {std::nullopt, error};
            opts.gpu_devices = v;
        } else if (arg == "--intensity" || arg == "--gpu-intensity") {
            const char* v = need_value(i, arg, error);
            if (!v) return {std::nullopt, error};
            note_primary_spelling(arg);
            int value = 0;
            if (!parse_int(v, value) || value < 1 || value > 100)
                return {std::nullopt, "--intensity must be an integer between 1 and 100"};
            opts.intensity = value;
        } else if (arg == "--tls") {
            explicit_tls_flag = true;
        } else if (arg == "--tls-client-cert") {
            const char* v = need_value(i, arg, error);
            if (!v) return {std::nullopt, error};
            opts.tls_client_cert = v;
        } else if (arg == "--tls-client-key") {
            const char* v = need_value(i, arg, error);
            if (!v) return {std::nullopt, error};
            opts.tls_client_key = v;
        } else if (arg == "--temp-limit" || arg == "--temp-limit-hotspot" || arg == "--temp-limit-mem" ||
                   arg == "--temp-shutdown-margin") {
            const char* v = need_value(i, arg, error);
            if (!v) return {std::nullopt, error};
            int value = 0;
            const bool is_margin = arg == "--temp-shutdown-margin";
            const int lo = is_margin ? 1 : 30;
            const int hi = is_margin ? 40 : 125;
            if (!parse_int(v, value) || value < lo || value > hi) {
                return {std::nullopt, arg + " must be an integer between " + std::to_string(lo) + " and " +
                                          std::to_string(hi) + " (degrees Celsius)"};
            }
            if (arg == "--temp-limit") opts.temp_limit_edge_c = value;
            else if (arg == "--temp-limit-hotspot") opts.temp_limit_hotspot_c = value;
            else if (arg == "--temp-limit-mem") opts.temp_limit_mem_c = value;
            else opts.temp_shutdown_margin_c = value;
        } else if (arg == "--solo") {
            const char* v = need_value(i, arg, error);
            if (!v) return {std::nullopt, error};
            opts.solo_url = v;
        } else if (arg == "--benchmark-only") {
            opts.benchmark_only = true;
        } else if (arg == "--errorping") {
            opts.errorping = true;
        } else if (arg == "--hwinfo") {
            opts.hwinfo = true;
        } else if (arg == "--config") {
            const char* v = need_value(i, arg, error);
            if (!v) return {std::nullopt, error};
            if (*v == '\0') return {std::nullopt, "--config requires a non-empty path"};
        } else {
            return {std::nullopt, "unrecognized argument: " + arg};
        }
    }

    if (opts.tls_client_cert.empty() != opts.tls_client_key.empty())
        return {std::nullopt, "--tls-client-cert and --tls-client-key must be given together"};
    if (opts.pools.size() > 64) return {std::nullopt, "at most 64 pool endpoints are allowed"};
    if (opts.wallet.size() > 256 || opts.password.size() > 256)
        return {std::nullopt, "wallet and pool password must be at most 256 bytes"};
    if (opts.wallet.rfind("--", 0) == 0) return {std::nullopt, "invalid wallet value: a CLI switch was supplied as the wallet"};

    if (opts.list_algorithms || opts.list_devices) return {opts, ""};

    const AlgorithmMetadata& primary = algorithm_for(opts.algo).metadata;
    if (gpu_session_spelling && plain_session_spelling)
        return {std::nullopt, "--gpu-algo/--gpu-url/--gpu-user/--gpu-pass/--gpu-intensity/--gpu-backend name the GPU "
                              "session; do not mix them with -a/-o/-u/-p/--intensity"};
    if (gpu_session_spelling && opts.device != Device::Gpu)
        return {std::nullopt, "--gpu-* options describe the GPU session and require --device gpu"};
    if (!opts.benchmark_all) {
        if (opts.device != Device::Cpu && !primary.gpu)
            return {std::nullopt, std::string(primary.id) +
                                      " has no GPU implementation: use --device cpu, or mine it next to a GPU "
                                      "algorithm with --cpu-algo"};
        if (opts.device != Device::Gpu && !primary.cpu)
            return {std::nullopt, std::string(primary.id) + " has no CPU implementation: use --device gpu"};
    }
    if (cpu_session_flags && !has_cpu_session)
        return {std::nullopt, "--cpu-url/--cpu-user/--cpu-pass need --cpu-algo to define the CPU session"};
    if (has_cpu_session) {
        const AlgorithmMetadata& cpu_meta = algorithm_for(cpu_session.algo).metadata;
        if (!cpu_meta.cpu) return {std::nullopt, std::string("--cpu-algo ") + cpu_meta.id + " has no CPU implementation"};
        if (opts.device != Device::Gpu)
            return {std::nullopt, "--cpu-algo adds a CPU session next to GPU mining, so the main session must use "
                                  "--device gpu (for CPU-only mining use -a with --device cpu)"};
        if (opts.benchmark_only || opts.benchmark_all)
            return {std::nullopt, "--cpu-algo mines against pools; benchmark each algorithm separately with --benchmark"};
        if (!opts.solo_url.empty()) return {std::nullopt, "--solo cannot be combined with --cpu-algo"};
        if (cpu_session.pools.empty()) return {std::nullopt, "missing --cpu-url for the CPU session"};
        if (cpu_session.pools.size() > 64) return {std::nullopt, "at most 64 CPU session pool endpoints are allowed"};
        if (cpu_session.wallet.empty()) return {std::nullopt, "missing --cpu-user for the CPU session"};
        if (cpu_session.wallet.size() > 256 || cpu_session.password.size() > 256)
            return {std::nullopt, "CPU session wallet and pool password must be at most 256 bytes"};
        if (cpu_session.wallet.rfind("--", 0) == 0)
            return {std::nullopt, "invalid --cpu-user value: a CLI switch was supplied as the wallet"};
        for (auto& pool : cpu_session.pools) {
            bool url_implies_tls = false;
            if (!parse_stratum_url(pool.url, pool.host, pool.port, url_implies_tls))
                return {std::nullopt, "--cpu-url must be stratum+tcp://host:port or stratum+ssl://host:port (stratum+tls:// is accepted too; without "
                                      "credentials, path, or control characters)"};
            pool.use_tls = opts.use_tls || url_implies_tls || explicit_tls_flag || pool.port == 443;
        }
        opts.cpu_session = cpu_session;
    }
    if (opts.cpu_tune != CpuTuneMode::Off) {
        if (opts.cpu_threads != 0 || opts.cpu_affinity != CpuAffinity::None)
            return {std::nullopt, "--cpu-tune chooses the thread count and affinity itself; remove --cpu-threads and "
                                  "--cpu-affinity, or drop --cpu-tune"};
        const Algo cpu_algo = opts.cpu_session ? opts.cpu_session->algo : opts.algo;
        if (!opts.benchmark_all && algorithm_for(cpu_algo).metadata.family != AlgoFamily::RandomX)
            return {std::nullopt, "--cpu-tune currently supports randomx only"};
    }

    if (!opts.solo_url.empty()) {
        if (opts.algo != Algo::Etchash) {
            return {std::nullopt,
                    "--solo currently supports -a etchash only. Ravencoin solo mining needs the miner to assemble "
                    "the block itself (getblocktemplate: coinbase transaction, merkle root, block serialization), "
                    "which is not implemented -- use a pool for kawpow, or a \"solo pool\" that pays the whole "
                    "block to the finder"};
        }
        if (cli_provided_pools || !opts.pools.empty())
            return {std::nullopt, "--solo and -o/--url are mutually exclusive: solo mining does not use a pool"};
        if (has_wallet)
            return {std::nullopt,
                    "--solo does not take -u/--user: the block reward goes to whichever address your node is "
                    "configured to mine to, not to one this miner names"};
        return {opts, ""};
    }

    if (!opts.benchmark_only && opts.pools.empty())
        return {std::nullopt, "missing required -o <pool url>"};
    for (auto& pool : opts.pools) {
        bool url_implies_tls = false;
        if (!parse_stratum_url(pool.url, pool.host, pool.port, url_implies_tls))
            return {std::nullopt, "-o must be stratum+tcp://host:port or stratum+ssl://host:port (stratum+tls:// is accepted too; without credentials, path, or control characters)"};
        pool.use_tls = opts.use_tls || url_implies_tls || explicit_tls_flag || pool.port == 443;
    }
    if (!opts.benchmark_only && (!has_wallet || opts.wallet.empty()))
        return {std::nullopt, "missing required -u <wallet>"};

    return {opts, ""};
}

CpuMode resolve_cpu_mode(CpuMode requested, Algo algo, int memory_limit_mib) {
    if (requested != CpuMode::Auto) return requested;
    const int full_mib = algorithm_for(algo).metadata.cpu_full_memory_mib;
    return full_mib > 0 && memory_limit_mib >= full_mib ? CpuMode::Full : CpuMode::Light;
}

}
