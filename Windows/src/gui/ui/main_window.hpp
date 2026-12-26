#pragma once

#include <FL/Fl_Double_Window.H>

#include <array>
#include <atomic>
#include <memory>
#include <thread>

#include "ui/app.hpp"
#include "ui/dialogs.hpp"
#include "ui/page_dashboard.hpp"
#include "ui/page_hardware.hpp"
#include "ui/page_logs.hpp"
#include "ui/page_mining.hpp"
#include "ui/page_profiles.hpp"
#include "ui/page_settings.hpp"
#include "ui/page_setup.hpp"
#include "ui/page_tester.hpp"
#include "ui/tray.hpp"

namespace floppa::gui::ui {

class MainWindow : public Fl_Double_Window, public UiHost {
public:
    explicit MainWindow(App& app);
    ~MainWindow() override;

    void begin_session();
    bool done() const { return done_; }
    void select_page(PageId page);
    void dump_pages(const std::string& directory);
    void request_start_for_demo();
    void request_tester_for_demo();
    void fit_to_screen();
    void select_page_by_name(const std::string& name);
    void set_demo_arguments(std::vector<std::string> arguments) { demo_arguments_ = std::move(arguments); }

    void notify(MessageBar::Kind kind, const std::string& text, const std::string& action_label = {},
                std::function<void()> action = nullptr) override;
    void start_mining() override;
    void stop_mining() override;
    void goto_page(PageId page) override { select_page(page); }
    void config_edited() override;
    void config_replaced() override;
    void set_ui_mode(const std::string& mode) override;
    void redetect_hardware() override;
    void settings_changed() override;
    void check_updates_now() override;
    void ignore_update() override;
    void apply_tester_choice(const std::string& gpu_coin, const std::string& cpu_coin) override;

    void resize(int x, int y, int w, int h) override;
    void draw() override;
    int handle(int event) override;

private:
    struct ProbePayload;
    struct UpdatePayload;

    void layout_children();
    void layout_nav();
    std::vector<PageId> nav_order() const;
    void refresh_mining_views();
    void apply_mode_everywhere();
    void tick();
    void update_header(const MiningStatus& status);
    void on_state_changed(MiningState from, const MiningStatus& status);
    void on_close_requested();
    void stop_and_quit();
    void quit();
    void go_background();
    void restore_from_background();
    void begin_probe();
    void probe_finished(EngineInfo info);
    void maybe_check_updates(bool force);
    void update_finished(UpdateCheckResult result, bool forced);
    void schedule_latency_probe(const MiningData& data, const MiningStatus& status);
    void apply_settings_side_effects();
    void schedule_save();
    void save_state();
    void refresh_caps();
    std::string summary_text(const MiningData& data) const;
    PageId current_page() const { return page_; }

    static void tick_cb(void* data);
    static void save_cb(void* data);
    static void hide_message_cb(void* data);
    static void close_cb(Fl_Widget*, void* data);
    static void probe_cb(void* data);
    static void update_cb(void* data);
    static void demo_tester_cb(void* data);

    App& app_;
    PageId page_ = PageId::Dashboard;
    bool done_ = false;
    bool in_background_ = false;
    bool quitting_ = false;
    bool background_notified_ = false;
    MiningState last_state_ = MiningState::Idle;

    std::array<NavButton*, 7> nav_{};
    TextLabel* brand_ = nullptr;
    TextLabel* side_version_ = nullptr;
    SegmentedToggle* mode_toggle_ = nullptr;
    bool extra_pages_unlocked_ = false;
    TextLabel* page_title_ = nullptr;
    FlatButton* header_button_ = nullptr;
    MiningState header_state_ = MiningState::Idle;
    bool header_known_ = false;
    MessageBar* message_bar_ = nullptr;

    DashboardPage* dashboard_ = nullptr;
    MiningPage* mining_ = nullptr;
    HardwarePage* hardware_ = nullptr;
    ProfilesPage* profiles_ = nullptr;
    LogsPage* logs_ = nullptr;
    SettingsPage* settings_ = nullptr;
    SetupPage* setup_ = nullptr;
    TesterPage* tester_ = nullptr;
    std::array<Fl_Widget*, 7> pages_{};
    bool last_tester_busy_ = false;

    std::unique_ptr<Tray> tray_;
    std::thread probe_thread_;
    std::thread update_thread_;
    std::thread latency_thread_;
    std::atomic<bool> update_busy_{false};
    std::chrono::steady_clock::time_point last_latency_start_{};
    std::chrono::steady_clock::time_point last_slow_tick_{};
    std::chrono::steady_clock::time_point last_update_poll_{};
    std::string last_title_;
    int tick_counter_ = 0;
    bool first_run_ = false;
    bool log_file_enabled_ = false;
    std::vector<std::string> demo_arguments_;
};

}
