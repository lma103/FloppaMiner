#include "ui/page_logs.hpp"

#include <FL/Fl_Native_File_Chooser.H>
#include <FL/fl_draw.H>

#include <algorithm>
#include <fstream>

#include "core/paths.hpp"
#include "core/text.hpp"

namespace floppa::gui::ui {
namespace {

char style_for(LineLevel level) {
    switch (level) {
        case LineLevel::Info: return 'A';
        case LineLevel::Good: return 'B';
        case LineLevel::Warning: return 'C';
        case LineLevel::Error: return 'D';
    }
    return 'A';
}

}

LogsPage::LogsPage(App& app, UiHost& host) : Fl_Group(0, 0, 600, 400), app_(app), host_(host) {
    const Palette& p = pal();
    box(FL_NO_BOX);

    filter_ = make<Fl_Choice>(0, 0, 220, 28);
    filter_->color(p.input);
    filter_->textcolor(p.text);
    filter_->textfont(font_regular());
    filter_->textsize(kFontSize);
    filter_->add("All messages");
    filter_->add("Warnings and errors");
    filter_->add("Errors only");
    filter_->value(0);
    filter_->callback([](Fl_Widget*, void* data) { static_cast<LogsPage*>(data)->rebuild(); }, this);
    set_tip(filter_, "Choose which messages are shown. The log keeps everything.");

    follow_ = make<Fl_Check_Button>(0, 0, 150, 28);
    follow_->copy_label("Follow newest");
    follow_->labelcolor(p.text);
    follow_->labelfont(font_regular());
    follow_->labelsize(kFontSize);
    follow_->value(1);

    clear_ = make<FlatButton>("Clear", ButtonKind::Secondary);
    copy_ = make<FlatButton>("Copy all", ButtonKind::Secondary);
    save_ = make<FlatButton>("Save to file...", ButtonKind::Secondary);
    clear_->callback([](Fl_Widget*, void* data) {
        auto* self = static_cast<LogsPage*>(data);
        self->app_.log.clear();
        self->rebuild();
    }, this);
    copy_->callback([](Fl_Widget*, void* data) { static_cast<LogsPage*>(data)->copy_all(); }, this);
    save_->callback([](Fl_Widget*, void* data) { static_cast<LogsPage*>(data)->save_to_file(); }, this);
    hint_ = make<TextLabel>("", p.dim, kFontSmall + 1);

    buffer_ = new Fl_Text_Buffer();
    style_buffer_ = new Fl_Text_Buffer();
    display_ = make<Fl_Text_Display>(0, 0, 400, 300);
    display_->buffer(buffer_);
    display_->color(p.input);
    display_->textcolor(p.text);
    display_->textfont(font_mono());
    display_->textsize(kFontSmall + 1);
    display_->wrap_mode(Fl_Text_Display::WRAP_AT_BOUNDS, 0);
    display_->scrollbar_width(12);
    static Fl_Text_Display::Style_Table_Entry table[4];
    table[0] = {p.text, font_mono(), kFontSmall + 1, 0, 0};
    table[1] = {p.good, font_mono(), kFontSmall + 1, 0, 0};
    table[2] = {p.warn, font_mono(), kFontSmall + 1, 0, 0};
    table[3] = {p.bad, font_mono(), kFontSmall + 1, 0, 0};
    display_->highlight_data(style_buffer_, table, 4, 'A', nullptr, nullptr);

    add(filter_);
    add(follow_);
    add(clear_);
    add(copy_);
    add(save_);
    add(hint_);
    add(display_);
    resizable(nullptr);
    end();
    rebuild();
}

void LogsPage::resize(int nx, int ny, int nw, int nh) {
    Fl_Group::resize(nx, ny, nw, nh);
    const int margin = 18;
    const int top = ny + margin;
    filter_->resize(nx + margin, top, 200, 30);
    follow_->resize(nx + margin + 210, top, 130, 30);
    int right = nx + nw - margin;
    save_->resize(right - 120, top, 120, 30);
    right -= 128;
    copy_->resize(right - 90, top, 90, 30);
    right -= 98;
    clear_->resize(right - 70, top, 70, 30);
    hint_->resize(nx + margin, top + 36, nw - 2 * margin, 20);
    display_->resize(nx + margin, top + 60, nw - 2 * margin, std::max(60, nh - margin * 2 - 60));
}

void LogsPage::draw() {
    fl_color(pal().window);
    fl_rectf(x(), y(), w(), h());
    draw_children();
}

bool LogsPage::passes(LineLevel level) const {
    switch (filter_->value()) {
        case 1: return level == LineLevel::Warning || level == LineLevel::Error;
        case 2: return level == LineLevel::Error;
        default: return true;
    }
}

void LogsPage::append(const std::vector<LogLine>& lines) {
    if (lines.empty()) return;
    std::string text;
    std::string styles;
    int added = 0;
    for (const auto& line : lines) {
        last_seq_ = std::max(last_seq_, line.seq);
        if (!passes(line.level)) continue;
        const std::string formatted = LogBuffer::format_line(line) + "\n";
        text += formatted;
        styles.append(formatted.size(), style_for(line.level));
        ++added;
    }
    if (added == 0) return;
    buffer_->append(text.c_str());
    style_buffer_->append(styles.c_str());
    line_count_ += added;
    trim_to_cap();
    if (follow_->value()) {
        display_->insert_position(buffer_->length());
        display_->show_insert_position();
    }
}

void LogsPage::trim_to_cap() {
    const int cap = std::max(200, app_.settings.log_max_lines);
    if (line_count_ <= cap) return;
    const int remove_lines = line_count_ - cap;
    const int end = buffer_->skip_lines(0, remove_lines);
    if (end <= 0) return;
    buffer_->remove(0, end);
    style_buffer_->remove(0, end);
    line_count_ -= remove_lines;
}

void LogsPage::rebuild() {
    buffer_->text("");
    style_buffer_->text("");
    line_count_ = 0;
    last_seq_ = 0;
    append(app_.log.all());
    last_seq_ = app_.log.latest_seq();
    const char* names[] = {"Showing every message.", "Showing warnings and errors only.", "Showing errors only."};
    hint_->set(names[std::clamp(filter_->value(), 0, 2)] + std::string("  The newest lines are kept up to the limit set in Settings (") + std::to_string(app_.settings.log_max_lines) + " lines).");
}

void LogsPage::refresh() {
    const uint64_t latest = app_.log.latest_seq();
    if (latest == last_seq_) return;
    if (latest < last_seq_) {
        rebuild();
        return;
    }
    append(app_.log.read_since(last_seq_));
    last_seq_ = latest;
}

void LogsPage::copy_all() {
    std::string text;
    for (const auto& line : app_.log.all()) text += LogBuffer::format_line(line) + "\n";
    Fl::copy(text.c_str(), static_cast<int>(text.size()), 1);
    host_.notify(MessageBar::Kind::Info, "The log was copied to the clipboard.");
}

void LogsPage::save_to_file() {
    Fl_Native_File_Chooser chooser;
    chooser.title("Save the log");
    chooser.type(Fl_Native_File_Chooser::BROWSE_SAVE_FILE);
    chooser.options(Fl_Native_File_Chooser::SAVEAS_CONFIRM);
    chooser.preset_file("floppaminer-log.txt");
    if (chooser.show() != 0 || !chooser.filename()) return;
    std::ofstream out(path_from_utf8(chooser.filename()), std::ios::binary | std::ios::trunc);
    if (!out.is_open()) {
        host_.notify(MessageBar::Kind::Error, "The log file could not be written (check the folder permissions).");
        return;
    }
    for (const auto& line : app_.log.all()) out << LogBuffer::format_line(line) << "\n";
    host_.notify(MessageBar::Kind::Good, "The log was saved.");
}

}
