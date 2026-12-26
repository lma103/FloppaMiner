#include "crypto/argon2d.hpp"

#include <cstring>

#include "crypto/blake2b.hpp"

namespace floppa {
namespace {

constexpr size_t kBlockWords = 128;
constexpr size_t kBlockBytes = 1024;

inline uint64_t rotr64(uint64_t value, unsigned bits) { return (value >> bits) | (value << (64 - bits)); }

inline uint64_t load64(const uint8_t* p) {
    uint64_t v = 0;
    for (int i = 7; i >= 0; --i) v = (v << 8) | p[i];
    return v;
}

inline void store64(uint8_t* p, uint64_t v) {
    for (int i = 0; i < 8; ++i) p[i] = static_cast<uint8_t>(v >> (8 * i));
}

inline void store32(uint8_t* p, uint32_t v) {
    for (int i = 0; i < 4; ++i) p[i] = static_cast<uint8_t>(v >> (8 * i));
}

inline uint64_t mul_add(uint64_t a, uint64_t b) { return a + b + 2 * (a & 0xffffffffull) * (b & 0xffffffffull); }

inline void mix(uint64_t& a, uint64_t& b, uint64_t& c, uint64_t& d) {
    a = mul_add(a, b);
    d = rotr64(d ^ a, 32);
    c = mul_add(c, d);
    b = rotr64(b ^ c, 24);
    a = mul_add(a, b);
    d = rotr64(d ^ a, 16);
    c = mul_add(c, d);
    b = rotr64(b ^ c, 63);
}

void permute(uint64_t* v0, uint64_t* v1, uint64_t* v2, uint64_t* v3, uint64_t* v4, uint64_t* v5, uint64_t* v6, uint64_t* v7,
             uint64_t* v8, uint64_t* v9, uint64_t* v10, uint64_t* v11, uint64_t* v12, uint64_t* v13, uint64_t* v14, uint64_t* v15) {
    mix(*v0, *v4, *v8, *v12);
    mix(*v1, *v5, *v9, *v13);
    mix(*v2, *v6, *v10, *v14);
    mix(*v3, *v7, *v11, *v15);
    mix(*v0, *v5, *v10, *v15);
    mix(*v1, *v6, *v11, *v12);
    mix(*v2, *v7, *v8, *v13);
    mix(*v3, *v4, *v9, *v14);
}

void fill_block(const uint64_t* prev, const uint64_t* ref, uint64_t* next, bool xor_into_next) {
    uint64_t r[kBlockWords];
    uint64_t z[kBlockWords];
    for (size_t i = 0; i < kBlockWords; ++i) {
        r[i] = prev[i] ^ ref[i];
        z[i] = r[i];
    }
    for (size_t row = 0; row < 8; ++row) {
        uint64_t* w = z + 16 * row;
        permute(w, w + 1, w + 2, w + 3, w + 4, w + 5, w + 6, w + 7, w + 8, w + 9, w + 10, w + 11, w + 12, w + 13, w + 14, w + 15);
    }
    for (size_t col = 0; col < 8; ++col) {
        uint64_t* w = z + 2 * col;
        permute(w, w + 1, w + 16, w + 17, w + 32, w + 33, w + 48, w + 49, w + 64, w + 65, w + 80, w + 81, w + 96, w + 97, w + 112, w + 113);
    }
    if (xor_into_next) {
        for (size_t i = 0; i < kBlockWords; ++i) next[i] ^= z[i] ^ r[i];
    } else {
        for (size_t i = 0; i < kBlockWords; ++i) next[i] = z[i] ^ r[i];
    }
}

void variable_hash(uint32_t tag_size, const uint8_t* input, size_t input_size, uint8_t* out) {
    std::vector<uint8_t> message(4 + input_size);
    store32(message.data(), tag_size);
    if (input_size) std::memcpy(message.data() + 4, input, input_size);
    if (tag_size <= 64) {
        blake2b(out, tag_size, message.data(), message.size());
        return;
    }
    const uint32_t blocks = (tag_size + 31) / 32 - 2;
    uint8_t v[64];
    blake2b(v, 64, message.data(), message.size());
    std::memcpy(out, v, 32);
    size_t produced = 32;
    for (uint32_t i = 2; i <= blocks; ++i) {
        uint8_t next[64];
        blake2b(next, 64, v, 64);
        std::memcpy(v, next, 64);
        std::memcpy(out + produced, v, 32);
        produced += 32;
    }
    blake2b(out + produced, tag_size - 32 * blocks, v, 64);
}

}

bool argon2d_params_valid(const Argon2dParams& p, size_t tag_size) {
    if (p.iterations == 0 || p.lanes == 0 || p.lanes > 255 || tag_size < 4 || tag_size > 1024) return false;
    if (p.version != kArgon2Version10 && p.version != kArgon2Version13) return false;
    if (p.memory_kib < 8 * p.lanes || p.memory_kib > kArgon2dMaxMemoryKib) return false;
    return true;
}

bool Argon2dHasher::hash(const uint8_t* password, size_t password_size, const uint8_t* salt, size_t salt_size, const Argon2dParams& params,
                         uint8_t* out, size_t out_size, const uint8_t* secret, size_t secret_size, const uint8_t* ad, size_t ad_size) {
    if (!argon2d_params_valid(params, out_size) || !out) return false;
    if ((password_size && !password) || (salt_size && !salt) || (secret_size && !secret) || (ad_size && !ad)) return false;

    std::vector<uint8_t> prehash_input;
    auto put32 = [&](uint32_t v) {
        uint8_t b[4];
        store32(b, v);
        prehash_input.insert(prehash_input.end(), b, b + 4);
    };
    auto put_bytes = [&](const uint8_t* data, size_t size) {
        put32(static_cast<uint32_t>(size));
        if (size) prehash_input.insert(prehash_input.end(), data, data + size);
    };
    put32(params.lanes);
    put32(static_cast<uint32_t>(out_size));
    put32(params.memory_kib);
    put32(params.iterations);
    put32(params.version);
    put32(0);
    put_bytes(password, password_size);
    put_bytes(salt, salt_size);
    put_bytes(secret, secret_size);
    put_bytes(ad, ad_size);
    uint8_t h0[72];
    blake2b(h0, 64, prehash_input.data(), prehash_input.size());

    const uint32_t lanes = params.lanes;
    const uint32_t lane_length = 4 * (params.memory_kib / (4 * lanes));
    const uint32_t segment_length = lane_length / 4;
    memory_.resize(static_cast<size_t>(lane_length) * lanes * kBlockWords);
    auto block_at = [&](uint32_t lane, uint32_t index) { return memory_.data() + (static_cast<size_t>(lane) * lane_length + index) * kBlockWords; };

    for (uint32_t lane = 0; lane < lanes; ++lane) {
        for (uint32_t index = 0; index < 2; ++index) {
            store32(h0 + 64, index);
            store32(h0 + 68, lane);
            uint8_t bytes[kBlockBytes];
            variable_hash(kBlockBytes, h0, 72, bytes);
            uint64_t* block = block_at(lane, index);
            for (size_t w = 0; w < kBlockWords; ++w) block[w] = load64(bytes + 8 * w);
        }
    }

    for (uint32_t pass = 0; pass < params.iterations; ++pass) {
        for (uint32_t slice = 0; slice < 4; ++slice) {
            for (uint32_t lane = 0; lane < lanes; ++lane) {
                const uint32_t first = (pass == 0 && slice == 0) ? 2 : 0;
                for (uint32_t index = first; index < segment_length; ++index) {
                    const uint32_t position = slice * segment_length + index;
                    const uint32_t previous = (position + lane_length - 1) % lane_length;
                    const uint64_t* prev = block_at(lane, previous);
                    const uint64_t pseudo = prev[0];
                    const uint32_t j1 = static_cast<uint32_t>(pseudo);
                    const uint32_t j2 = static_cast<uint32_t>(pseudo >> 32);
                    const uint32_t ref_lane = (pass == 0 && slice == 0) ? lane : j2 % lanes;
                    const bool same_lane = ref_lane == lane;
                    int64_t area;
                    if (pass == 0) {
                        if (slice == 0) {
                            area = static_cast<int64_t>(index) - 1;
                        } else if (same_lane) {
                            area = static_cast<int64_t>(slice) * segment_length + index - 1;
                        } else {
                            area = static_cast<int64_t>(slice) * segment_length + (index == 0 ? -1 : 0);
                        }
                    } else if (same_lane) {
                        area = static_cast<int64_t>(lane_length) - segment_length + index - 1;
                    } else {
                        area = static_cast<int64_t>(lane_length) - segment_length + (index == 0 ? -1 : 0);
                    }
                    uint64_t relative = (static_cast<uint64_t>(j1) * j1) >> 32;
                    relative = (static_cast<uint64_t>(area) * relative) >> 32;
                    const uint64_t offset = static_cast<uint64_t>(area) - 1 - relative;
                    const uint32_t start = pass == 0 ? 0 : (slice == 3 ? 0 : (slice + 1) * segment_length);
                    const uint32_t ref_index = static_cast<uint32_t>((start + offset) % lane_length);
                    fill_block(prev, block_at(ref_lane, ref_index), block_at(lane, position), params.version == kArgon2Version13 && pass > 0);
                }
            }
        }
    }

    uint64_t final_block[kBlockWords];
    std::memcpy(final_block, block_at(0, lane_length - 1), kBlockBytes);
    for (uint32_t lane = 1; lane < lanes; ++lane) {
        const uint64_t* last = block_at(lane, lane_length - 1);
        for (size_t w = 0; w < kBlockWords; ++w) final_block[w] ^= last[w];
    }
    uint8_t final_bytes[kBlockBytes];
    for (size_t w = 0; w < kBlockWords; ++w) store64(final_bytes + 8 * w, final_block[w]);
    variable_hash(static_cast<uint32_t>(out_size), final_bytes, kBlockBytes, out);
    return true;
}

}
