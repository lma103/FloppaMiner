#include "ui/page_profiles.hpp"

#include "core/catalog.hpp"
#include "core/paths.hpp"
#include "core/text.hpp"
#include "ui/dialogs.hpp"

namespace floppa::gui::ui {
namespace {

std::string describe(const Profile& profile) {
    const MinerConfig& c = profile.config;
    std::string coin = c.main.coin.empty() ? algo_display_name(c.main.algo) : c.main.coin;
    std::string mode = c.mode == DeviceMode::Gpu ? "GPU" : c.mode == DeviceMode::Cpu ? "CPU" : c.mode == DeviceMode::Both ? "CPU + GPU" : "GPU + CPU";
    std::string text = coin + " on " + mode;
    if (c.mode == DeviceMode::Dual) text = coin + " (GPU) + " + (c.cpu_session.coin.empty() ? algo_display_name(c.cpu_session.algo) : c.cpu_session.coin) + " (CPU)";
    return text;
}

}

ProfilesPage::ProfilesPage(App& app, UiHost& host) : app_(app), host_(host) {
    const Palette& p = pal();

    list_card_ = make<Card>("Saved profiles");
    list_ = make<Fl_Hold_Browser>(0, 0, 100, 190);
    list_->color(p.input);
    list_->textcolor(p.text);
    list_->textfont(font_regular());
    list_->textsize(kFontSize);
    list_->selection_color(mix(p.input, p.accent, 0.45f));
    list_->callback([](Fl_Widget*, void* data) {
        auto* self = static_cast<ProfilesPage*>(data);
        self->on_selection();
        if (Fl::event_clicks() > 0) self->do_load();
    }, this);
    set_tip(list_, "A profile stores a complete mining configuration. Double-click to load it.");
    list_card_->add_row({flex(list_)}, 192);

    load_ = make<FlatButton>("Load", ButtonKind::Primary);
    rename_ = make<FlatButton>("Rename", ButtonKind::Secondary);
    duplicate_ = make<FlatButton>("Duplicate", ButtonKind::Secondary);
    delete_ = make<FlatButton>("Delete", ButtonKind::Danger);
    load_->callback([](Fl_Widget*, void* data) { static_cast<ProfilesPage*>(data)->do_load(); }, this);
    rename_->callback([](Fl_Widget*, void* data) { static_cast<ProfilesPage*>(data)->do_rename(); }, this);
    duplicate_->callback([](Fl_Widget*, void* data) { static_cast<ProfilesPage*>(data)->do_duplicate(); }, this);
    delete_->callback([](Fl_Widget*, void* data) { static_cast<ProfilesPage*>(data)->do_delete(); }, this);
    list_card_->add_row({fixed(load_, 110), fixed(rename_, 110), fixed(duplicate_, 110), fixed(delete_, 110)}, 32);
    preview_ = make<TextLabel>("", p.text, kFontSize);
    preview2_ = make<TextLabel>("", p.dim, kFontSmall + 1);
    list_card_->add_row({flex(preview_)}, 22);
    list_card_->add_row({flex(preview2_)}, 20);
    add_item(list_card_);

    save_card_ = make<Card>("Save the current configuration");
    current_label_ = make<TextLabel>("", p.dim, kFontSize);
    save_card_->add_row({flex(current_label_)}, 22);
    name_input_ = make<Fl_Input>(0, 0, 100, 30);
    style_input(name_input_);
    name_input_->maximum_size(60);
    set_tip(name_input_, "A profile name (1-60 characters, no slashes or special file characters).");
    save_ = make<FlatButton>("Save profile", ButtonKind::Primary);
    save_->callback([](Fl_Widget*, void* data) {
        auto* self = static_cast<ProfilesPage*>(data);
        self->save_current(trim(self->name_input_->value()));
    }, this);
    save_card_->add_row({fixed(make<TextLabel>("Profile name", p.dim, kFontSize), 150), flex(name_input_), fixed(save_, 140)}, 32);
    note_ = make<TextLabel>("The pool password is not stored unless you tick the option in Advanced > Account. Wallet addresses are public and are stored.", p.dim, kFontSmall + 1);
    save_card_->add_row({flex(note_)}, 20);
    add_item(save_card_);
    refresh();
}

std::string ProfilesPage::selected_name() const {
    const int line = list_->value();
    if (line < 1 || line > static_cast<int>(entries_.size())) return {};
    return entries_[static_cast<size_t>(line - 1)].name;
}

void ProfilesPage::refresh_current_label() {
    std::string text;
    if (app_.loaded_profile.empty()) text = "Current configuration: not saved as a profile" + std::string(app_.profile_dirty ? " (modified)" : "");
    else text = "Current configuration: based on the profile \"" + app_.loaded_profile + "\"" + (app_.profile_dirty ? " (modified, not saved)" : " (unchanged)");
    current_label_->set(text, app_.profile_dirty ? pal().warn : pal().dim);
}

void ProfilesPage::refresh() {
    entries_ = app_.profiles.list();
    list_->clear();
    for (const auto& entry : entries_) {
        std::string line = entry.name;
        if (!entry.valid) line += "   (unreadable: " + entry.problem + ")";
        else if (entry.name == app_.loaded_profile) line += "   (loaded)";
        list_->add(line.c_str());
    }
    if (entries_.empty()) list_->add("@i(no profiles yet)");
    if (name_input_->value()[0] == '\0') name_input_->value(app_.loaded_profile.c_str());
    refresh_current_label();
    on_selection();
}

void ProfilesPage::on_selection() {
    const int line = list_->value();
    const bool has = line >= 1 && line <= static_cast<int>(entries_.size());
    const bool valid = has && entries_[static_cast<size_t>(line - 1)].valid;
    const bool active = app_.controller.active();
    if (valid && !active) load_->activate();
    else load_->deactivate();
    if (valid) rename_->activate();
    else rename_->deactivate();
    if (valid) duplicate_->activate();
    else duplicate_->deactivate();
    if (has) delete_->activate();
    else delete_->deactivate();
    if (!has) {
        preview_->set("");
        preview2_->set("");
        return;
    }
    const ProfileEntry& entry = entries_[static_cast<size_t>(line - 1)];
    if (!entry.valid) {
        preview_->set("This file cannot be used: " + entry.problem, pal().bad);
        preview2_->set(path_to_utf8(entry.path), pal().dim);
        return;
    }
    Profile profile;
    std::vector<std::string> warnings;
    std::string error;
    if (app_.profiles.load(entry.name, profile, warnings, error)) {
        preview_->set(describe(profile), pal().text);
        std::string detail = std::string("Interface mode: ") + profile.ui_mode + ", intensity " + std::to_string(profile.config.intensity) + " %";
        if (!warnings.empty()) detail += "   -   " + std::to_string(warnings.size()) + " invalid value(s) were replaced by defaults when loading";
        preview2_->set(detail, warnings.empty() ? pal().dim : pal().warn);
    } else {
        preview_->set(error, pal().bad);
        preview2_->set("");
    }
}

void ProfilesPage::save_current(const std::string& name) {
    if (!is_safe_name(name, kMaxProfileNameLength)) {
        host_.notify(MessageBar::Kind::Error, "Choose a profile name of 1-60 characters without / \\ : * ? \" < > | and not starting with a dot.");
        return;
    }
    if (app_.profiles.exists(name) && name != app_.loaded_profile) {
        if (!show_confirm_dialog("Replace profile", "A profile named \"" + name + "\" already exists. Replace it with the current configuration?", "Replace", true)) return;
    }
    Profile profile = app_.working;
    profile.name = name;
    profile.ui_mode = app_.settings.ui_mode;
    std::string error;
    if (!app_.profiles.save(profile, error)) {
        host_.notify(MessageBar::Kind::Error, "The profile could not be saved: " + error);
        return;
    }
    app_.loaded_profile = name;
    app_.profile_dirty = false;
    app_.settings.last_profile = name;
    host_.settings_changed();
    host_.notify(MessageBar::Kind::Good, "Profile \"" + name + "\" saved.");
    refresh();
}

void ProfilesPage::do_load() {
    const std::string name = selected_name();
    if (name.empty() || app_.controller.active()) return;
    Profile profile;
    std::vector<std::string> warnings;
    std::string error;
    if (!app_.profiles.load(name, profile, warnings, error)) {
        host_.notify(MessageBar::Kind::Error, "The profile could not be loaded: " + error);
        return;
    }
    app_.working.config = profile.config;
    app_.settings.ui_mode = profile.ui_mode;
    app_.loaded_profile = name;
    app_.profile_dirty = false;
    app_.settings.last_profile = name;
    name_input_->value(name.c_str());
    host_.config_replaced();
    if (warnings.empty()) host_.notify(MessageBar::Kind::Good, "Profile \"" + name + "\" loaded.");
    else host_.notify(MessageBar::Kind::Warning, "Profile \"" + name + "\" loaded, but " + std::to_string(warnings.size()) + " invalid value(s) were replaced by defaults. Check the Mining page.");
    refresh();
}

void ProfilesPage::do_rename() {
    const std::string name = selected_name();
    if (name.empty()) return;
    std::string target;
    if (!show_prompt_dialog("Rename profile", "New name for \"" + name + "\"", name, target)) return;
    target = trim(target);
    std::string error;
    if (!app_.profiles.rename(name, target, error)) {
        host_.notify(MessageBar::Kind::Error, error);
        return;
    }
    if (app_.loaded_profile == name) app_.loaded_profile = target;
    refresh();
}

void ProfilesPage::do_duplicate() {
    const std::string name = selected_name();
    if (name.empty()) return;
    std::string target;
    if (!show_prompt_dialog("Duplicate profile", "Name of the copy", name + " copy", target)) return;
    target = trim(target);
    std::string error;
    if (!app_.profiles.duplicate(name, target, error)) {
        host_.notify(MessageBar::Kind::Error, error);
        return;
    }
    refresh();
}

void ProfilesPage::do_delete() {
    const int line = list_->value();
    if (line < 1 || line > static_cast<int>(entries_.size())) return;
    const ProfileEntry entry = entries_[static_cast<size_t>(line - 1)];
    if (!show_confirm_dialog("Delete profile", "Delete \"" + entry.name + "\"? This cannot be undone.", "Delete", true)) return;
    std::string error;
    if (entry.valid) {
        if (!app_.profiles.remove(entry.name, error)) {
            host_.notify(MessageBar::Kind::Error, error);
            return;
        }
    } else {
        std::error_code ec;
        std::filesystem::remove(entry.path, ec);
        if (ec) {
            host_.notify(MessageBar::Kind::Error, "The file could not be deleted: " + ec.message());
            return;
        }
    }
    if (app_.loaded_profile == entry.name) {
        app_.loaded_profile.clear();
        app_.settings.last_profile.clear();
    }
    refresh();
}

}
