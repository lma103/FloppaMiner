#pragma once

#include <FL/Fl.H>
#include <FL/Fl_Box.H>
#include <FL/Fl_Button.H>
#include <FL/Fl_Group.H>
#include <FL/Fl_Scrollbar.H>
#include <FL/Fl_Widget.H>

#include <algorithm>
#include <functional>
#include <string>
#include <vector>

#include "core/stats.hpp"
#include "ui/theme.hpp"

namespace floppa::gui::ui {

template <class T, class... Args>
T* make(Args&&... args) {
    Fl_Group::current(nullptr);
    return new T(std::forward<Args>(args)...);
}

enum class ButtonKind { Primary, Secondary, Danger, Ghost };

class FlatButton : public Fl_Button {
public:
    FlatButton(const char* label, ButtonKind kind = ButtonKind::Secondary);
    void kind(ButtonKind value);
    ButtonKind kind() const { return kind_; }
    void draw() override;
    int handle(int event) override;

private:
    ButtonKind kind_;
    bool hover_ = false;
};

class NavButton : public Fl_Button {
public:
    explicit NavButton(const char* label);
    void draw() override;
    int handle(int event) override;

private:
    bool hover_ = false;
};

class SegmentedToggle : public Fl_Widget {
public:
    SegmentedToggle(std::vector<std::string> labels);
    int selected() const { return selected_; }
    void selected(int index, bool notify = false);
    void draw() override;
    int handle(int event) override;

private:
    int index_at(int x) const;
    std::vector<std::string> labels_;
    int selected_ = 0;
    int hover_ = -1;
};

enum class Ellipsis { End, Middle };

std::string shorten_to_width(const std::string& text, int max_width, Ellipsis where);

class TextLabel : public Fl_Box {
public:
    TextLabel(const std::string& text, Fl_Color color, int size = kFontSize, bool bold = false, Fl_Align alignment = FL_ALIGN_LEFT);
    void set(const std::string& text);
    void set(const std::string& text, Fl_Color color);
    void enable_wrap();
    void ellipsis(Ellipsis where) { ellipsis_ = where; }
    void draw() override;
    const std::string& text() const { return text_; }

private:
    std::string text_;
    bool wrap_ = false;
    Ellipsis ellipsis_ = Ellipsis::End;
};

class ILayout {
public:
    virtual ~ILayout() = default;
    virtual int layout_to(int x, int y, int w) = 0;
};

class StatCard : public Fl_Widget, public ILayout {
public:
    explicit StatCard(const std::string& title);
    void set(const std::string& value, const std::string& sub = {}, Fl_Color value_color = 0);
    void draw() override;
    int layout_to(int x, int y, int w) override;

private:
    std::string title_;
    std::string value_;
    std::string sub_;
    Fl_Color value_color_;
};

class ProgressBar : public Fl_Widget {
public:
    ProgressBar();
    void fraction(double value);
    double fraction() const { return fraction_; }
    void draw() override;

private:
    double fraction_ = 0.0;
};

class LineChart : public Fl_Widget {
public:
    LineChart();
    void set_series(const std::vector<HistoryPoint>& points, Fl_Color color);
    void clear();
    void set_title(const std::string& title);
    void draw() override;

private:
    std::vector<HistoryPoint> points_;
    Fl_Color color_;
    std::string title_;
};

struct Cell {
    Fl_Widget* widget = nullptr;
    int fixed = 0;
    float weight = 1.0f;
};

Cell fixed(Fl_Widget* widget, int width);
Cell flex(Fl_Widget* widget, float weight = 1.0f);

class Card : public Fl_Group, public ILayout {
public:
    explicit Card(const std::string& title = {});
    size_t add_row(std::vector<Cell> cells, int height = 30);
    void set_row_visible(size_t row, bool visible);
    void set_widget_hidden(Fl_Widget* widget, bool hidden);
    void set_collapsible(bool value);
    void set_collapsed(bool value);
    bool collapsed() const { return collapsed_; }
    void set_title(const std::string& title);
    int layout_to(int x, int y, int w) override;
    void draw() override;
    int handle(int event) override;
    void set_on_resize(std::function<void()> fn) { on_resize_ = std::move(fn); }

private:
    struct Row {
        std::vector<Cell> cells;
        int height = 30;
        bool visible = true;
    };
    std::string title_;
    std::vector<Row> rows_;
    bool collapsible_ = false;
    bool collapsed_ = false;
    std::vector<Fl_Widget*> hidden_widgets_;
    std::function<void()> on_resize_;
};

class CardRow : public Fl_Group, public ILayout {
public:
    CardRow(int min_child_width, int gap = 12);
    void add_item(Fl_Widget* widget);
    int layout_to(int x, int y, int w) override;

private:
    int min_child_width_;
    int gap_;
};

class Stack : public Fl_Group {
public:
    Stack();
    void add_item(Fl_Widget* widget);
    int layout_to(int x, int y, int w, int gap);
};

class ScrollPage : public Fl_Group {
public:
    ScrollPage();
    Stack* stack() { return stack_; }
    void add_item(Fl_Widget* widget);
    void relayout();
    void draw() override;
    int handle(int event) override;
    void resize(int x, int y, int w, int h) override;
    void scroll_to_top();

private:
    Stack* stack_;
    Fl_Scrollbar* bar_;
    int margin_ = 18;
    int gap_ = 14;
    int content_h_ = 0;
};

class MessageBar : public Fl_Group {
public:
    enum class Kind { Info, Good, Warning, Error };
    MessageBar();
    void show_message(Kind kind, const std::string& text, const std::string& action_label = {}, std::function<void()> action = nullptr);
    void clear();
    bool showing() const { return visible_message_; }
    void draw() override;
    void resize(int x, int y, int w, int h) override;
    int preferred_height() const;

private:
    TextLabel* label_;
    FlatButton* action_button_;
    FlatButton* close_button_;
    Kind kind_ = Kind::Info;
    bool visible_message_ = false;
    int width_hint_ = 700;
    std::function<void()> action_;
};

void style_input(Fl_Widget* input);
void set_tip(Fl_Widget* widget, const std::string& text);
void set_if_changed(Fl_Box* box, std::string& cache, const std::string& value);
std::string seconds_ago_text(double seconds);

}
