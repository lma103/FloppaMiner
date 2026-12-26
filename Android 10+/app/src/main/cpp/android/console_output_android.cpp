#include "util/console_output.hpp"

#include "android/log_ring.hpp"
#include "util/console_color.hpp"

namespace floppa {

ConsoleOutput& ConsoleOutput::instance() {
    static ConsoleOutput output;
    return output;
}

void ConsoleOutput::log_line(const std::string& text) {
    const bool good = text.find(kAnsiGreen) != std::string::npos;
    android::LogRing::instance().push(good ? android::LogLevel::Good : android::LogLevel::Info, text);
}

void ConsoleOutput::log_error(const std::string& text) {
    android::LogRing::instance().push(android::LogLevel::Error, text);
}

void ConsoleOutput::set_status(const std::string& block) {
    android::LogRing::instance().push(android::LogLevel::Stat, block);
}

void enable_ansi_colors() {}

}
