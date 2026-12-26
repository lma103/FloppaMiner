#pragma once

#include <cstddef>
#include <string>

namespace floppa {

inline void secure_wipe(std::string& s) {
    if (s.empty()) return;
    volatile char* p = &s[0];
    for (std::size_t i = 0; i < s.size(); ++i) p[i] = '\0';
    s.clear();
}

}
