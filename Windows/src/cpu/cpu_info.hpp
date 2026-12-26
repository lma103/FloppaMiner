#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "mining/cpu_policy.hpp"
#include "util/arch.hpp"

namespace floppa {

struct CpuFeatures {
    bool sse2 = false, ssse3 = false, sse41 = false, sse42 = false;
    bool aes = false, avx = false, avx2 = false, avx512f = false;
    bool vaes = false, bmi1 = false, bmi2 = false, sha = false;
    bool neon = false, arm_aes = false, arm_pmull = false, arm_sha1 = false, arm_sha2 = false, arm_crc32 = false;
};

CpuFeatures decode_cpu_features(uint32_t leaf1_ecx, uint32_t leaf1_edx,
                               uint32_t leaf7_ebx, uint32_t leaf7_ecx, uint64_t xcr0);
CpuFeatures decode_arm_hwcap(uint64_t hwcap);

struct ArmCoreId {
    unsigned implementer = 0;
    unsigned part = 0;
};

struct ArmCpuInfoText {
    std::vector<ArmCoreId> cores;
    unsigned architecture = 0;
    std::string hardware;
    std::string model_name;
};

ArmCpuInfoText parse_arm_cpuinfo(const std::string& text);
std::string arm_core_name(unsigned implementer, unsigned part);
std::string arm_implementer_name(unsigned implementer);
std::string describe_arm_cores(const std::vector<ArmCoreId>& cores);

struct SystemMemory {
    uint64_t total_bytes = 0;
    uint64_t available_bytes = 0;
};

SystemMemory parse_meminfo(const std::string& text);
SystemMemory detect_system_memory();
uint64_t auto_memory_ceiling_mib(const SystemMemory& memory);

struct CpuCacheInfo {
    unsigned level = 0;
    uint64_t bytes = 0;
    unsigned shared_logical = 0;
};

struct CpuCore {
    std::vector<unsigned> logical;
    unsigned efficiency_class = 0;
    int l3_domain = -1;
};

struct CpuInfo {
    std::string architecture = FLOPPA_ARCH_NAME;
    std::string vendor = "unknown";
    std::string brand = "unknown";
    std::string device_model;
    unsigned family = 0, model = 0;
    unsigned physical_cores = 0;
    unsigned logical_cores = 1;
    unsigned numa_nodes = 0;
    unsigned efficiency_classes = 0;
    bool smt = false;
    CpuFeatures features;
    SystemMemory memory;
    std::vector<CpuCacheInfo> caches;
    std::vector<CpuCore> cores;
};

CpuInfo detect_cpu();
unsigned choose_cpu_threads(unsigned logical, unsigned requested, unsigned reserve, int intensity);
bool is_arm_cpu(const CpuInfo& info);
std::string cpu_description(const CpuInfo& info);

std::vector<unsigned> plan_cpu_affinity(const CpuInfo& info, unsigned threads, CpuAffinity affinity);
bool pin_current_thread_to_logical(unsigned logical);

void lower_current_thread_priority();

}
