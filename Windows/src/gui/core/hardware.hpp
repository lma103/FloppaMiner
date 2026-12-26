#pragma once

#include <filesystem>
#include <string>
#include <vector>

#include "core/config.hpp"

namespace floppa::gui {

struct EngineAlgo {
    std::string id;
    std::string version;
    std::string protocol;
    bool cpu = false;
    bool gpu = false;
    std::string gpu_backends;
};

struct GpuDevice {
    int index = 0;
    std::string name;
    std::string platform;
};

struct CpuDetails {
    bool known = false;
    std::string brand;
    std::string vendor_line;
    int physical_cores = 0;
    int logical_cores = 0;
    int numa_nodes = 0;
    std::string features;
    std::vector<std::string> caches;
};

struct BuildFeatures {
    bool known = false;
    bool tls = true;
    bool cuda = false;
    bool opencl = false;
};

struct EngineInfo {
    bool engine_found = false;
    bool algorithms_ok = false;
    bool devices_ok = false;
    std::vector<EngineAlgo> algorithms;
    CpuDetails cpu;
    std::vector<GpuDevice> gpus;
    std::vector<std::string> notes;
    BuildFeatures build;
    std::string error;
};

EngineInfo parse_engine_output(const std::string& algorithms_text, const std::string& devices_text);
BuildFeatures parse_build_info(const std::string& text);
EngineInfo probe_engine(const std::filesystem::path& miner, const std::string& backend, int timeout_ms, const std::string& config_path = {});
Capabilities capabilities_from(const EngineInfo& info);
const EngineAlgo* find_engine_algo(const EngineInfo& info, const std::string& id);

}
