#pragma once

#include <cstddef>
#include <cstdint>

#include "crypto/blake2b.hpp"

namespace floppa {

constexpr size_t kBeamHash3SolutionSize = 104;
constexpr size_t kBeamHash3IndexBytes = 100;
constexpr uint32_t kBeamHash3WorkBits = 448;
constexpr uint32_t kBeamHash3CollisionBits = 24;
constexpr uint32_t kBeamHash3Rounds = 5;

void beamhash3_initial_state(Blake2bState& state);

void beamhash3_job_state(const uint8_t* input, size_t input_size, const uint8_t* nonce, size_t nonce_size,
                         Blake2bState& state);

void beamhash3_prepow(const Blake2bState& job_state, const uint8_t extra_nonce[4], uint64_t prepow[4]);

uint64_t beamhash3_siphash(const uint64_t prepow[4], uint64_t nonce);

void beamhash3_indices_from_minimal(const uint8_t minimal[kBeamHash3IndexBytes], uint32_t indices[32]);
void beamhash3_minimal_from_indices(const uint32_t indices[32], uint8_t minimal[kBeamHash3IndexBytes]);

bool beamhash3_verify(const Blake2bState& job_state, const uint8_t solution[kBeamHash3SolutionSize]);

}
