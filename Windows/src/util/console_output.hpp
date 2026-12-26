#pragma once

#include <mutex>
#include <string>

namespace floppa {

class ConsoleOutput {
public:
    static ConsoleOutput& instance();

    void log_line(const std::string& text);

    void log_error(const std::string& text);

    void set_status(const std::string& block);

private:
    ConsoleOutput() = default;

    std::mutex mutex_;
};

}
