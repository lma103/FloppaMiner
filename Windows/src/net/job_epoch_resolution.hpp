#pragma once

#include <atomic>
#include <chrono>
#include <cstdint>
#include <mutex>

#include "cli/cli_options.hpp"
#include "net/stratum_client.hpp"
#include "net/work_source.hpp"

namespace floppa {

int mining_epoch(Algo algo, int block_number);

int resolve_job_epoch(Algo algo, const StratumJob& job);

class SharedEpochResolutionCache {
public:
    int resolve(Algo algo, const StratumJob& job);

private:
    std::mutex mutex_;
    uint64_t cached_sequence_ = 0;
    uint64_t cached_source_generation_ = 0;
    Algo cached_algo_ = Algo::KawPow;
    int cached_epoch_ = -1;
};

constexpr auto kJobDroughtWarningInterval = std::chrono::minutes(5);

class JobEpochWatchdog {
public:
    void mark_resolved();

    void note_unresolvable();

private:
    std::chrono::steady_clock::time_point last_resolved_ = std::chrono::steady_clock::now();
    std::chrono::steady_clock::time_point last_warning_{};
};

int resolve_job_epoch_or_warn(Algo algo, const StratumJob& job, JobEpochWatchdog& watchdog);

bool wait_for_resolvable_job(IWorkSource& client, Algo algo, StratumJob& job, int& out_epoch,
                              JobEpochWatchdog& watchdog, const std::atomic<bool>& stop_requested);

}
