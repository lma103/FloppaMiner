#include "cuda_search_preamble.hpp"

#include "gpu/gpu_types.hpp"

namespace floppa {

std::string cuda_search_kernel_preamble() {
    std::string src = "#define GROUP_SIZE " + std::to_string(kProgpowGroupSize) + "u\n";
    src += "#define MAX_SEARCH_RESULTS " + std::to_string(kMaxSearchResults) + "u\n";
    src += R"CUDA(
#define PROGPOW_LANES 16u
#define PROGPOW_REGS 32u
#define PROGPOW_DAG_LOADS 4u
#define PROGPOW_CACHE_WORDS 4096u
#define PROGPOW_CNT_DAG 64u
#define FNV_PRIME 0x01000193u
#define FNV_OFFSET_BASIS 0x811c9dc5u

typedef unsigned int uint;
typedef unsigned long long ulong;

struct __align__(16) DagWords { uint x, y, z, w; };

__device__ __forceinline__ uint rotl32(uint x, uint c) {
    c &= 31u;
    return c == 0u ? x : (x << c) | (x >> (32u - c));
}
__device__ __forceinline__ uint rotr32(uint x, uint c) {
    c &= 31u;
    return c == 0u ? x : (x >> c) | (x << (32u - c));
}

__device__ __forceinline__ uint fnv1a_word(uint h, uint d) { return (h ^ d) * FNV_PRIME; }

__device__ __forceinline__ uint bswap32(uint x) {
    return (x << 24) | ((x << 8) & 0x00FF0000u) | ((x >> 8) & 0x0000FF00u) | (x >> 24);
}

__constant__ uint ravencoin_kawpow[15] = {
    0x00000072u, 0x00000041u, 0x00000056u, 0x00000045u, 0x0000004Eu, 0x00000043u, 0x0000004Fu,
    0x00000049u, 0x0000004Eu, 0x0000004Bu, 0x00000041u, 0x00000057u, 0x00000050u, 0x0000004Fu,
    0x00000057u,
};

__constant__ uint keccakf800_rndc[22] = {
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

__device__ void keccak_f800(uint st[25]) {
    for (uint round = 0u; round < 22u; ++round) {
        uint c[5];
#pragma unroll
        for (int i = 0; i < 5; ++i) c[i] = st[i] ^ st[i + 5] ^ st[i + 10] ^ st[i + 15] ^ st[i + 20];
#pragma unroll
        for (int i = 0; i < 5; ++i) {
            uint d = c[(i + 4) % 5] ^ rotl32(c[(i + 1) % 5], 1u);
#pragma unroll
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

#pragma unroll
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

struct kiss99_state {
    uint z, w, jsr, jcong;
};

__device__ uint kiss99_next(kiss99_state* st) {
    st->z = 36969u * (st->z & 0xffffu) + (st->z >> 16);
    st->w = 18000u * (st->w & 0xffffu) + (st->w >> 16);
    st->jcong = 69069u * st->jcong + 1234567u;
    st->jsr ^= (st->jsr << 17);
    st->jsr ^= (st->jsr >> 13);
    st->jsr ^= (st->jsr << 5);
    return (((st->z << 16) + st->w) ^ st->jcong) + st->jsr;
}

__device__ void init_mix_lane(uint seed_lo, uint seed_hi, uint lane_id, uint mix[PROGPOW_REGS]) {
    uint z = fnv1a_word(FNV_OFFSET_BASIS, seed_lo);
    uint w = fnv1a_word(z, seed_hi);
    uint jsr = fnv1a_word(w, lane_id);
    uint jcong = fnv1a_word(jsr, lane_id);
    kiss99_state st;
    st.z = z;
    st.w = w;
    st.jsr = jsr;
    st.jcong = jcong;
#pragma unroll
    for (uint r = 0u; r < PROGPOW_REGS; ++r) mix[r] = kiss99_next(&st);
}

__device__ void progpow_loop_program(uint* mix, const uint* l1_cache, DagWords dag_words);

struct SearchResult {
    uint gid;
    uint mix[8];
};

struct SearchResults {
    SearchResult results[MAX_SEARCH_RESULTS];
    uint count;
    uint canary;
};

extern "C" __global__ void __launch_bounds__(GROUP_SIZE)
    progpow_search(SearchResults* __restrict__ out, const uint* __restrict__ header, const uint* __restrict__ dag,
                   uint dag_num_items_2048, ulong start_nonce, ulong boundary_hi64) {
    __shared__ uint l1_cache[PROGPOW_CACHE_WORDS];

    uint local_id = threadIdx.x;
    uint lane_id = local_id % PROGPOW_LANES;

    const uint group_mask = 0xFFFFu << (local_id & 16u);

    for (uint i = local_id; i < PROGPOW_CACHE_WORDS; i += GROUP_SIZE) l1_cache[i] = dag[i];
    __syncthreads();

    ulong gid = (ulong)blockIdx.x * (ulong)blockDim.x + (ulong)threadIdx.x;
    ulong nonce = start_nonce + gid;

    uint seed_state[8];
    {
        uint state[25];
        for (int i = 0; i < 25; ++i) state[i] = 0u;
        for (int i = 0; i < 8; ++i) state[i] = header[i];
        state[8] = static_cast<uint>(nonce);
        state[9] = static_cast<uint>(nonce >> 32);
#ifdef FLOPPA_FIROPOW
        state[10] = 0x00000001u;
        state[18] = 0x80008081u;
#else
        for (int i = 10; i < 25; ++i) state[i] = ravencoin_kawpow[i - 10];
#endif

        keccak_f800(state);
        for (int i = 0; i < 8; ++i) seed_state[i] = state[i];
    }

    uint own_mix_hash[8];

    for (uint h = 0u; h < PROGPOW_LANES; ++h) {
        const uint seed_lo = __shfl_sync(group_mask, seed_state[0], h, PROGPOW_LANES);
        const uint seed_hi = __shfl_sync(group_mask, seed_state[1], h, PROGPOW_LANES);

        uint mix[PROGPOW_REGS];
        init_mix_lane(seed_lo, seed_hi, lane_id, mix);

        for (uint r = 0u; r < PROGPOW_CNT_DAG; ++r) {
            uint item_index = __shfl_sync(group_mask, mix[0], r % PROGPOW_LANES, PROGPOW_LANES) % dag_num_items_2048;
            unsigned long long item_base = static_cast<unsigned long long>(item_index) * 64ULL;
            uint off = ((lane_id ^ r) % PROGPOW_LANES) * PROGPOW_DAG_LOADS;
            const DagWords dag_words = *reinterpret_cast<const DagWords*>(dag + item_base + off);
            progpow_loop_program(mix, l1_cache, dag_words);
        }

        uint lane_fold = FNV_OFFSET_BASIS;
#pragma unroll
        for (uint i = 0u; i < PROGPOW_REGS; ++i) lane_fold = fnv1a_word(lane_fold, mix[i]);

        uint mix_hash[8];
#pragma unroll
        for (int i = 0; i < 8; ++i) mix_hash[i] = FNV_OFFSET_BASIS;
#pragma unroll
        for (uint l = 0u; l < PROGPOW_LANES; ++l)
            mix_hash[l % 8u] = fnv1a_word(mix_hash[l % 8u], __shfl_sync(group_mask, lane_fold, l, PROGPOW_LANES));

        if (h == lane_id) {
#pragma unroll
            for (int i = 0; i < 8; ++i) own_mix_hash[i] = mix_hash[i];
        }
    }

    uint final_state[25];
    for (int i = 0; i < 25; ++i) final_state[i] = 0u;
    for (int i = 0; i < 8; ++i) final_state[i] = seed_state[i];
    for (int i = 8; i < 16; ++i) final_state[i] = own_mix_hash[i - 8];
#ifdef FLOPPA_FIROPOW
    final_state[17] = 0x00000001u;
    final_state[24] = 0x80008081u;
#else
    for (int i = 16; i < 25; ++i) final_state[i] = ravencoin_kawpow[i - 16];
#endif
    keccak_f800(final_state);

    ulong final_hi64 = ((ulong)bswap32(final_state[0]) << 32) | (ulong)bswap32(final_state[1]);
    if (final_hi64 <= boundary_hi64) {
        uint slot = atomicAdd(&out->count, 1u);
        if (slot < MAX_SEARCH_RESULTS) {
            out->results[slot].gid = (uint)gid;
            for (int i = 0; i < 8; ++i) out->results[slot].mix[i] = own_mix_hash[i];
        }
    }
}
)CUDA";
    return src;
}

}
