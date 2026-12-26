#include "algorithm.hpp"

#include <stdexcept>
#include "crypto/etchash.hpp"

namespace floppa {
namespace {
#if defined(FLOPPA_BUILT_OPENCL) && defined(FLOPPA_BUILT_CUDA)
constexpr const char* kCompiledGpuBackends = "OpenCL/CUDA";
#elif defined(FLOPPA_BUILT_OPENCL)
constexpr const char* kCompiledGpuBackends = "OpenCL";
#elif defined(FLOPPA_BUILT_CUDA)
constexpr const char* kCompiledGpuBackends = "CUDA";
#else
constexpr const char* kCompiledGpuBackends = nullptr;
#endif
#if defined(FLOPPA_BUILT_OPENCL)
constexpr const char* kOpenclOnlyBackends = "OpenCL";
#else
constexpr const char* kOpenclOnlyBackends = nullptr;
#endif
#if defined(FLOPPA_HAVE_POW_GPU)
constexpr bool kSha256dGpu = true;
#else
constexpr bool kSha256dGpu = false;
#endif
ProgpowResult etchash_reference(const EpochContext& context, int, const Hash256& header, uint64_t nonce) {
    return etchash_hash(context, header, nonce);
}
}

const std::vector<AlgorithmImplementation>& algorithm_registry() {
    static const std::vector<AlgorithmImplementation> entries{
        {{Algo::KawPow, AlgoFamily::Ethash, "kawpow", "Ravencoin ProgPoW 0.9.4", "kawpow-stratum", true, true,
          kProgpowEpochLength, kProgpowPeriodLength, kFullDatasetItemParents, 0, kCompiledGpuBackends}, &progpow_hash},
        {{Algo::Etchash, AlgoFamily::Ethash, "etchash", "ECIP-1099", "EthereumStratum/1.0.0", true, true,
          kEtchashEpochLength, 0, kEthashDatasetParents, 0, kCompiledGpuBackends}, &etchash_reference},
        {{Algo::Ethash, AlgoFamily::Ethash, "ethash", "Ethash (30,000-block epochs, seed = epoch)",
          "EthereumStratum/1.0.0", true, true, kEthashEpochLength, 0, kEthashDatasetParents, 0, kCompiledGpuBackends},
         &etchash_reference},
        {{Algo::EvrProgPow, AlgoFamily::Ethash, "evrprogpow", "Evrmore EvrProgPoW (ProgPoW 0.9.4, epoch length 12,000)", "kawpow-stratum",
          true, true, kEvrprogpowEpochLength, kEvrprogpowPeriodLength, kFullDatasetItemParents, 0, kOpenclOnlyBackends}, &evrprogpow_hash},
        {{Algo::FiroPow, AlgoFamily::Ethash, "firopow", "Firo ProgPoW 0.9.4, terminal epoch 650", "kawpow-stratum",
          true, true, kFiropowEpochLength, kFiropowPeriodLength, kFullDatasetItemParents, 0, kCompiledGpuBackends}, &firopow_hash},
#if defined(FLOPPA_HAVE_RANDOMX)
        {{Algo::RandomX, AlgoFamily::RandomX, "randomx", "RandomX v1 rx/0 (tevador/RandomX v1.2.3)",
          "cryptonote-stratum", true, false, 2048, 0, 0, 2336}, nullptr},
#endif
        {{Algo::VerusHash, AlgoFamily::Verus, "verushash", "VerusHash 2.2 (VRSC, solution versions 4-8)", "verus-stratum",
          true, false, 0, 0, 0, 0}, nullptr},
        {{Algo::XelisHash, AlgoFamily::Xelis, "xelishash", "XelisHash v3 (Xelis xel/v3, ChaCha8 + BLAKE3, 531 KiB scratchpad)",
          "xelis-stratum", true, false, 0, 0, 0, 0}, nullptr},
        {{Algo::Yespower, AlgoFamily::BtcCpu, "yespower", "Yespower 1.0 (N=2048, r=32, no personalization)",
          "bitcoin-stratum", true, false, 0, 0, 0, 0}, nullptr},
        {{Algo::YespowerR16, AlgoFamily::BtcCpu, "yespowerr16", "Yespower 1.0 (N=4096, r=16, no personalization)",
          "bitcoin-stratum", true, false, 0, 0, 0, 0}, nullptr},
        {{Algo::YespowerR8, AlgoFamily::BtcCpu, "yespowerr8", "Yespower 1.0 (N=2048, r=8, no personalization)",
          "bitcoin-stratum", true, false, 0, 0, 0, 0}, nullptr},
        {{Algo::Yescrypt, AlgoFamily::BtcCpu, "yescrypt", "Yescrypt 0.5 / Yespower 0.5 (N=2048, r=8, the 80-byte header as personalization)",
          "bitcoin-stratum", true, false, 0, 0, 0, 0}, nullptr},
        {{Algo::YescryptR8, AlgoFamily::BtcCpu, "yescryptr8", "Yescrypt 0.5 / Yespower 0.5 (N=2048, r=8, \"Client Key\")",
          "bitcoin-stratum", true, false, 0, 0, 0, 0}, nullptr},
        {{Algo::YescryptR16, AlgoFamily::BtcCpu, "yescryptr16", "Yescrypt 0.5 / Yespower 0.5 (N=4096, r=16, \"Client Key\")",
          "bitcoin-stratum", true, false, 0, 0, 0, 0}, nullptr},
        {{Algo::YescryptR32, AlgoFamily::BtcCpu, "yescryptr32", "Yescrypt 0.5 / Yespower 0.5 (N=4096, r=32, \"WaviBanana\")",
          "bitcoin-stratum", true, false, 0, 0, 0, 0}, nullptr},
        {{Algo::YespowerSugar, AlgoFamily::BtcCpu, "yespowersugar", "Yespower 1.0 (N=2048, r=32, Sugarchain personalization)",
          "bitcoin-stratum", true, false, 0, 0, 0, 0}, nullptr},
        {{Algo::YespowerUrx, AlgoFamily::BtcCpu, "yespowerurx", "Yespower 1.0 (N=2048, r=32, \"UraniumX\")",
          "bitcoin-stratum", true, false, 0, 0, 0, 0}, nullptr},
        {{Algo::Scrypt, AlgoFamily::BtcCpu, "scrypt", "Scrypt (N=1024, r=1, p=1; Litecoin-style 80-byte header)",
          "bitcoin-stratum", true, false, 0, 0, 0, 0}, nullptr},
        {{Algo::Power2b, AlgoFamily::BtcCpu, "power2b", "Power2b (Yespower 1.0 with BLAKE2b, N=2048, r=32, \"Now I am become Death\" key)",
          "bitcoin-stratum", true, false, 0, 0, 0, 0}, nullptr},
        {{Algo::Argon2d500, AlgoFamily::BtcCpu, "argon2d500", "Argon2d v1.0 (m=500 KiB, t=2, 8 lanes; Dynamic-style, password = salt = header)",
          "bitcoin-stratum", true, false, 0, 0, 0, 0}, nullptr},
        {{Algo::Argon2d1000, AlgoFamily::BtcCpu, "argon2d1000", "Argon2d v1.0 (m=1000 KiB, t=2, 8 lanes; password = salt = header)",
          "bitcoin-stratum", true, false, 0, 0, 0, 0}, nullptr},
        {{Algo::Argon2d4096, AlgoFamily::BtcCpu, "argon2d4096", "Argon2d v1.3 (m=4096 KiB, t=1, 1 lane; password = salt = header)",
          "bitcoin-stratum", true, false, 0, 0, 0, 0}, nullptr},
        {{Algo::Argon2d16000, AlgoFamily::BtcCpu, "argon2d16000", "Argon2d v1.0 (m=16000 KiB, t=1, 1 lane; password = salt = header)",
          "bitcoin-stratum", true, false, 0, 0, 0, 0}, nullptr},
        {{Algo::Sha256d, AlgoFamily::Sha256d, "sha256", "SHA-256d (Bitcoin-style double SHA-256 of the 80-byte header)",
          "bitcoin-stratum", true, kSha256dGpu, 0, 0, 0, 0, kCompiledGpuBackends}, nullptr},
        {{Algo::Sha512256d, AlgoFamily::BtcCpu, "sha512256d", "SHA-512/256d (Radiant-style double SHA-512/256 of the 80-byte header)",
          "bitcoin-stratum", true, false, 0, 0, 0, 0}, nullptr},
#if defined(FLOPPA_HAVE_POW_GPU)
        {{Algo::Autolykos2, AlgoFamily::Autolykos, "autolykos2", "Autolykos v2 (Ergo, table N grows with height)",
          "ergo-stratum", false, true, 0, 0, 0, 0, kCompiledGpuBackends}, nullptr},
        {{Algo::FishHash, AlgoFamily::FishHash, "fishhash", "FishHash (Iron Fish FIP-3, 4.5 GiB dataset)",
          "ironfish-stratum-v3", false, true, 0, 0, 0, 0, kCompiledGpuBackends}, nullptr},
        {{Algo::NexaPow, AlgoFamily::NexaPow, "nexapow", "NexaPoW (Nexa, SHA-256 + BCH Schnorr over secp256k1)",
          "nexa-echelon", false, true, 0, 0, 0, 0, kCompiledGpuBackends}, nullptr},
        {{Algo::KHeavyHash, AlgoFamily::KHeavyHash, "kheavyhash", "kHeavyHash (Kaspa, cSHAKE256 + 64x64 4-bit matrix)",
          "kaspa-stratum", false, true, 0, 0, 0, 0, kOpenclOnlyBackends}, nullptr},
        {{Algo::Alephium, AlgoFamily::Alephium, "alephium",
          "Alephium Blake3 (double BLAKE3 over a 24-byte nonce and the header blob)", "alephium-stratum", false, true, 0, 0, 0, 0,
          kOpenclOnlyBackends}, nullptr},
#endif
    };
    return entries;
}

const AlgorithmImplementation* find_algorithm(std::string_view id) {
    if (id == "rx/0") id = "randomx";
    if (id == "verus") id = "verushash";
    if (id == "autolykos") id = "autolykos2";
    if (id == "kaspa" || id == "kas") id = "kheavyhash";
    if (id == "alph" || id == "blake3-alephium") id = "alephium";
    if (id == "yespowerr32") id = "yespower";
    if (id == "sha256d") id = "sha256";
    if (id == "evr" || id == "evrmore") id = "evrprogpow";
    if (id == "xelis" || id == "xelishashv3" || id == "xel/v3") id = "xelishash";
    for (const auto& entry : algorithm_registry())
        if (id == entry.metadata.id) return &entry;
    return nullptr;
}

const AlgorithmImplementation& algorithm_for(Algo id) {
    for (const auto& entry : algorithm_registry())
        if (id == entry.metadata.legacy_id) return entry;
    throw std::invalid_argument("unregistered algorithm");
}

const char* algo_name(Algo algo) { return algorithm_for(algo).metadata.id; }

bool is_ethash_family(Algo algo) {
    return algo == Algo::KawPow || algo == Algo::Etchash || algo == Algo::FiroPow || algo == Algo::Ethash || algo == Algo::EvrProgPow;
}

EpochContext build_mining_context(Algo algo, int size_epoch) {
    if (!is_ethash_family(algo)) throw std::invalid_argument("algorithm has no Ethash epoch context");
    if (size_epoch < 0 || size_epoch > 20000) throw std::invalid_argument("unsupported dataset epoch");
    if (algo == Algo::FiroPow) return build_epoch_context(size_epoch, size_epoch, kFiropowDatasetInitSize);
    return build_epoch_context(size_epoch, algo == Algo::Etchash ? size_epoch * 2 : size_epoch);
}
}
