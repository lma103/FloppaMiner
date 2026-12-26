#include "core/hardware.hpp"

#include <regex>
#include <system_error>

#include "core/catalog.hpp"
#include "core/paths.hpp"
#include "core/process.hpp"
#include "core/text.hpp"

namespace floppa::gui {
namespace {

std::vector<std::string> clean_lines(const std::string& text) {
    std::vector<std::string> lines;
    for (const auto& raw : split(text, '\n')) {
        const std::string line = trim(sanitize_line(raw));
        if (!line.empty()) lines.push_back(line);
    }
    return lines;
}

bool yes_no(const std::string& text, const char* label) {
    const auto at = text.find(label);
    if (at == std::string::npos) return false;
    return trim(text.substr(at + std::char_traits<char>::length(label))).rfind("yes", 0) == 0;
}

}

EngineInfo parse_engine_output(const std::string& algorithms_text, const std::string& devices_text) {
    EngineInfo info;
    info.engine_found = true;

    for (const auto& line : clean_lines(algorithms_text)) {
        const auto parts = split(line, '|');
        if (parts.size() < 5) continue;
        EngineAlgo algo;
        algo.id = normalize_algo_id(trim(parts[0]));
        algo.version = trim(parts[1]);
        algo.protocol = trim(parts[2]);
        algo.cpu = yes_no(parts[3], "CPU:");
        const std::string gpu_text = trim(parts[4]);
        algo.gpu = yes_no(gpu_text, "GPU:");
        const auto open = gpu_text.find('(');
        const auto comma = gpu_text.find(',', open == std::string::npos ? 0 : open);
        if (algo.gpu && open != std::string::npos && comma != std::string::npos && comma > open)
            algo.gpu_backends = trim(gpu_text.substr(open + 1, comma - open - 1));
        if (!algo.id.empty()) info.algorithms.push_back(std::move(algo));
    }
    info.algorithms_ok = !info.algorithms.empty();

    static const std::regex gpu_line(R"(^GPU\s+(\d+):\s+(.*?)\s+\|\s+(.*)$)");
    static const std::regex topology(R"(^CPU topology:\s+(\d+) physical,\s+(\d+) usable logical,\s+(\d+) NUMA nodes.*$)");
    static const std::regex brand_line(R"(^(.*)\s+\(([^,()]*),\s+family\s+\d+,\s+model\s+\d+\)$)");
    static const std::regex cache_line(R"(^CPU cache L(\d+):\s+(\d+) KiB, shared by (\d+) logical CPUs$)");
    for (const auto& line : clean_lines(devices_text)) {
        std::smatch m;
        if (std::regex_match(line, m, gpu_line)) {
            GpuDevice device;
            parse_int(m[1].str(), device.index);
            device.name = trim(m[2].str());
            device.platform = trim(m[3].str());
            info.gpus.push_back(std::move(device));
        } else if (std::regex_match(line, m, topology)) {
            parse_int(m[1].str(), info.cpu.physical_cores);
            parse_int(m[2].str(), info.cpu.logical_cores);
            parse_int(m[3].str(), info.cpu.numa_nodes);
            info.cpu.known = true;
        } else if (starts_with(line, "CPU features")) {
            const auto colon = line.find(':');
            if (colon != std::string::npos) info.cpu.features = trim(line.substr(colon + 1));
        } else if (std::regex_match(line, m, cache_line)) {
            info.cpu.caches.push_back("L" + m[1].str() + " " + m[2].str() + " KiB (shared by " + m[3].str() + ")");
        } else if (starts_with(line, "Note:")) {
            info.notes.push_back(trim(line.substr(5)));
        } else if (info.cpu.brand.empty() && std::regex_match(line, m, brand_line)) {
            info.cpu.brand = trim(m[1].str());
            info.cpu.vendor_line = trim(m[2].str());
        }
    }
    info.devices_ok = info.cpu.known || !info.gpus.empty();
    return info;
}

BuildFeatures parse_build_info(const std::string& text) {
    BuildFeatures features;
    for (const auto& line : split(text, '\n')) {
        const auto dots = line.rfind("...");
        if (dots == std::string::npos) continue;
        const std::string value = to_lower(trim(line.substr(dots + 3)));
        const bool yes = value.rfind("yes", 0) == 0;
        if (line.find("TLS (") != std::string::npos) {
            features.tls = yes;
            features.known = true;
        } else if (line.find("CUDA backend") != std::string::npos) {
            features.cuda = yes;
        } else if (line.find("OpenCL backend") != std::string::npos) {
            features.opencl = yes;
        }
    }
    return features;
}

EngineInfo probe_engine(const std::filesystem::path& miner, const std::string& backend, int timeout_ms, const std::string& config_path) {
    EngineInfo info;
    std::error_code ec;
    if (!std::filesystem::is_regular_file(miner, ec)) {
        info.error = "The mining engine was not found at " + path_to_utf8(miner) +
                     ". Place floppaminer next to this program, or choose its location in Settings.";
        return info;
    }
    info.engine_found = true;

    ProcessSpec algorithms;
    algorithms.executable = miner;
    if (!config_path.empty()) algorithms.args.push_back("--config=" + config_path);
    algorithms.args.push_back("--list-algorithms");
    const CaptureResult algo_result = run_capture(algorithms, timeout_ms);
    if (!algo_result.started) {
        info.engine_found = false;
        info.error = algo_result.error.empty() ? "The mining engine could not be started." : algo_result.error;
        return info;
    }

    ProcessSpec devices;
    devices.executable = miner;
    if (!config_path.empty()) devices.args.push_back("--config=" + config_path);
    devices.args.push_back("--list-devices");
    if (backend == "cuda" || backend == "opencl") devices.args.push_back("--backend=" + backend);
    const CaptureResult device_result = run_capture(devices, timeout_ms);

    EngineInfo parsed = parse_engine_output(algo_result.out, device_result.out);
    if (!parsed.algorithms_ok) {
        parsed.error = algo_result.timed_out ? "The mining engine did not answer --list-algorithms in time."
                                              : "The mining engine returned no algorithm list (exit code " +
                                                    std::to_string(algo_result.exit_code) + ").";
    } else if (device_result.timed_out) {
        parsed.devices_ok = false;
        parsed.error = "The mining engine did not finish listing the graphics cards within " + std::to_string((timeout_ms + 999) / 1000) +
                       " seconds. Use Redetect to try again.";
    } else if (device_result.exit_code != 0 || !parsed.devices_ok) {
        parsed.devices_ok = false;
        const std::string detail = trim(sanitize_line(device_result.err.empty() ? device_result.out : device_result.err, 200));
        parsed.error = "Device detection failed" + (detail.empty() ? std::string(".") : ": " + detail);
    }

    std::string build_text;
    std::string read_error;
    if (read_text_file(miner.parent_path() / "BUILD-INFO.txt", build_text, 64 * 1024, read_error))
        parsed.build = parse_build_info(build_text);
    return parsed;
}

Capabilities capabilities_from(const EngineInfo& info) {
    Capabilities caps;
    if (info.algorithms_ok) {
        caps.known = true;
        for (const auto& algo : info.algorithms) {
            if (algo.gpu) caps.gpu_algos.insert(algo.id);
            if (algo.cpu) caps.cpu_algos.insert(algo.id);
        }
    }
    if (info.build.known) caps.tls_built = info.build.tls;
    caps.logical_cores = info.cpu.logical_cores;
#if defined(_WIN32)
    caps.windows = true;
#endif
    return caps;
}

const EngineAlgo* find_engine_algo(const EngineInfo& info, const std::string& id) {
    const std::string wanted = normalize_algo_id(id);
    for (const auto& algo : info.algorithms)
        if (algo.id == wanted) return &algo;
    return nullptr;
}

}
