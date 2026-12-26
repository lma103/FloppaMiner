#pragma once

#include <cstdint>
#include <string>

namespace floppa {

enum class ProgpowDialect { OpenCL, Cuda };

std::string generate_progpow_loop_program(uint64_t period_seed, ProgpowDialect dialect = ProgpowDialect::OpenCL);

}
