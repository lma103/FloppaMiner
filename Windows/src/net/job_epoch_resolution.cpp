#include "job_epoch_resolution.hpp"


#include "crypto/ethash_cache.hpp"
#include "crypto/etchash.hpp"
#include "crypto/progpow.hpp"
#include "util/console_color.hpp"
#include "util/console_output.hpp"
#include "util/interruptible_sleep.hpp"
#include "util/sanitize.hpp"

namespace floppa {

int mining_epoch(Algo algo, int block_number) {
    if (!is_ethash_family(algo)) return -1;
    if (algo == Algo::FiroPow) return firopow_epoch(block_number);
    if (algo == Algo::EvrProgPow) return evrprogpow_epoch(block_number);
    if (algo == Algo::Ethash) return ethash_epoch(block_number);
    return algo == Algo::KawPow ? progpow_epoch(block_number) : etchash_epoch(block_number);
}

int resolve_job_epoch(Algo algo, const StratumJob& job) {
    if (!is_ethash_family(algo)) return -1;
    if (algo == Algo::KawPow || algo == Algo::FiroPow || algo == Algo::EvrProgPow) return job.height >= 0 ? mining_epoch(algo, job.height) : -1;
    const int seed_epoch = resolve_epoch_from_seed_hash(job.seed_hash);
    if (algo == Algo::Ethash) {
        if (seed_epoch < 0) return -1;
        if (job.height >= 0 && mining_epoch(algo, job.height) != seed_epoch) return -1;
        return seed_epoch;
    }
    if (seed_epoch < 0 || seed_epoch % 2 != 0) return -1;
    const int dataset_epoch = seed_epoch / 2;
    if (job.height >= 0 && mining_epoch(algo, job.height) != dataset_epoch) return -1;
    return dataset_epoch;
}

int SharedEpochResolutionCache::resolve(Algo algo, const StratumJob& job) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (job.sequence != 0 && job.sequence == cached_sequence_ && algo == cached_algo_ &&
        job.source_generation == cached_source_generation_) return cached_epoch_;
    cached_epoch_ = resolve_job_epoch(algo, job);
    cached_sequence_ = job.sequence;
    cached_algo_ = algo;
    cached_source_generation_ = job.source_generation;
    return cached_epoch_;
}

void JobEpochWatchdog::mark_resolved() { last_resolved_ = std::chrono::steady_clock::now(); }

void JobEpochWatchdog::note_unresolvable() {
    const auto now = std::chrono::steady_clock::now();
    if (now - last_resolved_ < kJobDroughtWarningInterval) return;
    if (now - last_warning_ < kJobDroughtWarningInterval) return;
    ConsoleOutput::instance().log_error(
        std::string(kAnsiRed) +
        "No usable mining job in several minutes (pool sending only unresolvable jobs?) -- still waiting, not "
        "giving up." +
        kAnsiReset);
    last_warning_ = now;
}

int resolve_job_epoch_or_warn(Algo algo, const StratumJob& job, JobEpochWatchdog& watchdog) {
    const int epoch = resolve_job_epoch(algo, job);
    if (epoch < 0) {
        ConsoleOutput::instance().log_error(std::string(kAnsiRed) + "Could not resolve epoch for job " + sanitize_for_console(job.job_id) +
                                            " (no height and no matching seed hash) -- ignoring this job, waiting "
                                            "for the next one." +
                                            kAnsiReset);
        watchdog.note_unresolvable();
    } else {
        watchdog.mark_resolved();
    }
    return epoch;
}

bool wait_for_resolvable_job(IWorkSource& client, Algo algo, StratumJob& job, int& out_epoch,
                              JobEpochWatchdog& watchdog, const std::atomic<bool>& stop_requested) {
    out_epoch = resolve_job_epoch_or_warn(algo, job, watchdog);
    while (out_epoch < 0) {
        if (stop_requested.load(std::memory_order_relaxed)) return false;
        interruptible_sleep(std::chrono::milliseconds(500),
                            [&stop_requested] { return stop_requested.load(std::memory_order_relaxed); });
        const StratumJob latest = client.current_job();
        if (latest.sequence != job.sequence) {
            job = latest;
            out_epoch = resolve_job_epoch_or_warn(algo, job, watchdog);
        }
    }
    return true;
}

}
