#include "progpow_codegen.hpp"

#include <array>
#include <cstdint>
#include <sstream>
#include <string>
#include <utility>

#include "crypto/bit_ops.hpp"
#include "crypto/kiss99.hpp"
#include "crypto/progpow.hpp"

namespace floppa {
namespace {

std::string emit_merge(const std::string& dest, const std::string& value, uint32_t selector) {
    const uint32_t x = (selector >> 16) % 31 + 1;
    std::ostringstream out;
    switch (selector % 4) {
        case 0: out << "    " << dest << " = (" << dest << " * 33u) + " << value << ";\n"; break;
        case 1: out << "    " << dest << " = (" << dest << " ^ " << value << ") * 33u;\n"; break;
        case 2:
            out << "    " << dest << " = rotl32(" << dest << ", " << x << "u) ^ " << value << ";\n";
            break;
        default:
            out << "    " << dest << " = rotr32(" << dest << ", " << x << "u) ^ " << value << ";\n";
            break;
    }
    return out.str();
}

std::string emit_math(const std::string& dest, const std::string& a, const std::string& b, uint32_t selector,
                       ProgpowDialect dialect) {
    std::ostringstream out;
    switch (selector % 11) {
        case 0: out << "    " << dest << " = " << a << " + " << b << ";\n"; break;
        case 1: out << "    " << dest << " = " << a << " * " << b << ";\n"; break;
        case 2:
            if (dialect == ProgpowDialect::Cuda)
                out << "    " << dest << " = __umulhi(" << a << ", " << b << ");\n";
            else
                out << "    " << dest << " = mul_hi(" << a << ", " << b << ");\n";
            break;
        case 3: out << "    " << dest << " = min(" << a << ", " << b << ");\n"; break;
        case 4: out << "    " << dest << " = rotl32(" << a << ", " << b << ");\n"; break;
        case 5: out << "    " << dest << " = rotr32(" << a << ", " << b << ");\n"; break;
        case 6: out << "    " << dest << " = " << a << " & " << b << ";\n"; break;
        case 7: out << "    " << dest << " = " << a << " | " << b << ";\n"; break;
        case 8: out << "    " << dest << " = " << a << " ^ " << b << ";\n"; break;
        case 9:
            if (dialect == ProgpowDialect::Cuda)
                out << "    " << dest << " = __clz((int)" << a << ") + __clz((int)" << b << ");\n";
            else
                out << "    " << dest << " = clz(" << a << ") + clz(" << b << ");\n";
            break;
        default:
            if (dialect == ProgpowDialect::Cuda)
                out << "    " << dest << " = __popc(" << a << ") + __popc(" << b << ");\n";
            else
                out << "    " << dest << " = popcount(" << a << ") + popcount(" << b << ");\n";
            break;
    }
    return out.str();
}

}

std::string generate_progpow_loop_program(uint64_t period_seed, ProgpowDialect dialect) {
    const uint32_t seed_lo = static_cast<uint32_t>(period_seed);
    const uint32_t seed_hi = static_cast<uint32_t>(period_seed >> 32);

    const uint32_t z = fnv1a(fnv_offset_basis, seed_lo);
    const uint32_t w = fnv1a(z, seed_hi);
    const uint32_t jsr = fnv1a(w, seed_lo);
    const uint32_t jcong = fnv1a(jsr, seed_hi);
    Kiss99 rng(z, w, jsr, jcong);

    std::array<uint32_t, kProgpowRegs> dst_seq{};
    std::array<uint32_t, kProgpowRegs> src_seq{};
    for (uint32_t i = 0; i < kProgpowRegs; ++i) {
        dst_seq[i] = i;
        src_seq[i] = i;
    }
    for (uint32_t i = static_cast<uint32_t>(kProgpowRegs); i > 1; --i) {
        std::swap(dst_seq[i - 1], dst_seq[rng() % i]);
        std::swap(src_seq[i - 1], src_seq[rng() % i]);
    }

    size_t dst_counter = 0;
    size_t src_counter = 0;
    auto next_dst = [&]() { return dst_seq[(dst_counter++) % kProgpowRegs]; };
    auto next_src = [&]() { return src_seq[(src_counter++) % kProgpowRegs]; };

    std::ostringstream out;
    if (dialect == ProgpowDialect::Cuda)
        out << "__device__ void progpow_loop_program(uint* mix, const uint* l1_cache, DagWords dag_words) {\n";
    else
        out << "void progpow_loop_program(uint* mix, __local const uint* l1_cache, uint4 dag_words) {\n";
    out << "    uint offset, data;\n";

    constexpr int max_ops =
        kProgpowCacheAccesses > kProgpowMathOperations ? kProgpowCacheAccesses : kProgpowMathOperations;

    for (int i = 0; i < max_ops; ++i) {
        if (i < kProgpowCacheAccesses) {
            const uint32_t src = next_src();
            const uint32_t dst = next_dst();
            const uint32_t sel = rng();
            out << "    offset = mix[" << src << "] % PROGPOW_CACHE_WORDS;\n";
            out << "    data = l1_cache[offset];\n";
            out << emit_merge("mix[" + std::to_string(dst) + "]", "data", sel);
        }
        if (i < kProgpowMathOperations) {
            const uint32_t src_rnd =
                rng() % (static_cast<uint32_t>(kProgpowRegs) * (static_cast<uint32_t>(kProgpowRegs) - 1));
            const uint32_t src1 = src_rnd % static_cast<uint32_t>(kProgpowRegs);
            uint32_t src2 = src_rnd / static_cast<uint32_t>(kProgpowRegs);
            if (src2 >= src1) ++src2;
            const uint32_t sel1 = rng();
            const uint32_t dst = next_dst();
            const uint32_t sel2 = rng();
            out << emit_math("data", "mix[" + std::to_string(src1) + "]", "mix[" + std::to_string(src2) + "]", sel1,
                              dialect);
            out << emit_merge("mix[" + std::to_string(dst) + "]", "data", sel2);
        }
    }

    constexpr int num_words_per_lane = 4;
    uint32_t dsts[num_words_per_lane];
    uint32_t sels[num_words_per_lane];
    for (int i = 0; i < num_words_per_lane; ++i) {
        dsts[i] = i == 0 ? 0 : next_dst();
        sels[i] = rng();
    }
    static const char* kVectorFields[4] = {"x", "y", "z", "w"};
    for (int i = 0; i < num_words_per_lane; ++i)
        out << emit_merge("mix[" + std::to_string(dsts[i]) + "]", std::string("dag_words.") + kVectorFields[i],
                           sels[i]);

    out << "}\n";
    return out.str();
}

}
