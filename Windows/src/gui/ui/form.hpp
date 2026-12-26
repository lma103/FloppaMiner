#pragma once

#include <FL/Fl_Check_Button.H>
#include <FL/Fl_Choice.H>
#include <FL/Fl_Input.H>
#include <FL/Fl_Slider.H>

#include <string>

#include "ui/widgets.hpp"

namespace floppa::gui::ui {

inline std::string menu_escape(const std::string& text) {
    std::string out;
    for (char c : text) {
        if (c == '/') out += "\\/";
        else if (c == '&') out += "&&";
        else out.push_back(c);
    }
    return out;
}

inline int choice_add(Fl_Choice* choice, const std::string& label, bool inactive = false) {
    return choice->add(menu_escape(label).c_str(), 0, nullptr, nullptr, inactive ? FL_MENU_INACTIVE : 0);
}

inline std::string host_of(const std::string& url) {
    const auto scheme = url.find("://");
    return scheme == std::string::npos ? url : url.substr(scheme + 3);
}

inline std::string intensity_text(int value) {
    const char* word = value <= 40 ? "Light" : (value <= 70 ? "Moderate" : (value <= 90 ? "Balanced" : "Maximum"));
    return std::to_string(value) + " %   " + word;
}

inline Fl_Input* new_input(const std::string& tip) {
    auto* input = make<Fl_Input>(0, 0, 100, 28);
    style_input(input);
    input->when(FL_WHEN_CHANGED);
    if (!tip.empty()) set_tip(input, tip);
    return input;
}

inline Fl_Choice* new_choice(const std::string& tip) {
    const Palette& p = pal();
    auto* choice = make<Fl_Choice>(0, 0, 100, 28);
    choice->color(p.input);
    choice->textcolor(p.text);
    choice->textfont(font_regular());
    choice->textsize(kFontSize);
    choice->labelcolor(p.text);
    if (!tip.empty()) set_tip(choice, tip);
    return choice;
}

inline Fl_Check_Button* new_check(const std::string& label, const std::string& tip) {
    auto* check = make<Fl_Check_Button>(0, 0, 100, 28);
    check->copy_label(label.c_str());
    check->labelcolor(pal().text);
    check->labelfont(font_regular());
    check->labelsize(kFontSize);
    if (!tip.empty()) set_tip(check, tip);
    return check;
}

inline Fl_Slider* new_slider(const std::string& tip) {
    const Palette& p = pal();
    auto* slider = make<Fl_Slider>(0, 0, 100, 24);
    slider->type(FL_HOR_NICE_SLIDER);
    slider->bounds(1, 100);
    slider->step(1);
    slider->value(80);
    slider->color(p.input);
    slider->selection_color(p.accent);
    slider->slider_size(0.08f);
    slider->when(FL_WHEN_CHANGED);
    set_tip(slider, tip);
    return slider;
}

inline TextLabel* row_label(const std::string& text, const std::string& tip = {}) {
    auto* label = make<TextLabel>(text, pal().dim, kFontSize);
    if (!tip.empty()) set_tip(label, tip);
    return label;
}

inline TextLabel* note_label(const std::string& text = {}) { return make<TextLabel>(text, pal().dim, kFontSmall + 1); }

}
