#include "cpu_info.hpp"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <iterator>
#include <set>
#include <sstream>
#include <thread>

#if defined(_WIN32)
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#endif
#if defined(_MSC_VER) && (defined(_M_X64) || defined(_M_IX86))
#include <intrin.h>
#elif defined(__x86_64__) || defined(__i386__)
#include <cpuid.h>
#endif
#if defined(__linux__)
#include <cerrno>
#include <filesystem>
#include <fstream>
#include <map>
#include <pthread.h>
#include <sched.h>
#include <sys/auxv.h>
#include <sys/resource.h>
#include <sys/syscall.h>
#include <unistd.h>
#endif

namespace floppa {
namespace {
bool cpuid(uint32_t leaf, uint32_t sub, uint32_t (&out)[4]) {
#if defined(_MSC_VER) && (defined(_M_X64) || defined(_M_IX86))
    int registers[4]{};
    __cpuidex(registers, static_cast<int>(leaf), static_cast<int>(sub));
    std::memcpy(out, registers, sizeof(out));
    return true;
#elif defined(__x86_64__) || defined(__i386__)
    __cpuid_count(leaf, sub, out[0], out[1], out[2], out[3]);
    return true;
#else
    (void)leaf; (void)sub; (void)out;
    return false;
#endif
}
uint64_t read_xcr0() {
#if defined(_MSC_VER) && (defined(_M_X64) || defined(_M_IX86))
    return _xgetbv(0);
#elif defined(__x86_64__) || defined(__i386__)
    uint32_t low, high;
    __asm__ volatile ("xgetbv" : "=a"(low), "=d"(high) : "c"(0));
    return (static_cast<uint64_t>(high) << 32) | low;
#else
    return 0;
#endif
}
}

namespace {

std::string trim_copy(const std::string& text) {
    const auto first = text.find_first_not_of(" \t\r\n");
    if (first == std::string::npos) return {};
    const auto last = text.find_last_not_of(" \t\r\n");
    return text.substr(first, last - first + 1);
}

uint64_t parse_kib_as_bytes(const std::string& value) {
    const unsigned long long kib = std::strtoull(value.c_str(), nullptr, 10);
    return static_cast<uint64_t>(kib) * 1024u;
}

#if defined(__linux__)
std::string read_text_file(const char* path, size_t limit = 1u << 20) {
    std::ifstream file(path, std::ios::binary);
    std::string text;
    if (!file) return text;
    char buffer[4096];
    while (file.read(buffer, sizeof(buffer)) || file.gcount() > 0) {
        text.append(buffer, static_cast<size_t>(file.gcount()));
        if (text.size() >= limit) break;
    }
    return text;
}
#endif

}

CpuFeatures decode_arm_hwcap(uint64_t hwcap) {
    constexpr uint64_t kAsimd = 1u << 1, kAes = 1u << 3, kPmull = 1u << 4, kSha1 = 1u << 5, kSha2 = 1u << 6,
                       kCrc32 = 1u << 7;
    CpuFeatures f;
    f.neon = (hwcap & kAsimd) != 0;
    f.arm_aes = (hwcap & kAes) != 0;
    f.arm_pmull = (hwcap & kPmull) != 0;
    f.arm_sha1 = (hwcap & kSha1) != 0;
    f.arm_sha2 = (hwcap & kSha2) != 0;
    f.arm_crc32 = (hwcap & kCrc32) != 0;
    return f;
}

ArmCpuInfoText parse_arm_cpuinfo(const std::string& text) {
    ArmCpuInfoText result;
    std::istringstream in(text);
    std::string line;
    while (std::getline(in, line)) {
        const auto colon = line.find(':');
        if (colon == std::string::npos) continue;
        const std::string key = trim_copy(line.substr(0, colon));
        const std::string value = trim_copy(line.substr(colon + 1));
        if (key == "processor") {
            result.cores.emplace_back();
        } else if (key == "CPU implementer") {
            if (result.cores.empty()) result.cores.emplace_back();
            result.cores.back().implementer = static_cast<unsigned>(std::strtoul(value.c_str(), nullptr, 0));
        } else if (key == "CPU part") {
            if (result.cores.empty()) result.cores.emplace_back();
            result.cores.back().part = static_cast<unsigned>(std::strtoul(value.c_str(), nullptr, 0));
        } else if (key == "CPU architecture") {
            if (result.architecture == 0) result.architecture = static_cast<unsigned>(std::strtoul(value.c_str(), nullptr, 10));
        } else if (key == "Hardware") {
            result.hardware = value;
        } else if (key == "model name") {
            result.model_name = value;
        }
    }
    const bool identified = std::any_of(result.cores.begin(), result.cores.end(), [](const ArmCoreId& core) {
        return core.implementer != 0 || core.part != 0;
    });
    if (!identified) result.cores.clear();
    return result;
}

std::string arm_implementer_name(unsigned implementer) {
    switch (implementer) {
        case 0x41: return "ARM";
        case 0x42: return "Broadcom";
        case 0x43: return "Cavium";
        case 0x46: return "Fujitsu";
        case 0x48: return "HiSilicon";
        case 0x4e: return "NVIDIA";
        case 0x50: return "Applied Micro";
        case 0x51: return "Qualcomm";
        case 0x53: return "Samsung";
        case 0x56: return "Marvell";
        case 0x61: return "Apple";
        case 0x6d: return "Microsoft";
        case 0xc0: return "Ampere";
        default: break;
    }
    char text[32];
    std::snprintf(text, sizeof(text), "implementer 0x%02x", implementer);
    return text;
}

std::string arm_core_name(unsigned implementer, unsigned part) {
    struct Entry {
        unsigned part;
        const char* name;
    };
    static const Entry arm[] = {
        {0xd01, "Cortex-A32"}, {0xd02, "Cortex-A34"}, {0xd03, "Cortex-A53"}, {0xd04, "Cortex-A35"},
        {0xd05, "Cortex-A55"}, {0xd06, "Cortex-A65"}, {0xd07, "Cortex-A57"}, {0xd08, "Cortex-A72"},
        {0xd09, "Cortex-A73"}, {0xd0a, "Cortex-A75"}, {0xd0b, "Cortex-A76"}, {0xd0c, "Neoverse-N1"},
        {0xd0d, "Cortex-A77"}, {0xd0e, "Cortex-A76AE"}, {0xd40, "Neoverse-V1"}, {0xd41, "Cortex-A78"},
        {0xd42, "Cortex-A78AE"}, {0xd44, "Cortex-X1"}, {0xd46, "Cortex-A510"}, {0xd47, "Cortex-A710"},
        {0xd48, "Cortex-X2"}, {0xd49, "Neoverse-N2"}, {0xd4b, "Cortex-A78C"}, {0xd4d, "Cortex-A715"},
        {0xd4e, "Cortex-X3"}, {0xd4f, "Neoverse-V2"}, {0xd80, "Cortex-A520"}, {0xd81, "Cortex-A720"},
        {0xd82, "Cortex-X4"}, {0xd84, "Neoverse-V3"}, {0xd85, "Cortex-X925"}, {0xd87, "Cortex-A725"},
    };
    static const Entry nvidia[] = {{0x000, "Denver"}, {0x003, "Denver 2"}, {0x004, "Carmel"}};
    if (implementer == 0x41)
        for (const auto& entry : arm)
            if (entry.part == part) return entry.name;
    if (implementer == 0x4e)
        for (const auto& entry : nvidia)
            if (entry.part == part) return entry.name;
    char text[64];
    std::snprintf(text, sizeof(text), "%s core (part 0x%03x)", arm_implementer_name(implementer).c_str(), part);
    return text;
}

std::string describe_arm_cores(const std::vector<ArmCoreId>& cores) {
    std::vector<std::pair<std::string, unsigned>> groups;
    for (const auto& core : cores) {
        const std::string name = arm_core_name(core.implementer, core.part);
        auto group = std::find_if(groups.begin(), groups.end(), [&](const auto& g) { return g.first == name; });
        if (group == groups.end()) groups.emplace_back(name, 1u);
        else ++group->second;
    }
    std::string text;
    for (const auto& group : groups) {
        if (!text.empty()) text += " + ";
        text += group.first;
        if (group.second > 1 || groups.size() > 1) text += " x" + std::to_string(group.second);
    }
    return text;
}

SystemMemory parse_meminfo(const std::string& text) {
    SystemMemory memory;
    uint64_t free_bytes = 0, buffers = 0, cached = 0;
    bool have_available = false;
    std::istringstream in(text);
    std::string line;
    while (std::getline(in, line)) {
        const auto colon = line.find(':');
        if (colon == std::string::npos) continue;
        const std::string key = line.substr(0, colon);
        const std::string value = trim_copy(line.substr(colon + 1));
        if (key == "MemTotal") {
            memory.total_bytes = parse_kib_as_bytes(value);
        } else if (key == "MemAvailable") {
            memory.available_bytes = parse_kib_as_bytes(value);
            have_available = true;
        } else if (key == "MemFree") {
            free_bytes = parse_kib_as_bytes(value);
        } else if (key == "Buffers") {
            buffers = parse_kib_as_bytes(value);
        } else if (key == "Cached") {
            cached = parse_kib_as_bytes(value);
        }
    }
    if (!have_available) memory.available_bytes = free_bytes + buffers + cached;
    if (memory.total_bytes != 0) memory.available_bytes = (std::min)(memory.available_bytes, memory.total_bytes);
    return memory;
}

SystemMemory detect_system_memory() {
#if defined(_WIN32)
    MEMORYSTATUSEX status{};
    status.dwLength = sizeof(status);
    SystemMemory memory;
    if (GlobalMemoryStatusEx(&status)) {
        memory.total_bytes = status.ullTotalPhys;
        memory.available_bytes = status.ullAvailPhys;
    }
    return memory;
#elif defined(__linux__)
    return parse_meminfo(read_text_file("/proc/meminfo"));
#else
    return {};
#endif
}

uint64_t auto_memory_ceiling_mib(const SystemMemory& memory) {
    if (memory.total_bytes == 0) return 0;
    constexpr uint64_t kMib = 1048576;
    const uint64_t headroom = (std::min)((std::max)(static_cast<uint64_t>(768) * kMib, memory.total_bytes / 5),
                                         static_cast<uint64_t>(2048) * kMib);
    return memory.available_bytes > headroom ? (memory.available_bytes - headroom) / kMib : 1;
}

bool is_arm_cpu(const CpuInfo& info) { return info.architecture == "arm64" || info.architecture == "arm"; }

CpuFeatures decode_cpu_features(uint32_t ecx, uint32_t edx, uint32_t ebx7, uint32_t ecx7, uint64_t xcr0) {
    CpuFeatures f;
    f.sse2 = (edx & (1u << 26)) != 0;
    f.ssse3 = (ecx & (1u << 9)) != 0;
    f.sse41 = (ecx & (1u << 19)) != 0;
    f.sse42 = (ecx & (1u << 20)) != 0;
    f.aes = (ecx & (1u << 25)) != 0;
    const bool os_avx = (ecx & (1u << 26)) && (ecx & (1u << 27)) && ((xcr0 & 0x6) == 0x6);
    f.avx = (ecx & (1u << 28)) && os_avx;
    f.avx2 = f.avx && (ebx7 & (1u << 5));
    f.avx512f = f.avx && ((xcr0 & 0xe6) == 0xe6) && (ebx7 & (1u << 16));
    f.vaes = f.avx && (ecx7 & (1u << 9));
    f.bmi1 = (ebx7 & (1u << 3)) != 0;
    f.bmi2 = (ebx7 & (1u << 8)) != 0;
    f.sha = (ebx7 & (1u << 29)) != 0;
    return f;
}

#if defined(FLOPPA_ARCH_ARM64)
namespace {

void detect_arm_identity(CpuInfo& info) {
#if defined(__linux__)
    info.features = decode_arm_hwcap(getauxval(AT_HWCAP));
    const ArmCpuInfoText parsed = parse_arm_cpuinfo(read_text_file("/proc/cpuinfo"));
    if (!parsed.cores.empty()) {
        info.brand = describe_arm_cores(parsed.cores);
        info.vendor = arm_implementer_name(parsed.cores.front().implementer);
        info.model = parsed.cores.front().part;
    } else if (!parsed.model_name.empty()) {
        info.brand = parsed.model_name;
    } else if (!parsed.hardware.empty()) {
        info.brand = parsed.hardware;
    }
    info.family = parsed.architecture != 0 ? parsed.architecture : 8;
    std::string model = read_text_file("/proc/device-tree/model", 256);
    model.erase(std::find(model.begin(), model.end(), '\0'), model.end());
    info.device_model = trim_copy(model);
    if (info.device_model.empty()) info.device_model = trim_copy(read_text_file("/sys/class/dmi/id/product_name", 256));
#elif defined(_WIN32)
    info.features.neon = IsProcessorFeaturePresent(PF_ARM_NEON_INSTRUCTIONS_AVAILABLE) != 0;
    const bool crypto = IsProcessorFeaturePresent(PF_ARM_V8_CRYPTO_INSTRUCTIONS_AVAILABLE) != 0;
    info.features.arm_aes = crypto;
    info.features.arm_pmull = crypto;
    info.features.arm_sha1 = crypto;
    info.features.arm_sha2 = crypto;
    info.features.arm_crc32 = IsProcessorFeaturePresent(PF_ARM_V8_CRC32_INSTRUCTIONS_AVAILABLE) != 0;
    info.family = 8;
    char text[256];
    DWORD size = sizeof(text);
    if (RegGetValueA(HKEY_LOCAL_MACHINE, "HARDWARE\\DESCRIPTION\\System\\CentralProcessor\\0", "ProcessorNameString",
                     RRF_RT_REG_SZ, nullptr, text, &size) == ERROR_SUCCESS)
        info.brand = trim_copy(text);
    size = sizeof(text);
    if (RegGetValueA(HKEY_LOCAL_MACHINE, "HARDWARE\\DESCRIPTION\\System\\CentralProcessor\\0", "VendorIdentifier",
                     RRF_RT_REG_SZ, nullptr, text, &size) == ERROR_SUCCESS)
        info.vendor = trim_copy(text);
#else
    (void)info;
#endif
}

}
#endif

CpuInfo detect_cpu() {
    CpuInfo info;
    info.logical_cores = std::max(1u, std::thread::hardware_concurrency());
    info.memory = detect_system_memory();
    uint32_t r[4]{};
    if (cpuid(0, 0, r)) {
        const uint32_t max_leaf = r[0];
        char vendor[13]{};
        std::memcpy(vendor, &r[1], 4); std::memcpy(vendor + 4, &r[3], 4); std::memcpy(vendor + 8, &r[2], 4);
        info.vendor = vendor;
        uint32_t ecx = 0, edx = 0, ebx7 = 0, ecx7 = 0;
        if (max_leaf >= 1) {
            cpuid(1, 0, r);
            const unsigned base_family = (r[0] >> 8) & 0xf;
            info.family = base_family + (base_family == 0xf ? ((r[0] >> 20) & 0xff) : 0);
            info.model = ((r[0] >> 4) & 0xf) | ((base_family == 6 || base_family == 0xf) ? ((r[0] >> 12) & 0xf0) : 0);
            ecx = r[2]; edx = r[3];
        }
        if (max_leaf >= 7) { cpuid(7, 0, r); ebx7 = r[1]; ecx7 = r[2]; }
        const uint64_t xcr0 = (ecx & (1u << 26)) && (ecx & (1u << 27)) ? read_xcr0() : 0;
        info.features = decode_cpu_features(ecx, edx, ebx7, ecx7, xcr0);
        cpuid(0x80000000u, 0, r);
        const uint32_t max_extended = r[0];
        if (max_extended >= 0x80000004u) {
            char brand[49]{};
            for (uint32_t i = 0; i < 3; ++i) { cpuid(0x80000002u + i, 0, r); std::memcpy(brand + 16 * i, r, 16); }
            info.brand = brand;
        }
        const uint32_t cache_leaf = info.vendor == "AuthenticAMD" && max_extended >= 0x8000001du
            ? 0x8000001du : (max_leaf >= 4 ? 4u : 0u);
        if (cache_leaf) for (uint32_t i = 0; i < 64; ++i) {
            cpuid(cache_leaf, i, r);
            if (!(r[0] & 31)) break;
            CpuCacheInfo cache;
            cache.level = (r[0] >> 5) & 7;
            cache.bytes = static_cast<uint64_t>((r[1] & 0xfff) + 1) * (((r[1] >> 12) & 0x3ff) + 1)
                * (((r[1] >> 22) & 0x3ff) + 1) * (static_cast<uint64_t>(r[2]) + 1);
            cache.shared_logical = ((r[0] >> 14) & 0xfff) + 1;
            info.caches.push_back(cache);
        }
    }
#if defined(FLOPPA_ARCH_ARM64)
    detect_arm_identity(info);
#endif
#if defined(_WIN32)
    DWORD bytes = 0;
    GetLogicalProcessorInformationEx(RelationAll, nullptr, &bytes);
    if (bytes && bytes <= 16 * 1024 * 1024) {
        std::vector<unsigned char> storage(bytes);
        if (GetLogicalProcessorInformationEx(RelationAll,
              reinterpret_cast<PSYSTEM_LOGICAL_PROCESSOR_INFORMATION_EX>(storage.data()), &bytes)) {
            std::set<BYTE> classes;
            for (size_t offset = 0; offset + sizeof(DWORD) * 2 <= bytes;) {
                const auto* entry = reinterpret_cast<const SYSTEM_LOGICAL_PROCESSOR_INFORMATION_EX*>(storage.data() + offset);
                if (entry->Size < sizeof(DWORD) * 2 || entry->Size > bytes - offset) break;
                if (entry->Relationship == RelationProcessorCore) {
                    ++info.physical_cores;
                    classes.insert(entry->Processor.EfficiencyClass);
                    info.smt = info.smt || (entry->Processor.Flags & LTP_PC_SMT) != 0;
                    if (entry->Processor.GroupCount >= 1 && entry->Processor.GroupMask[0].Group == 0) {
                        CpuCore core;
                        core.efficiency_class = entry->Processor.EfficiencyClass;
                        const KAFFINITY mask = entry->Processor.GroupMask[0].Mask;
                        for (unsigned bit = 0; bit < sizeof(KAFFINITY) * 8; ++bit)
                            if (mask & (static_cast<KAFFINITY>(1) << bit)) core.logical.push_back(bit);
                        if (!core.logical.empty()) info.cores.push_back(std::move(core));
                    }
                } else if (entry->Relationship == RelationNumaNode) ++info.numa_nodes;
                offset += entry->Size;
            }
            info.efficiency_classes = static_cast<unsigned>(classes.size());
        }
    }
    DWORD_PTR process_mask = 0, system_mask = 0;
    if (GetActiveProcessorGroupCount() == 1 && GetProcessAffinityMask(GetCurrentProcess(), &process_mask, &system_mask)) {
        for (auto& core : info.cores) {
            core.logical.erase(std::remove_if(core.logical.begin(), core.logical.end(), [&](unsigned logical) {
                return (process_mask & (static_cast<DWORD_PTR>(1) << logical)) == 0;
            }), core.logical.end());
        }
        info.cores.erase(std::remove_if(info.cores.begin(), info.cores.end(), [](const CpuCore& core) {
            return core.logical.empty();
        }), info.cores.end());
        unsigned count = 0;
        while (process_mask) { process_mask &= process_mask - 1; ++count; }
        if (count) info.logical_cores = count;
    }
#elif defined(__linux__)
    cpu_set_t allowed;
    CPU_ZERO(&allowed);
    if (sched_getaffinity(0, sizeof(allowed), &allowed) == 0) {
        const unsigned count = static_cast<unsigned>(CPU_COUNT(&allowed));
        if (count) info.logical_cores = count;
        std::set<std::pair<int, int>> cores;
        std::map<std::pair<int, int>, CpuCore> core_map;
        for (int cpu = 0; cpu < CPU_SETSIZE; ++cpu) if (CPU_ISSET(cpu, &allowed)) {
            const std::string base = "/sys/devices/system/cpu/cpu" + std::to_string(cpu) + "/topology/";
            int package = -1, core = -1;
            std::ifstream(base + "physical_package_id") >> package;
            std::ifstream(base + "core_id") >> core;
#if defined(FLOPPA_ARCH_ARM64)
            if (package < 0 || core < 0) {
                package = 0;
                core = cpu;
            }
#endif
            if (package >= 0 && core >= 0) {
                cores.insert({package, core});
                core_map[{package, core}].logical.push_back(static_cast<unsigned>(cpu));
            }
        }
        for (auto& entry : core_map) {
            const unsigned first_cpu = entry.second.logical.front();
            for (unsigned index = 0; index < 8; ++index) {
                const std::string cache = "/sys/devices/system/cpu/cpu" + std::to_string(first_cpu) + "/cache/index" +
                                          std::to_string(index) + "/";
                unsigned level = 0;
                if (!(std::ifstream(cache + "level") >> level)) break;
                if (level != 3) continue;
                std::string shared;
                std::ifstream(cache + "shared_cpu_list") >> shared;
                if (!shared.empty() && shared.front() >= '0' && shared.front() <= '9')
                    entry.second.l3_domain = std::atoi(shared.c_str());
                break;
            }
#if defined(FLOPPA_ARCH_ARM64)
            unsigned capacity = 0;
            std::ifstream("/sys/devices/system/cpu/cpu" + std::to_string(first_cpu) + "/cpu_capacity") >> capacity;
            entry.second.efficiency_class = capacity;
#endif
            info.cores.push_back(std::move(entry.second));
        }
#if defined(FLOPPA_ARCH_ARM64)
        std::set<unsigned> capacities;
        for (const auto& core : info.cores)
            if (core.efficiency_class != 0) capacities.insert(core.efficiency_class);
        info.efficiency_classes = static_cast<unsigned>(capacities.size());
#endif
        info.physical_cores = static_cast<unsigned>(cores.size());
        info.smt = info.physical_cores > 0 && info.logical_cores > info.physical_cores;
    }
    std::error_code ec;
    for (const auto& node : std::filesystem::directory_iterator("/sys/devices/system/node", ec)) {
        const std::string name = node.path().filename().string();
        if (name.size() > 4 && name.compare(0, 4, "node") == 0 &&
            std::all_of(name.begin() + 4, name.end(), [](char c) { return c >= '0' && c <= '9'; })) ++info.numa_nodes;
    }
#endif
    return info;
}

unsigned choose_cpu_threads(unsigned logical, unsigned requested, unsigned reserve, int intensity) {
    logical = std::max(1u, logical);
    const unsigned available = reserve < logical ? logical - reserve : 1;
    if (requested) return std::min(requested, available);
    const unsigned load = static_cast<unsigned>(std::max(1, std::min(100, intensity)));
    return std::max(1u, static_cast<unsigned>(static_cast<uint64_t>(available) * load / 100));
}

namespace {

std::vector<const CpuCore*> interleave_l3_domains(const std::vector<const CpuCore*>& ordered) {
    std::vector<const CpuCore*> result;
    size_t begin = 0;
    while (begin < ordered.size()) {
        size_t end = begin;
        while (end < ordered.size() && ordered[end]->efficiency_class == ordered[begin]->efficiency_class) ++end;
        std::vector<std::pair<int, std::vector<const CpuCore*>>> groups;
        bool known = true;
        for (size_t i = begin; i < end; ++i) {
            const int domain = ordered[i]->l3_domain;
            if (domain < 0) known = false;
            auto group = std::find_if(groups.begin(), groups.end(), [domain](const auto& g) { return g.first == domain; });
            if (group == groups.end()) {
                groups.emplace_back(domain, std::vector<const CpuCore*>{});
                group = groups.end() - 1;
            }
            group->second.push_back(ordered[i]);
        }
        if (!known || groups.size() < 2) {
            result.insert(result.end(), ordered.begin() + static_cast<std::ptrdiff_t>(begin),
                          ordered.begin() + static_cast<std::ptrdiff_t>(end));
        } else {
            std::vector<size_t> next(groups.size(), 0);
            for (size_t remaining = end - begin; remaining > 0;) {
                for (size_t g = 0; g < groups.size(); ++g) {
                    if (next[g] >= groups[g].second.size()) continue;
                    result.push_back(groups[g].second[next[g]++]);
                    --remaining;
                }
            }
        }
        begin = end;
    }
    return result;
}

}

std::vector<unsigned> plan_cpu_affinity(const CpuInfo& info, unsigned threads, CpuAffinity affinity) {
    std::vector<unsigned> plan;
    if (affinity == CpuAffinity::None || info.cores.empty() || threads == 0) return plan;
    std::vector<const CpuCore*> ordered;
    for (const auto& core : info.cores)
        if (!core.logical.empty()) ordered.push_back(&core);
    std::stable_sort(ordered.begin(), ordered.end(),
                     [](const CpuCore* a, const CpuCore* b) { return a->efficiency_class > b->efficiency_class; });
    std::vector<unsigned> order;
    if (affinity == CpuAffinity::Physical) {
        ordered = interleave_l3_domains(ordered);
        size_t max_siblings = 0;
        for (const auto* core : ordered) max_siblings = (std::max)(max_siblings, core->logical.size());
        for (size_t sibling = 0; sibling < max_siblings; ++sibling)
            for (const auto* core : ordered)
                if (sibling < core->logical.size()) order.push_back(core->logical[sibling]);
    } else {
        for (const auto* core : ordered)
            for (unsigned logical : core->logical) order.push_back(logical);
    }
    if (order.empty()) return plan;
    for (unsigned t = 0; t < threads; ++t) plan.push_back(order[t % order.size()]);
    return plan;
}

bool pin_current_thread_to_logical(unsigned logical) {
#if defined(_WIN32)
    if (logical >= sizeof(DWORD_PTR) * 8) return false;
    return SetThreadAffinityMask(GetCurrentThread(), static_cast<DWORD_PTR>(1) << logical) != 0;
#elif defined(__linux__)
    if (logical >= CPU_SETSIZE) return false;
    cpu_set_t set;
    CPU_ZERO(&set);
    CPU_SET(logical, &set);
    return pthread_setaffinity_np(pthread_self(), sizeof(set), &set) == 0;
#else
    (void)logical;
    return false;
#endif
}

void lower_current_thread_priority() {
#if defined(_WIN32)
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL);
#elif defined(__linux__)
    const auto tid = static_cast<id_t>(syscall(SYS_gettid));
    errno = 0;
    const int current = getpriority(PRIO_PROCESS, tid);
    if (current == -1 && errno != 0) return;
    setpriority(PRIO_PROCESS, tid, (std::min)(current + 5, 19));
#endif
}

std::string cpu_description(const CpuInfo& info) {
    std::ostringstream out;
    out << info.brand << " (" << info.vendor << ", family " << info.family << ", model " << info.model << ")\n"
        << "CPU topology: " << info.physical_cores << " physical, " << info.logical_cores << " usable logical, "
        << info.numa_nodes << " NUMA nodes, " << info.efficiency_classes << " efficiency classes; 0 = unavailable\n";
    if (is_arm_cpu(info)) {
        out << "CPU features (OS enabled): NEON=" << info.features.neon << " AES=" << info.features.arm_aes
            << " PMULL=" << info.features.arm_pmull << " SHA1=" << info.features.arm_sha1
            << " SHA2=" << info.features.arm_sha2 << " CRC32=" << info.features.arm_crc32 << '\n';
    } else {
        out << "CPU features (OS enabled): SSE2=" << info.features.sse2 << " SSSE3=" << info.features.ssse3
            << " SSE4.1=" << info.features.sse41 << " SSE4.2=" << info.features.sse42 << " AES=" << info.features.aes
            << " AVX=" << info.features.avx << " AVX2=" << info.features.avx2 << " AVX512F=" << info.features.avx512f
            << " VAES=" << info.features.vaes << " BMI1=" << info.features.bmi1 << " BMI2=" << info.features.bmi2
            << " SHA=" << info.features.sha << '\n';
    }
    if (!info.device_model.empty()) out << "Device: " << info.device_model << '\n';
    if (info.memory.total_bytes != 0)
        out << "Memory: " << info.memory.total_bytes / 1048576 << " MiB total, " << info.memory.available_bytes / 1048576
            << " MiB available\n";
    out << "Build target: " << build_operating_system() << "/" << build_architecture() << ", " << build_pointer_bits()
        << "-bit pointers\n";
    for (const auto& cache : info.caches) out << "CPU cache L" << cache.level << ": " << cache.bytes / 1024 << " KiB, shared by " << cache.shared_logical << " logical CPUs\n";
    out << "Hash implementation: portable Ethash-family CPU code; RandomX, VerusHash and SHA-256d pick their hardware "
           "paths at run time\n";
    return out.str();
}
}
