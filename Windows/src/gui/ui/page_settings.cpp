#include "ui/page_settings.hpp"

#include <FL/Fl_Native_File_Chooser.H>
#include <FL/Fl_Window.H>

#include <algorithm>

#include "core/paths.hpp"
#include "core/text.hpp"
#include "version.hpp"
#include "ui/platform.hpp"

namespace floppa::gui::ui {
namespace {

Fl_Choice* new_choice(const std::vector<std::string>& items, const std::string& tip) {
    const Palette& p = pal();
    auto* choice = make<Fl_Choice>(0, 0, 100, 28);
    choice->color(p.input);
    choice->textcolor(p.text);
    choice->textfont(font_regular());
    choice->textsize(kFontSize);
    for (const auto& item : items) choice->add(item.c_str());
    choice->value(0);
    set_tip(choice, tip);
    return choice;
}

Fl_Check_Button* new_check(const std::string& label, const std::string& tip) {
    auto* check = make<Fl_Check_Button>(0, 0, 100, 28);
    check->copy_label(label.c_str());
    check->labelcolor(pal().text);
    check->labelfont(font_regular());
    check->labelsize(kFontSize);
    set_tip(check, tip);
    return check;
}

const int kRefreshValues[] = {500, 1000, 2000, 5000};
const int kLogValues[] = {500, 1000, 3000, 10000};
const int kScaleValues[] = {0, 80, 100, 125, 150, 175, 200};
const int kIntervalValues[] = {6, 24, 72, 168};

template <size_t N>
int index_of(const int (&values)[N], int wanted, int fallback) {
    for (size_t i = 0; i < N; ++i)
        if (values[i] == wanted) return static_cast<int>(i);
    return fallback;
}

}

TextLabel* SettingsPage::kv(Card* card, const std::string& key, const std::string& tip) {
    auto* key_label = make<TextLabel>(key, pal().dim, kFontSize);
    auto* value_label = make<TextLabel>("N/A", pal().text, kFontSize);
    if (!tip.empty()) {
        set_tip(key_label, tip);
        set_tip(value_label, tip);
    }
    card->add_row({fixed(key_label, 190), flex(value_label)}, 22);
    return value_label;
}

SettingsPage::SettingsPage(App& app, UiHost& host) : app_(app), host_(host) {
    const Palette& p = pal();

    display_card_ = make<Card>("Display");
    refresh_ = new_choice({"0.5 seconds", "1 second", "2 seconds", "5 seconds"}, "How often the statistics are redrawn. A longer interval uses slightly less CPU.");
    log_lines_ = new_choice({"500 lines", "1,000 lines", "3,000 lines", "10,000 lines"}, "The log view and the in-memory log keep at most this many lines.");
    scale_ = new_choice({"Automatic", "80 %", "100 %", "125 %", "150 %", "175 %", "200 %"},
                        "Automatic follows the scaling of Windows or your desktop. Pick a value to force a size. Ctrl+Plus and Ctrl+Minus also zoom the window.");
    display_card_->add_row({fixed(make<TextLabel>("Interface size", p.dim, kFontSize), 190), flex(scale_)}, 32);
    refresh_row_ = display_card_->add_row({fixed(make<TextLabel>("Statistics refresh", p.dim, kFontSize), 190), flex(refresh_)}, 32);
    log_row_ = display_card_->add_row({fixed(make<TextLabel>("Log length", p.dim, kFontSize), 190), flex(log_lines_)}, 32);
    add_item(display_card_);

    tools_card_ = make<Card>("More tools");
    auto* hardware_button = make<FlatButton>("Hardware details", ButtonKind::Secondary);
    auto* profiles_button = make<FlatButton>("Saved profiles", ButtonKind::Secondary);
    hardware_button->callback([](Fl_Widget*, void* data) { static_cast<SettingsPage*>(data)->host_.goto_page(PageId::Hardware); }, this);
    profiles_button->callback([](Fl_Widget*, void* data) { static_cast<SettingsPage*>(data)->host_.goto_page(PageId::Profiles); }, this);
    tools_card_->add_row({fixed(hardware_button, 190), fixed(profiles_button, 170), flex(make<TextLabel>("Detected hardware, and saved mining setups.", p.dim, kFontSmall + 1))}, 34);
    add_item(tools_card_);

    engine_card_ = make<Card>("Mining engine");
    Card* engine = engine_card_;
    miner_path_ = make<Fl_Input>(0, 0, 100, 28);
    style_input(miner_path_);
    miner_path_->when(FL_WHEN_CHANGED);
    set_tip(miner_path_, "Leave empty to use the floppaminer program next to this window.");
    auto* browse = make<FlatButton>("Browse...", ButtonKind::Secondary);
    auto* reset = make<FlatButton>("Default", ButtonKind::Secondary);
    browse->callback([](Fl_Widget*, void* data) {
        auto* self = static_cast<SettingsPage*>(data);
        Fl_Native_File_Chooser chooser;
        chooser.title("Choose the mining engine");
        chooser.type(Fl_Native_File_Chooser::BROWSE_FILE);
        if (chooser.show() == 0 && chooser.filename()) {
            self->miner_path_->value(chooser.filename());
            self->changed();
        }
    }, this);
    reset->callback([](Fl_Widget*, void* data) {
        auto* self = static_cast<SettingsPage*>(data);
        self->miner_path_->value("");
        self->changed();
    }, this);
    miner_path_->callback([](Fl_Widget*, void* data) { static_cast<SettingsPage*>(data)->changed(); }, this);
    engine->add_row({fixed(make<TextLabel>("Engine location", p.dim, kFontSize), 190), flex(miner_path_), fixed(browse, 100), fixed(reset, 80)}, 30);
    miner_status_ = kv(engine, "Status");
    miner_status_->ellipsis(Ellipsis::Middle);
    add_item(engine);

    logs_card_ = make<Card>("Logs and files");
    Card* logs = logs_card_;
    log_file_ = new_check("Also write the log to a file (rotated at 5 MB)", "The file is kept in the logs folder below. Wallet addresses are already shortened by the miner.");
    log_file_->callback([](Fl_Widget*, void* data) { static_cast<SettingsPage*>(data)->changed(); }, this);
    logs->add_row({fixed(make<TextLabel>("", p.dim, kFontSize), 190), flex(log_file_)}, 28);
    config_dir_ = kv(logs, "Settings folder");
    config_dir_->ellipsis(Ellipsis::Middle);
    auto* open_dir = make<FlatButton>("Open settings folder", ButtonKind::Secondary);
    open_dir->callback([](Fl_Widget*, void*) { open_folder(path_to_utf8(config_directory())); }, nullptr);
    logs->add_row({fixed(open_dir, 220)}, 30);
    add_item(logs);

    network_card_ = make<Card>("Network");
    Card* network = network_card_;
    latency_ = new_check("Measure the latency to my pool while mining", "Opens a plain TCP connection to the current pool every 10 minutes and measures how long it takes. Nothing is sent.");
    latency_->callback([](Fl_Widget*, void* data) { static_cast<SettingsPage*>(data)->changed(); }, this);
    network->add_row({fixed(make<TextLabel>("", p.dim, kFontSize), 190), flex(latency_)}, 28);
    add_item(network);

    updates_card_ = make<Card>("Updates");
    updates_ = new_check("Notify me when a new version is available", "Off by default. Nothing is ever downloaded or installed automatically.");
    updates_->callback([](Fl_Widget*, void* data) { static_cast<SettingsPage*>(data)->changed(); }, this);
    updates_card_->add_row({fixed(make<TextLabel>("", p.dim, kFontSize), 190), flex(updates_)}, 28);
    update_url_ = make<Fl_Input>(0, 0, 100, 28);
    style_input(update_url_);
    update_url_->when(FL_WHEN_CHANGED);
    set_tip(update_url_, "An https:// address that returns JSON such as {\"version\": \"0.3.0\", \"url\": \"https://...\"}. FloppaMiner has no official release feed yet, so this is empty.");
    update_url_->callback([](Fl_Widget*, void* data) { static_cast<SettingsPage*>(data)->changed(); }, this);
    update_source_row_ = updates_card_->add_row({fixed(make<TextLabel>("Update source", p.dim, kFontSize), 190), flex(update_url_)}, 30);
    update_interval_ = new_choice({"Every 6 hours", "Every day", "Every 3 days", "Every week"}, "How often the source is checked while the window is open.");
    update_interval_->callback([](Fl_Widget*, void* data) { static_cast<SettingsPage*>(data)->changed(); }, this);
    update_interval_row_ = updates_card_->add_row({fixed(make<TextLabel>("Check", p.dim, kFontSize), 190), flex(update_interval_)}, 30);
    check_now_ = make<FlatButton>("Check now", ButtonKind::Secondary);
    ignore_ = make<FlatButton>("Ignore this version", ButtonKind::Secondary);
    open_release_ = make<FlatButton>("Open release page", ButtonKind::Primary);
    check_now_->callback([](Fl_Widget*, void* data) { static_cast<SettingsPage*>(data)->host_.check_updates_now(); }, this);
    ignore_->callback([](Fl_Widget*, void* data) { static_cast<SettingsPage*>(data)->host_.ignore_update(); }, this);
    open_release_->callback([](Fl_Widget*, void* data) {
        auto* self = static_cast<SettingsPage*>(data);
        open_link(self->app_.update.info.url);
    }, this);
    update_buttons_row_ = updates_card_->add_row({fixed(check_now_, 130), fixed(ignore_, 170), fixed(open_release_, 170)}, 32);
    update_status_ = make<TextLabel>("", p.dim, kFontSmall + 1);
    update_status_row_ = updates_card_->add_row({flex(update_status_)}, 22);
    add_item(updates_card_);

    auto* privacy = make<Card>("Privacy");
    privacy->add_row({flex(make<TextLabel>("FloppaMiner sends no telemetry and collects no personal data.", p.text, kFontSize))}, 22);
    privacy->add_row({flex(make<TextLabel>("Network activity of this window: the optional latency check to your own pool, the optional update check, and the public coin, price and network data the Tester downloads when you ask.", p.dim, kFontSmall + 1))}, 20);
    privacy->add_row({flex(make<TextLabel>("The mining engine itself talks to your pool only. Updates are never downloaded or installed automatically.", p.dim, kFontSmall + 1))}, 20);
    add_item(privacy);

    about_card_ = make<Card>("About this window");
    about_version_ = kv(about_card_, "Version");
    about_ram_ = kv(about_card_, "Memory used by this window", "Measured from the operating system (working set of this process).");
    about_cpu_ = kv(about_card_, "CPU used by this window", "Measured from the operating system, as a share of all logical CPUs.");
    add_item(about_card_);
    load();
}

void SettingsPage::load() {
    loading_ = true;
    const AppSettings& s = app_.settings;
    refresh_->value(index_of(kRefreshValues, s.refresh_ms, 1));
    log_lines_->value(index_of(kLogValues, s.log_max_lines, 2));
    scale_->value(index_of(kScaleValues, s.ui_scale_percent, 0));
    miner_path_->value(s.miner_path.c_str());
    log_file_->value(s.log_to_file ? 1 : 0);
    latency_->value(s.measure_latency ? 1 : 0);
    updates_->value(s.check_updates ? 1 : 0);
    update_url_->value(s.update_url.c_str());
    update_interval_->value(index_of(kIntervalValues, s.update_interval_hours, 1));
    config_dir_->set(path_to_utf8(config_directory()), pal().text);
    about_version_->set(std::string("FloppaMiner ") + floppa::kFloppaVersion + " desktop interface");
    loading_ = false;
    refresh_dynamic();
    apply_mode();
}

void SettingsPage::apply_mode() {
    const bool advanced = app_.settings.ui_mode == "advanced";
    display_card_->set_row_visible(refresh_row_, advanced);
    display_card_->set_row_visible(log_row_, advanced);
    const bool custom_engine = !app_.settings.miner_path.empty();
    if (advanced || custom_engine || !engine_found_) engine_card_->show();
    else engine_card_->hide();
    const bool notify_on = updates_->value() != 0;
    updates_card_->set_row_visible(update_source_row_, advanced || notify_on || !app_.settings.update_url.empty());
    updates_card_->set_row_visible(update_interval_row_, advanced);
    updates_card_->set_row_visible(update_buttons_row_, advanced || notify_on);
    updates_card_->set_row_visible(update_status_row_, advanced || notify_on);
    if (advanced) {
        logs_card_->show();
        network_card_->show();
        tools_card_->hide();
    } else {
        logs_card_->hide();
        network_card_->hide();
        tools_card_->show();
    }
    relayout();
    redraw();
}

void SettingsPage::changed() {
    if (loading_) return;
    AppSettings& s = app_.settings;
    s.refresh_ms = kRefreshValues[std::clamp(refresh_->value(), 0, 3)];
    s.log_max_lines = kLogValues[std::clamp(log_lines_->value(), 0, 3)];
    s.ui_scale_percent = kScaleValues[std::clamp(scale_->value(), 0, 6)];
    s.miner_path = trim(miner_path_->value());
    s.log_to_file = log_file_->value() != 0;
    s.measure_latency = latency_->value() != 0;
    s.check_updates = updates_->value() != 0;
    s.update_url = trim(update_url_->value());
    s.update_interval_hours = kIntervalValues[std::clamp(update_interval_->value(), 0, 3)];
    host_.settings_changed();
    refresh_dynamic();
    apply_mode();
}

void SettingsPage::set_update_status(const std::string& text, Fl_Color color, bool release_available) {
    update_status_->set(text, color);
    if (release_available) {
        ignore_->activate();
        open_release_->activate();
    } else {
        ignore_->deactivate();
        open_release_->deactivate();
    }
    if (app_.update.info.url.empty()) open_release_->deactivate();
}

void SettingsPage::refresh_dynamic() {
    const Palette& p = pal();
    std::error_code ec;
    const std::filesystem::path path = app_.miner_path();
    const bool found = std::filesystem::is_regular_file(path, ec);
    if (found) miner_status_->set("Found: " + path_to_utf8(path), p.good);
    else miner_status_->set("Not found: " + path_to_utf8(path), p.bad);
    if (found != engine_found_) {
        engine_found_ = found;
        apply_mode();
    }
    if (!app_.settings.update_url.empty()) check_now_->activate();
    else check_now_->deactivate();
    if (app_.self_sample.valid && app_.self_sample.working_set) about_ram_->set(format_bytes(app_.self_sample.working_set), p.text);
    else about_ram_->set("N/A", p.dim);
    if (app_.self_sample.valid && app_.self_sample.cpu_percent >= 0) about_cpu_->set(format_fixed(app_.self_sample.cpu_percent, 1) + " %", p.text);
    else about_cpu_->set("Measuring...", p.dim);
}

}
