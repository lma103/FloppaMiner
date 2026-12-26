#pragma once

#include <string>

namespace floppa {

enum class CpuAffinity { None, Physical, All };

enum class CpuTuneMode { Off, Performance, Balanced, Efficiency };

inline const char* cpu_affinity_name(CpuAffinity affinity) {
    switch (affinity) {
        case CpuAffinity::None: return "none";
        case CpuAffinity::Physical: return "physical";
        case CpuAffinity::All: return "all";
    }
    return "none";
}

inline bool parse_cpu_affinity(const std::string& text, CpuAffinity& out) {
    if (text == "none") out = CpuAffinity::None;
    else if (text == "physical") out = CpuAffinity::Physical;
    else if (text == "all") out = CpuAffinity::All;
    else return false;
    return true;
}

inline const char* cpu_tune_mode_name(CpuTuneMode mode) {
    switch (mode) {
        case CpuTuneMode::Off: return "off";
        case CpuTuneMode::Performance: return "performance";
        case CpuTuneMode::Balanced: return "balanced";
        case CpuTuneMode::Efficiency: return "efficiency";
    }
    return "off";
}

inline bool parse_cpu_tune_mode(const std::string& text, CpuTuneMode& out) {
    if (text == "off") out = CpuTuneMode::Off;
    else if (text == "performance") out = CpuTuneMode::Performance;
    else if (text == "balanced") out = CpuTuneMode::Balanced;
    else if (text == "efficiency") out = CpuTuneMode::Efficiency;
    else return false;
    return true;
}

}
