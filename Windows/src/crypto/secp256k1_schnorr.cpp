#include "crypto/secp256k1_schnorr.hpp"

#include <atomic>
#include <cstring>
#include <exception>
#include <mutex>
#include <thread>
#include <vector>

#include "crypto/sha256.hpp"
#include "mining/worker_group.hpp"
#include "util/cancellation.hpp"

#if defined(_MSC_VER) && defined(_M_X64)
#include <intrin.h>
#endif

namespace floppa {
namespace {

struct U256 {
    uint64_t v[4];
};

inline void mul64(uint64_t a, uint64_t b, uint64_t& lo, uint64_t& hi) {
#if defined(_MSC_VER) && defined(_M_X64)
    lo = _umul128(a, b, &hi);
#elif defined(__SIZEOF_INT128__)
    const unsigned __int128 p = static_cast<unsigned __int128>(a) * b;
    lo = static_cast<uint64_t>(p);
    hi = static_cast<uint64_t>(p >> 64);
#else
    const uint64_t a_lo = a & 0xffffffffULL, a_hi = a >> 32, b_lo = b & 0xffffffffULL, b_hi = b >> 32;
    const uint64_t ll = a_lo * b_lo, hl = a_hi * b_lo, lh = a_lo * b_hi, hh = a_hi * b_hi;
    const uint64_t cross = (ll >> 32) + (hl & 0xffffffffULL) + lh;
    lo = (cross << 32) | (ll & 0xffffffffULL);
    hi = (hl >> 32) + (cross >> 32) + hh;
#endif
}

inline uint64_t add_carry(uint64_t a, uint64_t b, uint64_t& carry) {
    const uint64_t s = a + b;
    const uint64_t c1 = s < a;
    const uint64_t t = s + carry;
    const uint64_t c2 = t < s;
    carry = c1 | c2;
    return t;
}

inline uint64_t sub_borrow(uint64_t a, uint64_t b, uint64_t& borrow) {
    const uint64_t d = a - b;
    const uint64_t b1 = a < b;
    const uint64_t t = d - borrow;
    const uint64_t b2 = d < borrow;
    borrow = b1 | b2;
    return t;
}

int cmp(const U256& a, const U256& b) {
    for (int i = 3; i >= 0; --i) {
        if (a.v[i] != b.v[i]) return a.v[i] < b.v[i] ? -1 : 1;
    }
    return 0;
}

bool is_zero(const U256& a) { return (a.v[0] | a.v[1] | a.v[2] | a.v[3]) == 0; }

U256 from_be(const uint8_t b[32]) {
    U256 r{};
    for (int limb = 0; limb < 4; ++limb) {
        uint64_t x = 0;
        for (int i = 0; i < 8; ++i) x = (x << 8) | b[24 - 8 * limb + i];
        r.v[limb] = x;
    }
    return r;
}

void to_be(const U256& a, uint8_t b[32]) {
    for (int limb = 0; limb < 4; ++limb)
        for (int i = 0; i < 8; ++i) b[24 - 8 * limb + i] = static_cast<uint8_t>(a.v[limb] >> (56 - 8 * i));
}

uint64_t add_raw(const U256& a, const U256& b, U256& out) {
    uint64_t carry = 0;
    for (int i = 0; i < 4; ++i) out.v[i] = add_carry(a.v[i], b.v[i], carry);
    return carry;
}

uint64_t sub_raw(const U256& a, const U256& b, U256& out) {
    uint64_t borrow = 0;
    for (int i = 0; i < 4; ++i) out.v[i] = sub_borrow(a.v[i], b.v[i], borrow);
    return borrow;
}

void mul_full(const U256& a, const U256& b, uint64_t t[8]) {
    std::memset(t, 0, 8 * sizeof(uint64_t));
    for (int i = 0; i < 4; ++i) {
        uint64_t carry = 0;
        for (int j = 0; j < 4; ++j) {
            uint64_t lo, hi;
            mul64(a.v[i], b.v[j], lo, hi);
            uint64_t c = 0;
            lo = add_carry(lo, carry, c);
            hi += c;
            c = 0;
            t[i + j] = add_carry(t[i + j], lo, c);
            carry = hi + c;
        }
        t[i + 4] = carry;
    }
}

U256 reduce_special(uint64_t* t, int limbs, const uint64_t c[3], const U256& m) {
    uint64_t work[12] = {};
    std::memcpy(work, t, static_cast<size_t>(limbs) * sizeof(uint64_t));
    int used = limbs;
    while (true) {
        bool high = false;
        for (int i = 4; i < used; ++i) high = high || work[i] != 0;
        if (!high) break;
        uint64_t next[12] = {};
        for (int i = 0; i < 4; ++i) next[i] = work[i];
        for (int i = 4; i < used; ++i) {
            if (!work[i]) continue;
            uint64_t carry = 0;
            int j = 0;
            for (; j < 3; ++j) {
                uint64_t lo, hi;
                mul64(work[i], c[j], lo, hi);
                uint64_t cc = 0;
                lo = add_carry(lo, carry, cc);
                hi += cc;
                cc = 0;
                next[i - 4 + j] = add_carry(next[i - 4 + j], lo, cc);
                carry = hi + cc;
            }
            for (int k = i - 4 + j; carry && k < 12; ++k) {
                uint64_t cc = 0;
                next[k] = add_carry(next[k], carry, cc);
                carry = cc;
            }
        }
        std::memcpy(work, next, sizeof(work));
        used = 12;
    }
    U256 r{{work[0], work[1], work[2], work[3]}};
    while (cmp(r, m) >= 0) sub_raw(r, m, r);
    return r;
}

const U256 kP{{0xFFFFFFFEFFFFFC2FULL, 0xFFFFFFFFFFFFFFFFULL, 0xFFFFFFFFFFFFFFFFULL, 0xFFFFFFFFFFFFFFFFULL}};
constexpr uint64_t kPc[3] = {0x1000003D1ULL, 0, 0};

U256 fe_add(const U256& a, const U256& b) {
    U256 r;
    const uint64_t carry = add_raw(a, b, r);
    if (carry || cmp(r, kP) >= 0) sub_raw(r, kP, r);
    return r;
}

U256 fe_sub(const U256& a, const U256& b) {
    U256 r;
    if (sub_raw(a, b, r)) add_raw(r, kP, r);
    return r;
}

U256 fe_mul(const U256& a, const U256& b) {
    uint64_t t[8];
    mul_full(a, b, t);
    return reduce_special(t, 8, kPc, kP);
}

U256 fe_sqr(const U256& a) { return fe_mul(a, a); }

U256 fe_small(uint64_t x) { return U256{{x, 0, 0, 0}}; }

U256 fe_pow(const U256& base, const U256& exponent) {
    U256 result = fe_small(1);
    for (int bit = 255; bit >= 0; --bit) {
        result = fe_sqr(result);
        if ((exponent.v[bit / 64] >> (bit % 64)) & 1) result = fe_mul(result, base);
    }
    return result;
}

U256 fe_inv(const U256& a) {
    U256 e;
    sub_raw(kP, fe_small(2), e);
    return fe_pow(a, e);
}

bool fe_is_quad(const U256& a) {
    if (is_zero(a)) return false;
    U256 e;
    sub_raw(kP, fe_small(1), e);
    for (int i = 0; i < 4; ++i) e.v[i] = (e.v[i] >> 1) | (i < 3 ? (e.v[i + 1] << 63) : 0);
    return cmp(fe_pow(a, e), fe_small(1)) == 0;
}

const U256 kN{{0xBFD25E8CD0364141ULL, 0xBAAEDCE6AF48A03BULL, 0xFFFFFFFFFFFFFFFEULL, 0xFFFFFFFFFFFFFFFFULL}};
constexpr uint64_t kNc[3] = {0x402DA1732FC9BEBFULL, 0x4551231950B75FC4ULL, 0x1ULL};

U256 sc_add(const U256& a, const U256& b) {
    U256 r;
    const uint64_t carry = add_raw(a, b, r);
    if (carry) {
        uint64_t t[5] = {r.v[0], r.v[1], r.v[2], r.v[3], 0};
        uint64_t c = 0;
        for (int i = 0; i < 3; ++i) t[i] = add_carry(t[i], kNc[i], c);
        for (int i = 3; i < 5 && c; ++i) {
            uint64_t cc = 0;
            t[i] = add_carry(t[i], c, cc);
            c = cc;
        }
        return reduce_special(t, 5, kNc, kN);
    }
    while (cmp(r, kN) >= 0) sub_raw(r, kN, r);
    return r;
}

U256 sc_mul(const U256& a, const U256& b) {
    uint64_t t[8];
    mul_full(a, b, t);
    return reduce_special(t, 8, kNc, kN);
}

U256 sc_negate(const U256& a) {
    if (is_zero(a)) return a;
    U256 r;
    sub_raw(kN, a, r);
    return r;
}

struct Jac {
    U256 x, y, z;
    bool infinity;
};

const U256 kGx{{0x59F2815B16F81798ULL, 0x029BFCDB2DCE28D9ULL, 0x55A06295CE870B07ULL, 0x79BE667EF9DCBBACULL}};
const U256 kGy{{0x9C47D08FFB10D4B8ULL, 0xFD17B448A6855419ULL, 0x5DA4FBFC0E1108A8ULL, 0x483ADA7726A3C465ULL}};

Jac jac_double(const Jac& p) {
    if (p.infinity || is_zero(p.y)) return Jac{{}, {}, {}, true};
    const U256 y2 = fe_sqr(p.y);
    const U256 s = fe_mul(fe_small(4), fe_mul(p.x, y2));
    const U256 m = fe_mul(fe_small(3), fe_sqr(p.x));
    const U256 x3 = fe_sub(fe_sqr(m), fe_add(s, s));
    const U256 y4 = fe_sqr(y2);
    const U256 y3 = fe_sub(fe_mul(m, fe_sub(s, x3)), fe_mul(fe_small(8), y4));
    const U256 z3 = fe_mul(fe_add(p.y, p.y), p.z);
    return Jac{x3, y3, z3, false};
}

Jac jac_add(const Jac& p, const Jac& q) {
    if (p.infinity) return q;
    if (q.infinity) return p;
    const U256 z1z1 = fe_sqr(p.z);
    const U256 z2z2 = fe_sqr(q.z);
    const U256 u1 = fe_mul(p.x, z2z2);
    const U256 u2 = fe_mul(q.x, z1z1);
    const U256 s1 = fe_mul(p.y, fe_mul(q.z, z2z2));
    const U256 s2 = fe_mul(q.y, fe_mul(p.z, z1z1));
    if (cmp(u1, u2) == 0) {
        if (cmp(s1, s2) == 0) return jac_double(p);
        return Jac{{}, {}, {}, true};
    }
    const U256 h = fe_sub(u2, u1);
    const U256 r = fe_sub(s2, s1);
    const U256 h2 = fe_sqr(h);
    const U256 h3 = fe_mul(h, h2);
    const U256 u1h2 = fe_mul(u1, h2);
    const U256 x3 = fe_sub(fe_sub(fe_sqr(r), h3), fe_add(u1h2, u1h2));
    const U256 y3 = fe_sub(fe_mul(r, fe_sub(u1h2, x3)), fe_mul(s1, h3));
    const U256 z3 = fe_mul(h, fe_mul(p.z, q.z));
    return Jac{x3, y3, z3, false};
}

Jac jac_add_affine(const Jac& p, const U256& qx, const U256& qy) {
    if (p.infinity) return Jac{qx, qy, fe_small(1), false};
    const U256 z1z1 = fe_sqr(p.z);
    const U256 u2 = fe_mul(qx, z1z1);
    const U256 s2 = fe_mul(qy, fe_mul(p.z, z1z1));
    if (cmp(p.x, u2) == 0) {
        if (cmp(p.y, s2) == 0) return jac_double(p);
        return Jac{{}, {}, {}, true};
    }
    const U256 h = fe_sub(u2, p.x);
    const U256 r = fe_sub(s2, p.y);
    const U256 h2 = fe_sqr(h);
    const U256 h3 = fe_mul(h, h2);
    const U256 u1h2 = fe_mul(p.x, h2);
    const U256 x3 = fe_sub(fe_sub(fe_sqr(r), h3), fe_add(u1h2, u1h2));
    const U256 y3 = fe_sub(fe_mul(r, fe_sub(u1h2, x3)), fe_mul(p.y, h3));
    const U256 z3 = fe_mul(h, p.z);
    return Jac{x3, y3, z3, false};
}

Jac scalar_mul_g(const U256& k) {
    const Jac g{kGx, kGy, fe_small(1), false};
    Jac result{{}, {}, {}, true};
    for (int bit = 255; bit >= 0; --bit) {
        result = jac_double(result);
        if ((k.v[bit / 64] >> (bit % 64)) & 1) result = jac_add(result, g);
    }
    return result;
}

bool to_affine(const Jac& p, U256& x, U256& y) {
    if (p.infinity) return false;
    const U256 zi = fe_inv(p.z);
    const U256 zi2 = fe_sqr(zi);
    x = fe_mul(p.x, zi2);
    y = fe_mul(p.y, fe_mul(zi, zi2));
    return true;
}

bool valid_scalar(const uint8_t b[32], U256& out) {
    out = from_be(b);
    return !is_zero(out) && cmp(out, kN) < 0;
}

}

void secp256k1_rfc6979_nonce(const uint8_t msg32[32], const uint8_t key32[32], const uint8_t algo16[16], unsigned counter,
                             uint8_t nonce32[32]) {
    uint8_t keydata[80];
    std::memcpy(keydata, key32, 32);
    std::memcpy(keydata + 32, msg32, 32);
    std::memcpy(keydata + 64, algo16, 16);
    uint8_t v[32], k[32];
    std::memset(v, 0x01, 32);
    std::memset(k, 0x00, 32);
    const uint8_t zero = 0x00, one = 0x01;
    HmacSha256(k, 32).write(v, 32).write(&zero, 1).write(keydata, sizeof(keydata)).finalize(k);
    HmacSha256(k, 32).write(v, 32).finalize(v);
    HmacSha256(k, 32).write(v, 32).write(&one, 1).write(keydata, sizeof(keydata)).finalize(k);
    HmacSha256(k, 32).write(v, 32).finalize(v);
    bool retry = false;
    for (unsigned i = 0; i <= counter; ++i) {
        if (retry) {
            HmacSha256(k, 32).write(v, 32).write(&zero, 1).finalize(k);
            HmacSha256(k, 32).write(v, 32).finalize(v);
        }
        HmacSha256(k, 32).write(v, 32).finalize(v);
        std::memcpy(nonce32, v, 32);
        retry = true;
    }
}

bool secp256k1_mul_g_affine(const uint8_t k32[32], uint8_t x32[32], uint8_t y32[32]) {
    U256 k;
    if (!valid_scalar(k32, k)) return false;
    U256 x, y;
    if (!to_affine(scalar_mul_g(k), x, y)) return false;
    to_be(x, x32);
    to_be(y, y32);
    return true;
}

void secp256k1_field_inverse(const uint8_t a32[32], uint8_t out32[32]) { to_be(fe_inv(from_be(a32)), out32); }

bool secp256k1_field_is_quad(const uint8_t a32[32]) { return fe_is_quad(from_be(a32)); }

void secp256k1_field_mul(const uint8_t a32[32], const uint8_t b32[32], uint8_t out32[32]) {
    to_be(fe_mul(from_be(a32), from_be(b32)), out32);
}

void secp256k1_scalar_mul(const uint8_t a32[32], const uint8_t b32[32], uint8_t out32[32]) {
    to_be(sc_mul(from_be(a32), from_be(b32)), out32);
}

void secp256k1_build_g_table(uint64_t* table, unsigned threads) {
    throw_if_cancelled("NexaPoW generator table");
    std::atomic<bool> halt{false};
    constexpr unsigned kWindows = kSecp256k1GTableWindows;
    constexpr unsigned kEntries = kSecp256k1GTableEntries;
    U256 bx[kWindows], by[kWindows];
    Jac base{kGx, kGy, fe_small(1), false};
    for (unsigned w = 0; w < kWindows; ++w) {
        to_affine(base, bx[w], by[w]);
        base = Jac{bx[w], by[w], fe_small(1), false};
        for (int d = 0; d < 16; ++d) base = jac_double(base);
    }
    const auto build_window = [&](unsigned w) {
        std::vector<Jac> points(kEntries);
        points[0] = Jac{bx[w], by[w], fe_small(1), false};
        for (unsigned j = 1; j < kEntries; ++j) {
            if ((j & 0x3ff) == 0) {
                if (halt.load(std::memory_order_relaxed)) return;
                throw_if_cancelled("NexaPoW generator table");
            }
            points[j] = jac_add_affine(points[j - 1], bx[w], by[w]);
        }
        std::vector<U256> prefix(kEntries);
        U256 acc = fe_small(1);
        for (unsigned j = 0; j < kEntries; ++j) {
            if ((j & 0x3ff) == 0 && halt.load(std::memory_order_relaxed)) return;
            acc = fe_mul(acc, points[j].z);
            prefix[j] = acc;
        }
        U256 inv = fe_inv(acc);
        for (unsigned j = kEntries; j-- > 0;) {
            if ((j & 0x3ff) == 0) {
                if (halt.load(std::memory_order_relaxed)) return;
                throw_if_cancelled("NexaPoW generator table");
            }
            const U256 zi = j > 0 ? fe_mul(inv, prefix[j - 1]) : inv;
            inv = fe_mul(inv, points[j].z);
            const U256 zi2 = fe_sqr(zi);
            const U256 x = fe_mul(points[j].x, zi2);
            const U256 y = fe_mul(points[j].y, fe_mul(zi2, zi));
            const size_t at = (size_t{w} * kEntries + j) * 8;
            for (size_t i = 0; i < 4; ++i) {
                table[at + i] = x.v[i];
                table[at + 4 + i] = y.v[i];
            }
        }
    };
    const unsigned workers = threads == 0 ? 1 : (threads < kWindows ? threads : kWindows);
    std::atomic<unsigned> next{0};
    std::exception_ptr error;
    std::mutex error_mutex;
    {
        JoiningWorkers pool([&] { halt.store(true); });
        pool.reserve(workers);
        for (unsigned t = 0; t < workers; ++t)
            pool.emplace_back([&] {
                try {
                    for (unsigned w; !halt.load(std::memory_order_relaxed) && (w = next.fetch_add(1)) < kWindows;)
                        build_window(w);
                } catch (...) {
                    halt.store(true);
                    std::lock_guard<std::mutex> lock(error_mutex);
                    if (!error) error = std::current_exception();
                }
            });
        for (auto& worker : pool) worker.join();
    }
    if (error) std::rethrow_exception(error);
}

bool secp256k1_pubkey_compressed(const uint8_t seckey32[32], uint8_t out33[33]) {
    U256 x;
    if (!valid_scalar(seckey32, x)) return false;
    U256 px, py;
    if (!to_affine(scalar_mul_g(x), px, py)) return false;
    out33[0] = (py.v[0] & 1) ? 0x03 : 0x02;
    to_be(px, out33 + 1);
    return true;
}

bool secp256k1_schnorr_sign_nexa(const uint8_t seckey32[32], const uint8_t msg32[32], uint8_t sig64[64]) {
    U256 x;
    if (!valid_scalar(seckey32, x)) return false;
    static const uint8_t kAlgo16[16] = {'S', 'c', 'h', 'n', 'o', 'r', 'r', '+', 'S', 'H', 'A', '2', '5', '6', ' ', ' '};
    U256 k{};
    for (unsigned counter = 0;; ++counter) {
        uint8_t nonce[32];
        secp256k1_rfc6979_nonce(msg32, seckey32, kAlgo16, counter, nonce);
        if (valid_scalar(nonce, k)) break;
    }
    U256 rx, ry;
    if (!to_affine(scalar_mul_g(k), rx, ry)) return false;
    if (!fe_is_quad(ry)) k = sc_negate(k);
    to_be(rx, sig64);

    uint8_t pubkey[33];
    if (!secp256k1_pubkey_compressed(seckey32, pubkey)) return false;
    uint8_t e_bytes[32];
    Sha256().write(sig64, 32).write(pubkey, 33).write(msg32, 32).finalize(e_bytes);
    U256 e;
    if (!valid_scalar(e_bytes, e)) return false;
    const U256 s = sc_add(sc_mul(e, x), k);
    to_be(s, sig64 + 32);
    return true;
}

}
