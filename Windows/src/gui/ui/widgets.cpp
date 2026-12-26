#include "ui/widgets.hpp"

#include <FL/Fl_Input_.H>
#include <FL/Fl_Window.H>
#include <FL/fl_draw.H>

#include <algorithm>
#include <cmath>

#include "core/text.hpp"

namespace floppa::gui::ui {
namespace {

constexpr int kRadius = 3;

Fl_Color backdrop_color(const Fl_Widget* widget) {
    const Fl_Group* parent = widget->parent();
    if (parent && dynamic_cast<const Card*>(parent)) return pal().card;
    return pal().window;
}

void draw_focus_ring(int x, int y, int w, int h) {
    fl_color(pal().accent);
    fl_line_style(FL_DOT, 1);
    fl_rect(x + 2, y + 2, w - 4, h - 4);
    fl_line_style(0);
}

}

FlatButton::FlatButton(const char* label, ButtonKind kind) : Fl_Button(0, 0, 100, 32, nullptr), kind_(kind) {
    copy_label(label ? label : "");
    box(FL_NO_BOX);
    clear_visible_focus();
    visible_focus(1);
}

void FlatButton::kind(ButtonKind value) {
    kind_ = value;
    redraw();
}

int FlatButton::handle(int event) {
    switch (event) {
        case FL_ENTER:
            hover_ = true;
            redraw();
            return 1;
        case FL_LEAVE:
            hover_ = false;
            redraw();
            return 1;
        default:
            break;
    }
    return Fl_Button::handle(event);
}

void FlatButton::draw() {
    const Palette& p = pal();
    Fl_Color background = p.card_hover;
    Fl_Color foreground = p.text;
    switch (kind_) {
        case ButtonKind::Primary:
            background = p.accent_dark;
            foreground = p.on_accent;
            break;
        case ButtonKind::Danger:
            background = fl_rgb_color(0xC6, 0x28, 0x28);
            foreground = p.on_accent;
            break;
        case ButtonKind::Ghost:
            background = p.card;
            break;
        case ButtonKind::Secondary:
            break;
    }
    if (!active()) {
        background = mix(background, p.window, 0.6f);
        foreground = p.dim;
    } else if (value() || (Fl::pushed() == this)) {
        background = mix(background, p.window, 0.25f);
    } else if (hover_) {
        background = mix(background, fl_rgb_color(255, 255, 255), 0.12f);
    }
    fl_color(backdrop_color(this));
    fl_rectf(x(), y(), w(), h());
    fl_color(background);
    fl_rounded_rectf(x(), y(), w(), h(), kRadius);
    if (kind_ == ButtonKind::Secondary || kind_ == ButtonKind::Ghost) {
        fl_color(p.border);
        fl_rounded_rect(x(), y(), w(), h(), kRadius);
    }
    fl_font(font_bold(), kFontSize);
    fl_color(foreground);
    fl_draw(label(), x() + 6, y(), w() - 12, h(), FL_ALIGN_CENTER | FL_ALIGN_CLIP);
    if (Fl::focus() == this) draw_focus_ring(x(), y(), w(), h());
}

NavButton::NavButton(const char* label) : Fl_Button(0, 0, 180, 40, nullptr) {
    copy_label(label);
    box(FL_NO_BOX);
    type(FL_RADIO_BUTTON);
    visible_focus(1);
}

int NavButton::handle(int event) {
    if (event == FL_ENTER) {
        hover_ = true;
        redraw();
        return 1;
    }
    if (event == FL_LEAVE) {
        hover_ = false;
        redraw();
        return 1;
    }
    return Fl_Button::handle(event);
}

void NavButton::draw() {
    const Palette& p = pal();
    fl_color(p.sidebar);
    fl_rectf(x(), y(), w(), h());
    if (value()) {
        fl_color(mix(p.sidebar, p.accent, 0.14f));
        fl_rectf(x(), y(), w(), h());
        fl_color(p.accent);
        fl_rectf(x(), y(), 4, h());
    } else if (hover_) {
        fl_color(mix(p.sidebar, p.card_hover, 0.8f));
        fl_rectf(x(), y(), w(), h());
    }
    fl_font(value() ? font_bold() : font_regular(), kFontSize + 1);
    fl_color(value() ? p.text : p.dim);
    fl_draw(label(), x() + 22, y(), w() - 26, h(), FL_ALIGN_LEFT | FL_ALIGN_INSIDE | FL_ALIGN_CLIP);
    if (Fl::focus() == this) draw_focus_ring(x(), y(), w(), h());
}

SegmentedToggle::SegmentedToggle(std::vector<std::string> labels) : Fl_Widget(0, 0, 200, 32), labels_(std::move(labels)) {
    visible_focus(1);
}

int SegmentedToggle::index_at(int px) const {
    if (labels_.empty() || w() <= 0) return -1;
    const int index = (px - x()) * static_cast<int>(labels_.size()) / w();
    return std::clamp(index, 0, static_cast<int>(labels_.size()) - 1);
}

void SegmentedToggle::selected(int index, bool notify) {
    if (index < 0 || index >= static_cast<int>(labels_.size()) || index == selected_) return;
    selected_ = index;
    redraw();
    if (notify) do_callback();
}

int SegmentedToggle::handle(int event) {
    switch (event) {
        case FL_ENTER:
        case FL_MOVE:
            hover_ = index_at(Fl::event_x());
            redraw();
            return 1;
        case FL_LEAVE:
            hover_ = -1;
            redraw();
            return 1;
        case FL_PUSH:
            if (Fl::visible_focus()) Fl::focus(this);
            return 1;
        case FL_RELEASE:
            selected(index_at(Fl::event_x()), true);
            return 1;
        case FL_FOCUS:
        case FL_UNFOCUS:
            redraw();
            return 1;
        case FL_KEYBOARD:
            if (Fl::event_key() == FL_Left) {
                selected(selected_ - 1, true);
                return 1;
            }
            if (Fl::event_key() == FL_Right) {
                selected(selected_ + 1, true);
                return 1;
            }
            return 0;
        default:
            return Fl_Widget::handle(event);
    }
}

void SegmentedToggle::draw() {
    const Palette& p = pal();
    fl_color(backdrop_color(this));
    fl_rectf(x(), y(), w(), h());
    fl_color(p.input);
    fl_rounded_rectf(x(), y(), w(), h(), kRadius);
    fl_color(p.border);
    fl_rounded_rect(x(), y(), w(), h(), kRadius);
    const int count = static_cast<int>(labels_.size());
    if (count == 0) return;
    const int segment = w() / count;
    for (int i = 0; i < count; ++i) {
        const int sx = x() + i * segment;
        const int sw = i == count - 1 ? w() - i * segment : segment;
        if (i == selected_) {
            fl_color(p.accent_dark);
            fl_rounded_rectf(sx + 2, y() + 2, sw - 4, h() - 4, kRadius);
        } else if (i == hover_) {
            fl_color(p.card_hover);
            fl_rounded_rectf(sx + 2, y() + 2, sw - 4, h() - 4, kRadius);
        }
        fl_font(i == selected_ ? font_bold() : font_regular(), kFontSize);
        fl_color(i == selected_ ? p.on_accent : p.text);
        const std::string label = shorten_to_width(labels_[static_cast<size_t>(i)], sw - 12, Ellipsis::End);
        fl_draw(label.c_str(), sx, y(), sw, h(), FL_ALIGN_CENTER | FL_ALIGN_CLIP);
    }
    if (Fl::focus() == this) draw_focus_ring(x(), y(), w(), h());
}

TextLabel::TextLabel(const std::string& text, Fl_Color color, int size, bool bold, Fl_Align alignment)
    : Fl_Box(0, 0, 100, 22, nullptr), text_(text) {
    box(FL_NO_BOX);
    labelcolor(color);
    labelfont(bold ? font_bold() : font_regular());
    labelsize(size);
    align(alignment | FL_ALIGN_INSIDE | FL_ALIGN_CLIP);
    copy_label(text.c_str());
}

void TextLabel::set(const std::string& text) {
    if (text == text_) return;
    text_ = text;
    copy_label(text_.c_str());
    redraw_label();
}

void TextLabel::enable_wrap() {
    wrap_ = true;
    align((align() & ~FL_ALIGN_CLIP) | FL_ALIGN_WRAP | FL_ALIGN_TOP);
}

std::string shorten_to_width(const std::string& text, int max_width, Ellipsis where) {
    if (static_cast<int>(fl_width(text.c_str())) <= max_width) return text;
    std::vector<size_t> starts;
    for (size_t i = 0; i < text.size(); ++i)
        if ((static_cast<unsigned char>(text[i]) & 0xC0) != 0x80) starts.push_back(i);
    const std::string dots = "...";
    auto build = [&](size_t keep) {
        const size_t head = where == Ellipsis::End ? keep : (keep + 1) / 2;
        const size_t tail = where == Ellipsis::End ? 0 : keep / 2;
        const size_t head_end = head < starts.size() ? starts[head] : text.size();
        const size_t tail_begin = tail == 0 ? text.size() : starts[starts.size() - tail];
        return text.substr(0, head_end) + dots + text.substr(tail_begin);
    };
    size_t low = 0;
    size_t high = starts.size();
    while (low < high) {
        const size_t mid = (low + high + 1) / 2;
        if (static_cast<int>(fl_width(build(mid).c_str())) <= max_width) low = mid;
        else high = mid - 1;
    }
    return build(low);
}

void TextLabel::draw() {
    if (wrap_ || w() <= 8 || text_.empty()) {
        Fl_Box::draw();
        return;
    }
    fl_font(labelfont(), labelsize());
    if (static_cast<int>(fl_width(text_.c_str())) <= w()) {
        Fl_Box::draw();
        return;
    }
    const std::string shown = shorten_to_width(text_, w(), ellipsis_);
    fl_color(active_r() ? labelcolor() : fl_inactive(labelcolor()));
    fl_draw(shown.c_str(), x(), y(), w(), h(), (align() & (FL_ALIGN_LEFT | FL_ALIGN_RIGHT)) | FL_ALIGN_CLIP, nullptr, 0);
}

void TextLabel::set(const std::string& text, Fl_Color color) {
    if (color != labelcolor()) {
        labelcolor(color);
        redraw_label();
    }
    set(text);
}

StatCard::StatCard(const std::string& title) : Fl_Widget(0, 0, 200, 92), title_(title), value_color_(pal().text) {}

void StatCard::set(const std::string& value, const std::string& sub, Fl_Color value_color) {
    const Fl_Color color = value_color ? value_color : pal().text;
    if (value == value_ && sub == sub_ && color == value_color_) return;
    value_ = value;
    sub_ = sub;
    value_color_ = color;
    redraw();
}

int StatCard::layout_to(int px, int py, int pw) {
    resize(px, py, pw, 92);
    return h();
}

void StatCard::draw() {
    const Palette& p = pal();
    fl_color(p.window);
    fl_rectf(x(), y(), w(), h());
    fl_color(p.card);
    fl_rounded_rectf(x(), y(), w(), h(), kRadius);
    fl_color(p.border);
    fl_rounded_rect(x(), y(), w(), h(), kRadius);
    fl_font(font_regular(), kFontSmall + 1);
    fl_color(p.dim);
    fl_draw(title_.c_str(), x() + 14, y() + 8, w() - 28, 18, FL_ALIGN_LEFT | FL_ALIGN_CLIP);
    fl_font(font_mono(), kFontBig - 4);
    fl_color(value_color_);
    fl_draw(value_.c_str(), x() + 14, y() + 28, w() - 28, 34, FL_ALIGN_LEFT | FL_ALIGN_CLIP);
    fl_font(font_regular(), kFontSmall);
    fl_color(p.dim);
    fl_draw(sub_.c_str(), x() + 14, y() + 64, w() - 28, 20, FL_ALIGN_LEFT | FL_ALIGN_CLIP);
}

ProgressBar::ProgressBar() : Fl_Widget(0, 0, 200, 14) {}

void ProgressBar::fraction(double value) {
    const double clamped = std::clamp(value, 0.0, 1.0);
    if (std::fabs(clamped - fraction_) < 0.0005) return;
    fraction_ = clamped;
    redraw();
}

void ProgressBar::draw() {
    const Palette& p = pal();
    fl_color(backdrop_color(this));
    fl_rectf(x(), y(), w(), h());
    fl_color(p.input);
    fl_rectf(x(), y(), w(), h());
    const int filled = static_cast<int>((w() - 2) * fraction_);
    if (filled > 0) {
        fl_color(p.accent_dark);
        fl_rectf(x() + 1, y() + 1, filled, h() - 2);
    }
    fl_color(p.border);
    fl_rect(x(), y(), w(), h());
}

LineChart::LineChart() : Fl_Widget(0, 0, 400, 200), color_(pal().accent) {}

void LineChart::set_series(const std::vector<HistoryPoint>& points, Fl_Color color) {
    points_ = points;
    color_ = color;
    redraw();
}

void LineChart::clear() {
    if (points_.empty()) return;
    points_.clear();
    redraw();
}

void LineChart::set_title(const std::string& title) {
    if (title == title_) return;
    title_ = title;
    redraw();
}

void LineChart::draw() {
    const Palette& p = pal();
    fl_color(p.window);
    fl_rectf(x(), y(), w(), h());
    fl_color(p.input);
    fl_rounded_rectf(x(), y(), w(), h(), kRadius);
    fl_color(p.border);
    fl_rounded_rect(x(), y(), w(), h(), kRadius);

    const int left = 78;
    const int right = 14;
    const int top = 40;
    const int bottom = 26;
    const int px = x() + left;
    const int py = y() + top;
    const int pw = std::max(10, w() - left - right);
    const int ph = std::max(10, h() - top - bottom);

    fl_font(font_bold(), kFontSmall + 1);
    fl_color(p.text);
    fl_draw(title_.c_str(), x() + 14, y() + 6, w() - 28, 20, FL_ALIGN_LEFT | FL_ALIGN_CLIP);

    double max_value = 0.0;
    for (const auto& point : points_) max_value = std::max(max_value, point.hps);
    if (max_value <= 0.0) max_value = 1.0;
    const double magnitude = std::pow(10.0, std::floor(std::log10(max_value)));
    const double steps[] = {1.0, 1.5, 2.0, 2.5, 3.0, 4.0, 5.0, 7.5, 10.0};
    double scale_max = magnitude * 10.0;
    for (double step : steps) {
        if (magnitude * step >= max_value * 1.05) {
            scale_max = magnitude * step;
            break;
        }
    }

    fl_font(font_regular(), kFontSmall);
    for (int i = 0; i <= 4; ++i) {
        const int gy = py + ph - ph * i / 4;
        fl_color(p.grid);
        fl_line(px, gy, px + pw, gy);
        if (points_.size() < 2) continue;
        fl_color(p.dim);
        fl_draw(floppa::gui::format_hashrate(scale_max * i / 4.0).c_str(), x() + 6, gy - 8, left - 10, 16, FL_ALIGN_RIGHT | FL_ALIGN_CLIP);
    }

    if (points_.size() < 2) {
        fl_font(font_regular(), kFontSize);
        fl_color(p.dim);
        fl_draw(points_.empty() ? "No data yet" : "Collecting data...", px, py, pw, ph, FL_ALIGN_CENTER);
        return;
    }

    const double t0 = points_.front().seconds;
    const double span = std::max(1.0, points_.back().seconds - t0);
    const size_t step = std::max<size_t>(1, points_.size() / static_cast<size_t>(pw));
    std::vector<std::pair<int, int>> coords;
    coords.reserve(points_.size() / step + 2);
    for (size_t i = 0; i < points_.size(); i += step) {
        const int cx = px + static_cast<int>((points_[i].seconds - t0) / span * (pw - 1));
        const int cy = py + ph - static_cast<int>(std::min(1.0, points_[i].hps / scale_max) * (ph - 1));
        coords.emplace_back(cx, cy);
    }
    {
        const auto& last = points_.back();
        coords.emplace_back(px + pw - 1, py + ph - static_cast<int>(std::min(1.0, last.hps / scale_max) * (ph - 1)));
    }

    fl_color(mix(p.input, color_, 0.22f));
    fl_begin_complex_polygon();
    fl_vertex(coords.front().first, py + ph);
    for (const auto& c : coords) fl_vertex(c.first, c.second);
    fl_vertex(coords.back().first, py + ph);
    fl_end_complex_polygon();

    fl_color(color_);
    fl_line_style(FL_SOLID, 2);
    fl_begin_line();
    for (const auto& c : coords) fl_vertex(c.first, c.second);
    fl_end_line();
    fl_line_style(0);

    fl_font(font_regular(), kFontSmall);
    fl_color(p.dim);
    const std::string start_label = span >= 3600 ? "-" + format_fixed(span / 3600.0, 1) + " h"
                                    : (span >= 90 ? "-" + format_fixed(span / 60.0, span < 600 ? 1 : 0) + " min" : "-" + format_fixed(span, 0) + " s");
    fl_draw(start_label.c_str(), px, py + ph + 4, 120, 18, FL_ALIGN_LEFT);
    fl_draw("now", px + pw - 60, py + ph + 4, 60, 18, FL_ALIGN_RIGHT);
}

Cell fixed(Fl_Widget* widget, int width) {
    Cell cell;
    cell.widget = widget;
    cell.fixed = width;
    return cell;
}

Cell flex(Fl_Widget* widget, float weight) {
    Cell cell;
    cell.widget = widget;
    cell.weight = weight;
    return cell;
}

Card::Card(const std::string& title) : Fl_Group(0, 0, 400, 100), title_(title) {
    box(FL_NO_BOX);
    resizable(nullptr);
    end();
}

size_t Card::add_row(std::vector<Cell> cells, int height) {
    Row row;
    row.height = height;
    for (auto& cell : cells)
        if (cell.widget) add(cell.widget);
    row.cells = std::move(cells);
    rows_.push_back(std::move(row));
    return rows_.size() - 1;
}

void Card::set_row_visible(size_t row, bool visible) {
    if (row < rows_.size()) rows_[row].visible = visible;
}

void Card::set_widget_hidden(Fl_Widget* widget, bool hidden) {
    const auto it = std::find(hidden_widgets_.begin(), hidden_widgets_.end(), widget);
    if (hidden && it == hidden_widgets_.end()) hidden_widgets_.push_back(widget);
    if (!hidden && it != hidden_widgets_.end()) hidden_widgets_.erase(it);
}

void Card::set_collapsible(bool value) { collapsible_ = value; }

void Card::set_collapsed(bool value) {
    if (collapsed_ == value) return;
    collapsed_ = value;
    if (on_resize_) on_resize_();
}

void Card::set_title(const std::string& title) {
    title_ = title;
    redraw();
}

int Card::layout_to(int px, int py, int pw) {
    const int pad = 16;
    const int gap = 8;
    const int title_h = title_.empty() ? 0 : 34;
    int cursor = py + pad + title_h;
    if (title_.empty()) cursor = py + pad;
    for (auto& row : rows_) {
        const bool show = row.visible && !collapsed_;
        if (!show) {
            for (auto& cell : row.cells)
                if (cell.widget && cell.widget->visible()) cell.widget->hide();
            continue;
        }
        int fixed_total = 0;
        float weight_total = 0.0f;
        int count = 0;
        const auto is_hidden = [this](const Cell& cell) {
            return std::find(hidden_widgets_.begin(), hidden_widgets_.end(), cell.widget) != hidden_widgets_.end();
        };
        for (const auto& cell : row.cells) {
            if (!cell.widget || is_hidden(cell)) continue;
            ++count;
            if (cell.fixed > 0) fixed_total += cell.fixed;
            else weight_total += cell.weight;
        }
        const int available = pw - 2 * pad - gap * std::max(0, count - 1) - fixed_total;
        int cx = px + pad;
        for (auto& cell : row.cells) {
            if (!cell.widget) continue;
            if (is_hidden(cell)) {
                if (cell.widget->visible()) cell.widget->hide();
                continue;
            }
            int cw = cell.fixed > 0 ? cell.fixed : (weight_total > 0 ? static_cast<int>(available * cell.weight / weight_total) : 0);
            cw = std::max(cw, 20);
            cell.widget->resize(cx, cursor, cw, row.height);
            if (!cell.widget->visible()) cell.widget->show();
            cx += cw + gap;
        }
        cursor += row.height + gap;
    }
    const int bottom = (collapsed_ || rows_.empty()) ? py + pad + title_h : cursor - gap + pad;
    const int total_h = std::max(bottom - py, pad + title_h + pad / 2);
    resize(px, py, pw, total_h);
    return total_h;
}

int Card::handle(int event) {
    if (collapsible_ && !title_.empty() && event == FL_PUSH && Fl::event_y() >= y() && Fl::event_y() < y() + 38 && Fl::event_inside(this)) {
        set_collapsed(!collapsed_);
        return 1;
    }
    return Fl_Group::handle(event);
}

void Card::draw() {
    const Palette& p = pal();
    fl_color(p.window);
    fl_rectf(x(), y(), w(), h());
    fl_color(p.card);
    fl_rounded_rectf(x(), y(), w(), h(), kRadius);
    fl_color(p.border);
    fl_rounded_rect(x(), y(), w(), h(), kRadius);
    if (!title_.empty()) {
        fl_font(font_bold(), kFontSmall + 1);
        fl_color(p.dim);
        fl_draw(title_.c_str(), x() + 16, y() + 10, w() - 60, 22, FL_ALIGN_LEFT | FL_ALIGN_CLIP);
        if (collapsible_) {
            fl_color(p.dim);
            const int cx = x() + w() - 26;
            const int cy = y() + 21;
            fl_begin_polygon();
            if (collapsed_) {
                fl_vertex(cx - 3, cy - 5);
                fl_vertex(cx + 4, cy);
                fl_vertex(cx - 3, cy + 5);
            } else {
                fl_vertex(cx - 5, cy - 3);
                fl_vertex(cx + 5, cy - 3);
                fl_vertex(cx, cy + 4);
            }
            fl_end_polygon();
        }
    }
    draw_children();
}

CardRow::CardRow(int min_child_width, int gap) : Fl_Group(0, 0, 400, 100), min_child_width_(min_child_width), gap_(gap) {
    box(FL_NO_BOX);
    resizable(nullptr);
    end();
}

void CardRow::add_item(Fl_Widget* widget) { add(widget); }

int CardRow::layout_to(int px, int py, int pw) {
    std::vector<Fl_Widget*> items;
    for (int i = 0; i < children(); ++i)
        if (child(i)->visible()) items.push_back(child(i));
    const int count = static_cast<int>(items.size());
    if (count == 0) {
        resize(px, py, pw, 0);
        return 0;
    }
    int columns = std::clamp((pw + gap_) / (min_child_width_ + gap_), 1, count);
    for (int candidate = columns; candidate > 1; --candidate) {
        if (count % candidate == 0) {
            columns = candidate;
            break;
        }
    }
    const int cell_w = (pw - gap_ * (columns - 1)) / columns;
    int cursor = py;
    int index = 0;
    while (index < count) {
        int row_h = 0;
        const int row_start = index;
        for (int c = 0; c < columns && index < count; ++c, ++index) {
            Fl_Widget* item = items[static_cast<size_t>(index)];
            if (auto* layout = dynamic_cast<ILayout*>(item)) row_h = std::max(row_h, layout->layout_to(px + c * (cell_w + gap_), cursor, cell_w));
            else {
                item->resize(px + c * (cell_w + gap_), cursor, cell_w, item->h());
                row_h = std::max(row_h, item->h());
            }
        }
        for (int i = row_start; i < index; ++i) {
            Fl_Widget* item = items[static_cast<size_t>(i)];
            if (item->h() != row_h) item->resize(item->x(), item->y(), item->w(), row_h);
        }
        cursor += row_h + gap_;
    }
    const int total = cursor - gap_ - py;
    resize(px, py, pw, total);
    return total;
}

Stack::Stack() : Fl_Group(0, 0, 400, 100) {
    box(FL_NO_BOX);
    resizable(nullptr);
    end();
}

void Stack::add_item(Fl_Widget* widget) { add(widget); }

int Stack::layout_to(int px, int py, int pw, int gap) {
    int cursor = py;
    for (int i = 0; i < children(); ++i) {
        Fl_Widget* item = child(i);
        if (!item->visible()) continue;
        int item_h = 0;
        if (auto* layout = dynamic_cast<ILayout*>(item)) item_h = layout->layout_to(px, cursor, pw);
        else {
            item->resize(px, cursor, pw, item->h());
            item_h = item->h();
        }
        cursor += item_h + gap;
    }
    const int total = std::max(0, cursor - gap - py);
    resize(px, py, pw, total);
    return total;
}

ScrollPage::ScrollPage() : Fl_Group(0, 0, 600, 400) {
    box(FL_NO_BOX);
    stack_ = new Stack();
    add(stack_);
    bar_ = new Fl_Scrollbar(0, 0, 12, 100);
    bar_->type(FL_VERTICAL);
    bar_->linesize(24);
    bar_->callback([](Fl_Widget*, void* data) {
        auto* page = static_cast<ScrollPage*>(data);
        page->relayout();
        page->redraw();
    }, this);
    add(bar_);
    resizable(nullptr);
    end();
}

void ScrollPage::add_item(Fl_Widget* widget) { stack_->add_item(widget); }

void ScrollPage::scroll_to_top() {
    bar_->value(0);
    relayout();
}

void ScrollPage::relayout() {
    const int viewport_h = h();
    const int bar_w = 12;
    bar_->resize(x() + w() - bar_w, y(), bar_w, h());
    const int content_w = std::max(200, w() - 2 * margin_ - bar_w);
    content_h_ = stack_->layout_to(x() + margin_, y() + margin_, content_w, gap_) + 2 * margin_;
    const bool need_bar = content_h_ > viewport_h;
    if (need_bar) {
        const int range = content_h_ - viewport_h;
        int offset = std::clamp(static_cast<int>(bar_->value()), 0, range);
        bar_->scrollvalue(offset, viewport_h, 0, content_h_);
        bar_->show();
        stack_->layout_to(x() + margin_, y() + margin_ - offset, content_w, gap_);
    } else {
        bar_->scrollvalue(0, viewport_h, 0, std::max(content_h_, viewport_h));
        bar_->hide();
    }
}

void ScrollPage::resize(int nx, int ny, int nw, int nh) {
    Fl_Group::resize(nx, ny, nw, nh);
    relayout();
}

int ScrollPage::handle(int event) {
    if (event == FL_MOUSEWHEEL && bar_->visible()) {
        const int delta = Fl::event_dy() * 48;
        const int range = std::max(0, content_h_ - h());
        const int next = std::clamp(static_cast<int>(bar_->value()) + delta, 0, range);
        bar_->value(next);
        relayout();
        redraw();
        return 1;
    }
    return Fl_Group::handle(event);
}

void ScrollPage::draw() {
    fl_color(pal().window);
    fl_rectf(x(), y(), w(), h());
    fl_push_clip(x(), y(), w(), h());
    draw_child(*stack_);
    fl_pop_clip();
    if (bar_->visible()) draw_child(*bar_);
}

MessageBar::MessageBar() : Fl_Group(0, 0, 600, 40) {
    box(FL_NO_BOX);
    label_ = new TextLabel("", pal().text, kFontSize, false);
    label_->enable_wrap();
    add(label_);
    action_button_ = new FlatButton("", ButtonKind::Secondary);
    add(action_button_);
    close_button_ = new FlatButton("x", ButtonKind::Ghost);
    close_button_->callback([](Fl_Widget*, void* data) { static_cast<MessageBar*>(data)->clear(); }, this);
    add(close_button_);
    action_button_->callback([](Fl_Widget*, void* data) {
        auto* bar = static_cast<MessageBar*>(data);
        if (bar->action_) bar->action_();
    }, this);
    resizable(nullptr);
    end();
    hide();
}

void MessageBar::show_message(Kind kind, const std::string& text, const std::string& action_label, std::function<void()> action) {
    kind_ = kind;
    visible_message_ = true;
    action_ = std::move(action);
    label_->set(text);
    if (action_label.empty() || !action_) {
        action_button_->hide();
    } else {
        action_button_->copy_label(action_label.c_str());
        action_button_->show();
    }
    show();
    resize(x(), y(), w(), h());
    if (parent()) parent()->redraw();
}

void MessageBar::clear() {
    if (!visible_message_) return;
    visible_message_ = false;
    hide();
    if (window()) window()->redraw();
    do_callback();
}

int MessageBar::preferred_height() const {
    if (!visible_message_) return 0;
    const int close_w = 34;
    const int action_w = action_button_->visible() ? 150 : 0;
    const int available = std::max(100, width_hint_ - close_w - action_w - 50);
    fl_font(font_regular(), kFontSize);
    int measured_w = available;
    int measured_h = 0;
    fl_measure(label_->text().c_str(), measured_w, measured_h, 0);
    return std::max(40, measured_h + 20);
}

void MessageBar::resize(int nx, int ny, int nw, int nh) {
    Fl_Group::resize(nx, ny, nw, nh);
    width_hint_ = nw;
    const int close_w = 34;
    const int action_w = action_button_->visible() ? 150 : 0;
    close_button_->resize(nx + nw - close_w - 8, ny + (nh - 30) / 2, close_w, 30);
    action_button_->resize(nx + nw - close_w - 16 - action_w, ny + (nh - 30) / 2, action_w, 30);
    label_->resize(nx + 20, ny + 8, nw - close_w - action_w - 50, nh - 12);
}

void MessageBar::draw() {
    if (!visible_message_) return;
    const Palette& p = pal();
    Fl_Color accent = p.accent;
    switch (kind_) {
        case Kind::Info: accent = p.accent; break;
        case Kind::Good: accent = p.good; break;
        case Kind::Warning: accent = p.warn; break;
        case Kind::Error: accent = p.bad; break;
    }
    fl_color(p.window);
    fl_rectf(x(), y(), w(), h());
    fl_color(mix(p.card, accent, 0.16f));
    fl_rounded_rectf(x(), y() + 2, w(), h() - 4, kRadius);
    fl_color(accent);
    fl_rectf(x(), y() + 2, 4, h() - 4);
    draw_children();
}

void style_input(Fl_Widget* input) {
    const Palette& p = pal();
    input->color(p.input);
    input->labelcolor(p.text);
    if (auto* base = dynamic_cast<Fl_Input_*>(input)) {
        base->textcolor(p.text);
        base->textfont(font_regular());
        base->textsize(kFontSize);
        base->cursor_color(p.accent);
    }
}

void set_tip(Fl_Widget* widget, const std::string& text) { widget->copy_tooltip(text.c_str()); }

void set_if_changed(Fl_Box* box, std::string& cache, const std::string& value) {
    if (cache == value) return;
    cache = value;
    box->copy_label(cache.c_str());
    box->redraw_label();
    box->redraw();
}

std::string seconds_ago_text(double seconds) {
    if (seconds < 0) return "N/A";
    const long long total = static_cast<long long>(seconds);
    if (total < 5) return "just now";
    if (total < 60) return std::to_string(total) + " s ago";
    if (total < 3600) return std::to_string(total / 60) + " min ago";
    return std::to_string(total / 3600) + " h " + std::to_string((total % 3600) / 60) + " min ago";
}

}
