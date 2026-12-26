#pragma once

#include <cstdint>

namespace floppa {

class Kiss99 {
public:
    Kiss99() = default;
    Kiss99(uint32_t z, uint32_t w, uint32_t jsr, uint32_t jcong)
        : z_(z), w_(w), jsr_(jsr), jcong_(jcong) {}

    uint32_t operator()() {
        z_ = 36969u * (z_ & 0xffffu) + (z_ >> 16);
        w_ = 18000u * (w_ & 0xffffu) + (w_ >> 16);
        jcong_ = 69069u * jcong_ + 1234567u;
        jsr_ ^= (jsr_ << 17);
        jsr_ ^= (jsr_ >> 13);
        jsr_ ^= (jsr_ << 5);
        return (((z_ << 16) + w_) ^ jcong_) + jsr_;
    }

private:
    uint32_t z_ = 362436069u;
    uint32_t w_ = 521288629u;
    uint32_t jsr_ = 123456789u;
    uint32_t jcong_ = 380116160u;
};

}
