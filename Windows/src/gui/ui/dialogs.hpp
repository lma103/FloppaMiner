#pragma once

#include <string>

namespace floppa::gui::ui {

enum class CloseChoice { StopAndExit, ContinueInBackground, Cancel };

CloseChoice show_close_dialog(bool background_supported, const std::string& background_note);
bool show_confirm_dialog(const std::string& title, const std::string& message, const std::string& confirm_label, bool danger);
bool show_prompt_dialog(const std::string& title, const std::string& prompt, const std::string& initial, std::string& out);
void show_info_dialog(const std::string& title, const std::string& message);

}
