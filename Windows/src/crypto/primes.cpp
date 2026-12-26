#include "primes.hpp"

#include <cstdint>

namespace floppa {
namespace {

bool is_odd_prime(int n) {
    for (int d = 3; static_cast<int64_t>(d) * d <= n; d += 2)
        if (n % d == 0) return false;
    return true;
}

}

int find_largest_prime(int upper_bound) {
    int n = upper_bound;
    if (n < 2) return 0;
    if (n == 2) return 2;
    if (n % 2 == 0) --n;
    while (n >= 3 && !is_odd_prime(n)) n -= 2;
    return n >= 3 ? n : 2;
}

}
