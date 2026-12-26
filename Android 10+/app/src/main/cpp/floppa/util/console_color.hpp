#pragma once

namespace floppa {

constexpr const char* kAnsiGreen = "\x1b[32m";
constexpr const char* kAnsiRed = "\x1b[31m";
constexpr const char* kAnsiReset = "\x1b[0m";

void enable_ansi_colors();

}
