#include "ui/theme.hpp"

#include <FL/Fl_Tooltip.H>
#include <FL/fl_draw.H>

namespace floppa::gui::ui {
namespace {

Fl_Color rgb(unsigned hex) {
    return fl_rgb_color(static_cast<uchar>((hex >> 16) & 0xff), static_cast<uchar>((hex >> 8) & 0xff), static_cast<uchar>(hex & 0xff));
}

Palette make_palette() {
    Palette p;
    p.window = rgb(0x000000);
    p.sidebar = rgb(0x080808);
    p.card = rgb(0x101010);
    p.card_hover = rgb(0x1E1E1E);
    p.border = rgb(0x2A2A2A);
    p.input = rgb(0x141414);
    p.text = rgb(0xE8E8E8);
    p.dim = rgb(0x9A9A9A);
    p.accent = rgb(0x4CAF50);
    p.accent_dark = rgb(0x1E7D34);
    p.on_accent = rgb(0xFFFFFF);
    p.good = rgb(0x66BB6A);
    p.warn = rgb(0xFFB300);
    p.bad = rgb(0xEF5350);
    p.grid = rgb(0x1C1C1C);
    p.chart_fill = rgb(0x0F2A16);
    return p;
}

Fl_Font g_regular = FL_HELVETICA;
Fl_Font g_bold = FL_HELVETICA_BOLD;
Fl_Font g_mono = FL_COURIER;

}

const Palette& pal() {
    static const Palette palette = make_palette();
    return palette;
}

Fl_Font font_regular() { return g_regular; }
Fl_Font font_bold() { return g_bold; }
Fl_Font font_mono() { return g_mono; }

Fl_Color mix(Fl_Color a, Fl_Color b, float t) {
    uchar ar, ag, ab, br, bg, bb;
    Fl::get_color(a, ar, ag, ab);
    Fl::get_color(b, br, bg, bb);
    const auto lerp = [t](uchar x, uchar y) { return static_cast<uchar>(x + (y - x) * t); };
    return fl_rgb_color(lerp(ar, br), lerp(ag, bg), lerp(ab, bb));
}

void init_theme() {
    const Palette& p = pal();
    Fl::scheme("gtk+");
    uchar r, g, b;
    Fl::get_color(p.card, r, g, b);
    Fl::background(r, g, b);
    Fl::get_color(p.input, r, g, b);
    Fl::background2(r, g, b);
    Fl::get_color(p.text, r, g, b);
    Fl::foreground(r, g, b);
    Fl::set_color(FL_SELECTION_COLOR, 0x2E, 0x7D, 0x32);
    Fl::set_color(FL_INACTIVE_COLOR, 0x5A, 0x5A, 0x5A);

#if defined(_WIN32)
    Fl::set_font(FL_FREE_FONT, "Segoe UI");
    Fl::set_font(static_cast<Fl_Font>(FL_FREE_FONT + 1), "Segoe UI Semibold");
    Fl::set_font(static_cast<Fl_Font>(FL_FREE_FONT + 2), "Consolas");
#else
    Fl::set_font(FL_FREE_FONT, "Sans");
    Fl::set_font(static_cast<Fl_Font>(FL_FREE_FONT + 1), "Sans Bold");
    Fl::set_font(static_cast<Fl_Font>(FL_FREE_FONT + 2), "Monospace");
#endif
    g_regular = FL_FREE_FONT;
    g_bold = static_cast<Fl_Font>(FL_FREE_FONT + 1);
    g_mono = static_cast<Fl_Font>(FL_FREE_FONT + 2);

    FL_NORMAL_SIZE = kFontSize;
    Fl_Tooltip::font(g_regular);
    Fl_Tooltip::size(kFontSmall + 1);
    Fl_Tooltip::color(p.card_hover);
    Fl_Tooltip::textcolor(p.text);
    Fl_Tooltip::delay(0.5f);
    Fl_Tooltip::enable();
}

}
