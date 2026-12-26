#pragma once

#include <atomic>
#include <chrono>
#include <functional>
#include <memory>
#include <string>
#include <vector>

#include "core/config.hpp"
#include "core/controller.hpp"
#include "core/cpu_sensors.hpp"
#include "core/hw_format.hpp"
#include "core/hardware.hpp"
#include "core/log_buffer.hpp"
#include "core/profiles.hpp"
#include "core/settings.hpp"
#include "core/stats.hpp"
#include "core/sysmon.hpp"
#include "core/updater.hpp"
#include "ui/widgets.hpp"

namespace floppa::gui::ui {

enum class PageId { Dashboard = 0, Mining, Hardware, Profiles, Logs, Settings, Tester };

struct App {
    App();

    AppSettings settings;
    Profile working;
    std::string loaded_profile;
    bool profile_dirty = false;
    bool tester_busy = false;

    EngineInfo engine;
    Capabilities caps;
    bool engine_probed = false;
    bool engine_probing = false;

    StatsModel stats;
    LogBuffer log;
    MiningController controller;
    ProfileStore profiles;

    UpdateCheckResult update;
    bool update_banner_dismissed = false;

    SystemMonitor sys_monitor;
    SystemMonitor self_monitor;
    SystemSample system_sample;
    ProcessSample miner_sample;
    ProcessSample self_sample;
    CpuSensorReader cpu_sensor_reader;
    CpuSensors cpu_sensors;
    std::atomic<double> latency_ms{-1.0};
    std::atomic<bool> latency_busy{false};
    std::chrono::steady_clock::time_point started_at;
    std::vector<float> auto_scales;

    MinerConfig& config() { return working.config; }
    std::filesystem::path miner_path() const;
    bool gpu_present() const;
    bool gpu_unknown() const;
    std::vector<SessionHint> session_hints() const;
    BuildResult build() const;
    std::string command_text(bool mask) const;
};

struct StateView {
    Fl_Color dot = 0;
    std::string text;
};

StateView describe_state(const MiningData& data, const MiningStatus& status);

class UiHost {
public:
    virtual ~UiHost() = default;
    virtual void notify(MessageBar::Kind kind, const std::string& text, const std::string& action_label = {},
                        std::function<void()> action = nullptr) = 0;
    virtual void start_mining() = 0;
    virtual void stop_mining() = 0;
    virtual void goto_page(PageId page) = 0;
    virtual void config_edited() = 0;
    virtual void config_replaced() = 0;
    virtual void set_ui_mode(const std::string& mode) = 0;
    virtual void redetect_hardware() = 0;
    virtual void settings_changed() = 0;
    virtual void check_updates_now() = 0;
    virtual void ignore_update() = 0;
    virtual void apply_tester_choice(const std::string& gpu_coin, const std::string& cpu_coin) = 0;
};

}
