#include "crypto/sha256d_scan.hpp"

#include <atomic>
#include <cstring>

#if defined(FLOPPA_SHA256D_FORCE_ARM)
#define FLOPPA_SHA256D_ARM 1
#include "arm_neon_shim.hpp"
#elif defined(__x86_64__) || defined(_M_X64)
#define FLOPPA_SHA256D_X86 1
#include <immintrin.h>
#if defined(_MSC_VER)
#include <intrin.h>
#else
#include <cpuid.h>
#endif
#elif defined(__aarch64__) || defined(_M_ARM64)
#define FLOPPA_SHA256D_ARM 1
#if defined(_MSC_VER)
#include <arm64_neon.h>
#include <windows.h>
#else
#include <arm_neon.h>
#include <asm/hwcap.h>
#include <sys/auxv.h>
#endif
#endif

namespace floppa {
namespace {

constexpr uint32_t kRoundConstants[64] = {
    0x428a2f98, 0x71374491, 0xb5c0fbcf, 0xe9b5dba5, 0x3956c25b, 0x59f111f1, 0x923f82a4, 0xab1c5ed5, 0xd807aa98, 0x12835b01,
    0x243185be, 0x550c7dc3, 0x72be5d74, 0x80deb1fe, 0x9bdc06a7, 0xc19bf174, 0xe49b69c1, 0xefbe4786, 0x0fc19dc6, 0x240ca1cc,
    0x2de92c6f, 0x4a7484aa, 0x5cb0a9dc, 0x76f988da, 0x983e5152, 0xa831c66d, 0xb00327c8, 0xbf597fc7, 0xc6e00bf3, 0xd5a79147,
    0x06ca6351, 0x14292967, 0x27b70a85, 0x2e1b2138, 0x4d2c6dfc, 0x53380d13, 0x650a7354, 0x766a0abb, 0x81c2c92e, 0x92722c85,
    0xa2bfe8a1, 0xa81a664b, 0xc24b8b70, 0xc76c51a3, 0xd192e819, 0xd6990624, 0xf40e3585, 0x106aa070, 0x19a4c116, 0x1e376c08,
    0x2748774c, 0x34b0bcb5, 0x391c0cb3, 0x4ed8aa4a, 0x5b9cca4f, 0x682e6ff3, 0x748f82ee, 0x78a5636f, 0x84c87814, 0x8cc70208,
    0x90befffa, 0xa4506ceb, 0xbef9a3f7, 0xc67178f2,
};

constexpr uint32_t kInitialState[8] = {0x6a09e667, 0xbb67ae85, 0x3c6ef372, 0xa54ff53a,
                                       0x510e527f, 0x9b05688c, 0x1f83d9ab, 0x5be0cd19};

inline uint32_t rotr32(uint32_t value, unsigned bits) { return (value >> bits) | (value << (32 - bits)); }

inline uint32_t bswap32(uint32_t value) {
    return (value >> 24) | ((value >> 8) & 0x0000ff00u) | ((value << 8) & 0x00ff0000u) | (value << 24);
}

inline uint32_t load_be32(const uint8_t* p) {
    return static_cast<uint32_t>(p[0]) << 24 | static_cast<uint32_t>(p[1]) << 16 | static_cast<uint32_t>(p[2]) << 8 | p[3];
}

void compress_scalar(uint32_t state[8], const uint32_t block[16]) {
    uint32_t w[64];
    std::memcpy(w, block, 16 * sizeof(uint32_t));
    for (int i = 16; i < 64; ++i) {
        const uint32_t s0 = rotr32(w[i - 15], 7) ^ rotr32(w[i - 15], 18) ^ (w[i - 15] >> 3);
        const uint32_t s1 = rotr32(w[i - 2], 17) ^ rotr32(w[i - 2], 19) ^ (w[i - 2] >> 10);
        w[i] = w[i - 16] + s0 + w[i - 7] + s1;
    }
    uint32_t a = state[0], b = state[1], c = state[2], d = state[3], e = state[4], f = state[5], g = state[6], h = state[7];
    for (int i = 0; i < 64; ++i) {
        const uint32_t s1 = rotr32(e, 6) ^ rotr32(e, 11) ^ rotr32(e, 25);
        const uint32_t choose = (e & f) ^ (~e & g);
        const uint32_t t1 = h + s1 + choose + kRoundConstants[i] + w[i];
        const uint32_t s0 = rotr32(a, 2) ^ rotr32(a, 13) ^ rotr32(a, 22);
        const uint32_t majority = (a & b) ^ (a & c) ^ (b & c);
        const uint32_t t2 = s0 + majority;
        h = g;
        g = f;
        f = e;
        e = d + t1;
        d = c;
        c = b;
        b = a;
        a = t1 + t2;
    }
    state[0] += a;
    state[1] += b;
    state[2] += c;
    state[3] += d;
    state[4] += e;
    state[5] += f;
    state[6] += g;
    state[7] += h;
}

void second_block(const Sha256dJob& job, uint32_t nonce, uint32_t block[16]) {
    block[0] = job.tail[0];
    block[1] = job.tail[1];
    block[2] = job.tail[2];
    block[3] = bswap32(nonce);
    block[4] = 0x80000000u;
    for (int i = 5; i < 15; ++i) block[i] = 0;
    block[15] = 640;
}

void digest_block(const uint32_t digest[8], uint32_t block[16]) {
    for (int i = 0; i < 8; ++i) block[i] = digest[i];
    block[8] = 0x80000000u;
    for (int i = 9; i < 15; ++i) block[i] = 0;
    block[15] = 256;
}

void hash_words(const Sha256dJob& job, uint32_t nonce, uint32_t out[8]) {
    uint32_t block[16];
    uint32_t inner[8];
    std::memcpy(inner, job.midstate, sizeof(inner));
    second_block(job, nonce, block);
    compress_scalar(inner, block);
    std::memcpy(out, kInitialState, sizeof(uint32_t) * 8);
    digest_block(inner, block);
    compress_scalar(out, block);
}

#if defined(FLOPPA_SHA256D_X86)

#if defined(_MSC_VER)
#define FLOPPA_SHANI_TARGET
#else
#define FLOPPA_SHANI_TARGET __attribute__((target("sha,sse4.1,ssse3")))
#endif

FLOPPA_SHANI_TARGET void compress_shani(uint32_t state[8], const uint32_t block[16]) {
    __m128i tmp = _mm_loadu_si128(reinterpret_cast<const __m128i*>(&state[0]));
    __m128i state1 = _mm_loadu_si128(reinterpret_cast<const __m128i*>(&state[4]));
    tmp = _mm_shuffle_epi32(tmp, 0xB1);
    state1 = _mm_shuffle_epi32(state1, 0x1B);
    __m128i state0 = _mm_alignr_epi8(tmp, state1, 8);
    state1 = _mm_blend_epi16(state1, tmp, 0xF0);
    const __m128i saved0 = state0;
    const __m128i saved1 = state1;

    __m128i msg[16];
    for (int g = 0; g < 4; ++g) msg[g] = _mm_loadu_si128(reinterpret_cast<const __m128i*>(block + 4 * g));
    for (int g = 4; g < 16; ++g) {
        __m128i t = _mm_sha256msg1_epu32(msg[g - 4], msg[g - 3]);
        t = _mm_add_epi32(t, _mm_alignr_epi8(msg[g - 1], msg[g - 2], 4));
        msg[g] = _mm_sha256msg2_epu32(t, msg[g - 1]);
    }
    for (int g = 0; g < 16; ++g) {
        __m128i m = _mm_add_epi32(msg[g], _mm_loadu_si128(reinterpret_cast<const __m128i*>(kRoundConstants + 4 * g)));
        state1 = _mm_sha256rnds2_epu32(state1, state0, m);
        m = _mm_shuffle_epi32(m, 0x0E);
        state0 = _mm_sha256rnds2_epu32(state0, state1, m);
    }

    state0 = _mm_add_epi32(state0, saved0);
    state1 = _mm_add_epi32(state1, saved1);
    tmp = _mm_shuffle_epi32(state0, 0x1B);
    state1 = _mm_shuffle_epi32(state1, 0xB1);
    state0 = _mm_blend_epi16(tmp, state1, 0xF0);
    state1 = _mm_alignr_epi8(state1, tmp, 8);
    _mm_storeu_si128(reinterpret_cast<__m128i*>(&state[0]), state0);
    _mm_storeu_si128(reinterpret_cast<__m128i*>(&state[4]), state1);
}

struct ShaniState {
    __m128i abef;
    __m128i cdgh;
};

FLOPPA_SHANI_TARGET inline ShaniState shani_load(const uint32_t state[8]) {
    __m128i tmp = _mm_loadu_si128(reinterpret_cast<const __m128i*>(&state[0]));
    __m128i cdgh = _mm_loadu_si128(reinterpret_cast<const __m128i*>(&state[4]));
    tmp = _mm_shuffle_epi32(tmp, 0xB1);
    cdgh = _mm_shuffle_epi32(cdgh, 0x1B);
    ShaniState out;
    out.abef = _mm_alignr_epi8(tmp, cdgh, 8);
    out.cdgh = _mm_blend_epi16(cdgh, tmp, 0xF0);
    return out;
}

FLOPPA_SHANI_TARGET inline void shani_store(uint32_t state[8], ShaniState value) {
    const __m128i tmp = _mm_shuffle_epi32(value.abef, 0x1B);
    const __m128i cdgh = _mm_shuffle_epi32(value.cdgh, 0xB1);
    _mm_storeu_si128(reinterpret_cast<__m128i*>(&state[0]), _mm_blend_epi16(tmp, cdgh, 0xF0));
    _mm_storeu_si128(reinterpret_cast<__m128i*>(&state[4]), _mm_alignr_epi8(cdgh, tmp, 8));
}

FLOPPA_SHANI_TARGET inline void shani_schedule(__m128i msg[16], const uint32_t block[16]) {
    for (int g = 0; g < 4; ++g) msg[g] = _mm_loadu_si128(reinterpret_cast<const __m128i*>(block + 4 * g));
    for (int g = 4; g < 16; ++g) {
        __m128i t = _mm_sha256msg1_epu32(msg[g - 4], msg[g - 3]);
        t = _mm_add_epi32(t, _mm_alignr_epi8(msg[g - 1], msg[g - 2], 4));
        msg[g] = _mm_sha256msg2_epu32(t, msg[g - 1]);
    }
}

FLOPPA_SHANI_TARGET inline void shani_rounds(ShaniState& state, __m128i msg, const uint32_t* constants) {
    __m128i m = _mm_add_epi32(msg, _mm_loadu_si128(reinterpret_cast<const __m128i*>(constants)));
    state.cdgh = _mm_sha256rnds2_epu32(state.cdgh, state.abef, m);
    m = _mm_shuffle_epi32(m, 0x0E);
    state.abef = _mm_sha256rnds2_epu32(state.abef, state.cdgh, m);
}

constexpr uint32_t kShaniLanes = 4;

template <uint32_t N>
FLOPPA_SHANI_TARGET void compress_shani_lanes(uint32_t (*states)[8], const uint32_t (*blocks)[16]) {
    ShaniState lane[N];
    ShaniState saved[N];
    __m128i msg[N][16];
    for (uint32_t k = 0; k < N; ++k) {
        lane[k] = shani_load(states[k]);
        saved[k] = lane[k];
        shani_schedule(msg[k], blocks[k]);
    }
    for (int g = 0; g < 16; ++g)
        for (uint32_t k = 0; k < N; ++k) shani_rounds(lane[k], msg[k][g], kRoundConstants + 4 * g);
    for (uint32_t k = 0; k < N; ++k) {
        lane[k].abef = _mm_add_epi32(lane[k].abef, saved[k].abef);
        lane[k].cdgh = _mm_add_epi32(lane[k].cdgh, saved[k].cdgh);
        shani_store(states[k], lane[k]);
    }
}

FLOPPA_SHANI_TARGET void scan_shani_impl(const Sha256dJob& job, uint32_t first, uint32_t count, uint32_t top_limit,
                                         std::vector<uint32_t>& hits);

FLOPPA_SHANI_TARGET void scan_shani_lanes_impl(const Sha256dJob& job, uint32_t first, uint32_t count, uint32_t top_limit,
                                               std::vector<uint32_t>& hits) {
    constexpr uint32_t N = kShaniLanes;
    uint32_t blocks[N][16];
    uint32_t inner[N][8];
    uint32_t outer[N][8];
    uint32_t digest[N][16];
    for (uint32_t k = 0; k < N; ++k) {
        second_block(job, first, blocks[k]);
        digest[k][8] = 0x80000000u;
        for (int j = 9; j < 15; ++j) digest[k][j] = 0;
        digest[k][15] = 256;
    }
    uint32_t i = 0;
    for (; i + N <= count; i += N) {
        for (uint32_t k = 0; k < N; ++k) {
            blocks[k][3] = bswap32(first + i + k);
            std::memcpy(inner[k], job.midstate, sizeof(inner[k]));
        }
        compress_shani_lanes<N>(inner, blocks);
        for (uint32_t k = 0; k < N; ++k) {
            std::memcpy(digest[k], inner[k], sizeof(inner[k]));
            std::memcpy(outer[k], kInitialState, sizeof(outer[k]));
        }
        compress_shani_lanes<N>(outer, digest);
        for (uint32_t k = 0; k < N; ++k)
            if (bswap32(outer[k][7]) <= top_limit) hits.push_back(first + i + k);
    }
    if (i < count) scan_shani_impl(job, first + i, count - i, top_limit, hits);
}

FLOPPA_SHANI_TARGET void scan_shani_impl(const Sha256dJob& job, uint32_t first, uint32_t count, uint32_t top_limit,
                                         std::vector<uint32_t>& hits) {
    uint32_t block[16];
    uint32_t inner[8];
    uint32_t outer[8];
    second_block(job, first, block);
    for (uint32_t i = 0; i < count; ++i) {
        const uint32_t nonce = first + i;
        block[3] = bswap32(nonce);
        std::memcpy(inner, job.midstate, sizeof(inner));
        compress_shani(inner, block);
        uint32_t digest[16];
        std::memcpy(digest, inner, sizeof(inner));
        digest[8] = 0x80000000u;
        for (int k = 9; k < 15; ++k) digest[k] = 0;
        digest[15] = 256;
        std::memcpy(outer, kInitialState, sizeof(outer));
        compress_shani(outer, digest);
        if (bswap32(outer[7]) <= top_limit) hits.push_back(nonce);
    }
}

bool detect_shani() {
#if defined(_MSC_VER)
    int regs[4] = {0, 0, 0, 0};
    __cpuid(regs, 0);
    if (regs[0] < 7) return false;
    __cpuid(regs, 1);
    const bool ssse3 = (regs[2] & (1 << 9)) != 0;
    const bool sse41 = (regs[2] & (1 << 19)) != 0;
    __cpuidex(regs, 7, 0);
    const bool sha = (regs[1] & (1 << 29)) != 0;
#else
    unsigned eax = 0, ebx = 0, ecx = 0, edx = 0;
    if (!__get_cpuid(0, &eax, &ebx, &ecx, &edx) || eax < 7) return false;
    __get_cpuid(1, &eax, &ebx, &ecx, &edx);
    const bool ssse3 = (ecx & (1u << 9)) != 0;
    const bool sse41 = (ecx & (1u << 19)) != 0;
    __cpuid_count(7, 0, eax, ebx, ecx, edx);
    const bool sha = (ebx & (1u << 29)) != 0;
#endif
    return ssse3 && sse41 && sha;
}

#endif

#if defined(FLOPPA_SHA256D_ARM)

#if defined(FLOPPA_SHA256D_FORCE_ARM)
#define FLOPPA_SHA2_TARGET
#elif defined(__clang__)
#define FLOPPA_SHA2_TARGET __attribute__((target("sha2")))
#elif defined(__GNUC__)
#define FLOPPA_SHA2_TARGET __attribute__((target("+crypto")))
#else
#define FLOPPA_SHA2_TARGET
#endif

constexpr uint32_t kArmLanes = 2;

struct ArmState {
    uint32x4_t abcd;
    uint32x4_t efgh;
};

FLOPPA_SHA2_TARGET inline void arm_rounds(ArmState& state, uint32x4_t message, const uint32_t* constants) {
    const uint32x4_t wk = vaddq_u32(message, vld1q_u32(constants));
    const uint32x4_t previous = state.abcd;
    state.abcd = vsha256hq_u32(state.abcd, state.efgh, wk);
    state.efgh = vsha256h2q_u32(state.efgh, previous, wk);
}

template <uint32_t N, bool Schedule>
FLOPPA_SHA2_TARGET inline void arm_group_set(ArmState (&lane)[N], uint32x4_t (&message)[N][4], const uint32_t* constants) {
    for (uint32_t k = 0; k < N; ++k) arm_rounds(lane[k], message[k][0], constants);
    if (Schedule)
        for (uint32_t k = 0; k < N; ++k)
            message[k][0] = vsha256su1q_u32(vsha256su0q_u32(message[k][0], message[k][1]), message[k][2], message[k][3]);
    for (uint32_t k = 0; k < N; ++k) arm_rounds(lane[k], message[k][1], constants + 4);
    if (Schedule)
        for (uint32_t k = 0; k < N; ++k)
            message[k][1] = vsha256su1q_u32(vsha256su0q_u32(message[k][1], message[k][2]), message[k][3], message[k][0]);
    for (uint32_t k = 0; k < N; ++k) arm_rounds(lane[k], message[k][2], constants + 8);
    if (Schedule)
        for (uint32_t k = 0; k < N; ++k)
            message[k][2] = vsha256su1q_u32(vsha256su0q_u32(message[k][2], message[k][3]), message[k][0], message[k][1]);
    for (uint32_t k = 0; k < N; ++k) arm_rounds(lane[k], message[k][3], constants + 12);
    if (Schedule)
        for (uint32_t k = 0; k < N; ++k)
            message[k][3] = vsha256su1q_u32(vsha256su0q_u32(message[k][3], message[k][0]), message[k][1], message[k][2]);
}

template <uint32_t N>
FLOPPA_SHA2_TARGET void compress_arm_lanes(const uint32_t init[8], const uint32_t (*blocks)[16], uint32_t (*out)[8]) {
    const ArmState start{vld1q_u32(init), vld1q_u32(init + 4)};
    ArmState lane[N];
    uint32x4_t message[N][4];
    for (uint32_t k = 0; k < N; ++k) {
        lane[k] = start;
        for (int g = 0; g < 4; ++g) message[k][g] = vld1q_u32(blocks[k] + 4 * g);
    }
    arm_group_set<N, true>(lane, message, kRoundConstants);
    arm_group_set<N, true>(lane, message, kRoundConstants + 16);
    arm_group_set<N, true>(lane, message, kRoundConstants + 32);
    arm_group_set<N, false>(lane, message, kRoundConstants + 48);
    for (uint32_t k = 0; k < N; ++k) {
        vst1q_u32(out[k], vaddq_u32(lane[k].abcd, start.abcd));
        vst1q_u32(out[k] + 4, vaddq_u32(lane[k].efgh, start.efgh));
    }
}

template <uint32_t N>
FLOPPA_SHA2_TARGET void scan_arm_lanes(const Sha256dJob& job, uint32_t first, uint32_t count, uint32_t top_limit,
                                       uint32_t& done, std::vector<uint32_t>& hits) {
    uint32_t blocks[N][16];
    uint32_t inner[N][8];
    uint32_t outer[N][8];
    uint32_t digest[N][16];
    for (uint32_t k = 0; k < N; ++k) {
        second_block(job, first, blocks[k]);
        digest[k][8] = 0x80000000u;
        for (int j = 9; j < 15; ++j) digest[k][j] = 0;
        digest[k][15] = 256;
    }
    for (; done + N <= count; done += N) {
        for (uint32_t k = 0; k < N; ++k) blocks[k][3] = bswap32(first + done + k);
        compress_arm_lanes<N>(job.midstate, blocks, inner);
        for (uint32_t k = 0; k < N; ++k) std::memcpy(digest[k], inner[k], sizeof(inner[k]));
        compress_arm_lanes<N>(kInitialState, digest, outer);
        for (uint32_t k = 0; k < N; ++k)
            if (bswap32(outer[k][7]) <= top_limit) hits.push_back(first + done + k);
    }
}

FLOPPA_SHA2_TARGET void scan_arm_impl(const Sha256dJob& job, uint32_t first, uint32_t count, uint32_t top_limit,
                                      std::vector<uint32_t>& hits) {
    uint32_t done = 0;
    scan_arm_lanes<kArmLanes>(job, first, count, top_limit, done, hits);
    scan_arm_lanes<1>(job, first, count, top_limit, done, hits);
}

bool detect_arm_sha2() {
#if defined(FLOPPA_SHA256D_FORCE_ARM)
    return true;
#elif defined(_MSC_VER)
    return IsProcessorFeaturePresent(PF_ARM_V8_CRYPTO_INSTRUCTIONS_AVAILABLE) != 0;
#else
    return (getauxval(AT_HWCAP) & HWCAP_SHA2) != 0;
#endif
}

#endif

std::atomic<bool> g_hardware_allowed{true};

}

void sha256d_prepare(const uint8_t header[kSha256dHeaderSize], Sha256dJob& out) {
    uint32_t block[16];
    for (int i = 0; i < 16; ++i) block[i] = load_be32(header + 4 * i);
    std::memcpy(out.midstate, kInitialState, sizeof(out.midstate));
    compress_scalar(out.midstate, block);
    for (int i = 0; i < 3; ++i) out.tail[i] = load_be32(header + 64 + 4 * i);
}

uint32_t sha256d_top_word(const Sha256dJob& job, uint32_t nonce) {
    uint32_t words[8];
    hash_words(job, nonce, words);
    return bswap32(words[7]);
}

void sha256d_hash(const Sha256dJob& job, uint32_t nonce, uint8_t out[32]) {
    uint32_t words[8];
    hash_words(job, nonce, words);
    for (int i = 0; i < 8; ++i) {
        out[4 * i] = static_cast<uint8_t>(words[i] >> 24);
        out[4 * i + 1] = static_cast<uint8_t>(words[i] >> 16);
        out[4 * i + 2] = static_cast<uint8_t>(words[i] >> 8);
        out[4 * i + 3] = static_cast<uint8_t>(words[i]);
    }
}

bool sha256d_hardware_available() {
    if (!g_hardware_allowed.load(std::memory_order_relaxed)) return false;
#if defined(FLOPPA_SHA256D_X86)
    static const bool available = detect_shani();
    return available;
#elif defined(FLOPPA_SHA256D_ARM)
    static const bool available = detect_arm_sha2();
    return available;
#else
    return false;
#endif
}

void sha256d_set_hardware_allowed(bool allowed) { g_hardware_allowed.store(allowed, std::memory_order_relaxed); }

const char* sha256d_scan_implementation() {
    if (!sha256d_hardware_available()) return "portable";
#if defined(FLOPPA_SHA256D_X86)
    return "SHA-NI";
#else
    return "ARMv8 SHA2";
#endif
}

void sha256d_scan_scalar(const Sha256dJob& job, uint32_t first, uint32_t count, uint32_t top_limit, std::vector<uint32_t>& hits) {
    for (uint32_t i = 0; i < count; ++i) {
        const uint32_t nonce = first + i;
        if (sha256d_top_word(job, nonce) <= top_limit) hits.push_back(nonce);
    }
}

void sha256d_scan_hardware(const Sha256dJob& job, uint32_t first, uint32_t count, uint32_t top_limit, std::vector<uint32_t>& hits) {
    if (sha256d_hardware_available()) {
#if defined(FLOPPA_SHA256D_X86)
        scan_shani_lanes_impl(job, first, count, top_limit, hits);
        return;
#elif defined(FLOPPA_SHA256D_ARM)
        scan_arm_impl(job, first, count, top_limit, hits);
        return;
#endif
    }
    sha256d_scan_scalar(job, first, count, top_limit, hits);
}

void sha256d_scan(const Sha256dJob& job, uint32_t first, uint32_t count, uint32_t top_limit, std::vector<uint32_t>& hits) {
    sha256d_scan_hardware(job, first, count, top_limit, hits);
}

}
