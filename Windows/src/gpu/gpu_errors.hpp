#pragma once

#include <stdexcept>

namespace floppa {

class GpuAllocationLimitError : public std::runtime_error {
public:
    using std::runtime_error::runtime_error;
};

}
