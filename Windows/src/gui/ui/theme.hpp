#pragma once

#include <FL/Enumerations.H>
#include <FL/Fl.H>

namespace floppa::gui::ui {

struct Palette {
    Fl_Color window;
    Fl_Color sidebar;
    Fl_Color card;
    Fl_Color card_hover;
    Fl_Color border;
    Fl_Color input;
    Fl_Color text;
    Fl_Color dim;
    Fl_Color accent;
    Fl_Color accent_dark;
    Fl_Color on_accent;
    Fl_Color good;
    Fl_Color warn;
    Fl_Color bad;
    Fl_Color grid;
    Fl_Color chart_fill;
};

const Palette& pal();
void init_theme();

Fl_Font font_regular();
Fl_Font font_bold();
Fl_Font font_mono();

constexpr int kFontSize = 14;
constexpr int kFontSmall = 12;
constexpr int kFontTitle = 20;
constexpr int kFontBig = 26;

Fl_Color mix(Fl_Color a, Fl_Color b, float t);

}
