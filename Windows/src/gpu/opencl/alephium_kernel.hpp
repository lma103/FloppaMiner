#pragma once

namespace floppa {

inline constexpr unsigned kAlephiumResultSlots = 1024;
inline constexpr unsigned kAlephiumResultsCanary = 0x5AFEC0DEu;
inline constexpr unsigned kAlephiumMaxBlocks = 16;

inline constexpr const char* kAlephiumKernelSource = R"CLC(
#define ALPH_RESULT_SLOTS 1024u

__constant uint blake3_iv[8] = {0x6A09E667u, 0xBB67AE85u, 0x3C6EF372u, 0xA54FF53Au,
                                0x510E527Fu, 0x9B05688Cu, 0x1F83D9ABu, 0x5BE0CD19u};
__constant uchar blake3_perm[16] = {2, 6, 3, 10, 7, 0, 4, 13, 1, 11, 12, 5, 9, 14, 15, 8};

#define ROTR32(x, n) rotate((uint)(x), (uint)(32 - (n)))
#define BG(a, b, c, d, mx, my) \
    s[a] = s[a] + s[b] + (mx); s[d] = ROTR32(s[d] ^ s[a], 16); s[c] = s[c] + s[d]; s[b] = ROTR32(s[b] ^ s[c], 12); \
    s[a] = s[a] + s[b] + (my); s[d] = ROTR32(s[d] ^ s[a], 8);  s[c] = s[c] + s[d]; s[b] = ROTR32(s[b] ^ s[c], 7);

void blake3_compress(const uint cv[8], uint m[16], uint block_len, uint flags, uint out[8]) {
    uint s[16];
#pragma unroll
    for (int i = 0; i < 8; ++i) s[i] = cv[i];
    s[8] = 0x6A09E667u;
    s[9] = 0xBB67AE85u;
    s[10] = 0x3C6EF372u;
    s[11] = 0xA54FF53Au;
    s[12] = 0u;
    s[13] = 0u;
    s[14] = block_len;
    s[15] = flags;
#pragma unroll
    for (int round = 0; round < 7; ++round) {
        BG(0, 4, 8, 12, m[0], m[1])
        BG(1, 5, 9, 13, m[2], m[3])
        BG(2, 6, 10, 14, m[4], m[5])
        BG(3, 7, 11, 15, m[6], m[7])
        BG(0, 5, 10, 15, m[8], m[9])
        BG(1, 6, 11, 12, m[10], m[11])
        BG(2, 7, 8, 13, m[12], m[13])
        BG(3, 4, 9, 14, m[14], m[15])
        uint p[16];
#pragma unroll
        for (int i = 0; i < 16; ++i) p[i] = m[blake3_perm[i]];
#pragma unroll
        for (int i = 0; i < 16; ++i) m[i] = p[i];
    }
#pragma unroll
    for (int i = 0; i < 8; ++i) out[i] = s[i] ^ s[i + 8];
}

inline uint bswap32(uint x) { return (x >> 24) | ((x >> 8) & 0xff00u) | ((x << 8) & 0xff0000u) | (x << 24); }

void alephium_hash_words(__constant uint* message, uint message_len, uint block_count, ulong nonce_number, uint hash[8]) {
    uint cv[8];
#pragma unroll
    for (int i = 0; i < 8; ++i) cv[i] = blake3_iv[i];
    for (uint block = 0u; block < block_count; ++block) {
        uint m[16];
#pragma unroll
        for (int i = 0; i < 16; ++i) m[i] = message[block * 16u + (uint)i];
        if (block == 0u) {
            m[0] = bswap32((uint)(nonce_number >> 32));
            m[1] = bswap32((uint)nonce_number);
        }
        const uint last = block + 1u == block_count ? 1u : 0u;
        const uint block_len = last ? message_len - block * 64u : 64u;
        const uint flags = (block == 0u ? 1u : 0u) | (last ? 10u : 0u);
        uint out[8];
        blake3_compress(cv, m, block_len, flags, out);
#pragma unroll
        for (int i = 0; i < 8; ++i) cv[i] = out[i];
    }
    uint m2[16];
#pragma unroll
    for (int i = 0; i < 8; ++i) m2[i] = cv[i];
#pragma unroll
    for (int i = 8; i < 16; ++i) m2[i] = 0u;
    uint iv[8];
#pragma unroll
    for (int i = 0; i < 8; ++i) iv[i] = blake3_iv[i];
    blake3_compress(iv, m2, 32u, 11u, hash);
}

__kernel void alephium_search(__global uint* results, __constant uint* message, uint message_len, uint block_count,
                              __constant ulong* target, uint chain, ulong base, uint count) {
    uint gid = (uint)get_global_id(0);
    if (gid >= count) return;
    uint h[8];
    alephium_hash_words(message, message_len, block_count, base + (ulong)gid, h);
    if (((h[7] >> 24) & 15u) != chain) return;
    int meets = 1;
#pragma unroll
    for (int k = 0; k < 4; ++k) {
        const ulong value = ((ulong)bswap32(h[2 * k]) << 32) | (ulong)bswap32(h[2 * k + 1]);
        const ulong limit = target[k];
        if (meets == 1 && value != limit) meets = value < limit ? 2 : 0;
    }
    if (meets != 0) {
        atomic_xchg(&results[1u + (gid % ALPH_RESULT_SLOTS)], gid + 1u);
        atomic_inc(&results[0]);
    }
}

__kernel void alephium_hashes(__global uint* out, __constant uint* message, uint message_len, uint block_count, ulong base,
                              uint count) {
    uint gid = (uint)get_global_id(0);
    if (gid >= count) return;
    uint h[8];
    alephium_hash_words(message, message_len, block_count, base + (ulong)gid, h);
#pragma unroll
    for (int i = 0; i < 8; ++i) out[8u * gid + (uint)i] = h[i];
}
)CLC";

}
