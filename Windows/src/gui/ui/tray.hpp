#pragma once

#include <functional>
#include <memory>
#include <string>

class Fl_Window;

namespace floppa::gui::ui {

struct TrayCallbacks {
    std::function<void()> show_window;
    std::function<void()> stop_mining;
    std::function<void()> stop_and_exit;
};

class Tray {
public:
    Tray(Fl_Window* window, TrayCallbacks callbacks);
    ~Tray();
    Tray(const Tray&) = delete;
    Tray& operator=(const Tray&) = delete;

    static bool supported();
    bool show(const std::string& tooltip);
    void update(const std::string& tooltip);
    void hide();
    void balloon(const std::string& title, const std::string& text);
    bool visible() const;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

}
