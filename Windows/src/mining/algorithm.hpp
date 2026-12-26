#pragma once

#include <string_view>
#include <vector>

#include "crypto/progpow.hpp"

namespace floppa {

enum class Algo { KawPow, Etchash, RandomX, FiroPow, VerusHash, Autolykos2, FishHash, NexaPow, Ethash, KHeavyHash, XelisHash, Alephium, Yespower, YespowerR16, YespowerR8, Yescrypt, YescryptR8, YescryptR16, YescryptR32, YespowerSugar, YespowerUrx, Scrypt, Sha256d, Sha512256d, Power2b, Argon2d500, Argon2d1000, Argon2d4096, Argon2d16000, EvrProgPow };

enum class AlgoFamily {
    Ethash,
    RandomX,
    Verus,
    Autolykos,
    FishHash,
    NexaPow,
    KHeavyHash,
    Xelis,
    Alephium,
    BtcCpu,
    Sha256d,
};

struct AlgorithmMetadata {
    Algo legacy_id;
    AlgoFamily family;
    const char* id;
    const char* version;
    const char* protocol;
    bool cpu;
    bool gpu;
    int epoch_length;
    int period_length;
    int dataset_parents;
    int cpu_full_memory_mib;
    const char* gpu_backends = nullptr;
};

using ReferenceHash = ProgpowResult (*)(const EpochContext&, int, const Hash256&, uint64_t);
struct AlgorithmImplementation {
    AlgorithmMetadata metadata;
    ReferenceHash reference_hash;
};

const std::vector<AlgorithmImplementation>& algorithm_registry();
const AlgorithmImplementation* find_algorithm(std::string_view id);
const AlgorithmImplementation& algorithm_for(Algo id);
const char* algo_name(Algo algo);
bool is_ethash_family(Algo algo);
EpochContext build_mining_context(Algo algo, int size_epoch);

}
