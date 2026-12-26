#include "ui/app.hpp"

#include "core/paths.hpp"
#include "core/text.hpp"

namespace floppa::gui::ui {

App::App()
    : log(3000), controller(stats, log), profiles(profiles_directory()), started_at(std::chrono::steady_clock::now()) {
    working.name = "Current";
    working.config = default_config();
}

std::filesystem::path App::miner_path() const {
    if (!settings.miner_path.empty()) return path_from_utf8(settings.miner_path);
    return default_miner_path();
}

bool App::gpu_present() const { return engine.devices_ok && !engine.gpus.empty(); }

bool App::gpu_unknown() const { return !engine.devices_ok; }

std::vector<SessionHint> App::session_hints() const {
    const MinerConfig& config = working.config;
    std::vector<SessionHint> hints;
    switch (config.mode) {
        case DeviceMode::Gpu: hints.push_back({"gpu", config.main.algo, true}); break;
        case DeviceMode::Cpu: hints.push_back({"cpu", config.main.algo, false}); break;
        case DeviceMode::Both: hints.push_back({"main", config.main.algo, true}); break;
        case DeviceMode::Dual:
            hints.push_back({"gpu", config.main.algo, true});
            hints.push_back({"cpu", config.cpu_session.algo, false});
            break;
    }
    return hints;
}

BuildResult App::build() const {
    BuildOptions options;
    std::string error;
    if (ensure_miner_defaults_file(error)) options.config_path = path_to_utf8(miner_defaults_path());
    return build_arguments(working.config, caps, options);
}

StateView describe_state(const MiningData& data, const MiningStatus& status) {
    const Palette& p = pal();
    StateView view;
    view.dot = p.dim;
    view.text = "Stopped";
    switch (status.state) {
        case MiningState::Idle: view.text = "Ready"; break;
        case MiningState::Stopped: view.text = "Stopped"; break;
        case MiningState::Starting: view.dot = p.warn; view.text = "Starting..."; break;
        case MiningState::Stopping: view.dot = p.warn; view.text = "Stopping..."; break;
        case MiningState::Failed:
            view.dot = p.bad;
            view.text = status.unexpected ? "Stopped unexpectedly" : "Could not start";
            break;
        case MiningState::Running: {
            view.dot = p.warn;
            view.text = "Preparing...";
            bool all_mining = !data.sessions.empty();
            bool any_paused = false;
            bool any_failed = false;
            for (const auto& session : data.sessions) {
                if (session.worker != WorkerState::Mining) all_mining = false;
                if (session.worker == WorkerState::Paused) any_paused = true;
                if (session.worker == WorkerState::Failed) any_failed = true;
            }
            if (any_failed) {
                view.dot = p.bad;
                view.text = "Device failure";
            } else if (any_paused) {
                view.text = "Waiting for the pool";
            } else if (all_mining) {
                view.dot = p.good;
                view.text = "Mining";
            }
            break;
        }
    }
    return view;
}

std::string App::command_text(bool mask) const {
    const BuildResult result = build();
    if (!result.ok) return {};
    return describe_command(path_to_utf8(miner_path().filename()), result.args, mask);
}

}
