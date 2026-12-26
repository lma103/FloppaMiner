#pragma once

#include <cstddef>
#include <mutex>
#include <string>
#include <vector>

#include "gpu_types.hpp"
#include "gpu_recovery.hpp"

namespace floppa {

class GpuOwnershipTable {
public:
    explicit GpuOwnershipTable(std::vector<GpuDeviceInfo> devices) : devices_(std::move(devices)) {}

    GpuDeviceInfo device_for(size_t index) {
        std::lock_guard<std::mutex> lock(mutex_);
        return devices_[index];
    }

    std::vector<GpuDeviceInfo> others(size_t index) {
        std::lock_guard<std::mutex> lock(mutex_);
        std::vector<GpuDeviceInfo> out;
        out.reserve(devices_.size() > 0 ? devices_.size() - 1 : 0);
        for (size_t i = 0; i < devices_.size(); ++i)
            if (i != index) out.push_back(devices_[i]);
        return out;
    }

    void set(size_t index, const GpuDeviceInfo& device) {
        std::lock_guard<std::mutex> lock(mutex_);
        devices_[index] = device;
    }

    bool try_claim(size_t index, const GpuDeviceInfo& device) {
        GpuDeviceInfo candidate = device;
        std::lock_guard<std::mutex> lock(mutex_);
        if (index >= devices_.size()) return false;
        for (size_t i = 0; i < devices_.size(); ++i)
            if (i != index && same_gpu_device(devices_[i], candidate)) return false;
        devices_[index] = std::move(candidate);
        return true;
    }

    size_t size() const { return devices_.size(); }

private:
    std::mutex mutex_;
    std::vector<GpuDeviceInfo> devices_;
};

enum class GpuLossPolicy {
    StopSession,
    CpuContinues,
    EndGpuSession,
};

enum class GpuFailureOutcome {
    OthersStillMining,
    LastGpuGoneStopSession,
    LastGpuGoneCpuContinues,
    LastGpuGoneEndGpuSession,
};

struct GpuFailureReport {
    GpuFailureOutcome outcome = GpuFailureOutcome::OthersStillMining;
    size_t still_mining = 0;
    bool newly_failed = false;
};

class GpuFailureTracker {
public:
    GpuFailureTracker(size_t gpu_count, GpuLossPolicy policy)
        : failed_(gpu_count), gpu_count_(gpu_count), policy_(policy) {}

    GpuFailureReport mark_failed(size_t index) {
        std::lock_guard<std::mutex> lock(mutex_);
        GpuFailureReport report;
        if (index < failed_.size() && !failed_[index]) {
            failed_[index] = true;
            ++failed_count_;
            report.newly_failed = true;
        }
        const bool all_dead = failed_count_ >= gpu_count_;
        report.still_mining = gpu_count_ - failed_count_;
        if (!all_dead) {
            report.outcome = GpuFailureOutcome::OthersStillMining;
        } else {
            switch (policy_) {
                case GpuLossPolicy::StopSession: report.outcome = GpuFailureOutcome::LastGpuGoneStopSession; break;
                case GpuLossPolicy::CpuContinues: report.outcome = GpuFailureOutcome::LastGpuGoneCpuContinues; break;
                case GpuLossPolicy::EndGpuSession: report.outcome = GpuFailureOutcome::LastGpuGoneEndGpuSession; break;
            }
        }
        return report;
    }

    bool is_failed(size_t index) {
        std::lock_guard<std::mutex> lock(mutex_);
        return index < failed_.size() && failed_[index];
    }

    std::vector<bool> failed_snapshot() {
        std::lock_guard<std::mutex> lock(mutex_);
        return failed_;
    }

    bool any_failed() {
        std::lock_guard<std::mutex> lock(mutex_);
        return failed_count_ > 0;
    }

    bool all_failed() {
        std::lock_guard<std::mutex> lock(mutex_);
        return gpu_count_ > 0 && failed_count_ >= gpu_count_;
    }

private:
    std::mutex mutex_;
    std::vector<bool> failed_;
    size_t failed_count_ = 0;
    size_t gpu_count_ = 0;
    GpuLossPolicy policy_ = GpuLossPolicy::StopSession;
};

}
