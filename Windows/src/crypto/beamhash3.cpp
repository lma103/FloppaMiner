#include "crypto/beamhash3.hpp"

#include <algorithm>
#include <cstring>
#include <vector>

namespace floppa {
namespace {

inline uint64_t rotl64(uint64_t x, unsigned b) {
    b &= 63;
    return b ? (x << b) | (x >> (64 - b)) : x;
}

struct Bits512 {
    uint64_t limb[8] = {};

    void shift_right(unsigned k) {
        if (k >= 512) {
            std::memset(limb, 0, sizeof(limb));
            return;
        }
        const unsigned words = k / 64, bits = k % 64;
        for (unsigned i = 0; i < 8; ++i) {
            const unsigned src = i + words;
            uint64_t v = src < 8 ? limb[src] >> bits : 0;
            if (bits && src + 1 < 8) v |= limb[src + 1] << (64 - bits);
            limb[i] = v;
        }
    }

    void mask_low(unsigned len) {
        for (unsigned i = 0; i < 8; ++i) {
            const unsigned start = 64 * i;
            if (len <= start) {
                limb[i] = 0;
            } else if (len < start + 64) {
                limb[i] &= (~0ULL) >> (64 - (len - start));
            }
        }
    }

    void or_at(uint64_t value, unsigned pos) {
        if (pos >= 512) return;
        const unsigned word = pos / 64, bits = pos % 64;
        limb[word] |= value << bits;
        if (bits && word + 1 < 8) limb[word + 1] |= value >> (64 - bits);
    }

    bool none() const {
        for (uint64_t l : limb)
            if (l) return false;
        return true;
    }
};

struct StepElem {
    Bits512 work;
    std::vector<uint32_t> tree;

    StepElem(const uint64_t prepow[4], uint32_t index) {
        for (int i = 0; i < 7; ++i) work.limb[i] = beamhash3_siphash(prepow, (static_cast<uint64_t>(index) << 3) + i);
        tree.assign(1, index);
    }

    StepElem(const StepElem& a, const StepElem& b, unsigned rem_len) {
        for (int i = 0; i < 8; ++i) work.limb[i] = a.work.limb[i] ^ b.work.limb[i];
        work.shift_right(kBeamHash3CollisionBits);
        work.mask_low(std::min(rem_len, kBeamHash3WorkBits));
        const StepElem& first = a.tree[0] < b.tree[0] ? a : b;
        const StepElem& second = a.tree[0] < b.tree[0] ? b : a;
        tree = first.tree;
        tree.insert(tree.end(), second.tree.begin(), second.tree.end());
    }

    void apply_mix(unsigned rem_len) {
        Bits512 temp = work;
        uint32_t pad = ((512 - rem_len) + kBeamHash3CollisionBits) / (kBeamHash3CollisionBits + 1);
        pad = std::min<uint32_t>(pad, static_cast<uint32_t>(tree.size()));
        for (uint32_t i = 0; i < pad; ++i) temp.or_at(tree[i], rem_len + i * (kBeamHash3CollisionBits + 1));
        uint64_t result = 0;
        for (unsigned i = 0; i < 8; ++i) result += rotl64(temp.limb[i], (29 * (i + 1)) & 0x3F);
        result = rotl64(result, 24);
        work.limb[0] = result;
    }

    uint32_t collision_bits() const { return static_cast<uint32_t>(work.limb[0] & ((1ULL << kBeamHash3CollisionBits) - 1)); }
};

bool distinct(const StepElem& a, const StepElem& b) {
    for (uint32_t x : a.tree)
        for (uint32_t y : b.tree)
            if (x == y) return false;
    return true;
}

}

uint64_t beamhash3_siphash(const uint64_t prepow[4], uint64_t nonce) {
    uint64_t v0 = prepow[0], v1 = prepow[1], v2 = prepow[2], v3 = prepow[3];
    const auto round = [&] {
        v0 += v1;
        v2 += v3;
        v1 = rotl64(v1, 13);
        v3 = rotl64(v3, 16);
        v1 ^= v0;
        v3 ^= v2;
        v0 = rotl64(v0, 32);
        v2 += v1;
        v0 += v3;
        v1 = rotl64(v1, 17);
        v3 = rotl64(v3, 21);
        v1 ^= v2;
        v3 ^= v0;
        v2 = rotl64(v2, 32);
    };
    v3 ^= nonce;
    round();
    round();
    v0 ^= nonce;
    v2 ^= 0xff;
    round();
    round();
    round();
    round();
    return v0 ^ v1 ^ v2 ^ v3;
}

void beamhash3_initial_state(Blake2bState& state) {
    uint8_t personal[16] = {'B', 'e', 'a', 'm', '-', 'P', 'o', 'W'};
    for (int i = 0; i < 4; ++i) {
        personal[8 + i] = static_cast<uint8_t>(kBeamHash3WorkBits >> (8 * i));
        personal[12 + i] = static_cast<uint8_t>(kBeamHash3Rounds >> (8 * i));
    }
    blake2b_init(state, 32, personal);
}

void beamhash3_job_state(const uint8_t* input, size_t input_size, const uint8_t* nonce, size_t nonce_size,
                         Blake2bState& state) {
    beamhash3_initial_state(state);
    blake2b_update(state, input, input_size);
    blake2b_update(state, nonce, nonce_size);
}

void beamhash3_prepow(const Blake2bState& job_state, const uint8_t extra_nonce[4], uint64_t prepow[4]) {
    Blake2bState state = job_state;
    blake2b_update(state, extra_nonce, 4);
    uint8_t digest[32];
    blake2b_final(state, digest);
    for (int i = 0; i < 4; ++i) {
        uint64_t v = 0;
        for (int b = 7; b >= 0; --b) v = (v << 8) | digest[8 * i + b];
        prepow[i] = v;
    }
}

void beamhash3_indices_from_minimal(const uint8_t minimal[kBeamHash3IndexBytes], uint32_t indices[32]) {
    const unsigned width = kBeamHash3CollisionBits + 1;
    for (unsigned n = 0; n < 32; ++n) {
        uint32_t value = 0;
        for (unsigned bit = 0; bit < width; ++bit) {
            const unsigned pos = n * width + bit;
            value |= static_cast<uint32_t>((minimal[pos / 8] >> (pos % 8)) & 1) << bit;
        }
        indices[n] = value;
    }
}

void beamhash3_minimal_from_indices(const uint32_t indices[32], uint8_t minimal[kBeamHash3IndexBytes]) {
    std::memset(minimal, 0, kBeamHash3IndexBytes);
    const unsigned width = kBeamHash3CollisionBits + 1;
    for (unsigned n = 0; n < 32; ++n)
        for (unsigned bit = 0; bit < width; ++bit) {
            const unsigned pos = n * width + bit;
            if ((indices[n] >> bit) & 1) minimal[pos / 8] |= static_cast<uint8_t>(1u << (pos % 8));
        }
}

bool beamhash3_verify(const Blake2bState& job_state, const uint8_t solution[kBeamHash3SolutionSize]) {
    uint64_t prepow[4];
    beamhash3_prepow(job_state, solution + kBeamHash3IndexBytes, prepow);
    uint32_t indices[32];
    beamhash3_indices_from_minimal(solution, indices);

    std::vector<StepElem> x;
    x.reserve(32);
    for (uint32_t index : indices) x.emplace_back(prepow, index);

    for (uint32_t round = 1; x.size() > 1; ++round) {
        std::vector<StepElem> next;
        next.reserve(x.size() / 2);
        for (size_t i = 0; i + 1 < x.size(); i += 2) {
            unsigned rem_len = kBeamHash3WorkBits - (round - 1) * kBeamHash3CollisionBits;
            if (round == 5) rem_len -= 64;
            x[i].apply_mix(rem_len);
            x[i + 1].apply_mix(rem_len);
            if (x[i].collision_bits() != x[i + 1].collision_bits()) return false;
            if (!distinct(x[i], x[i + 1])) return false;
            if (!(x[i].tree[0] < x[i + 1].tree[0])) return false;
            rem_len = kBeamHash3WorkBits - round * kBeamHash3CollisionBits;
            if (round == 4) rem_len -= 64;
            if (round == 5) rem_len = kBeamHash3CollisionBits;
            next.emplace_back(x[i], x[i + 1], rem_len);
        }
        x = std::move(next);
    }
    return x[0].work.none();
}

}
