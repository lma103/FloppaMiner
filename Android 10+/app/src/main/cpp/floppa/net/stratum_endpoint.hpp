#pragma once

#include <cstdint>
#include <string>

namespace floppa {

struct StratumEndpoint {
    std::string host;
    uint16_t port = 0;
    bool use_tls = false;
};

}
