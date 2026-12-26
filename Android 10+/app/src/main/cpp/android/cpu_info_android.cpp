#include "cpu/cpu_info.hpp"

#include <unistd.h>

#include <cstdio>
#include <map>

#if defined(__aarch64__)
#include <asm/hwcap.h>
#include <sys/auxv.h>
#endif

namespace floppa {
namespace {

long read_long(const char* path) {
    FILE* f = std::fopen(path, "r");
    if (f == nullptr) return -1;
    long value = -1;
    if (std::fscanf(f, "%ld", &value) != 1) value = -1;
    std::fclose(f);
    return value;
}

}

CpuInfo detect_cpu() {
    CpuInfo info;
    const long cores = sysconf(_SC_NPROCESSORS_CONF);
    info.logical_cores = cores > 0 ? static_cast<unsigned>(cores) : 1u;

#if defined(__aarch64__)
    info.architecture = "arm64-v8a";
    const unsigned long hwcap = getauxval(AT_HWCAP);
    info.features.asimd = (hwcap & HWCAP_ASIMD) != 0;
    info.features.arm_aes = (hwcap & HWCAP_AES) != 0;
    info.features.pmull = (hwcap & HWCAP_PMULL) != 0;
    info.features.sha1 = (hwcap & HWCAP_SHA1) != 0;
    info.features.sha2 = (hwcap & HWCAP_SHA2) != 0;
#elif defined(__x86_64__)
    info.architecture = "x86_64";
    __builtin_cpu_init();
    info.features.aes = __builtin_cpu_supports("aes");
    info.features.avx2 = __builtin_cpu_supports("avx2");
    info.features.ssse3 = __builtin_cpu_supports("ssse3");
#else
    info.architecture = "unknown";
#endif

    std::map<long, unsigned> clusters;
    for (unsigned cpu = 0; cpu < info.logical_cores && cpu < 64; ++cpu) {
        char path[96];
        std::snprintf(path, sizeof(path), "/sys/devices/system/cpu/cpu%u/cpufreq/cpuinfo_max_freq", cpu);
        const long khz = read_long(path);
        if (khz > 0) ++clusters[khz];
    }
    if (!clusters.empty()) info.fast_cores = clusters.rbegin()->second;
    return info;
}

std::string describe_cpu(const CpuInfo& info) {
    std::string text = info.architecture + ", " + std::to_string(info.logical_cores) + " cores";
    if (info.fast_cores != 0 && info.fast_cores != info.logical_cores)
        text += " (" + std::to_string(info.fast_cores) + " fast)";
    std::string flags;
    const auto add = [&](bool present, const char* name) {
        if (present) flags += std::string(flags.empty() ? "" : " ") + name;
    };
    add(info.features.asimd, "NEON");
    add(info.features.arm_aes, "AES");
    add(info.features.pmull, "PMULL");
    add(info.features.sha1, "SHA1");
    add(info.features.sha2, "SHA2");
    add(info.features.aes, "AES-NI");
    add(info.features.ssse3, "SSSE3");
    add(info.features.avx2, "AVX2");
    return text + ", " + (flags.empty() ? std::string("no crypto extensions") : flags);
}

}
