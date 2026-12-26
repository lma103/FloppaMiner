#pragma once

#include <FL/Fl_Check_Button.H>
#include <FL/Fl_Choice.H>
#include <FL/Fl_Text_Buffer.H>
#include <FL/Fl_Text_Display.H>

#include "ui/app.hpp"

namespace floppa::gui::ui {

class LogsPage : public Fl_Group {
public:
    LogsPage(App& app, UiHost& host);

    void refresh();
    void rebuild();
    void resize(int x, int y, int w, int h) override;
    void draw() override;

private:
    void append(const std::vector<LogLine>& lines);
    void trim_to_cap();
    bool passes(LineLevel level) const;
    void save_to_file();
    void copy_all();

    App& app_;
    UiHost& host_;
    Fl_Choice* filter_ = nullptr;
    Fl_Check_Button* follow_ = nullptr;
    FlatButton* clear_ = nullptr;
    FlatButton* copy_ = nullptr;
    FlatButton* save_ = nullptr;
    TextLabel* hint_ = nullptr;
    Fl_Text_Display* display_ = nullptr;
    Fl_Text_Buffer* buffer_ = nullptr;
    Fl_Text_Buffer* style_buffer_ = nullptr;
    uint64_t last_seq_ = 0;
    int line_count_ = 0;
};

}
