#pragma once

#include <FL/Fl_Check_Button.H>
#include <FL/Fl_Choice.H>
#include <FL/Fl_Input.H>

#include "ui/app.hpp"

namespace floppa::gui::ui {

class SettingsPage : public ScrollPage {
public:
    SettingsPage(App& app, UiHost& host);

    void load();
    void apply_mode();
    void refresh_dynamic();
    void set_update_status(const std::string& text, Fl_Color color, bool release_available);

private:
    void changed();
    TextLabel* kv(Card* card, const std::string& key, const std::string& tip = {});

    App& app_;
    UiHost& host_;
    bool loading_ = false;

    Card* display_card_ = nullptr;
    Card* tools_card_ = nullptr;
    Card* logs_card_ = nullptr;
    Card* network_card_ = nullptr;
    Card* engine_card_ = nullptr;
    size_t refresh_row_ = 0;
    size_t log_row_ = 0;
    size_t update_source_row_ = 0;
    size_t update_interval_row_ = 0;
    size_t update_status_row_ = 0;
    bool engine_found_ = true;
    Fl_Choice* refresh_ = nullptr;
    Fl_Choice* log_lines_ = nullptr;
    Fl_Choice* scale_ = nullptr;

    Fl_Input* miner_path_ = nullptr;
    TextLabel* miner_status_ = nullptr;

    Fl_Check_Button* log_file_ = nullptr;
    TextLabel* config_dir_ = nullptr;

    Fl_Check_Button* latency_ = nullptr;

    Fl_Check_Button* updates_ = nullptr;
    Fl_Input* update_url_ = nullptr;
    Fl_Choice* update_interval_ = nullptr;
    TextLabel* update_status_ = nullptr;
    FlatButton* check_now_ = nullptr;
    FlatButton* ignore_ = nullptr;
    FlatButton* open_release_ = nullptr;
    size_t update_buttons_row_ = 0;

    Card* about_card_ = nullptr;
    TextLabel* about_version_ = nullptr;
    TextLabel* about_ram_ = nullptr;
    TextLabel* about_cpu_ = nullptr;
    Card* updates_card_ = nullptr;
};

}
