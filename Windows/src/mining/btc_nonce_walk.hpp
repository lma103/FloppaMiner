#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>

namespace floppa {

constexpr uint64_t kBtcNonceSpace = uint64_t{1} << 32;

inline uint64_t btc_extranonce2_limit(size_t extranonce2_bytes) {
    const uint64_t by_size = extranonce2_bytes >= 8 ? ~uint64_t{0} : (uint64_t{1} << (8 * extranonce2_bytes)) - 1;
    return (std::min)(by_size, kBtcNonceSpace - 1);
}

class BtcNonceWalk {
public:
    BtcNonceWalk(unsigned thread, unsigned threads) : thread_(thread), threads_(threads == 0 ? 1 : threads) { restart(); }

    void restart() {
        extranonce2_ = thread_;
        consumed_ = 0;
    }

    uint64_t extranonce2() const { return extranonce2_; }
    uint32_t nonce() const { return static_cast<uint32_t>(consumed_); }
    uint64_t remaining() const { return kBtcNonceSpace - consumed_; }
    bool exhausted(size_t extranonce2_bytes) const { return extranonce2_ > btc_extranonce2_limit(extranonce2_bytes); }

    bool advance(uint64_t count) {
        consumed_ += count;
        if (consumed_ < kBtcNonceSpace) return false;
        extranonce2_ += threads_;
        consumed_ = 0;
        return true;
    }

private:
    unsigned thread_;
    unsigned threads_;
    uint64_t extranonce2_ = 0;
    uint64_t consumed_ = 0;
};

}
