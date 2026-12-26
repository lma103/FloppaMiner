#pragma once

#include <string>

#include "gpu/gpu_types.hpp"

namespace floppa {

inline std::string opencl_dag_kernel_source(int num_parents = 512) {
    std::string src = "#define DATASET_PARENTS " + std::to_string(num_parents) + "u\n";
    src += R"CLC(
#define FNV_PRIME 0x01000193u

inline ulong rotl64(ulong x, uint c) {
    c &= 63u;
    return c == 0u ? x : (x << c) | (x >> (64u - c));
}

inline uint fnv1_word(uint x, uint y) { return (x * FNV_PRIME) ^ y; }

__constant ulong keccakf1600_rndc[24] = {
    0x0000000000000001UL, 0x0000000000008082UL, 0x800000000000808aUL, 0x8000000080008000UL,
    0x000000000000808bUL, 0x0000000080000001UL, 0x8000000080008081UL, 0x8000000000008009UL,
    0x000000000000008aUL, 0x0000000000000088UL, 0x0000000080008009UL, 0x000000008000000aUL,
    0x000000008000808bUL, 0x800000000000008bUL, 0x8000000000008089UL, 0x8000000000008003UL,
    0x8000000000008002UL, 0x8000000000000080UL, 0x000000000000800aUL, 0x800000008000000aUL,
    0x8000000080008081UL, 0x8000000000008080UL, 0x0000000080000001UL, 0x8000000080008008UL,
};

__constant uint keccakf_rho[24] = {
    1u, 3u, 6u, 10u, 15u, 21u, 28u, 36u, 45u, 55u, 2u, 14u,
    27u, 41u, 56u, 8u, 25u, 43u, 62u, 18u, 39u, 61u, 20u, 44u,
};

__constant uint keccakf_pi[24] = {
    10u, 7u, 11u, 17u, 18u, 3u, 5u, 16u, 8u, 21u, 24u, 4u,
    15u, 23u, 19u, 13u, 12u, 2u, 20u, 14u, 22u, 9u, 6u, 1u,
};

void keccak_f1600(ulong st[25]) {
    for (uint round = 0u; round < 24u; ++round) {
        ulong c[5];
        for (int i = 0; i < 5; ++i) c[i] = st[i] ^ st[i + 5] ^ st[i + 10] ^ st[i + 15] ^ st[i + 20];
        for (int i = 0; i < 5; ++i) {
            ulong d = c[(i + 4) % 5] ^ rotl64(c[(i + 1) % 5], 1u);
            for (int j = 0; j < 25; j += 5) st[j + i] ^= d;
        }
        ulong t = st[1];
        for (int i = 0; i < 24; ++i) {
            uint j = keccakf_pi[i];
            ulong tmp = st[j];
            st[j] = rotl64(t, keccakf_rho[i]);
            t = tmp;
        }
        for (int j = 0; j < 25; j += 5) {
            ulong a0 = st[j], a1 = st[j + 1], a2 = st[j + 2], a3 = st[j + 3], a4 = st[j + 4];
            st[j] = a0 ^ (~a1 & a2);
            st[j + 1] = a1 ^ (~a2 & a3);
            st[j + 2] = a2 ^ (~a3 & a4);
            st[j + 3] = a3 ^ (~a4 & a0);
            st[j + 4] = a4 ^ (~a0 & a1);
        }
        st[0] ^= keccakf1600_rndc[round];
    }
}

void keccak512_inplace(uint mix[16]) {
    ulong state[25];
    for (uint i = 0u; i < 8u; ++i) state[i] = ((ulong)mix[2u * i + 1u] << 32) | (ulong)mix[2u * i];
    for (uint i = 8u; i < 25u; ++i) state[i] = 0UL;
    state[8] ^= 0x8000000000000001UL;

    keccak_f1600(state);

    for (uint i = 0u; i < 8u; ++i) {
        mix[2u * i] = (uint)(state[i] & 0xFFFFFFFFUL);
        mix[2u * i + 1u] = (uint)(state[i] >> 32);
    }
}

__kernel void generate_dag_item(uint start_index, __global const uint* light_cache, uint light_cache_num_items,
                                 __global uint* dag_out) {
    ulong node_index = (ulong)start_index + (ulong)get_global_id(0);
    uint node_index32 = (uint)node_index;

    uint mix[16];
    uint cache_base = (uint)(node_index % light_cache_num_items) * 16u;
    for (uint w = 0u; w < 16u; ++w) mix[w] = light_cache[cache_base + w];
    mix[0] ^= node_index32;

    keccak512_inplace(mix);

    for (uint round = 0u; round < DATASET_PARENTS; ++round) {
        uint t = fnv1_word(node_index32 ^ round, mix[round % 16u]);
        uint parent_base = (t % light_cache_num_items) * 16u;
        for (uint w = 0u; w < 16u; ++w) mix[w] = fnv1_word(mix[w], light_cache[parent_base + w]);
    }

    keccak512_inplace(mix);

    ulong out_base = node_index * 16UL;
    for (uint w = 0u; w < 16u; ++w) dag_out[out_base + w] = mix[w];
}
)CLC";
    return src;
}

inline std::string opencl_search_kernel_preamble() {
    std::string src = "#define GROUP_SIZE " + std::to_string(kProgpowGroupSize) + "u\n";
    src += "#define MAX_SEARCH_RESULTS " + std::to_string(kMaxSearchResults) + "u\n";
    src += R"CLC(
#define PROGPOW_LANES 16u
#define PROGPOW_REGS 32u
#define PROGPOW_DAG_LOADS 4u
#define PROGPOW_CACHE_WORDS 4096u
#define PROGPOW_CNT_DAG 64u
#define FNV_PRIME 0x01000193u
#define FNV_OFFSET_BASIS 0x811c9dc5u

inline uint rotl32(uint x, uint c) { return rotate(x, c & 31u); }
inline uint rotr32(uint x, uint c) { return rotate(x, (32u - (c & 31u)) & 31u); }

inline uint fnv1a_word(uint h, uint d) { return (h ^ d) * FNV_PRIME; }

inline uint bswap32(uint x) {
    return (x << 24) | ((x << 8) & 0x00FF0000u) | ((x >> 8) & 0x0000FF00u) | (x >> 24);
}

__constant uint ravencoin_kawpow[15] = {
    0x00000072u, 0x00000041u, 0x00000056u, 0x00000045u, 0x0000004Eu, 0x00000043u, 0x0000004Fu,
    0x00000049u, 0x0000004Eu, 0x0000004Bu, 0x00000041u, 0x00000057u, 0x00000050u, 0x0000004Fu,
    0x00000057u,
};

__constant uint evrmore_evrprogpow[15] = {
    0x00000045u, 0x00000056u, 0x00000052u, 0x0000004Du, 0x0000004Fu, 0x00000052u, 0x00000045u,
    0x0000002Du, 0x00000050u, 0x00000052u, 0x0000004Fu, 0x00000047u, 0x00000050u, 0x0000004Fu,
    0x00000057u,
};


__constant uint keccakf800_rndc[22] = {
    0x00000001u, 0x00008082u, 0x0000808au, 0x80008000u, 0x0000808bu, 0x80000001u, 0x80008081u,
    0x00008009u, 0x0000008au, 0x00000088u, 0x80008009u, 0x8000000au, 0x8000808bu, 0x0000008bu,
    0x00008089u, 0x00008003u, 0x00008002u, 0x00000080u, 0x0000800au, 0x8000000au, 0x80008081u,
    0x00008080u,
};

#define KECCAK_RHO_PI(J, R)      \
    {                             \
        uint keccak_tmp = st[J];  \
        st[J] = rotl32(t, R##u);  \
        t = keccak_tmp;           \
    }

void keccak_f800(uint st[25]) {
    for (uint round = 0u; round < 22u; ++round) {
        uint c[5];
        for (int i = 0; i < 5; ++i) c[i] = st[i] ^ st[i + 5] ^ st[i + 10] ^ st[i + 15] ^ st[i + 20];
        for (int i = 0; i < 5; ++i) {
            uint d = c[(i + 4) % 5] ^ rotl32(c[(i + 1) % 5], 1u);
            for (int j = 0; j < 25; j += 5) st[j + i] ^= d;
        }
        uint t = st[1];
        KECCAK_RHO_PI(10, 1)
        KECCAK_RHO_PI(7, 3)
        KECCAK_RHO_PI(11, 6)
        KECCAK_RHO_PI(17, 10)
        KECCAK_RHO_PI(18, 15)
        KECCAK_RHO_PI(3, 21)
        KECCAK_RHO_PI(5, 28)
        KECCAK_RHO_PI(16, 36)
        KECCAK_RHO_PI(8, 45)
        KECCAK_RHO_PI(21, 55)
        KECCAK_RHO_PI(24, 2)
        KECCAK_RHO_PI(4, 14)
        KECCAK_RHO_PI(15, 27)
        KECCAK_RHO_PI(23, 41)
        KECCAK_RHO_PI(19, 56)
        KECCAK_RHO_PI(13, 8)
        KECCAK_RHO_PI(12, 25)
        KECCAK_RHO_PI(2, 43)
        KECCAK_RHO_PI(20, 62)
        KECCAK_RHO_PI(14, 18)
        KECCAK_RHO_PI(22, 39)
        KECCAK_RHO_PI(9, 61)
        KECCAK_RHO_PI(6, 20)
        KECCAK_RHO_PI(1, 44)
        for (int j = 0; j < 25; j += 5) {
            uint a0 = st[j], a1 = st[j + 1], a2 = st[j + 2], a3 = st[j + 3], a4 = st[j + 4];
            st[j] = a0 ^ (~a1 & a2);
            st[j + 1] = a1 ^ (~a2 & a3);
            st[j + 2] = a2 ^ (~a3 & a4);
            st[j + 3] = a3 ^ (~a4 & a0);
            st[j + 4] = a4 ^ (~a0 & a1);
        }
        st[0] ^= keccakf800_rndc[round];
    }
}

typedef struct {
    uint z, w, jsr, jcong;
} kiss99_state;

uint kiss99_next(kiss99_state* st) {
    st->z = 36969u * (st->z & 0xffffu) + (st->z >> 16);
    st->w = 18000u * (st->w & 0xffffu) + (st->w >> 16);
    st->jcong = 69069u * st->jcong + 1234567u;
    st->jsr ^= (st->jsr << 17);
    st->jsr ^= (st->jsr >> 13);
    st->jsr ^= (st->jsr << 5);
    return (((st->z << 16) + st->w) ^ st->jcong) + st->jsr;
}

void init_mix_lane(uint seed_lo, uint seed_hi, uint lane_id, uint mix[PROGPOW_REGS]) {
    uint z = fnv1a_word(FNV_OFFSET_BASIS, seed_lo);
    uint w = fnv1a_word(z, seed_hi);
    uint jsr = fnv1a_word(w, lane_id);
    uint jcong = fnv1a_word(jsr, lane_id);
    kiss99_state st;
    st.z = z;
    st.w = w;
    st.jsr = jsr;
    st.jcong = jcong;
    for (uint r = 0u; r < PROGPOW_REGS; ++r) mix[r] = kiss99_next(&st);
}

void progpow_loop_program(uint* mix, __local const uint* l1_cache, uint4 dag_words);

typedef struct {
    uint gid;
    uint mix[8];
} SearchResult;

typedef struct {
    SearchResult results[MAX_SEARCH_RESULTS];
    uint count;
    uint canary;
} SearchResults;

__attribute__((reqd_work_group_size(GROUP_SIZE, 1, 1)))
__kernel void progpow_search(__global SearchResults* out, __constant uint* header, __global const uint* dag,
                              uint dag_num_items_2048, ulong start_nonce, ulong boundary_hi64) {
    __local uint seed_share[GROUP_SIZE / PROGPOW_LANES][2];
    __local uint item_share[GROUP_SIZE / PROGPOW_LANES];
    __local uint lane_fold_share[GROUP_SIZE];
    __local uint l1_cache[PROGPOW_CACHE_WORDS];

    uint local_id = get_local_id(0);
    uint lane_id = local_id % PROGPOW_LANES;
    uint group_id = local_id / PROGPOW_LANES;

    for (uint i = local_id; i < PROGPOW_CACHE_WORDS; i += GROUP_SIZE) l1_cache[i] = dag[i];
    barrier(CLK_LOCAL_MEM_FENCE);

    ulong nonce = start_nonce + get_global_id(0);

    uint seed_state[8];
    {
        uint state[25];
        for (int i = 0; i < 25; ++i) state[i] = 0u;
        for (int i = 0; i < 8; ++i) state[i] = header[i];
        state[8] = (uint)nonce;
        state[9] = (uint)(nonce >> 32);
#ifdef FLOPPA_FIROPOW
        state[10] = 0x00000001u;
        state[18] = 0x80008081u;
#elif defined(FLOPPA_EVRPROGPOW)
        for (int i = 10; i < 25; ++i) state[i] = evrmore_evrprogpow[i - 10];
#else
        for (int i = 10; i < 25; ++i) state[i] = ravencoin_kawpow[i - 10];
#endif

        keccak_f800(state);
        for (int i = 0; i < 8; ++i) seed_state[i] = state[i];
    }

    uint own_mix_hash[8];

    for (uint h = 0u; h < PROGPOW_LANES; ++h) {
        if (lane_id == h) {
            seed_share[group_id][0] = seed_state[0];
            seed_share[group_id][1] = seed_state[1];
        }
        barrier(CLK_LOCAL_MEM_FENCE);

        uint mix[PROGPOW_REGS];
        init_mix_lane(seed_share[group_id][0], seed_share[group_id][1], lane_id, mix);

        for (uint r = 0u; r < PROGPOW_CNT_DAG; ++r) {
            if (lane_id == (r % PROGPOW_LANES)) item_share[group_id] = mix[0];
            barrier(CLK_LOCAL_MEM_FENCE);

            uint item_index = item_share[group_id] % dag_num_items_2048;
            ulong item_base = (ulong)item_index * 64UL;
            uint off = ((lane_id ^ r) % PROGPOW_LANES) * PROGPOW_DAG_LOADS;
            uint4 dag_words = (uint4)(dag[item_base + off], dag[item_base + off + 1], dag[item_base + off + 2],
                                       dag[item_base + off + 3]);
            progpow_loop_program(mix, l1_cache, dag_words);

            barrier(CLK_LOCAL_MEM_FENCE);
        }

        uint lane_fold = FNV_OFFSET_BASIS;
        for (uint i = 0u; i < PROGPOW_REGS; ++i) lane_fold = fnv1a_word(lane_fold, mix[i]);
        lane_fold_share[local_id] = lane_fold;
        barrier(CLK_LOCAL_MEM_FENCE);

        uint mix_hash[8];
        for (int i = 0; i < 8; ++i) mix_hash[i] = FNV_OFFSET_BASIS;
        for (uint l = 0u; l < PROGPOW_LANES; ++l)
            mix_hash[l % 8u] = fnv1a_word(mix_hash[l % 8u], lane_fold_share[group_id * PROGPOW_LANES + l]);

        if (h == lane_id) {
            for (int i = 0; i < 8; ++i) own_mix_hash[i] = mix_hash[i];
        }
        barrier(CLK_LOCAL_MEM_FENCE);
    }

    uint final_state[25];
    for (int i = 0; i < 25; ++i) final_state[i] = 0u;
    for (int i = 0; i < 8; ++i) final_state[i] = seed_state[i];
    for (int i = 8; i < 16; ++i) final_state[i] = own_mix_hash[i - 8];
#ifdef FLOPPA_FIROPOW
    final_state[17] = 0x00000001u;
    final_state[24] = 0x80008081u;
#elif defined(FLOPPA_EVRPROGPOW)
    for (int i = 16; i < 25; ++i) final_state[i] = evrmore_evrprogpow[i - 16];
#else
    for (int i = 16; i < 25; ++i) final_state[i] = ravencoin_kawpow[i - 16];
#endif
    keccak_f800(final_state);

    ulong final_hi64 = ((ulong)bswap32(final_state[0]) << 32) | (ulong)bswap32(final_state[1]);
    if (final_hi64 <= boundary_hi64) {
        uint slot = atomic_inc(&out->count);
        if (slot < MAX_SEARCH_RESULTS) {
            out->results[slot].gid = get_global_id(0);
            for (int i = 0; i < 8; ++i) out->results[slot].mix[i] = own_mix_hash[i];
        }
    }
}
)CLC";
    return src;
}

inline std::string opencl_etchash_search_kernel_source() {
    std::string src = "#define MAX_SEARCH_RESULTS " + std::to_string(kMaxSearchResults) + "u\n";
    src += R"CLC(
inline ulong rotl64(ulong x, uint c) {
    c &= 63u;
    return c == 0u ? x : (x << c) | (x >> (64u - c));
}

#define FNV_PRIME 0x01000193u
inline uint fnv1_word(uint x, uint y) { return (x * FNV_PRIME) ^ y; }

inline uint bswap32(uint x) {
    return (x << 24) | ((x << 8) & 0x00FF0000u) | ((x >> 8) & 0x0000FF00u) | (x >> 24);
}

__constant ulong keccakf1600_rndc[24] = {
    0x0000000000000001UL, 0x0000000000008082UL, 0x800000000000808aUL, 0x8000000080008000UL,
    0x000000000000808bUL, 0x0000000080000001UL, 0x8000000080008081UL, 0x8000000000008009UL,
    0x000000000000008aUL, 0x0000000000000088UL, 0x0000000080008009UL, 0x000000008000000aUL,
    0x000000008000808bUL, 0x800000000000008bUL, 0x8000000000008089UL, 0x8000000000008003UL,
    0x8000000000008002UL, 0x8000000000000080UL, 0x000000000000800aUL, 0x800000008000000aUL,
    0x8000000080008081UL, 0x8000000000008080UL, 0x0000000080000001UL, 0x8000000080008008UL,
};
__constant uint keccakf_rho[24] = {
    1u, 3u, 6u, 10u, 15u, 21u, 28u, 36u, 45u, 55u, 2u, 14u,
    27u, 41u, 56u, 8u, 25u, 43u, 62u, 18u, 39u, 61u, 20u, 44u,
};
__constant uint keccakf_pi[24] = {
    10u, 7u, 11u, 17u, 18u, 3u, 5u, 16u, 8u, 21u, 24u, 4u,
    15u, 23u, 19u, 13u, 12u, 2u, 20u, 14u, 22u, 9u, 6u, 1u,
};

void keccak_f1600(ulong st[25]) {
    for (uint round = 0u; round < 24u; ++round) {
        ulong c[5];
        for (int i = 0; i < 5; ++i) c[i] = st[i] ^ st[i + 5] ^ st[i + 10] ^ st[i + 15] ^ st[i + 20];
        for (int i = 0; i < 5; ++i) {
            ulong d = c[(i + 4) % 5] ^ rotl64(c[(i + 1) % 5], 1u);
            for (int j = 0; j < 25; j += 5) st[j + i] ^= d;
        }
        ulong t = st[1];
        for (int i = 0; i < 24; ++i) {
            uint j = keccakf_pi[i];
            ulong tmp = st[j];
            st[j] = rotl64(t, keccakf_rho[i]);
            t = tmp;
        }
        for (int j = 0; j < 25; j += 5) {
            ulong a0 = st[j], a1 = st[j + 1], a2 = st[j + 2], a3 = st[j + 3], a4 = st[j + 4];
            st[j] = a0 ^ (~a1 & a2);
            st[j + 1] = a1 ^ (~a2 & a3);
            st[j + 2] = a2 ^ (~a3 & a4);
            st[j + 3] = a3 ^ (~a4 & a0);
            st[j + 4] = a4 ^ (~a0 & a1);
        }
        st[0] ^= keccakf1600_rndc[round];
    }
}

void etchash_seed(const uint header[8], ulong nonce, uint out_seed[16]) {
    ulong state[25];
    for (uint i = 0u; i < 4u; ++i) state[i] = ((ulong)header[2u * i + 1u] << 32) | (ulong)header[2u * i];
    state[4] = nonce;
    state[5] = 0x1UL;
    state[6] = 0UL;
    state[7] = 0UL;
    state[8] = 0x8000000000000000UL;
    for (uint i = 9u; i < 25u; ++i) state[i] = 0UL;

    keccak_f1600(state);

    for (uint i = 0u; i < 8u; ++i) {
        out_seed[2u * i] = (uint)(state[i] & 0xFFFFFFFFUL);
        out_seed[2u * i + 1u] = (uint)(state[i] >> 32);
    }
}

void etchash_final(const uint seed[16], const uint cmix[8], uint out_hash[8]) {
    ulong state[25];
    for (uint i = 0u; i < 8u; ++i) state[i] = ((ulong)seed[2u * i + 1u] << 32) | (ulong)seed[2u * i];
    for (uint i = 0u; i < 4u; ++i) state[8u + i] = ((ulong)cmix[2u * i + 1u] << 32) | (ulong)cmix[2u * i];
    state[12] = 0x1UL;
    state[13] = 0UL;
    state[14] = 0UL;
    state[15] = 0UL;
    state[16] = 0x8000000000000000UL;
    for (uint i = 17u; i < 25u; ++i) state[i] = 0UL;

    keccak_f1600(state);

    for (uint i = 0u; i < 4u; ++i) {
        out_hash[2u * i] = (uint)(state[i] & 0xFFFFFFFFUL);
        out_hash[2u * i + 1u] = (uint)(state[i] >> 32);
    }
}

typedef struct {
    uint gid;
    uint mix[8];
} SearchResult;

typedef struct {
    SearchResult results[MAX_SEARCH_RESULTS];
    uint count;
    uint canary;
} SearchResults;

__kernel void etchash_search(__global SearchResults* out, __constant uint* header, __global const uint* dag,
                              uint dag_num_items_2048, ulong start_nonce, ulong boundary_hi64,
                              uint full_dataset_num_items) {
    ulong nonce = start_nonce + get_global_id(0);

    uint hdr[8];
    for (int i = 0; i < 8; ++i) hdr[i] = header[i];

    uint seed[16];
    etchash_seed(hdr, nonce, seed);

    uint mix[32];
    for (uint i = 0u; i < 16u; ++i) {
        mix[i] = seed[i];
        mix[16u + i] = seed[i];
    }

    const uint num_items = full_dataset_num_items;
    uint mix_sel = mix[0];
    for (uint i = 0u; i < 64u; ++i) {
        const uint next_sel = (i + 1u) & 31u;
        const ulong base = (ulong)(fnv1_word(i ^ seed[0], mix_sel) % num_items) * 32UL;

        for (uint w = 0u; w < 16u; ++w) {
            const uint lo = fnv1_word(mix[w], dag[base + w]);
            const uint hi = fnv1_word(mix[16u + w], dag[base + 16u + w]);
            mix[w] = lo;
            mix[16u + w] = hi;
            if (w == next_sel) mix_sel = lo;
            if (16u + w == next_sel) mix_sel = hi;
        }
    }

    uint cmix[8];
    for (int i = 0; i < 8; ++i)
        cmix[i] = fnv1_word(fnv1_word(fnv1_word(mix[4 * i], mix[4 * i + 1]), mix[4 * i + 2]), mix[4 * i + 3]);

    uint final_hash[8];
    etchash_final(seed, cmix, final_hash);

    ulong final_hi64 = ((ulong)bswap32(final_hash[0]) << 32) | (ulong)bswap32(final_hash[1]);
    if (final_hi64 <= boundary_hi64) {
        uint slot = atomic_inc(&out->count);
        if (slot < MAX_SEARCH_RESULTS) {
            out->results[slot].gid = get_global_id(0);
            for (int i = 0; i < 8; ++i) out->results[slot].mix[i] = cmix[i];
        }
    }
}
)CLC";
    return src;
}

}
