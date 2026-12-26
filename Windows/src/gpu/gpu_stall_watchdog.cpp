#include "gpu/gpu_stall_watchdog.hpp"

#include <cstdlib>

#if defined(_WIN32)
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#endif

#include "util/console_color.hpp"
#include "util/console_output.hpp"

namespace floppa {

void check_gpu_heartbeats(const std::vector<std::atomic<int64_t>>& heartbeat_ms, int64_t now_ms,
                          const std::function<bool(size_t)>& out_of_service,
                          const std::function<std::string(size_t)>& label, std::vector<bool>& warned) {
    if (warned.size() < heartbeat_ms.size()) warned.resize(heartbeat_ms.size(), false);
    for (size_t gi = 0; gi < heartbeat_ms.size(); ++gi) {
        if (out_of_service(gi)) continue;
        const int64_t last = heartbeat_ms[gi].load(std::memory_order_relaxed);
        if (last == 0) {
            warned[gi] = false;
            continue;
        }
        const int64_t silent_ms = now_ms - last;
        const GpuStallVerdict verdict = classify_gpu_stall(silent_ms, kGpuStallWarnMs, kGpuStallFatalMs);
        if (verdict == GpuStallVerdict::Fatal) {
            ConsoleOutput::instance().log_error(
                std::string(kAnsiRed) + "gpu" + std::to_string(gi) + " (" + label(gi) + ") has produced nothing for " +
                std::to_string(silent_ms / 1000) +
                "s -- the driver call it is inside cannot be interrupted, so this process cannot shut down cleanly "
                "either. Exiting with code " + std::to_string(kStalledGpuExitCode) +
                " so a supervisor can restart the miner." + kAnsiReset);
#if defined(_WIN32)
            TerminateProcess(GetCurrentProcess(), static_cast<UINT>(kStalledGpuExitCode));
#endif
            std::_Exit(kStalledGpuExitCode);
        }
        if (verdict == GpuStallVerdict::Warn) {
            if (warned[gi]) continue;
            warned[gi] = true;
            ConsoleOutput::instance().log_error(
                std::string(kAnsiRed) + "gpu" + std::to_string(gi) + " (" + label(gi) + ") has produced no work for " +
                std::to_string(silent_ms / 1000) + "s -- it is stuck inside a driver call. If it does not recover within " +
                std::to_string(kGpuStallFatalMs / 1000) + "s the miner will exit so a supervisor can restart it." +
                kAnsiReset);
        } else {
            warned[gi] = false;
        }
    }
}

}
