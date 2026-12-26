#pragma once

#include <cstddef>
#include <cstdint>

namespace floppa {

bool secp256k1_schnorr_sign_nexa(const uint8_t seckey32[32], const uint8_t msg32[32], uint8_t sig64[64]);

bool secp256k1_pubkey_compressed(const uint8_t seckey32[32], uint8_t out33[33]);

void secp256k1_rfc6979_nonce(const uint8_t msg32[32], const uint8_t key32[32], const uint8_t algo16[16], unsigned counter,
                             uint8_t nonce32[32]);

bool secp256k1_mul_g_affine(const uint8_t k32[32], uint8_t x32[32], uint8_t y32[32]);
void secp256k1_field_inverse(const uint8_t a32[32], uint8_t out32[32]);
bool secp256k1_field_is_quad(const uint8_t a32[32]);
void secp256k1_field_mul(const uint8_t a32[32], const uint8_t b32[32], uint8_t out32[32]);
void secp256k1_scalar_mul(const uint8_t a32[32], const uint8_t b32[32], uint8_t out32[32]);
inline constexpr unsigned kSecp256k1GTableWindows = 16;
inline constexpr unsigned kSecp256k1GTableEntries = 65535;
inline constexpr size_t kSecp256k1GTableWords = size_t{kSecp256k1GTableWindows} * kSecp256k1GTableEntries * 8;
void secp256k1_build_g_table(uint64_t* table, unsigned threads);

}
