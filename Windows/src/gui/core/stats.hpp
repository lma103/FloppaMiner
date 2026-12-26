#pragma once

#include <chrono>
#include <cstdint>
#include <deque>
#include <map>
#include <mutex>
#include <string>
#include <vector>

namespace floppa::gui {

using Clock = std::chrono::steady_clock;

enum class LineLevel { Info, Good, Warning, Error };
enum class ConnState { Unknown, Connecting, Connected, Authorized, Reconnecting, Backup, Paused };
enum class WorkerState { Idle, Preparing, Mining, Paused, Failed };

struct Telemetry {
    bool present = false;
    int temp_edge = -1;
    int temp_hotspot = -1;
    int temp_mem = -1;
    int power_w = -1;
    double fan_pct = -1.0;
    int fan_rpm = -1;
    int core_mhz = -1;
    int mem_mhz = -1;
};

struct DeviceStat {
    std::string id;
    std::string name;
    std::string state = "unknown";
    double hps = -1.0;
    double avg_hps = -1.0;
    double pool_hps = -1.0;
    Telemetry hw;
};

struct SessionStat {
    std::string key;
    std::string algo;
    std::vector<DeviceStat> devices;
    double hps = -1.0;
    double avg_hps = -1.0;
    double pool_hps = -1.0;
    double peak_hps = 0.0;
    uint64_t submitted = 0;
    uint64_t accepted = 0;
    uint64_t rejected = 0;
    uint64_t invalid = 0;
    bool has_invalid = false;
    uint64_t events_accepted = 0;
    uint64_t events_rejected = 0;
    std::string job_id;
    long long height = -1;
    double hashes_per_share = -1.0;
    double pool_difficulty = -1.0;
    std::string share_estimate;
    ConnState conn = ConnState::Unknown;
    std::string pool;
    int reconnects = 0;
    int failovers = 0;
    bool throttled = false;
    int effective_intensity = -1;
    int threads = -1;
    std::string last_reject_reason;
    std::string phase;
    bool has_status = false;
    bool has_last_accept = false;
    Clock::time_point last_accept_time{};
    Clock::time_point last_status_time{};
    WorkerState worker = WorkerState::Idle;
};

struct HistoryPoint {
    double seconds = 0.0;
    double hps = 0.0;
};

struct EventRecord {
    long long wall_time = 0;
    LineLevel level = LineLevel::Info;
    std::string text;
};

struct MiningData {
    std::vector<SessionStat> sessions;
    std::vector<std::string> gpu_names;
    std::map<std::string, std::deque<HistoryPoint>> history;
    std::deque<EventRecord> events;
    Clock::time_point started{};
    bool running = false;
    uint64_t lines_seen = 0;
};

constexpr size_t kMaxHistoryPoints = 1440;
constexpr size_t kMaxEvents = 300;

class StatsModel {
public:
    void reset(Clock::time_point started);
    void set_running(bool running);
    MiningData snapshot() const;

    std::mutex& mutex() const { return mutex_; }
    MiningData& data() { return data_; }
    const MiningData& data() const { return data_; }

    static SessionStat& session_locked(MiningData& data, const std::string& key);
    static DeviceStat& device_locked(SessionStat& session, const std::string& id);
    static void recompute_locked(SessionStat& session, Clock::time_point now);
    static void push_history_locked(MiningData& data, const std::string& key, Clock::time_point now, double hps);
    static void push_event_locked(MiningData& data, LineLevel level, const std::string& text);

private:
    mutable std::mutex mutex_;
    MiningData data_;
};

std::string conn_state_name(ConnState state);
std::string worker_state_name(WorkerState state);

}
