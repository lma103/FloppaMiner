#pragma once

#include "crypto/keccak.hpp"

namespace floppa {

Hash256 difficulty_to_target(double difficulty);

enum class TargetPlausibility { Plausible, SuspiciouslyEasy, PracticallyImpossible };
TargetPlausibility classify_target_plausibility(const Hash256& boundary);

}
