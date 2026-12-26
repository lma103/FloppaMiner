#include "ui/main_window.hpp"

#include <FL/Fl_Image_Surface.H>
#include <FL/Fl_RGB_Image.H>
#include <FL/fl_draw.H>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <ctime>
#include <fstream>

#include "core/catalog.hpp"
#include "core/geometry.hpp"
#include "core/netprobe.hpp"
#include "core/paths.hpp"
#include "core/text.hpp"
#include "version.hpp"

namespace floppa::gui::ui {
namespace {

std::atomic<MainWindow*> g_instance{nullptr};

constexpr int kSidebarWidth = 214;
constexpr int kHeaderHeight = 64;

const char* kPageNames[] = {"Home", "Mining", "Hardware", "Profiles", "Logs", "Settings", "Tester"};

std::string page_title(PageId page) { return kPageNames[static_cast<int>(page)]; }

}

struct MainWindow::ProbePayload {
    MainWindow* window;
    EngineInfo info;
};

struct MainWindow::UpdatePayload {
    MainWindow* window;
    UpdateCheckResult result;
    bool forced;
};

MainWindow::MainWindow(App& app) : Fl_Double_Window(app.settings.window_w, app.settings.window_h, "FloppaMiner"), app_(app) {
    g_instance.store(this);
    color(pal().window);
    size_range(640, 480);
    callback(close_cb, this);

    const Palette& p = pal();
    brand_ = make<TextLabel>("FloppaMiner", p.text, kFontTitle, true);
    side_version_ = make<TextLabel>(std::string("Version ") + floppa::kFloppaVersion, p.dim, kFontSmall);
    mode_toggle_ = make<SegmentedToggle>(std::vector<std::string>{"Simple", "Advanced"});
    mode_toggle_->selected(app_.settings.ui_mode == "advanced" ? 1 : 0);
    mode_toggle_->callback([](Fl_Widget*, void* data) {
        auto* self = static_cast<MainWindow*>(data);
        self->set_ui_mode(self->mode_toggle_->selected() == 0 ? "simple" : "advanced");
    }, this);
    set_tip(mode_toggle_, "Simple shows only the essentials. Advanced shows every setting the miner supports.");
    add(brand_);
    add(side_version_);
    add(mode_toggle_);

    for (int i = 0; i < 7; ++i) {
        nav_[static_cast<size_t>(i)] = make<NavButton>(kPageNames[i]);
        nav_[static_cast<size_t>(i)]->callback([](Fl_Widget*, void* data) {
            auto* pair = static_cast<std::pair<MainWindow*, int>*>(data);
            pair->first->select_page(static_cast<PageId>(pair->second));
        }, new std::pair<MainWindow*, int>(this, i));
        add(nav_[static_cast<size_t>(i)]);
    }

    page_title_ = make<TextLabel>("Dashboard", p.text, kFontTitle, true);
    header_button_ = make<FlatButton>("Start mining", ButtonKind::Primary);
    header_button_->callback([](Fl_Widget*, void* data) {
        auto* self = static_cast<MainWindow*>(data);
        if (self->app_.controller.active()) self->stop_mining();
        else self->start_mining();
    }, this);
    message_bar_ = make<MessageBar>();
    message_bar_->callback([](Fl_Widget*, void* data) { static_cast<MainWindow*>(data)->layout_children(); }, this);
    add(page_title_);
    add(header_button_);

    dashboard_ = new DashboardPage(app_, *this);
    mining_ = new MiningPage(app_, *this);
    hardware_ = new HardwarePage(app_, *this);
    profiles_ = new ProfilesPage(app_, *this);
    logs_ = new LogsPage(app_, *this);
    settings_ = new SettingsPage(app_, *this);
    setup_ = new SetupPage(app_, *this);
    tester_ = new TesterPage(app_, *this);
    pages_ = {dashboard_, mining_, hardware_, profiles_, logs_, settings_, tester_};
    for (Fl_Widget* page : pages_) add(page);
    add(setup_);
    add(message_bar_);

    TrayCallbacks callbacks;
    callbacks.show_window = [this] { restore_from_background(); };
    callbacks.stop_mining = [this] { stop_mining(); };
    callbacks.stop_and_exit = [this] { stop_and_quit(); };
    tray_ = std::make_unique<Tray>(this, callbacks);

    resizable(nullptr);
    end();
    layout_children();
    select_page(app_.settings.ui_mode == "advanced" ? PageId::Dashboard : PageId::Mining);
    apply_mode_everywhere();
    refresh_caps();
    last_slow_tick_ = std::chrono::steady_clock::now();
    last_update_poll_ = std::chrono::steady_clock::now() - std::chrono::hours(1);
    Fl::add_timeout(0.2, tick_cb, this);
}

MainWindow::~MainWindow() {
    Fl::remove_timeout(tick_cb, this);
    Fl::remove_timeout(save_cb, this);
    Fl::remove_timeout(hide_message_cb, this);
    Fl::remove_timeout(demo_tester_cb, this);
    g_instance.store(nullptr);
    if (probe_thread_.joinable()) probe_thread_.join();
    if (update_thread_.joinable()) update_thread_.join();
    if (latency_thread_.joinable()) latency_thread_.join();
}

void MainWindow::refresh_caps() {
    if (app_.engine.algorithms_ok) {
        app_.caps = capabilities_from(app_.engine);
    } else {
        app_.caps = Capabilities{};
#if defined(_WIN32)
        app_.caps.windows = true;
#endif
    }
}

void MainWindow::begin_session() {
    std::string error;
    if (app_.settings.log_to_file) {
        if (app_.log.enable_file(logs_directory() / "floppaminer-gui.log", 5 * 1024 * 1024, error)) log_file_enabled_ = true;
        else notify(MessageBar::Kind::Warning, error);
    }
    app_.log.append(LineLevel::Info, std::string("FloppaMiner ") + floppa::kFloppaVersion + " desktop interface started.");
    begin_probe();
    first_run_ = app_.config().main.wallet.empty();
}

void MainWindow::layout_children() {
    const int side = kSidebarWidth;
    const bool advanced = app_.settings.ui_mode == "advanced";
    brand_->resize(22, 22, side - 30, 28);
    layout_nav();
    mode_toggle_->resize(18, h() - 82, side - 36, 32);
    side_version_->resize(22, h() - 38, side - 30, 18);

    const int content_x = side;
    const int content_w = std::max(100, w() - side);
    const int button_w = advanced ? 160 : 0;
    const int button_gap = advanced ? 14 : 0;
    if (advanced) {
        header_button_->resize(w() - 24 - button_w, 14, button_w, 36);
        header_button_->show();
    } else {
        header_button_->hide();
    }
    page_title_->resize(content_x + 24, 16, std::max(60, content_w - 24 - button_w - button_gap - 24), 32);
    const int bar_h = message_bar_->preferred_height();
    message_bar_->resize(content_x + 12, kHeaderHeight, content_w - 24, bar_h);
    const int pages_y = kHeaderHeight + (bar_h ? bar_h + 4 : 0);
    for (Fl_Widget* page : pages_) page->resize(content_x, pages_y, content_w, std::max(50, h() - pages_y));
    setup_->resize(content_x, pages_y, content_w, std::max(50, h() - pages_y));
    redraw();
}

std::vector<PageId> MainWindow::nav_order() const {
    if (app_.settings.ui_mode == "advanced")
        return {PageId::Dashboard, PageId::Mining, PageId::Tester, PageId::Hardware, PageId::Profiles, PageId::Logs, PageId::Settings};
    std::vector<PageId> order = {PageId::Mining, PageId::Tester};
    if (extra_pages_unlocked_) {
        order.push_back(PageId::Hardware);
        order.push_back(PageId::Profiles);
    }
    order.push_back(PageId::Settings);
    return order;
}

void MainWindow::layout_nav() {
    for (auto* button : nav_) button->hide();
    int y = 96;
    for (PageId page : nav_order()) {
        NavButton* button = nav_[static_cast<size_t>(page)];
        button->show();
        button->resize(0, y, kSidebarWidth, 46);
        y += 48;
    }
}

void MainWindow::apply_mode_everywhere() {
    const bool advanced = app_.settings.ui_mode == "advanced";
    mode_toggle_->selected(advanced ? 1 : 0);
    if (!advanced) {
        extra_pages_unlocked_ = false;
        if (page_ == PageId::Dashboard || page_ == PageId::Hardware || page_ == PageId::Profiles || page_ == PageId::Logs) page_ = PageId::Mining;
    }
    layout_children();
    dashboard_->apply_mode();
    settings_->apply_mode();
    mining_->apply_ui_mode();
    setup_->load_from_config();
    if (shown()) select_page(page_);
    redraw();
}

void MainWindow::select_page_by_name(const std::string& name) {
    const std::string wanted = to_lower(name);
    for (int i = 0; i < 7; ++i)
        if (to_lower(kPageNames[i]) == wanted || (wanted == "dashboard" && i == 0)) select_page(static_cast<PageId>(i));
}

void MainWindow::fit_to_screen() {
    int mouse_x = 0;
    int mouse_y = 0;
    Fl::get_mouse(mouse_x, mouse_y);
    const int screen = Fl::screen_num(mouse_x, mouse_y);
    int sx = 0, sy = 0, sw = 0, sh = 0;
    Fl::screen_work_area(sx, sy, sw, sh, screen);
    const WindowFit fit = fit_window({app_.settings.window_w, app_.settings.window_h}, {sw, sh}, {920, 600});
    size_range(fit.minimum.w, fit.minimum.h);
    if (!shown()) {
        screen_num(screen);
        resize(sx + (sw - fit.size.w) / 2, sy + (sh - fit.size.h) / 2, fit.size.w, fit.size.h);
    } else if (w() > fit.size.w || h() > fit.size.h || w() < fit.minimum.w || h() < fit.minimum.h) {
        const int nw = std::clamp(w(), fit.minimum.w, fit.size.w);
        const int nh = std::clamp(h(), fit.minimum.h, fit.size.h);
        const int nx = std::clamp(x(), sx, std::max(sx, sx + sw - nw));
        const int ny = std::clamp(y(), sy, std::max(sy, sy + sh - nh));
        resize(nx, ny, nw, nh);
    }
}

void MainWindow::resize(int nx, int ny, int nw, int nh) {
    Fl_Double_Window::resize(nx, ny, nw, nh);
    layout_children();
    app_.settings.window_w = std::max(560, nw);
    app_.settings.window_h = std::max(420, nh);
}

void MainWindow::draw() {
    const Palette& p = pal();
    fl_color(p.window);
    fl_rectf(0, 0, w(), h());
    fl_color(p.sidebar);
    fl_rectf(0, 0, kSidebarWidth, h());
    fl_color(p.border);
    fl_line(kSidebarWidth, 0, kSidebarWidth, h());
    fl_line(kSidebarWidth, kHeaderHeight - 1, w(), kHeaderHeight - 1);
    draw_children();
}

int MainWindow::handle(int event) {
    if (event == FL_SHOW && in_background_) {
        in_background_ = false;
        if (tray_) tray_->hide();
    }
    if (event == FL_SHORTCUT && Fl::event_state(FL_CTRL)) {
        const int key = Fl::event_key();
        if (key >= '1' && key <= '7') {
            select_page(static_cast<PageId>(key - '1'));
            return 1;
        }
    }
    return Fl_Double_Window::handle(event);
}

void MainWindow::select_page(PageId page) {
    const bool simple = app_.settings.ui_mode != "advanced";
    if (simple && (page == PageId::Dashboard || page == PageId::Logs)) page = PageId::Mining;
    page_ = page;
    if ((page == PageId::Hardware || page == PageId::Profiles) && simple && !extra_pages_unlocked_) {
        extra_pages_unlocked_ = true;
        layout_nav();
    }
    const size_t wanted = static_cast<size_t>(page);
    for (size_t i = 0; i < pages_.size(); ++i) {
        const bool mining_slot = i == static_cast<size_t>(PageId::Mining);
        if (i == wanted && !(mining_slot && simple)) pages_[i]->show();
        else pages_[i]->hide();
        nav_[i]->value(i == wanted ? 1 : 0);
    }
    if (simple && page == PageId::Mining) setup_->show();
    else setup_->hide();
    page_title_->set(page_title(page));
    switch (page) {
        case PageId::Dashboard: dashboard_->refresh(app_.stats.snapshot(), app_.controller.status()); break;
        case PageId::Mining:
            if (simple) {
                setup_->refresh_state();
                setup_->refresh_live(app_.stats.snapshot(), app_.controller.status());
            } else {
                mining_->refresh_state();
            }
            break;
        case PageId::Hardware: hardware_->refresh(); break;
        case PageId::Profiles: profiles_->refresh(); break;
        case PageId::Logs: logs_->refresh(); break;
        case PageId::Settings: settings_->load(); break;
        case PageId::Tester: tester_->refresh(); break;
    }
    redraw();
}

void MainWindow::refresh_mining_views() {
    mining_->refresh_state();
    setup_->refresh_state();
}

void MainWindow::notify(MessageBar::Kind kind, const std::string& text, const std::string& action_label, std::function<void()> action) {
    message_bar_->show_message(kind, text, action_label, std::move(action));
    layout_children();
    Fl::remove_timeout(hide_message_cb, this);
    if (kind == MessageBar::Kind::Info || kind == MessageBar::Kind::Good) Fl::add_timeout(9.0, hide_message_cb, this);
}

void MainWindow::hide_message_cb(void* data) {
    auto* self = static_cast<MainWindow*>(data);
    self->message_bar_->clear();
}

void MainWindow::close_cb(Fl_Widget*, void* data) {
    if (Fl::event() == FL_SHORTCUT && Fl::event_key() == FL_Escape) return;
    static_cast<MainWindow*>(data)->on_close_requested();
}

void MainWindow::start_mining() {
    if (app_.controller.active()) return;
    if (app_.tester_busy) {
        notify(MessageBar::Kind::Warning, "A hardware test is running. Wait for it to finish or cancel it first.", "Open the test", [this] { select_page(PageId::Tester); });
        return;
    }
    BuildResult built = app_.build();
    if (!demo_arguments_.empty()) {
        built.ok = true;
        built.args = demo_arguments_;
    }
    if (!built.ok) {
        select_page(PageId::Mining);
        mining_->show_problems();
        setup_->show_problems();
        std::string reason = first_error(built.issues);
        if (reason.empty()) reason = "The configuration is not valid.";
        notify(MessageBar::Kind::Error, "Mining cannot start yet: " + reason);
        return;
    }
    if (demo_arguments_.empty() && uses_gpu(app_.config()) && app_.engine.devices_ok && app_.engine.gpus.empty()) {
        notify(MessageBar::Kind::Error,
               "No usable graphics card was detected, so GPU mining cannot start. Choose a CPU coin such as Monero, or check your graphics driver.",
               "Hardware", [this] { select_page(PageId::Hardware); });
        return;
    }
    const std::filesystem::path miner = app_.miner_path();
    std::error_code ec;
    if (!std::filesystem::is_regular_file(miner, ec)) {
        notify(MessageBar::Kind::Error, "The mining engine was not found at " + path_to_utf8(miner) + ". Place floppaminer next to this program or choose it in Settings.",
               "Open Settings", [this] { select_page(PageId::Settings); });
        return;
    }
    StartRequest request;
    request.miner = miner;
    request.args = built.args;
    request.hints = app_.session_hints();
    request.display_command = demo_arguments_.empty() ? app_.command_text(true) : describe_command(path_to_utf8(miner.filename()), demo_arguments_, true);
    std::string error;
    app_.latency_ms.store(-1.0);
    if (!app_.controller.start(request, error)) {
        notify(MessageBar::Kind::Error, "Mining could not start: " + error);
        return;
    }
    for (const auto& issue : built.issues)
        if (issue.severity == Severity::Warning) {
            notify(MessageBar::Kind::Warning, issue.message);
            break;
        }
    save_state();
    refresh_mining_views();
}

void MainWindow::stop_mining() {
    if (!app_.controller.active()) return;
    app_.controller.stop();
    refresh_mining_views();
}

void MainWindow::config_edited() {
    app_.profile_dirty = true;
    profiles_->refresh_current_label();
    schedule_save();
}

void MainWindow::config_replaced() {
    mining_->load_from_config();
    setup_->load_from_config();
    profiles_->refresh_current_label();
    apply_mode_everywhere();
    schedule_save();
    redraw();
}

void MainWindow::set_ui_mode(const std::string& mode) {
    if (app_.settings.ui_mode == mode) return;
    app_.settings.ui_mode = mode;
    apply_mode_everywhere();
    schedule_save();
}

void MainWindow::redetect_hardware() { begin_probe(); }

void MainWindow::apply_tester_choice(const std::string& gpu_coin, const std::string& cpu_coin) {
    setup_->apply_choice(gpu_coin, cpu_coin);
    mining_->load_from_config();
    select_page(PageId::Mining);
    notify(MessageBar::Kind::Info, "The coins were set from the test results. Check the wallet address, then press Start.");
}

void MainWindow::settings_changed() {
    apply_settings_side_effects();
    schedule_save();
    settings_->refresh_dynamic();
}

void MainWindow::apply_settings_side_effects() {
    app_.log.set_max_lines(static_cast<size_t>(app_.settings.log_max_lines));
    std::string error;
    if (app_.settings.log_to_file && !log_file_enabled_) {
        if (app_.log.enable_file(logs_directory() / "floppaminer-gui.log", 5 * 1024 * 1024, error)) log_file_enabled_ = true;
        else notify(MessageBar::Kind::Warning, error);
    } else if (!app_.settings.log_to_file && log_file_enabled_) {
        app_.log.disable_file();
        log_file_enabled_ = false;
    }
    if (shown()) {
        bool changed = false;
        for (int n = 0; n < Fl::screen_count(); ++n) {
            const bool forced = app_.settings.ui_scale_percent > 0;
            const float wanted = forced ? static_cast<float>(app_.settings.ui_scale_percent) / 100.0f
                                        : (static_cast<size_t>(n) < app_.auto_scales.size() ? app_.auto_scales[static_cast<size_t>(n)] : 1.0f);
            if (std::fabs(Fl::screen_scale(n) - wanted) > 0.001f) {
                Fl::screen_scale(n, wanted);
                changed = true;
            }
        }
        if (changed) fit_to_screen();
    }
}

void MainWindow::schedule_save() {
    Fl::remove_timeout(save_cb, this);
    Fl::add_timeout(1.0, save_cb, this);
}

void MainWindow::save_cb(void* data) { static_cast<MainWindow*>(data)->save_state(); }

void MainWindow::save_state() {
    Fl::remove_timeout(save_cb, this);
    std::string error;
    if (!save_settings(settings_path(), app_.settings, error)) app_.log.append(LineLevel::Warning, "Settings could not be saved: " + error);
    Profile current = app_.working;
    current.name = "Current";
    current.ui_mode = app_.settings.ui_mode;
    if (!save_working_config(working_config_path(), current, error)) app_.log.append(LineLevel::Warning, "The current configuration could not be saved: " + error);
}

std::string MainWindow::summary_text(const MiningData& data) const {
    const MiningStatus status = app_.controller.status();
    if (status.state == MiningState::Starting) return "FloppaMiner - starting...";
    if (status.state == MiningState::Stopping) return "FloppaMiner - stopping...";
    if (status.state != MiningState::Running) return "FloppaMiner";
    std::string text = "FloppaMiner - mining";
    for (const auto& session : data.sessions) {
        if (session.hps < 0) continue;
        text += "  " + format_hashrate(session.hps);
    }
    return text;
}

void MainWindow::update_header(const MiningStatus& status) {
    if (header_known_ && status.state == header_state_) return;
    header_known_ = true;
    header_state_ = status.state;
    const bool active = status.state == MiningState::Starting || status.state == MiningState::Running || status.state == MiningState::Stopping;
    if (active) {
        header_button_->kind(ButtonKind::Danger);
        header_button_->copy_label(status.state == MiningState::Stopping ? "Stopping..." : "Stop mining");
        if (status.state == MiningState::Stopping) header_button_->deactivate();
        else header_button_->activate();
    } else {
        header_button_->kind(ButtonKind::Primary);
        header_button_->copy_label("Start mining");
        header_button_->activate();
    }
}

void MainWindow::on_state_changed(MiningState from, const MiningStatus& status) {
    refresh_mining_views();
    tester_->refresh();
    profiles_->refresh();
    const bool ended = status.state == MiningState::Stopped || status.state == MiningState::Failed;
    const bool was_active = from == MiningState::Starting || from == MiningState::Running || from == MiningState::Stopping;
    if (ended && was_active) {
        app_.latency_ms.store(-1.0);
        if (status.state == MiningState::Failed) {
            const std::string text = status.message.empty() ? "Mining stopped because of an error." : status.message;
            if (in_background_) {
                tray_->balloon("FloppaMiner stopped", text);
                restore_from_background();
            }
            notify(MessageBar::Kind::Error, text, "View logs", [this] { select_page(PageId::Logs); });
        } else {
            if (in_background_) restore_from_background();
            notify(status.unexpected ? MessageBar::Kind::Warning : MessageBar::Kind::Good, status.message.empty() ? "Mining stopped." : status.message);
        }
    }
    if (status.state == MiningState::Running && from == MiningState::Starting) {
        notify(MessageBar::Kind::Info, "Mining started. The first hashrate report can take a while: the dataset or DAG is built first.");
    }
}

void MainWindow::tick_cb(void* data) { static_cast<MainWindow*>(data)->tick(); }

void MainWindow::tick() {
    const auto now = std::chrono::steady_clock::now();
    const MiningStatus status = app_.controller.status();
    if (status.state != last_state_) {
        const MiningState previous = last_state_;
        last_state_ = status.state;
        on_state_changed(previous, status);
    }
    update_header(status);
    if (app_.tester_busy != last_tester_busy_) {
        last_tester_busy_ = app_.tester_busy;
        setup_->refresh_state();
        tester_->refresh();
    }
    tester_->tick();

    const bool active = app_.controller.active();
    const bool visible_window = visible() && !in_background_;
    const bool slow = now - last_slow_tick_ >= std::chrono::milliseconds(std::max(1000, app_.settings.refresh_ms));
    if (slow) {
        last_slow_tick_ = now;
        ++tick_counter_;
        if (visible_window || in_background_) {
            app_.system_sample = app_.sys_monitor.sample_system();
            if (status.state == MiningState::Running && status.pid) app_.miner_sample = app_.sys_monitor.sample_process(status.pid);
            else app_.miner_sample = ProcessSample{};
            app_.self_sample = app_.self_monitor.sample_self();
            if (status.state == MiningState::Running) app_.cpu_sensors = app_.cpu_sensor_reader.sample(std::chrono::duration<double>(now - app_.started_at).count());
            else app_.cpu_sensors = CpuSensors{};
        }
        const bool simple_mining = visible_window && page_ == PageId::Mining && app_.settings.ui_mode != "advanced";
        const bool need_data = (visible_window && page_ == PageId::Dashboard) || simple_mining || active;
        const MiningData data = need_data ? app_.stats.snapshot() : MiningData{};
        if (visible_window && page_ == PageId::Dashboard) dashboard_->refresh(data, status);
        if (simple_mining) setup_->refresh_live(data, status);
        if (visible_window && page_ == PageId::Settings) settings_->refresh_dynamic();
        const std::string title = summary_text(data);
        if (title != last_title_) {
            last_title_ = title;
            copy_label(title.c_str());
        }
        if (in_background_ && tray_->visible()) tray_->update(title);
        if (active) schedule_latency_probe(data, status);
    }
    if (visible_window && page_ == PageId::Logs) logs_->refresh();

    if (now - last_update_poll_ > std::chrono::minutes(30)) {
        last_update_poll_ = now;
        maybe_check_updates(false);
    }
    Fl::repeat_timeout(visible_window ? 0.25 : 1.0, tick_cb, this);
}

void MainWindow::schedule_latency_probe(const MiningData& data, const MiningStatus& status) {
    if (!app_.settings.measure_latency || status.state != MiningState::Running) return;
    const auto now = std::chrono::steady_clock::now();
    if (app_.latency_busy.load() || now - last_latency_start_ < std::chrono::minutes(10)) return;
    std::string endpoint;
    for (const auto& session : data.sessions) {
        if (session.key != "cpu" && !session.pool.empty()) endpoint = session.pool;
    }
    if (endpoint.empty() && !app_.config().main.pools.empty()) endpoint = app_.config().main.pools.front();
    std::string host;
    int port = 0;
    if (!split_pool_endpoint(endpoint, host, port)) return;
    last_latency_start_ = now;
    if (latency_thread_.joinable()) latency_thread_.join();
    app_.latency_busy.store(true);
    App* app = &app_;
    latency_thread_ = std::thread([app, host, port] {
        const double ms = measure_tcp_latency_ms(host, port, 3000);
        app->latency_ms.store(ms);
        app->latency_busy.store(false);
    });
}

void MainWindow::begin_probe() {
    if (app_.engine_probing) return;
    app_.engine_probing = true;
    hardware_->refresh();
    if (probe_thread_.joinable()) probe_thread_.join();
    const std::filesystem::path miner = app_.miner_path();
    const std::string backend = app_.config().backend;
    std::string defaults_error;
    const std::string defaults_path = ensure_miner_defaults_file(defaults_error) ? path_to_utf8(miner_defaults_path()) : std::string();
    MainWindow* self = this;
    probe_thread_ = std::thread([self, miner, backend, defaults_path] {
        auto* payload = new ProbePayload{self, probe_engine(miner, backend, 8000, defaults_path)};
        Fl::awake(probe_cb, payload);
    });
}

void MainWindow::probe_cb(void* data) {
    auto* payload = static_cast<ProbePayload*>(data);
    MainWindow* window = g_instance.load();
    if (window && window == payload->window) window->probe_finished(std::move(payload->info));
    delete payload;
}

void MainWindow::probe_finished(EngineInfo info) {
    app_.engine = std::move(info);
    app_.engine_probed = true;
    app_.engine_probing = false;
    refresh_caps();
    const bool adopt_cpu = first_run_ && app_.engine.devices_ok && app_.engine.gpus.empty() && app_.config().main.coin == "RVN" &&
                           app_.config().main.wallet.empty() && app_.config().mode == DeviceMode::Gpu;
    first_run_ = false;
    hardware_->refresh();
    mining_->note_hardware_changed();
    setup_->note_hardware_changed();
    tester_->note_hardware_changed();
    settings_->refresh_dynamic();
    if (adopt_cpu) {
        setup_->adopt_cpu_default();
        mining_->load_from_config();
    }
    if (!app_.engine.engine_found) {
        notify(MessageBar::Kind::Error, app_.engine.error.empty() ? "The mining engine was not found." : app_.engine.error, "Open Settings", [this] { select_page(PageId::Settings); });
    } else if (!app_.engine.algorithms_ok || !app_.engine.devices_ok) {
        notify(MessageBar::Kind::Warning, app_.engine.error.empty() ? "Hardware detection was incomplete." : app_.engine.error + " You can still configure mining manually.");
    } else if (adopt_cpu) {
        notify(MessageBar::Kind::Info, "No usable graphics card was detected, so the starting configuration is Monero on the CPU. You can change it on the Mining page.",
               "Open Mining", [this] { select_page(PageId::Mining); });
    } else if (app_.engine.gpus.empty()) {
        notify(MessageBar::Kind::Info, "No usable graphics card was detected, so only CPU coins are offered in Simple mode. See the Hardware page for details.", "Hardware", [this] { select_page(PageId::Hardware); });
    }
    app_.log.append(LineLevel::Info, app_.engine.algorithms_ok ? "Hardware detection finished: " + std::to_string(app_.engine.gpus.size()) + " GPU(s), " +
                                                                    std::to_string(app_.engine.algorithms.size()) + " algorithms."
                                                              : "Hardware detection did not complete.");
}

void MainWindow::check_updates_now() {
    maybe_check_updates(true);
}

void MainWindow::maybe_check_updates(bool force) {
    if (update_busy_.load()) return;
    if (!force && (!app_.settings.check_updates || app_.settings.update_url.empty())) return;
    if (update_thread_.joinable()) update_thread_.join();
    update_busy_.store(true);
    const AppSettings snapshot = app_.settings;
    const long long now = static_cast<long long>(std::time(nullptr));
    MainWindow* self = this;
    update_thread_ = std::thread([self, snapshot, now, force] {
        UpdateChecker checker(http_get);
        auto* payload = new UpdatePayload{self, checker.check(snapshot, now, floppa::kFloppaVersion, force), force};
        Fl::awake(update_cb, payload);
    });
}

void MainWindow::update_cb(void* data) {
    auto* payload = static_cast<UpdatePayload*>(data);
    MainWindow* window = g_instance.load();
    if (window && window == payload->window) window->update_finished(payload->result, payload->forced);
    delete payload;
}

void MainWindow::update_finished(UpdateCheckResult result, bool forced) {
    update_busy_.store(false);
    const Palette& p = pal();
    if (result.status != UpdateStatus::Disabled && result.status != UpdateStatus::NoSource && result.status != UpdateStatus::NotDue) {
        app_.settings.last_update_check = static_cast<long long>(std::time(nullptr));
        schedule_save();
    }
    if (result.status == UpdateStatus::Available || result.status == UpdateStatus::UpToDate || result.status == UpdateStatus::Ignored) app_.update = result;
    Fl_Color color = p.dim;
    std::string text = result.message;
    bool available = false;
    switch (result.status) {
        case UpdateStatus::Available:
            color = p.accent;
            available = true;
            if (!result.info.notes.empty()) text += "  " + result.info.notes.substr(0, 200);
            if (!app_.update_banner_dismissed) {
                notify(MessageBar::Kind::Info, "FloppaMiner " + result.info.version + " is available. Nothing was downloaded.", "Details", [this] { select_page(PageId::Settings); });
                app_.update_banner_dismissed = true;
            }
            break;
        case UpdateStatus::UpToDate: color = p.good; break;
        case UpdateStatus::Error: color = p.bad; break;
        default: break;
    }
    settings_->set_update_status(text, color, available);
    if (forced && result.status == UpdateStatus::NoSource) notify(MessageBar::Kind::Info, result.message);
}

void MainWindow::ignore_update() {
    if (app_.update.info.version.empty()) return;
    app_.settings.ignored_version = app_.update.info.version;
    settings_->set_update_status("Version " + app_.update.info.version + " will not be announced again.", pal().dim, false);
    message_bar_->clear();
    schedule_save();
}

void MainWindow::on_close_requested() {
    if (quitting_) return;
    if (!app_.controller.active()) {
        quit();
        return;
    }
    const bool fallback = !Tray::supported();
    const std::string note = fallback
                                 ? "Continue in Background minimizes this window to the taskbar. Mining keeps running and the taskbar entry shows the current hashrate. This system has no notification-area integration in FloppaMiner."
                                 : "Continue in Background hides this window and leaves an icon in the notification area. Right-click the icon to stop mining or reopen the window.";
    const CloseChoice choice = show_close_dialog(true, note);
    switch (choice) {
        case CloseChoice::StopAndExit: stop_and_quit(); break;
        case CloseChoice::ContinueInBackground: go_background(); break;
        case CloseChoice::Cancel: break;
    }
}

void MainWindow::go_background() {
    const MiningData data = app_.stats.snapshot();
    const std::string summary = summary_text(data);
    in_background_ = true;
    if (Tray::supported() && tray_->show(summary)) {
        hide();
        tray_->balloon("FloppaMiner is still mining", "Right-click this icon to stop mining or reopen the window.");
    } else {
        iconize();
        if (Tray::supported()) notify(MessageBar::Kind::Warning, "The notification-area icon could not be created, so the window was minimized to the taskbar instead.");
    }
}

void MainWindow::restore_from_background() {
    in_background_ = false;
    if (tray_) tray_->hide();
    show();
    redraw();
}

void MainWindow::stop_and_quit() {
    if (quitting_) return;
    quitting_ = true;
    if (in_background_) restore_from_background();
    app_.controller.stop();
    notify(MessageBar::Kind::Info, "Stopping the miner. The window closes as soon as it has stopped.");
    const auto start = std::chrono::steady_clock::now();
    while (app_.controller.active() && std::chrono::steady_clock::now() - start < std::chrono::seconds(45)) {
        Fl::wait(0.05);
        update_header(app_.controller.status());
    }
    quit();
}

void MainWindow::quit() {
    quitting_ = true;
    save_state();
    if (tray_) tray_->hide();
    done_ = true;
    hide();
}

void MainWindow::request_start_for_demo() { start_mining(); }

void MainWindow::request_tester_for_demo() {
    select_page(PageId::Tester);
    Fl::add_timeout(0.2, demo_tester_cb, this);
}

void MainWindow::demo_tester_cb(void* data) {
    auto* self = static_cast<MainWindow*>(data);
    if (!self->app_.engine_probed) {
        Fl::repeat_timeout(0.2, demo_tester_cb, data);
        return;
    }
    self->tester_->start_for_demo();
}

void MainWindow::dump_pages(const std::string& directory) {
    std::error_code ec;
    std::filesystem::create_directories(path_from_utf8(directory), ec);
    show();
    int dump_w = 1120;
    int dump_h = 1500;
    const std::string dump_size = environment_variable("FLOPPA_DUMP_SIZE");
    const auto cross = dump_size.find('x');
    if (cross != std::string::npos) {
        int parsed_w = 0, parsed_h = 0;
        if (parse_int(dump_size.substr(0, cross), parsed_w) && parse_int(dump_size.substr(cross + 1), parsed_h)) {
            dump_w = parsed_w;
            dump_h = parsed_h;
        }
    }
    Fl_Window::resize(x(), y(), dump_w, dump_h);
    layout_children();
    for (int i = 0; i < 20; ++i) Fl::wait(0.05);
    const auto render = [&](const std::string& file) {
        for (int k = 0; k < 6; ++k) Fl::wait(0.05);
        tick();
        for (int k = 0; k < 4; ++k) Fl::wait(0.05);
        Fl_Image_Surface surface(w(), h());
        surface.set_current();
        surface.draw(this);
        Fl_RGB_Image* image = surface.image();
        Fl_Display_Device::display_device()->set_current();
        if (!image) return;
        std::ofstream out(path_from_utf8(directory + "/" + file), std::ios::binary);
        out << "P6\n" << image->data_w() << " " << image->data_h() << "\n255\n";
        const int depth = image->d();
        const uchar* src = reinterpret_cast<const uchar*>(image->data()[0]);
        for (int row = 0; row < image->data_h(); ++row) {
            const uchar* line = src + static_cast<size_t>(row) * static_cast<size_t>(image->data_w() * depth + image->ld());
            for (int col = 0; col < image->data_w(); ++col) out.write(reinterpret_cast<const char*>(line + col * depth), 3);
        }
        delete image;
    };
    for (const char* mode : {"simple", "advanced"}) {
        set_ui_mode(mode);
        int index = 1;
        for (PageId page : nav_order()) {
            select_page(page);
            render(std::string(mode) + "_" + std::to_string(index++) + "_" + to_lower(kPageNames[static_cast<int>(page)]) + ".ppm");
        }
    }
}

}
