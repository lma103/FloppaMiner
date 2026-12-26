#pragma once

#include <FL/Fl_Hold_Browser.H>
#include <FL/Fl_Input.H>

#include "ui/app.hpp"

namespace floppa::gui::ui {

class ProfilesPage : public ScrollPage {
public:
    ProfilesPage(App& app, UiHost& host);
    void refresh();
    void refresh_current_label();

private:
    std::string selected_name() const;
    void save_current(const std::string& name);
    void do_load();
    void do_rename();
    void do_duplicate();
    void do_delete();
    void on_selection();

    App& app_;
    UiHost& host_;
    std::vector<ProfileEntry> entries_;

    Card* list_card_ = nullptr;
    Fl_Hold_Browser* list_ = nullptr;
    FlatButton* load_ = nullptr;
    FlatButton* rename_ = nullptr;
    FlatButton* duplicate_ = nullptr;
    FlatButton* delete_ = nullptr;
    TextLabel* preview_ = nullptr;
    TextLabel* preview2_ = nullptr;

    Card* save_card_ = nullptr;
    TextLabel* current_label_ = nullptr;
    Fl_Input* name_input_ = nullptr;
    FlatButton* save_ = nullptr;
    TextLabel* note_ = nullptr;
};

}
