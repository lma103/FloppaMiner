#pragma once

#include <algorithm>
#include <cctype>
#include <cstddef>
#include <string>
#include <vector>

#include "gpu_types.hpp"
#include "gpu_recovery.hpp"

namespace floppa {

struct GpuSelectionResult {
    std::vector<GpuDeviceInfo> devices;
    std::string error;
};

inline GpuSelectionResult select_gpu_devices(const std::vector<GpuDeviceInfo>& all, const std::string& selection) {
    GpuSelectionResult result;

    std::string lower = selection;
    for (char& c : lower) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));

    if (lower == "all") {
        result.devices = all;
    } else {
        size_t start = 0;
        while (start <= selection.size()) {
            const size_t comma = selection.find(',', start);
            const size_t token_len = comma == std::string::npos ? std::string::npos : comma - start;
            const std::string token = selection.substr(start, token_len);
            const bool all_digits =
                !token.empty() && std::all_of(token.begin(), token.end(), [](unsigned char c) { return std::isdigit(c) != 0; });
            if (!all_digits) {
                result.error = "invalid --gpu-devices token \"" + token +
                                "\" (expected \"all\" or a comma-separated list of device indices, e.g. \"0,2\")";
                result.devices.clear();
                return result;
            }
            size_t index = 0;
            try {
                index = static_cast<size_t>(std::stoul(token));
            } catch (const std::exception&) {
                result.error = "invalid --gpu-devices token \"" + token + "\" (not a valid number)";
                result.devices.clear();
                return result;
            }
            if (index >= all.size()) {
                result.error = "--gpu-devices index " + token + " is out of range (only " +
                                std::to_string(all.size()) + " GPU device(s) detected)";
                result.devices.clear();
                return result;
            }
            if (std::any_of(result.devices.begin(), result.devices.end(), [&all, index](const GpuDeviceInfo& used) {
                    return same_gpu_device(used, all[index]);
                })) {
                result.error = "--gpu-devices selects the same physical device more than once";
                result.devices.clear();
                return result;
            }
            result.devices.push_back(all[index]);
            if (comma == std::string::npos) break;
            start = comma + 1;
        }
    }

    if (result.devices.empty()) {
        result.error = "no GPU devices selected (--gpu-devices resolved to an empty list)";
    }
    return result;
}

}
