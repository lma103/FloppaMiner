#include "mining/cpu_tuning.hpp"

#include <algorithm>
#include <cstdint>
#include <cstdlib>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <sstream>
#include <stdexcept>
#include <system_error>

#include <nlohmann/json.hpp>

#include "net/bounded_json.hpp"
#include "version.hpp"

namespace floppa {
namespace {

constexpr size_t kMaxCacheBytes = 1u << 20;
constexpr size_t kMaxCacheEntries = 64;

std::string environment(const char* name) {
#if defined(_MSC_VER)
    char* value = nullptr;
    size_t size = 0;
    if (_dupenv_s(&value, &size, name) != 0 || value == nullptr) return {};
    std::string out(value);
    std::free(value);
    return out;
#else
    const char* value = std::getenv(name);
    return value ? std::string(value) : std::string();
#endif
}

std::string trimmed(const std::string& text) {
    const auto first = text.find_first_not_of(' ');
    if (first == std::string::npos) return {};
    return text.substr(first, text.find_last_not_of(' ') - first + 1);
}

bool read_bounded(const std::string& path, std::string& out) {
    std::ifstream in(path, std::ios::binary);
    if (!in) return false;
    out.resize(kMaxCacheBytes + 1);
    in.read(&out[0], static_cast<std::streamsize>(out.size()));
    out.resize(static_cast<size_t>(in.gcount()));
    return out.size() <= kMaxCacheBytes;
}

}

unsigned cpu_l3_thread_budget(const CpuInfo& cpu) {
    constexpr uint64_t kScratchpadBytes = uint64_t{2} << 20;
    const unsigned logical = (std::max)(1u, cpu.logical_cores);
    for (const CpuCacheInfo& cache : cpu.caches) {
        if (cache.level != 3 || cache.bytes == 0 || cache.shared_logical == 0) continue;
        const uint64_t domains = (uint64_t{logical} + cache.shared_logical - 1) / cache.shared_logical;
        const uint64_t budget = cache.bytes * domains / kScratchpadBytes;
        return static_cast<unsigned>((std::min)(budget, uint64_t{logical}));
    }
    return 0;
}

std::vector<CpuTuneCandidate> cpu_tune_candidates(const CpuInfo& cpu, unsigned reserve, unsigned default_threads) {
    const unsigned logical = (std::max)(1u, cpu.logical_cores);
    const unsigned physical = cpu.physical_cores ? (std::min)(cpu.physical_cores, logical) : logical;
    std::vector<unsigned> counts = {physical, physical + (logical - physical) / 2, reserve < logical ? logical - reserve : 1u,
                                    logical};
    if (default_threads) counts.push_back((std::clamp)(default_threads, 1u, logical));
    if (const unsigned l3_threads = cpu_l3_thread_budget(cpu)) counts.push_back((std::clamp)(l3_threads, 1u, logical));
    std::sort(counts.begin(), counts.end());
    counts.erase(std::unique(counts.begin(), counts.end()), counts.end());
    const bool topology = !cpu.cores.empty();
    std::vector<CpuTuneCandidate> out;
    for (unsigned threads : counts) {
        out.push_back({threads, CpuAffinity::None});
        if (!topology) continue;
        out.push_back({threads, CpuAffinity::Physical});
        if (threads < logical) out.push_back({threads, CpuAffinity::All});
    }
    return out;
}

size_t choose_cpu_tune(const std::vector<CpuTuneMeasurement>& measurements, CpuTuneMode mode) {
    if (measurements.empty()) throw std::invalid_argument("no CPU tuning measurement to choose from");
    size_t fastest = 0;
    for (size_t i = 1; i < measurements.size(); ++i)
        if (measurements[i].hashrate > measurements[fastest].hashrate) fastest = i;
    if (mode == CpuTuneMode::Performance || mode == CpuTuneMode::Off) return fastest;

    const double best_rate = measurements[fastest].hashrate;
    size_t chosen = fastest;
    for (size_t i = 0; i < measurements.size(); ++i) {
        const CpuTuneMeasurement& candidate = measurements[i];
        const CpuTuneMeasurement& current = measurements[chosen];
        if (mode == CpuTuneMode::Balanced) {
            if (candidate.hashrate < 0.95 * best_rate) continue;
            if (candidate.candidate.threads < current.candidate.threads ||
                (candidate.candidate.threads == current.candidate.threads && candidate.hashrate > current.hashrate))
                chosen = i;
        } else {
            const double candidate_per_thread = candidate.hashrate / candidate.candidate.threads;
            const double current_per_thread = current.hashrate / current.candidate.threads;
            if (candidate_per_thread > current_per_thread ||
                (candidate_per_thread == current_per_thread && candidate.hashrate > current.hashrate))
                chosen = i;
        }
    }
    return chosen;
}

std::string cpu_tune_cache_key(const CpuInfo& cpu, const std::string& algorithm, bool full_dataset, CpuTuneMode mode) {
    std::ostringstream key;
    key << kFloppaVersion << '|' << cpu.vendor << '|' << trimmed(cpu.brand) << '|' << cpu.family << '.' << cpu.model << '|'
        << cpu.logical_cores << "t|" << algorithm << '|' << (full_dataset ? "full" : "light") << '|'
        << cpu_tune_mode_name(mode);
    return key.str();
}

std::string default_cpu_tune_cache_path() {
#if defined(_WIN32)
    const std::string base = environment("LOCALAPPDATA");
    return base.empty() ? std::string() : base + "\\FloppaMiner\\cpu-tuning.json";
#else
    const std::string xdg = environment("XDG_CACHE_HOME");
    if (!xdg.empty()) return xdg + "/floppaminer/cpu-tuning.json";
    const std::string home = environment("HOME");
    return home.empty() ? std::string() : home + "/.cache/floppaminer/cpu-tuning.json";
#endif
}

bool load_cpu_tune(const std::string& path, const std::string& key, CpuTuneCandidate& out) {
    std::string text;
    if (path.empty() || !read_bounded(path, text)) return false;
    try {
        const nlohmann::json doc = parse_network_json(text, NetworkJsonLimits{kMaxCacheBytes, 16, 65536, 4096});
        const nlohmann::json& entry = doc.at("entries").at(key);
        const nlohmann::json& threads = entry.at("threads");
        if (!threads.is_number_unsigned() || threads.get<uint64_t>() == 0 || threads.get<uint64_t>() > 1024) return false;
        const nlohmann::json& affinity_text = entry.at("affinity");
        CpuAffinity affinity = CpuAffinity::None;
        if (!affinity_text.is_string() || !parse_cpu_affinity(affinity_text.get<std::string>(), affinity)) return false;
        out.threads = static_cast<unsigned>(threads.get<uint64_t>());
        out.affinity = affinity;
        return true;
    } catch (const std::exception&) {
        return false;
    }
}

bool store_cpu_tune(const std::string& path, const std::string& key, const std::vector<CpuTuneMeasurement>& measurements,
                    size_t best) {
    if (path.empty() || best >= measurements.size()) return false;
    nlohmann::json doc = nlohmann::json::object();
    std::string existing;
    if (read_bounded(path, existing)) {
        try {
            doc = parse_network_json(existing, NetworkJsonLimits{kMaxCacheBytes, 16, 65536, 4096});
        } catch (const std::exception&) {
            doc = nlohmann::json::object();
        }
    }
    if (!doc.is_object()) doc = nlohmann::json::object();
    if (!doc.contains("entries") || !doc["entries"].is_object()) doc["entries"] = nlohmann::json::object();
    doc["format"] = 1;

    nlohmann::json candidates = nlohmann::json::array();
    for (const auto& m : measurements)
        candidates.push_back({{"threads", m.candidate.threads}, {"affinity", cpu_affinity_name(m.candidate.affinity)},
                              {"hashrate", m.hashrate}});
    doc["entries"][key] = {{"threads", measurements[best].candidate.threads},
                           {"affinity", cpu_affinity_name(measurements[best].candidate.affinity)},
                           {"hashrate", measurements[best].hashrate},
                           {"measured_at_unix", static_cast<int64_t>(std::time(nullptr))},
                           {"candidates", candidates}};

    auto& entries = doc["entries"];
    const auto measured_at = [](const nlohmann::json& entry) -> int64_t {
        if (!entry.is_object()) return 0;
        const auto it = entry.find("measured_at_unix");
        return it != entry.end() && it->is_number_integer() ? it->get<int64_t>() : 0;
    };
    while (entries.size() > kMaxCacheEntries) {
        auto oldest = entries.begin();
        for (auto it = entries.begin(); it != entries.end(); ++it)
            if (measured_at(it.value()) < measured_at(oldest.value())) oldest = it;
        entries.erase(oldest);
    }

    std::error_code ec;
    const std::filesystem::path target(path);
    if (target.has_parent_path()) std::filesystem::create_directories(target.parent_path(), ec);
    const std::string temporary = path + ".tmp";
    {
        std::ofstream out(temporary, std::ios::binary | std::ios::trunc);
        if (!out) return false;
        out << doc.dump(1);
        if (!out) return false;
    }
    std::filesystem::rename(temporary, target, ec);
    if (ec) {
        std::filesystem::remove(temporary, ec);
        return false;
    }
    return true;
}

}
