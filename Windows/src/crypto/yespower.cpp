#include "yespower.hpp"

#include <cstring>

#include "sha256.hpp"
#include "blake2b.hpp"

namespace floppa {
namespace {

constexpr uint32_t kPwxSimple = 2;
constexpr uint32_t kPwxGather = 4;
constexpr uint32_t kPwxRounds05 = 6;
constexpr uint32_t kSwidth05 = 8;
constexpr uint32_t kPwxRounds10 = 3;
constexpr uint32_t kSwidth10 = 11;
constexpr uint32_t kPwxBytes = kPwxGather * kPwxSimple * 8;
constexpr uint32_t kPwxWords = kPwxBytes / sizeof(uint32_t);
constexpr uint32_t kRMin = (kPwxBytes + 127) / 128;

uint32_t swidth_to_sbytes1(uint32_t swidth) { return (1u << swidth) * kPwxSimple * 8; }
uint32_t swidth_to_smask(uint32_t swidth) { return ((1u << swidth) - 1) * kPwxSimple * 8; }

void blkcpy(uint32_t* dst, const uint32_t* src, size_t count) { std::memcpy(dst, src, count * sizeof(uint32_t)); }

void blkxor(uint32_t* dst, const uint32_t* src, size_t count) {
    for (size_t i = 0; i < count; ++i) dst[i] ^= src[i];
}

inline uint32_t rotl(uint32_t a, unsigned b) { return (a << b) | (a >> (32 - b)); }

void salsa20(uint32_t B[16], uint32_t rounds) {
    uint32_t x[16];
    for (size_t i = 0; i < 16; ++i) x[i * 5 % 16] = B[i];
    for (uint32_t i = 0; i < rounds; i += 2) {
        x[4] ^= rotl(x[0] + x[12], 7);
        x[8] ^= rotl(x[4] + x[0], 9);
        x[12] ^= rotl(x[8] + x[4], 13);
        x[0] ^= rotl(x[12] + x[8], 18);

        x[9] ^= rotl(x[5] + x[1], 7);
        x[13] ^= rotl(x[9] + x[5], 9);
        x[1] ^= rotl(x[13] + x[9], 13);
        x[5] ^= rotl(x[1] + x[13], 18);

        x[14] ^= rotl(x[10] + x[6], 7);
        x[2] ^= rotl(x[14] + x[10], 9);
        x[6] ^= rotl(x[2] + x[14], 13);
        x[10] ^= rotl(x[6] + x[2], 18);

        x[3] ^= rotl(x[15] + x[11], 7);
        x[7] ^= rotl(x[3] + x[15], 9);
        x[11] ^= rotl(x[7] + x[3], 13);
        x[15] ^= rotl(x[11] + x[7], 18);

        x[1] ^= rotl(x[0] + x[3], 7);
        x[2] ^= rotl(x[1] + x[0], 9);
        x[3] ^= rotl(x[2] + x[1], 13);
        x[0] ^= rotl(x[3] + x[2], 18);

        x[6] ^= rotl(x[5] + x[4], 7);
        x[7] ^= rotl(x[6] + x[5], 9);
        x[4] ^= rotl(x[7] + x[6], 13);
        x[5] ^= rotl(x[4] + x[7], 18);

        x[11] ^= rotl(x[10] + x[9], 7);
        x[8] ^= rotl(x[11] + x[10], 9);
        x[9] ^= rotl(x[8] + x[11], 13);
        x[10] ^= rotl(x[9] + x[8], 18);

        x[12] ^= rotl(x[15] + x[14], 7);
        x[13] ^= rotl(x[12] + x[15], 9);
        x[14] ^= rotl(x[13] + x[12], 13);
        x[15] ^= rotl(x[14] + x[13], 18);
    }
    for (size_t i = 0; i < 16; ++i) B[i] += x[i * 5 % 16];
}

void blockmix_salsa(uint32_t* B, uint32_t rounds) {
    uint32_t X[16];
    blkcpy(X, &B[16], 16);
    for (size_t i = 0; i < 2; ++i) {
        blkxor(X, &B[i * 16], 16);
        salsa20(X, rounds);
        blkcpy(&B[i * 16], X, 16);
    }
}

struct PwxContext {
    YespowerVersion version;
    uint32_t salsa20_rounds;
    uint32_t pwx_rounds;
    uint32_t swidth;
    uint32_t sbytes;
    uint32_t smask;
    uint32_t* s;
    uint32_t (*s0)[2];
    uint32_t (*s1)[2];
    uint32_t (*s2)[2];
    size_t w;
};

void pwxform(uint32_t* B, PwxContext* ctx) {
    uint32_t (*X)[kPwxSimple][2] = reinterpret_cast<uint32_t (*)[kPwxSimple][2]>(B);
    uint32_t (*S0)[2] = ctx->s0;
    uint32_t (*S1)[2] = ctx->s1;
    uint32_t (*S2)[2] = ctx->s2;
    const uint32_t smask = ctx->smask;
    size_t w = ctx->w;
    for (uint32_t i = 0; i < ctx->pwx_rounds; ++i) {
        for (uint32_t j = 0; j < kPwxGather; ++j) {
            uint32_t xl = X[j][0][0];
            uint32_t xh = X[j][0][1];
            uint32_t (*p0)[2] = S0 + (xl & smask) / sizeof(*S0);
            uint32_t (*p1)[2] = S1 + (xh & smask) / sizeof(*S1);
            for (uint32_t k = 0; k < kPwxSimple; ++k) {
                const uint64_t s0 = (static_cast<uint64_t>(p0[k][1]) << 32) + p0[k][0];
                const uint64_t s1 = (static_cast<uint64_t>(p1[k][1]) << 32) + p1[k][0];
                xl = X[j][k][0];
                xh = X[j][k][1];
                uint64_t x = static_cast<uint64_t>(xh) * xl;
                x += s0;
                x ^= s1;
                X[j][k][0] = static_cast<uint32_t>(x);
                X[j][k][1] = static_cast<uint32_t>(x >> 32);
            }
            if (ctx->version != YespowerVersion::V0_5 && (i == 0 || j < kPwxGather / 2)) {
                if (j & 1) {
                    for (uint32_t k = 0; k < kPwxSimple; ++k) {
                        S1[w][0] = X[j][k][0];
                        S1[w][1] = X[j][k][1];
                        ++w;
                    }
                } else {
                    for (uint32_t k = 0; k < kPwxSimple; ++k) {
                        S0[w + k][0] = X[j][k][0];
                        S0[w + k][1] = X[j][k][1];
                    }
                }
            }
        }
    }
    if (ctx->version != YespowerVersion::V0_5) {
        ctx->s0 = S2;
        ctx->s1 = S0;
        ctx->s2 = S1;
        ctx->w = w & ((static_cast<size_t>(1) << ctx->swidth) * kPwxSimple - 1);
    }
}

void blockmix_pwxform(uint32_t* B, PwxContext* ctx, size_t r) {
    uint32_t X[kPwxWords];
    const size_t r1 = 128 * r / kPwxBytes;
    blkcpy(X, &B[(r1 - 1) * kPwxWords], kPwxWords);
    for (size_t i = 0; i < r1; ++i) {
        if (r1 > 1) blkxor(X, &B[i * kPwxWords], kPwxWords);
        pwxform(X, ctx);
        blkcpy(&B[i * kPwxWords], X, kPwxWords);
    }
    size_t i = (r1 - 1) * kPwxBytes / 64;
    salsa20(&B[i * 16], ctx->salsa20_rounds);
    for (++i; i < 2 * r; ++i) {
        blkxor(&B[i * 16], &B[(i - 1) * 16], 16);
        salsa20(&B[i * 16], ctx->salsa20_rounds);
    }
}

uint32_t integerify(const uint32_t* B, size_t r) {
    const uint32_t* X = &B[(2 * r - 1) * 16];
    return X[0];
}

uint32_t p2floor(uint32_t x) {
    uint32_t y;
    while ((y = x & (x - 1))) x = y;
    return x;
}

uint32_t wrap(uint32_t x, uint32_t i) {
    const uint32_t n = p2floor(i);
    return (x & (n - 1)) + (i - n);
}

void smix1(uint32_t* B, size_t r, uint32_t N, uint32_t* V, uint32_t* X, PwxContext* ctx) {
    const size_t s = 32 * r;
    for (size_t k = 0; k < 2 * r; ++k)
        for (uint32_t i = 0; i < 16; ++i) X[k * 16 + i] = B[k * 16 + (i * 5 % 16)];
    if (ctx->version != YespowerVersion::V0_5) {
        for (size_t k = 1; k < r; ++k) {
            blkcpy(&X[k * 32], &X[(k - 1) * 32], 32);
            blockmix_pwxform(&X[k * 32], ctx, 1);
        }
    }
    for (uint32_t i = 0; i < N; ++i) {
        blkcpy(&V[i * s], X, s);
        if (i > 1) {
            const uint32_t j = wrap(integerify(X, r), i);
            blkxor(X, &V[j * s], s);
        }
        if (V != ctx->s)
            blockmix_pwxform(X, ctx, r);
        else
            blockmix_salsa(X, ctx->salsa20_rounds);
    }
    for (size_t k = 0; k < 2 * r; ++k)
        for (uint32_t i = 0; i < 16; ++i) B[k * 16 + (i * 5 % 16)] = X[k * 16 + i];
}

void smix2(uint32_t* B, size_t r, uint32_t N, uint32_t Nloop, uint32_t* V, uint32_t* X, PwxContext* ctx) {
    const size_t s = 32 * r;
    for (size_t k = 0; k < 2 * r; ++k)
        for (uint32_t i = 0; i < 16; ++i) X[k * 16 + i] = B[k * 16 + (i * 5 % 16)];
    for (uint32_t i = 0; i < Nloop; ++i) {
        const uint32_t j = integerify(X, r) & (N - 1);
        blkxor(X, &V[j * s], s);
        if (Nloop != 2) blkcpy(&V[j * s], X, s);
        blockmix_pwxform(X, ctx, r);
    }
    for (size_t k = 0; k < 2 * r; ++k)
        for (uint32_t i = 0; i < 16; ++i) B[k * 16 + (i * 5 % 16)] = X[k * 16 + i];
}

void smix(uint32_t* B, size_t r, uint32_t N, uint32_t* V, uint32_t* X, PwxContext* ctx) {
    uint32_t nloop_all = (N + 2) / 3;
    uint32_t nloop_rw = nloop_all;
    nloop_all++;
    nloop_all &= ~static_cast<uint32_t>(1);
    if (ctx->version == YespowerVersion::V0_5) {
        nloop_rw &= ~static_cast<uint32_t>(1);
    } else {
        nloop_rw++;
        nloop_rw &= ~static_cast<uint32_t>(1);
    }
    smix1(B, 1, ctx->sbytes / 128, ctx->s, X, ctx);
    smix1(B, r, N, V, X, ctx);
    smix2(B, r, N, nloop_rw, V, X, ctx);
    smix2(B, r, N, nloop_all - nloop_rw, V, X, ctx);
}

struct HmacBlake2b {
    Blake2bState inner;
    Blake2bState outer;

    HmacBlake2b(const uint8_t* key, size_t key_size) {
        uint8_t key_hash[32];
        if (key_size > 64) {
            blake2b(key_hash, 32, key, key_size);
            key = key_hash;
            key_size = 32;
        }
        uint8_t pad[64];
        std::memset(pad, 0x36, sizeof(pad));
        for (size_t i = 0; i < key_size; ++i) pad[i] ^= key[i];
        blake2b_init(inner, 32);
        blake2b_update(inner, pad, sizeof(pad));
        std::memset(pad, 0x5c, sizeof(pad));
        for (size_t i = 0; i < key_size; ++i) pad[i] ^= key[i];
        blake2b_init(outer, 32);
        blake2b_update(outer, pad, sizeof(pad));
    }

    void write(const uint8_t* data, size_t size) { blake2b_update(inner, data, size); }

    void finalize(uint8_t out[32]) {
        uint8_t inner_hash[32];
        blake2b_final(inner, inner_hash);
        blake2b_update(outer, inner_hash, sizeof(inner_hash));
        blake2b_final(outer, out);
    }
};

void digest256(bool use_blake2b, const uint8_t* data, size_t size, uint8_t out[32]) {
    if (use_blake2b) {
        blake2b(out, 32, data, size);
    } else {
        sha256(data, size, out);
    }
}

void hmac256(bool use_blake2b, const uint8_t* key, size_t key_size, const uint8_t* data, size_t data_size, uint8_t out[32]) {
    if (use_blake2b) {
        HmacBlake2b h(key, key_size);
        h.write(data, data_size);
        h.finalize(out);
    } else {
        HmacSha256 h(key, key_size);
        h.write(data, data_size);
        h.finalize(out);
    }
}

void pbkdf2_single(bool use_blake2b, const uint8_t* password, size_t password_size, const uint8_t* salt, size_t salt_size, uint8_t* out,
                   size_t out_size) {
    if (!use_blake2b) {
        pbkdf2_hmac_sha256_single(password, password_size, salt, salt_size, out, out_size);
        return;
    }
    HmacBlake2b base(password, password_size);
    base.write(salt, salt_size);
    size_t produced = 0;
    for (uint32_t block = 1; produced < out_size; ++block) {
        HmacBlake2b h = base;
        const uint8_t counter[4] = {static_cast<uint8_t>(block >> 24), static_cast<uint8_t>(block >> 16),
                                    static_cast<uint8_t>(block >> 8), static_cast<uint8_t>(block)};
        h.write(counter, 4);
        uint8_t u[32];
        h.finalize(u);
        const size_t take = out_size - produced < 32 ? out_size - produced : 32;
        std::memcpy(out + produced, u, take);
        produced += take;
    }
}

}

bool yespower_params_valid(const YespowerParams& p) {
    if (p.version != YespowerVersion::V0_5 && p.version != YespowerVersion::V1_0) return false;
    if (p.n < 1024 || p.n > 512 * 1024 || p.r < 8 || p.r > 32 || (p.n & (p.n - 1)) != 0 || p.r < kRMin) return false;
    if (!p.pers && p.pers_size) return false;
    if (p.blake2b && p.version != YespowerVersion::V1_0) return false;
    return true;
}

bool YespowerHasher::hash(const uint8_t* src, size_t src_size, const YespowerParams& params, uint8_t out[32]) {
    std::memset(out, 0xff, 32);
    if (!yespower_params_valid(params)) return false;
    const YespowerVersion version = params.version;
    const uint32_t N = params.n;
    const uint32_t r = params.r;
    const uint8_t* pers = params.pers;
    const size_t pers_size = params.pers_size;

    const size_t b_size = static_cast<size_t>(128) * r;
    const size_t v_size = b_size * N;
    v_.resize(v_size / sizeof(uint32_t));
    b_.resize(b_size / sizeof(uint32_t));
    x_.resize(b_size / sizeof(uint32_t));

    PwxContext ctx;
    ctx.version = version;
    if (version == YespowerVersion::V0_5) {
        ctx.salsa20_rounds = 8;
        ctx.pwx_rounds = kPwxRounds05;
        ctx.swidth = kSwidth05;
        ctx.sbytes = 2 * swidth_to_sbytes1(ctx.swidth);
    } else {
        ctx.salsa20_rounds = 2;
        ctx.pwx_rounds = kPwxRounds10;
        ctx.swidth = kSwidth10;
        ctx.sbytes = 3 * swidth_to_sbytes1(ctx.swidth);
    }
    s_.resize(ctx.sbytes / sizeof(uint32_t));
    ctx.s = s_.data();
    ctx.s0 = reinterpret_cast<uint32_t (*)[2]>(s_.data());
    ctx.s1 = ctx.s0 + (static_cast<size_t>(1) << ctx.swidth) * kPwxSimple;
    ctx.s2 = ctx.s1 + (static_cast<size_t>(1) << ctx.swidth) * kPwxSimple;
    ctx.smask = swidth_to_smask(ctx.swidth);
    ctx.w = 0;

    uint8_t sha[32];
    digest256(params.blake2b, src, src_size, sha);

    const uint8_t* salt = src;
    size_t salt_size = src_size;
    if (version != YespowerVersion::V0_5) {
        if (pers) {
            salt = pers;
            salt_size = pers_size;
        } else {
            salt_size = 0;
        }
    }

    pbkdf2_single(params.blake2b, sha, sizeof(sha), salt, salt_size, reinterpret_cast<uint8_t*>(b_.data()), b_size);
    std::memcpy(sha, b_.data(), sizeof(sha));

    smix(b_.data(), r, N, v_.data(), x_.data(), &ctx);

    if (version == YespowerVersion::V0_5) {
        pbkdf2_hmac_sha256_single(sha, sizeof(sha), reinterpret_cast<const uint8_t*>(b_.data()), b_size, out, 32);
        if (pers) {
            hmac256(false, out, 32, pers, pers_size, sha);
            digest256(false, sha, sizeof(sha), out);
        }
    } else {
        hmac256(params.blake2b, reinterpret_cast<const uint8_t*>(b_.data()) + b_size - 64, 64, sha, sizeof(sha), out);
    }
    return true;
}

}
