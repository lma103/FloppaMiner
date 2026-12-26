#include "console_output.hpp"

#include <cstdio>

namespace floppa {
namespace {

std::string with_single_newline(std::string text) {
    while (!text.empty() && (text.back() == '\n' || text.back() == '\r')) text.pop_back();
    text.push_back('\n');
    return text;
}

}

ConsoleOutput& ConsoleOutput::instance() {
    static ConsoleOutput inst;
    return inst;
}

void ConsoleOutput::log_line(const std::string& text) {
    const std::string line = with_single_newline(text);
    std::lock_guard<std::mutex> lock(mutex_);
    std::fputs(line.c_str(), stdout);
}

void ConsoleOutput::log_error(const std::string& text) {
    const std::string line = with_single_newline(text);
    std::lock_guard<std::mutex> lock(mutex_);
    std::fputs(line.c_str(), stderr);
}

void ConsoleOutput::set_status(const std::string& block) {
    std::lock_guard<std::mutex> lock(mutex_);
    std::fputs(block.c_str(), stdout);
}

}
