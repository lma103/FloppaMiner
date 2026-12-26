#pragma once

#include <cstddef>
#include <string>
#include <vector>

#include "cpu/cpu_info.hpp"
#include "mining/cpu_policy.hpp"

namespace floppa {

struct CpuTuneCandidate {
    unsigned threads = 1;
    CpuAffinity affinity = CpuAffinity::None;
};

struct CpuTuneMeasurement {
    CpuTuneCandidate candidate;
    double hashrate = 0.0;
};

unsigned cpu_l3_thread_budget(const CpuInfo& cpu);

std::vector<CpuTuneCandidate> cpu_tune_candidates(const CpuInfo& cpu, unsigned reserve, unsigned default_threads = 0);

size_t choose_cpu_tune(const std::vector<CpuTuneMeasurement>& measurements, CpuTuneMode mode);

std::string cpu_tune_cache_key(const CpuInfo& cpu, const std::string& algorithm, bool full_dataset, CpuTuneMode mode);

std::string default_cpu_tune_cache_path();

bool load_cpu_tune(const std::string& path, const std::string& key, CpuTuneCandidate& out);
bool store_cpu_tune(const std::string& path, const std::string& key, const std::vector<CpuTuneMeasurement>& measurements,
                    size_t best);

}
