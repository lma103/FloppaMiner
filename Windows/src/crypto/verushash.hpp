#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace floppa {

constexpr size_t kVerusKeySize = 1024 * 8 + 40 * 16;
constexpr uint64_t kVerusKeyMask = 8191;
constexpr size_t kVerusHeaderSize = 140;
constexpr size_t kVerusSolutionSize = 1344;
constexpr size_t kVerusHashedSize = kVerusHeaderSize + 3 + kVerusSolutionSize;
constexpr size_t kVerusNonceSpaceSize = 15;

void haraka256_portable(uint8_t out[32], const uint8_t in[32]);
void haraka512_portable(uint8_t out[32], const uint8_t in[64]);
void haraka512_keyed_portable(uint8_t out[32], const uint8_t in[64], const uint8_t* round_keys);

enum class VerusImplementation {
    Auto,
    Portable,
    Simd,
};

bool verushash_simd_supported();
bool verushash_arm_hwcap();
void verushash_set_hardware_allowed(bool allowed);

class VerusHasherV2_2 {
public:
    explicit VerusHasherV2_2(VerusImplementation implementation = VerusImplementation::Auto);
    VerusHasherV2_2(const VerusHasherV2_2&) = delete;
    VerusHasherV2_2& operator=(const VerusHasherV2_2&) = delete;

    bool uses_simd() const { return simd_; }
    const char* implementation_name() const { return name_; }

    std::array<uint8_t, 32> hash(const uint8_t* data, size_t len);

    void prepare(const uint8_t* prefix, size_t len);
    std::array<uint8_t, 32> hash_tail(const uint8_t* tail, size_t len);

private:
    void reset();
    void write(const uint8_t* data, size_t len);
    void finalize2b(uint8_t out[32]);
    uint8_t* key_for_chain_state();

    uint8_t buf1_[64]{};
    uint8_t buf2_[64]{};
    uint8_t* cur_ = buf1_;
    uint8_t* result_ = buf2_;
    size_t cur_pos_ = 0;

    uint8_t prepared_[64]{};
    bool prepared_valid_ = false;

    std::vector<uint8_t> key_;
    uint8_t key_seed_[32]{};
    bool key_valid_ = false;
    uint8_t* moved_[64]{};
    bool moved_valid_ = false;

    bool simd_ = false;
    const char* name_ = "portable";
    using Haraka512Fn = void (*)(uint8_t* out, const uint8_t* in, const uint8_t* round_keys);
    using Haraka256Fn = void (*)(uint8_t* out, const uint8_t* in);
    using ClhashFn = uint64_t (*)(uint8_t* key, const uint8_t* buf, uint8_t** moved);
    Haraka512Fn haraka512_ = nullptr;
    Haraka256Fn haraka256_ = nullptr;
    ClhashFn clhash_ = nullptr;
};

std::array<uint8_t, 32> verus_share_hash(VerusHasherV2_2& hasher, std::vector<uint8_t> data);

bool verus_clear_non_canonical(uint8_t* data, size_t len);

const std::array<uint8_t, kVerusHashedSize>& verushash_reference_block();

bool verushash_self_test(std::string& detail);

}
