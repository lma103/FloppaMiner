#include <FL/Fl.H>

#if defined(_WIN32)
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#endif

#include <chrono>
#include <cstring>
#include <string>

#include "core/paths.hpp"
#include "core/process.hpp"
#include "core/profiles.hpp"
#include "core/settings.hpp"
#include "ui/app.hpp"
#include "ui/main_window.hpp"
#include "ui/theme.hpp"

using namespace floppa::gui;
using namespace floppa::gui::ui;

namespace {

void load_state(App& app) {
    std::string error;
    ensure_directory(config_directory(), error);
    std::vector<std::string> problems;
    load_settings(settings_path(), app.settings, problems);
    for (const auto& problem : problems) app.log.append(LineLevel::Warning, problem);

    Profile working;
    std::vector<std::string> warnings;
    std::error_code ec;
    if (std::filesystem::exists(working_config_path(), ec)) {
        if (load_working_config(working_config_path(), working, warnings, error)) {
            app.working.config = working.config;
            if (working.ui_mode == "simple" || working.ui_mode == "advanced") app.settings.ui_mode = working.ui_mode;
        } else {
            app.log.append(LineLevel::Warning, "The saved configuration could not be read and was ignored: " + error);
        }
        for (const auto& warning : warnings) app.log.append(LineLevel::Warning, "Saved configuration: " + warning);
    }
    if (!app.settings.last_profile.empty() && app.profiles.exists(app.settings.last_profile)) app.loaded_profile = app.settings.last_profile;
    app.log.set_max_lines(static_cast<size_t>(app.settings.log_max_lines));
}

void apply_demo_config(App& app) {
    MinerConfig& config = app.config();
    config = default_config();
    config.main.wallet = "R" + std::string(33, '1');
    config.main.worker = "demo";
    config.cpu_session.wallet = "4" + std::string(94, 'A');
    config.cpu_session.worker = "demo";
    config.main.pools = {"stratum+tcp://127.0.0.1:3333"};
    config.cpu_session.pools = {"stratum+tcp://127.0.0.1:3334"};
    if (environment_variable("FLOPPA_SCRIPT_RUN") == "run_dual.txt") config.mode = DeviceMode::Dual;
}

}

int main(int argc, char** argv) {
#if defined(_WIN32)
    SetDllDirectoryW(L"");
    SetDefaultDllDirectories(LOAD_LIBRARY_SEARCH_SYSTEM32);
#endif
    const int helper = run_process_helper_if_requested(argc, argv);
    if (helper >= 0) return helper;

    std::string dump_dir;
    std::string start_page;
    bool demo = false;
    bool demo_tester = false;
    for (int i = 1; i < argc; ++i) {
        if (std::strcmp(argv[i], "--dump-ui") == 0 && i + 1 < argc) dump_dir = argv[++i];
        else if (std::strcmp(argv[i], "--page") == 0 && i + 1 < argc) start_page = argv[++i];
        else if (std::strcmp(argv[i], "--demo-fake-engine") == 0) demo = true;
        else if (std::strcmp(argv[i], "--demo-tester") == 0) demo_tester = true;
    }

    Fl::lock();
    init_theme();
    App app;
    load_state(app);
    if (demo) apply_demo_config(app);
    for (int n = 0; n < Fl::screen_count(); ++n) app.auto_scales.push_back(Fl::screen_scale(n));
    if (app.settings.ui_scale_percent > 0)
        for (int n = 0; n < Fl::screen_count(); ++n) Fl::screen_scale(n, static_cast<float>(app.settings.ui_scale_percent) / 100.0f);

    MainWindow window(app);
    if (demo) {
        std::string run = environment_variable("FLOPPA_SCRIPT_RUN");
        std::string interval = environment_variable("FLOPPA_SCRIPT_INTERVAL_MS");
        window.set_demo_arguments({"--script-run=" + (run.empty() ? std::string("run_dual.txt") : run), "--script-interval-ms=" + (interval.empty() ? std::string("250") : interval)});
    }
    window.fit_to_screen();
    window.show();
    window.settings_changed();
    window.begin_session();
    if (!start_page.empty()) window.select_page_by_name(start_page);
    if (demo) window.request_start_for_demo();
    if (demo_tester) window.request_tester_for_demo();
    if (!dump_dir.empty()) {
        const auto begin = std::chrono::steady_clock::now();
        while (std::chrono::steady_clock::now() - begin < std::chrono::seconds(45)) {
            Fl::wait(0.1);
            const MiningState state = app.controller.status().state;
            if (state == MiningState::Running || state == MiningState::Failed || state == MiningState::Idle) break;
        }
        for (int i = 0; i < 50; ++i) Fl::wait(0.1);
        window.dump_pages(dump_dir);
        app.controller.stop();
        app.controller.wait_until_idle(10000);
        return 0;
    }
    while (!window.done()) Fl::wait();
    return 0;
}
