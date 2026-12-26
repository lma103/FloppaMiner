#include "core/stats.hpp"

#include <algorithm>
#include <ctime>

namespace floppa::gui {

void StatsModel::reset(Clock::time_point started) {
    std::lock_guard<std::mutex> lock(mutex_);
    const std::vector<std::string> gpu_names = data_.gpu_names;
    data_ = MiningData{};
    data_.gpu_names = gpu_names;
    data_.started = started;
}

void StatsModel::set_running(bool running) {
    std::lock_guard<std::mutex> lock(mutex_);
    data_.running = running;
}

MiningData StatsModel::snapshot() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return data_;
}

SessionStat& StatsModel::session_locked(MiningData& data, const std::string& key) {
    for (auto& session : data.sessions)
        if (session.key == key) return session;
    data.sessions.emplace_back();
    data.sessions.back().key = key;
    return data.sessions.back();
}

DeviceStat& StatsModel::device_locked(SessionStat& session, const std::string& id) {
    for (auto& device : session.devices)
        if (device.id == id) return device;
    session.devices.emplace_back();
    session.devices.back().id = id;
    return session.devices.back();
}

void StatsModel::recompute_locked(SessionStat& session, Clock::time_point now) {
    double sum = 0.0;
    double avg_sum = 0.0;
    double pool_sum = 0.0;
    bool any = false;
    bool any_avg = false;
    bool any_pool = false;
    bool preparing = false;
    bool failed_all = !session.devices.empty();
    for (const auto& device : session.devices) {
        if (device.state == "preparing") preparing = true;
        if (device.state != "failed") failed_all = false;
        if (device.hps >= 0.0) {
            sum += device.hps;
            any = true;
        }
        if (device.avg_hps >= 0.0) {
            avg_sum += device.avg_hps;
            any_avg = true;
        }
        if (device.pool_hps >= 0.0) {
            pool_sum += device.pool_hps;
            any_pool = true;
        }
    }
    if (any && session.devices.size() > 1) session.hps = sum;
    else if (any && session.devices.size() == 1) session.hps = session.devices.front().hps;
    if (any_avg && session.devices.size() > 1) session.avg_hps = avg_sum;
    else if (any_avg) session.avg_hps = session.devices.front().avg_hps;
    if (any_pool && session.devices.size() > 1) session.pool_hps = pool_sum;
    else if (any_pool) session.pool_hps = session.devices.front().pool_hps;
    if (session.hps > session.peak_hps) session.peak_hps = session.hps;

    if (failed_all) session.worker = WorkerState::Failed;
    else if (session.conn == ConnState::Paused) session.worker = WorkerState::Paused;
    else if (preparing || (!session.has_status && !session.phase.empty())) session.worker = WorkerState::Preparing;
    else if (session.has_status && session.hps > 0.0) session.worker = WorkerState::Mining;
    else if (session.has_status) session.worker = WorkerState::Preparing;
    else session.worker = WorkerState::Idle;
    (void)now;
}

void StatsModel::push_history_locked(MiningData& data, const std::string& key, Clock::time_point now, double hps) {
    auto& series = data.history[key];
    HistoryPoint point;
    point.seconds = std::chrono::duration<double>(now - data.started).count();
    point.hps = hps < 0.0 ? 0.0 : hps;
    series.push_back(point);
    while (series.size() > kMaxHistoryPoints) series.pop_front();
}

void StatsModel::push_event_locked(MiningData& data, LineLevel level, const std::string& text) {
    EventRecord record;
    record.wall_time = static_cast<long long>(std::time(nullptr));
    record.level = level;
    record.text = text;
    data.events.push_back(std::move(record));
    while (data.events.size() > kMaxEvents) data.events.pop_front();
}

std::string conn_state_name(ConnState state) {
    switch (state) {
        case ConnState::Unknown: return "Unknown";
        case ConnState::Connecting: return "Connecting";
        case ConnState::Connected: return "Connected";
        case ConnState::Authorized: return "Connected";
        case ConnState::Reconnecting: return "Reconnecting";
        case ConnState::Backup: return "Connected (backup pool)";
        case ConnState::Paused: return "No pool: mining paused";
    }
    return "Unknown";
}

std::string worker_state_name(WorkerState state) {
    switch (state) {
        case WorkerState::Idle: return "Idle";
        case WorkerState::Preparing: return "Preparing";
        case WorkerState::Mining: return "Mining";
        case WorkerState::Paused: return "Paused";
        case WorkerState::Failed: return "Failed";
    }
    return "Idle";
}

}
