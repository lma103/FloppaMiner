#include "ui/dialogs.hpp"

#include <FL/Fl.H>
#include <FL/Fl_Double_Window.H>
#include <FL/Fl_Input.H>
#include <FL/fl_draw.H>

#include <algorithm>
#include <functional>

#include "ui/theme.hpp"
#include "ui/widgets.hpp"

namespace floppa::gui::ui {
namespace {

class DialogWindow : public Fl_Double_Window {
public:
    DialogWindow(int w, int h, const std::string& title) : Fl_Double_Window(w, h) {
        copy_label(title.c_str());
        color(pal().window);
        set_modal();
        result = -1;
    }

    int handle(int event) override {
        if (event == FL_SHORTCUT && Fl::event_key() == FL_Escape) {
            finish(escape_result);
            return 1;
        }
        return Fl_Double_Window::handle(event);
    }

    void finish(int value) {
        result = value;
        hide();
    }

    void run(Fl_Widget* focus = nullptr) {
        show();
        if (focus) Fl::focus(focus);
        while (shown()) Fl::wait();
    }

    int result = -1;
    int escape_result = -1;
};

struct Spec {
    DialogWindow* window;
    int value;
};

FlatButton* add_button(DialogWindow* window, const std::string& label, ButtonKind kind, int x, int y, int w, int value) {
    auto* button = make<FlatButton>(label.c_str(), kind);
    button->resize(x, y, w, 36);
    auto* spec = new Spec{window, value};
    button->callback([](Fl_Widget*, void* data) {
        auto* s = static_cast<Spec*>(data);
        s->window->finish(s->value);
    }, spec);
    window->add(button);
    return button;
}

int text_height(const std::string& text, int width, int size) {
    fl_font(font_regular(), size);
    int w = width;
    int h = 0;
    fl_measure(text.c_str(), w, h, 0);
    return h;
}

}

CloseChoice show_close_dialog(bool background_supported, const std::string& background_note) {
    const int width = 560;
    const std::string question = "Mining is currently running. What would you like to do?";
    const int note_h = std::max(20, text_height(background_note, width - 56, kFontSmall + 1));
    const int height = 40 + 34 + 16 + (background_note.empty() ? 0 : note_h + 10) + 28 + 36 + 28;
    DialogWindow window(width, height, "FloppaMiner");
    window.begin();
    auto* title = make<TextLabel>(question, pal().text, kFontSize + 2, true);
    title->resize(28, 24, width - 56, 28);
    window.add(title);
    int y = 62;
    if (!background_note.empty()) {
        auto* note = make<Fl_Box>(28, y, width - 56, note_h);
        note->box(FL_NO_BOX);
        note->labelcolor(background_supported ? pal().dim : pal().warn);
        note->labelfont(font_regular());
        note->labelsize(kFontSmall + 1);
        note->align(FL_ALIGN_LEFT | FL_ALIGN_TOP | FL_ALIGN_INSIDE | FL_ALIGN_WRAP);
        note->copy_label(background_note.c_str());
        window.add(note);
        y += note_h + 10;
    }
    y += 16;
    const int gap = 10;
    const int bw1 = 188;
    const int bw2 = 188;
    const int bw3 = 110;
    const int total = bw1 + bw2 + bw3 + 2 * gap;
    int x = (width - total) / 2;
    add_button(&window, "Stop Mining & Exit", ButtonKind::Danger, x, y, bw1, 0);
    x += bw1 + gap;
    auto* background = add_button(&window, "Continue in Background", ButtonKind::Primary, x, y, bw2, 1);
    if (!background_supported) background->deactivate();
    x += bw2 + gap;
    FlatButton* cancel = add_button(&window, "Cancel", ButtonKind::Secondary, x, y, bw3, 2);
    window.end();
    window.escape_result = 2;
    window.run(cancel);
    switch (window.result) {
        case 0: return CloseChoice::StopAndExit;
        case 1: return CloseChoice::ContinueInBackground;
        default: return CloseChoice::Cancel;
    }
}

bool show_confirm_dialog(const std::string& title, const std::string& message, const std::string& confirm_label, bool danger) {
    const int width = 480;
    const int body_h = std::max(22, text_height(message, width - 56, kFontSize));
    const int height = 28 + 26 + 10 + body_h + 22 + 36 + 24;
    DialogWindow window(width, height, title);
    window.begin();
    auto* heading = make<TextLabel>(title, pal().text, kFontSize + 2, true);
    heading->resize(28, 24, width - 56, 26);
    window.add(heading);
    auto* body = make<Fl_Box>(28, 58, width - 56, body_h);
    body->box(FL_NO_BOX);
    body->labelcolor(pal().dim);
    body->labelfont(font_regular());
    body->labelsize(kFontSize);
    body->align(FL_ALIGN_LEFT | FL_ALIGN_TOP | FL_ALIGN_INSIDE | FL_ALIGN_WRAP);
    body->copy_label(message.c_str());
    window.add(body);
    const int y = 58 + body_h + 22;
    add_button(&window, confirm_label, danger ? ButtonKind::Danger : ButtonKind::Primary, width - 28 - 110 - 10 - 150, y, 150, 1);
    FlatButton* cancel = add_button(&window, "Cancel", ButtonKind::Secondary, width - 28 - 110, y, 110, 0);
    window.end();
    window.escape_result = 0;
    window.run(danger ? cancel : nullptr);
    return window.result == 1;
}

bool show_prompt_dialog(const std::string& title, const std::string& prompt, const std::string& initial, std::string& out) {
    const int width = 460;
    const int height = 190;
    DialogWindow window(width, height, title);
    window.begin();
    auto* heading = make<TextLabel>(title, pal().text, kFontSize + 2, true);
    heading->resize(28, 22, width - 56, 26);
    window.add(heading);
    auto* label = make<TextLabel>(prompt, pal().dim, kFontSize);
    label->resize(28, 54, width - 56, 22);
    window.add(label);
    auto* input = make<Fl_Input>(28, 82, width - 56, 30);
    style_input(input);
    input->value(initial.c_str());
    input->maximum_size(60);
    window.add(input);
    auto* ok = add_button(&window, "OK", ButtonKind::Primary, width - 28 - 110 - 10 - 110, 130, 110, 1);
    add_button(&window, "Cancel", ButtonKind::Secondary, width - 28 - 110, 130, 110, 0);
    window.end();
    window.escape_result = 0;
    window.show();
    Fl::focus(input);
    input->insert_position(0, static_cast<int>(initial.size()));
    while (window.shown()) {
        Fl::wait();
        if (window.shown() && Fl::event_key() == FL_Enter && Fl::focus() == input) {
            window.finish(1);
        }
    }
    (void)ok;
    if (window.result != 1) return false;
    out = input->value();
    return true;
}

void show_info_dialog(const std::string& title, const std::string& message) {
    const int width = 520;
    const int body_h = std::max(22, text_height(message, width - 56, kFontSize));
    const int height = 28 + 26 + 10 + body_h + 22 + 36 + 24;
    DialogWindow window(width, height, title);
    window.begin();
    auto* heading = make<TextLabel>(title, pal().text, kFontSize + 2, true);
    heading->resize(28, 24, width - 56, 26);
    window.add(heading);
    auto* body = make<Fl_Box>(28, 58, width - 56, body_h);
    body->box(FL_NO_BOX);
    body->labelcolor(pal().dim);
    body->labelfont(font_regular());
    body->labelsize(kFontSize);
    body->align(FL_ALIGN_LEFT | FL_ALIGN_TOP | FL_ALIGN_INSIDE | FL_ALIGN_WRAP);
    body->copy_label(message.c_str());
    window.add(body);
    add_button(&window, "Close", ButtonKind::Primary, width - 28 - 110, 58 + body_h + 22, 110, 1);
    window.end();
    window.escape_result = 1;
    window.run();
}

}
