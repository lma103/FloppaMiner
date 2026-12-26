#pragma once

#include <string>

namespace floppa {

inline std::string mask_for_log(const std::string& s) {
    if (s.size() <= 12) return s;
    return s.substr(0, 6) + "..." + s.substr(s.size() - 4);
}

}
