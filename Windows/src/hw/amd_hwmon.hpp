#pragma once

#include <optional>
#include <string>

#include "amd_adl.hpp"

namespace floppa {

std::optional<AmdGpuTelemetry> read_amd_hwmon_telemetry(const std::string& pci_devices_root, unsigned domain,
                                                        unsigned bus, unsigned device, unsigned function);

}
