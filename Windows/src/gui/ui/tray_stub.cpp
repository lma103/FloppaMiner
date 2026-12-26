#include "ui/tray.hpp"

#if !defined(_WIN32)

namespace floppa::gui::ui {

struct Tray::Impl {};

Tray::Tray(Fl_Window*, TrayCallbacks) : impl_(std::make_unique<Impl>()) {}
Tray::~Tray() = default;
bool Tray::supported() { return false; }
bool Tray::show(const std::string&) { return false; }
void Tray::update(const std::string&) {}
void Tray::hide() {}
void Tray::balloon(const std::string&, const std::string&) {}
bool Tray::visible() const { return false; }

}

#endif
