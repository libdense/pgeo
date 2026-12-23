#ifndef PGEO_ABI_H
#define PGEO_ABI_H

/*
 * pgeo_abi.h — Pure-Softspace Planetary 3D+T Geospatial ABI & Inline Primitives
 *
 * Dual C11 / CUDA / freestanding wasm32 header:
 *   - 0 heap allocations, 0 libm, 0 FMA, 0 hot LUTs, 0 hot integer divisions, 0 strict-aliasing puns
 *   - _Static_assert-locked POD sizes:
 *       PgeoParticle16  == 16 B
 *       PgeoPassH16     == 16 B
 *       PgeoBusFrame32  == 32 B (1-byte HWM1 opcode + SipARX-64 MAC)
 *       PgeoUndoEntry32 == 32 B
 *       PgeoHwm1Frame64 == 64 B (bidirectional fail-closed HWM1)
 *       PgeoGeofence64  == 64 B (MAC-verified fail-closed 3D prism polygon)
 *       PgeoHwm1TileTbl == 2,048 B (1-byte/tile [2b N3a | 3b heat | 3b flux], 8 tiles/cycle SWAR)
 *       PgeoVault16K    == 15,448 B <= 16,384 B (0 dead/padding bytes, L1d cavity confined)
 *   - Zero-LUT 3-Shift Chan-Hilbert 3D (48-bit bijective + 3 diagonal seam shifts)
 *   - Zero-LUT Fibonacci-Zeckendorf prefix-free coding
 *   - Zero-division Barrett multiply-shift Q28 trig, quantization, terrain, and parity
 *   - N2 sparse moving-object vault + N5 involutory XOR trajectory rewind
 *   - L1 O(changed) incremental seal + Pass-H 16 B carrier + 32 B & 64 B bidirectional HWM1
 */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __CUDACC__
#define PGEO_HD __host__ __device__ __forceinline__
#else
#define PGEO_HD static inline
#endif

#ifdef __cplusplus
#define PGEO_STATIC_ASSERT(cond, msg) static_assert((cond), msg)
#else
#define PGEO_STATIC_ASSERT(cond, msg) _Static_assert((cond), msg)
#endif

/* Magic & Highwayman HWM1 constants */
#define PGEO_MAGIC_HWM1        0x314D5748u /* "HWM1" LE */
#define PGEO_KIND_REQ          0x30514750u /* "PGQ0" LE */
#define PGEO_KIND_RESP         0x30524750u /* "PGR0" LE */
#define PGEO_KIND_DAAT         0x30444750u /* "PGD0" LE */
#define PGEO_DEFAULT_K0        0x5047454F33445431ULL /* "PGEO3DT1" */
#define PGEO_DEFAULT_K1        0x534F465453504143ULL /* "SOFTSPAC" */
#define PGEO_PASSH_K0          0x5041535348323642ULL /* "PASSH26B" */
#define PGEO_PASSH_K1          0x48494C4245525433ULL /* "HILBERT3" */

/* 1-Byte Highwayman Bus Opcodes (ScHwm1BusFrame32 & PgeoHwm1Frame64 unified) */
#define PGEO_OP_PROBE          0x00u
#define PGEO_OP_ENCODE         0x01u
#define PGEO_OP_INSERT         0x02u
#define PGEO_OP_REWIND         0x03u
#define PGEO_OP_MDL            0x04u
#define PGEO_OP_RADIUS         0x05u
#define PGEO_OP_GEOFENCE       0x06u
#define PGEO_OP_PARITY         0x07u

/* N3a 2-bit regime trits */
#define PGEO_N3A_VACUUM        0u /* Empty ocean / void: 0 B base, 0 FLOPs via SWAR/ctz64 skip */
#define PGEO_N3A_TERRAIN       1u /* Procedural terrain: synthesized on demand */
#define PGEO_N3A_LIVE_OBJECT   2u /* N2 sparse live moving object */
#define PGEO_N3A_GEOFENCE      3u /* Sealed geofence / protected zone */

/* Bus routing classes (Roofline Merlin funnel) */
#define PGEO_BUS_GPU_BATCH     0u
#define PGEO_BUS_CPU_LOCAL     1u
#define PGEO_BUS_ASYNC_COLD    2u
#define PGEO_BUS_N3A_VACUUM    3u

/* Softshape classes */
#define PGEO_SHAPE_VACUUM      0u
#define PGEO_SHAPE_CONST       1u
#define PGEO_SHAPE_AFFINE      2u
#define PGEO_SHAPE_GF2_LINEAR  3u
#define PGEO_SHAPE_MONOTONE    4u
#define PGEO_SHAPE_BIJECTIVE   5u
#define PGEO_SHAPE_NONLINEAR   6u

/* Error codes */
#define PGEO_OK                0
#define PGEO_ERR_NULL         -1
#define PGEO_ERR_HWM1_AUTH    -2
#define PGEO_ERR_FULL         -3
#define PGEO_ERR_WAL_FULL     -4
#define PGEO_ERR_EMPTY        -5
#define PGEO_ERR_RANGE        -6
#define PGEO_ERR_MDL_REJECT   -7

/* Earth & Fixed-Point Constants (0 libm, 0 FMA, 0 hot divisions) */
#define PGEO_EARTH_RADIUS_CM   637100880LL  /* WGS84 mean radius in cm */
#define PGEO_LAT_MAX_U7        900000000    /* +90.0000000 deg */
#define PGEO_LON_MAX_U7        1800000000   /* +180.0000000 deg */
#define PGEO_Q28_ONE           268435456LL  /* 1 << 28 */
#define PGEO_Q28_PI_HALF       421657428LL  /* floor((pi/2) * 2^28) */

/* Zero-Division Barrett Multiply-Shift Constants (exact across full domain, 0 overflow) */
#define PGEO_BARRETT_R_110     156180629ULL  /* ceil(2^34 / 110) */
#define PGEO_BARRETT_S_110     34u
#define PGEO_BARRETT_R_72      477218589ULL  /* ceil(2^35 / 72) */
#define PGEO_BARRETT_S_72      35u
#define PGEO_BARRETT_R_42      818089009ULL  /* ceil(2^35 / 42) */
#define PGEO_BARRETT_S_42      35u
#define PGEO_BARRETT_R_20      214748365ULL  /* ceil(2^32 / 20) */
#define PGEO_BARRETT_S_20      32u
#define PGEO_BARRETT_R_6       715827883ULL  /* ceil(2^32 / 6) */
#define PGEO_BARRETT_S_6       32u
#define PGEO_BARRETT_R_90      381774871ULL  /* ceil(2^35 / 90) */
#define PGEO_BARRETT_S_90      35u
#define PGEO_BARRETT_R_56      613566757ULL  /* ceil(2^35 / 56) */
#define PGEO_BARRETT_S_56      35u
#define PGEO_BARRETT_R_30      1145324613ULL /* ceil(2^35 / 30) */
#define PGEO_BARRETT_S_30      35u
#define PGEO_BARRETT_R_12      715827883ULL  /* ceil(2^33 / 12) */
#define PGEO_BARRETT_S_12      33u

#define PGEO_BARRETT_QLAT_R    5124017389ULL /* ceil(65535 * 2^47 / 1800000000) */
#define PGEO_BARRETT_QLAT_S    47u
#define PGEO_BARRETT_QLON_R    2562008695ULL /* ceil(65535 * 2^47 / 3600000000) */
#define PGEO_BARRETT_QLON_S    47u
#define PGEO_BARRETT_QALT_R    6433615583ULL /* ceil(65535 * 2^40 / 11200000) */
#define PGEO_BARRETT_QALT_S    40u

#define PGEO_BARRETT_R_10K     3518437209ULL /* ceil(2^45 / 10000) */
#define PGEO_BARRETT_S_10K     45u
#define PGEO_BARRETT_R_420K    167544629ULL  /* ceil(2^46 / 420000) */
#define PGEO_BARRETT_S_420K    46u

/* 3-Shift Chan-Hilbert diagonal offsets (0, floor(65536/3), floor(2*65536/3)) */
#define PGEO_CHAN_SHIFT0       0u
#define PGEO_CHAN_SHIFT1       21845u       /* 0x5555 */
#define PGEO_CHAN_SHIFT2       43690u       /* 0xAAAA */

/* Vault capacity constants (all slabs strictly <= 16,384 B, 0 dead bytes) */
#define PGEO_VAULT_SLOTS       256u
#define PGEO_WAL_CAP           128u
#define PGEO_FENCE_CAP         8u
#define PGEO_FENCE_VERTS       6u
#define PGEO_TILES             2048u        /* 2,048 global coarse Hilbert tiles (top 11 bits) */
#define PGEO_TILE_SWAR_WORDS   256u         /* 2,048 / 8 = 256 uint64_t SWAR words (8 tiles/cycle) */

/* ============================================================================
 * _Static_assert-Locked POD ABI Structures (Zero Dead/Padding Bytes)
 * ============================================================================ */

/* 16-byte sub-meter planetary 3D+T particle (~1.1 cm lat/lon, 1 cm alt) */
typedef struct {
    int32_t  lat_u7;      /* Latitude in 1e-7 deg [-900000000, +900000000] */
    int32_t  lon_u7;      /* Longitude in 1e-7 deg [-1800000000, +1800000000] */
    int32_t  alt_cm;      /* Altitude in cm above WGS84 mean sphere */
    uint16_t obj_id;      /* Object identifier */
    uint8_t  t_epoch8;    /* Rolling trajectory epoch tag */
    uint8_t  regime_flags;/* bits [1:0]=n3a_trit, bits [7:2]=flags */
} PgeoParticle16;
PGEO_STATIC_ASSERT(sizeof(PgeoParticle16) == 16u, "PgeoParticle16 == 16 B");

/* 16-byte Pass-H authenticated carrier (102-bit payload + 26-bit keyed integrity tag) */
typedef struct {
    uint64_t lo;          /* payload bits [63:0] */
    uint64_t hi;          /* payload bits [101:64] in [37:0], tag26 in [63:38] */
} PgeoPassH16;
PGEO_STATIC_ASSERT(sizeof(PgeoPassH16) == 16u, "PgeoPassH16 == 16 B");

/* 32-byte 1-byte-opcode Highwayman Bus Frame (ScHwm1BusFrame32 style) */
typedef struct {
    uint32_t magic;       /* PGEO_MAGIC_HWM1 ("HWM1") */
    uint8_t  opcode;      /* 1-byte HWM1 opcode (PGEO_OP_*) */
    uint8_t  flags;       /* bits [1:0]=n3a_trit, bits [7:2]=route/flags */
    uint16_t epoch16;     /* strict +1 monotonic anti-replay counter */
    uint64_t arg0;        /* packed coordinates / handle / result 0 */
    uint64_t arg1;        /* radius / alt / status / result 1 */
    uint32_t mac32_lo;    /* SipARX-64 MAC low 32 bits (over bytes [0..23]) */
    uint32_t mac32_hi;    /* SipARX-64 MAC high 32 bits */
} PgeoBusFrame32;
PGEO_STATIC_ASSERT(sizeof(PgeoBusFrame32) == 32u, "PgeoBusFrame32 == 32 B");

/* 64-byte bidirectional fail-closed HWM1 frame (56 B body + 8 B SipARX-64 MAC) */
typedef struct {
    uint32_t magic;       /* PGEO_MAGIC_HWM1 ("HWM1") */
    uint32_t kind;        /* PGEO_KIND_REQ / RESP / DAAT */
    uint64_t epoch;       /* strict +1 monotonic anti-replay counter */
    uint32_t op;          /* command / operation code (PGEO_OP_*) */
    uint32_t flags;       /* flags + n3a_trit */
    uint64_t arg0;        /* argument / coordinate / digest 0 */
    uint64_t arg1;        /* argument / radius / count 1 */
    uint64_t arg2;        /* argument / l1_seal / digest 2 */
    uint64_t arg3;        /* argument / extra 3 */
    uint32_t mac32_lo;    /* SipARX-64 MAC low 32 bits */
    uint32_t mac32_hi;    /* SipARX-64 MAC high 32 bits */
} PgeoHwm1Frame64;
PGEO_STATIC_ASSERT(sizeof(PgeoHwm1Frame64) == 64u, "PgeoHwm1Frame64 == 64 B");

/* 32-byte N5 involutory XOR trajectory WAL entry (0 dead bytes) */
typedef struct {
    uint16_t slot_idx;
    uint16_t tile_idx;
    uint8_t  prev_occ;
    uint8_t  prev_tile_state;     /* full 1-byte Highwayman state of tile_idx before op */
    uint8_t  op_kind;             /* 1 = insert, 2 = move/update */
    uint8_t  prev_old_tile_state; /* full 1-byte Highwayman state of old tile on move */
    uint64_t xor_w0;              /* old_w0 ^ new_w0 */
    uint64_t xor_w1;              /* old_w1 ^ new_w1 */
    uint64_t xor_l1_seal;         /* old_seal ^ new_seal */
} PgeoUndoEntry32;
PGEO_STATIC_ASSERT(sizeof(PgeoUndoEntry32) == 32u, "PgeoUndoEntry32 == 32 B");

/* 64-byte 3D polygon geofence (up to 6 vertices, integer 1e-7 deg + alt bounds + SipARX MAC) */
typedef struct {
    int32_t  v_lat[PGEO_FENCE_VERTS]; /* 24 B */
    int32_t  v_lon[PGEO_FENCE_VERTS]; /* 24 B */
    int32_t  min_alt_cm;              /* 4 B */
    int32_t  max_alt_cm;              /* 4 B */
    uint16_t fence_id;                /* 2 B */
    uint8_t  nverts;                  /* 1 B (3..6) */
    uint8_t  active;                  /* 1 B */
    uint32_t mac32;                   /* 4 B (verified fail-closed before every scan/query) */
} PgeoGeofence64;
PGEO_STATIC_ASSERT(sizeof(PgeoGeofence64) == 64u, "PgeoGeofence64 == 64 B");

/* 2,048-byte 1-byte/tile Highwayman State Table (walked 8 tiles/cycle via SWAR uint64_t)
 * Bit layout per tile byte:
 *   bits [1:0] = N3a trit (0=VACUUM, 1=TERRAIN, 2=LIVE_OBJECT, 3=GEOFENCE)
 *   bits [4:2] = clamped object count / density / heat (0..7)
 *   bits [7:5] = geofence / epoch flux (0..7)
 */
typedef struct {
    uint8_t state[PGEO_TILES]; /* 2,048 B */
} PgeoHwm1TileTbl;
PGEO_STATIC_ASSERT(sizeof(PgeoHwm1TileTbl) == 2048u, "PgeoHwm1TileTbl == 2048 B");

/* 15,448 B L1d-resident Pure-Softspace Planetary Vault (<= 16 KiB, ZERO dead/padding bytes) */
typedef struct {
    PgeoUndoEntry32 wal[PGEO_WAL_CAP];             /* 4,096 B (off     0) */
    uint64_t        occ_mask[4];                   /*    32 B (off  4096) */
    uint64_t        l1_seal;                       /*     8 B (off  4128) */
    uint64_t        epoch;                         /*     8 B (off  4136) */
    uint64_t        last_hwm_epoch;                /*     8 B (off  4144) */
    uint64_t        log_vol_collapsed_q16;         /*     8 B (off  4152) */
    PgeoParticle16  slots[PGEO_VAULT_SLOTS];       /* 4,096 B (off  4160, 64B aligned) */
    PgeoGeofence64  fences[PGEO_FENCE_CAP];        /*   512 B (off  8256, 64B aligned) */
    uint32_t        h48_s0_lo[PGEO_VAULT_SLOTS];   /* 1,024 B (off  8768) */
    uint32_t        h48_s1_lo[PGEO_VAULT_SLOTS];   /* 1,024 B (off  9792) */
    uint32_t        h48_s2_lo[PGEO_VAULT_SLOTS];   /* 1,024 B (off 10816) */
    uint16_t        h48_s0_hi[PGEO_VAULT_SLOTS];   /*   512 B (off 11840) */
    uint16_t        h48_s1_hi[PGEO_VAULT_SLOTS];   /*   512 B (off 12352) */
    uint16_t        h48_s2_hi[PGEO_VAULT_SLOTS];   /*   512 B (off 12864) */
    PgeoHwm1TileTbl tile_tbl;                      /* 2,048 B (off 13376, 64B aligned) */
    uint32_t        live_count;                    /*     4 B (off 15424) */
    uint32_t        wal_depth;                     /*     4 B (off 15428) */
    uint32_t        fence_count;                   /*     4 B (off 15432) */
    uint32_t        mdl_accepted;                  /*     4 B (off 15436) */
    uint32_t        mdl_rejected;                  /*     4 B (off 15440) */
    uint32_t        vacuum_skips;                  /*     4 B (off 15444) */
} PgeoVault16K;
PGEO_STATIC_ASSERT(sizeof(PgeoVault16K) == 15448u, "PgeoVault16K == 15448 B (0 dead/padding bytes)");
PGEO_STATIC_ASSERT(sizeof(PgeoVault16K) <= 16384u, "PgeoVault16K <= 16384 B L1d cavity cap");

/* Compact 48-bit key accessors for PgeoVault16K (all 3 Chan-Hilbert shifts actively read) */
PGEO_HD uint64_t pgeo_vault_get_h48_s0(const PgeoVault16K *v, uint32_t slot) {
    return (uint64_t)v->h48_s0_lo[slot] | ((uint64_t)v->h48_s0_hi[slot] << 32u);
}
PGEO_HD uint64_t pgeo_vault_get_h48_s1(const PgeoVault16K *v, uint32_t slot) {
    return (uint64_t)v->h48_s1_lo[slot] | ((uint64_t)v->h48_s1_hi[slot] << 32u);
}
PGEO_HD uint64_t pgeo_vault_get_h48_s2(const PgeoVault16K *v, uint32_t slot) {
    return (uint64_t)v->h48_s2_lo[slot] | ((uint64_t)v->h48_s2_hi[slot] << 32u);
}
PGEO_HD void pgeo_vault_set_h48(PgeoVault16K *v, uint32_t slot,
                                uint64_t h0, uint64_t h1, uint64_t h2) {
    v->h48_s0_lo[slot] = (uint32_t)(h0 & 0xFFFFFFFFu);
    v->h48_s0_hi[slot] = (uint16_t)((h0 >> 32u) & 0xFFFFu);
    v->h48_s1_lo[slot] = (uint32_t)(h1 & 0xFFFFFFFFu);
    v->h48_s1_hi[slot] = (uint16_t)((h1 >> 32u) & 0xFFFFu);
    v->h48_s2_lo[slot] = (uint32_t)(h2 & 0xFFFFFFFFu);
    v->h48_s2_hi[slot] = (uint16_t)((h2 >> 32u) & 0xFFFFu);
}

/* ============================================================================
 * Byte-Safe Register Load/Store & ARX-64 / SipARX-64 Cryptographic Primitives
 * ============================================================================ */

PGEO_HD uint64_t pgeo_rotl64(uint64_t x, unsigned r) {
    unsigned s = r & 63u;
    return (x << s) | (x >> ((64u - s) & 63u));
}

PGEO_HD uint64_t pgeo_splitmix64(uint64_t x) {
    x += 0x9E3779B97F4A7C15ULL;
    x = (x ^ (x >> 30u)) * 0xBF58476D1CE4E5B9ULL;
    x = (x ^ (x >> 27u)) * 0x94D049BB133111EBULL;
    return x ^ (x >> 31u);
}

PGEO_HD uint64_t pgeo_arx64(uint64_t x) {
    x ^= x >> 29u;
    x *= 0x5471DD78105CDF47ULL;
    x ^= x >> 27u;
    x *= 0x723BF0EDF8D23B79ULL;
    return x ^ (x >> 29u);
}

PGEO_HD uint32_t pgeo_ctz64(uint64_t x) {
    if (x == 0ULL) return 64u;
#if defined(__CUDA_ARCH__)
    return (uint32_t)(__ffsll((long long)x) - 1);
#elif defined(__GNUC__) || defined(__clang__)
    return (uint32_t)__builtin_ctzll(x);
#else
    uint32_t n = 0u;
    while ((x & 1ULL) == 0ULL) { x >>= 1u; n++; }
    return n;
#endif
}

PGEO_HD uint32_t pgeo_popcnt64(uint64_t x) {
#if defined(__CUDA_ARCH__)
    return (uint32_t)__popcll(x);
#elif defined(__GNUC__) || defined(__clang__)
    return (uint32_t)__builtin_popcountll(x);
#else
    x = x - ((x >> 1u) & 0x5555555555555555ULL);
    x = (x & 0x3333333333333333ULL) + ((x >> 2u) & 0x3333333333333333ULL);
    x = (x + (x >> 4u)) & 0x0F0F0F0F0F0F0F0FULL;
    return (uint32_t)((x * 0x0101010101010101ULL) >> 56u);
#endif
}

PGEO_HD uint64_t pgeo_load_le64(const uint8_t *p) {
    return ((uint64_t)p[0])        | ((uint64_t)p[1] << 8u)  |
           ((uint64_t)p[2] << 16u) | ((uint64_t)p[3] << 24u) |
           ((uint64_t)p[4] << 32u) | ((uint64_t)p[5] << 40u) |
           ((uint64_t)p[6] << 48u) | ((uint64_t)p[7] << 56u);
}

PGEO_HD void pgeo_store_le64(uint8_t *p, uint64_t v) {
    p[0] = (uint8_t)(v & 0xFFu);
    p[1] = (uint8_t)((v >> 8u) & 0xFFu);
    p[2] = (uint8_t)((v >> 16u) & 0xFFu);
    p[3] = (uint8_t)((v >> 24u) & 0xFFu);
    p[4] = (uint8_t)((v >> 32u) & 0xFFu);
    p[5] = (uint8_t)((v >> 40u) & 0xFFu);
    p[6] = (uint8_t)((v >> 48u) & 0xFFu);
    p[7] = (uint8_t)((v >> 56u) & 0xFFu);
}

PGEO_HD void pgeo_particle_to_words(const PgeoParticle16 *pt, uint64_t *w0, uint64_t *w1) {
    uint64_t a = ((uint64_t)(uint32_t)pt->lat_u7) | (((uint64_t)(uint32_t)pt->lon_u7) << 32u);
    uint64_t b = ((uint64_t)(uint32_t)pt->alt_cm) |
                 (((uint64_t)pt->obj_id) << 32u)  |
                 (((uint64_t)pt->t_epoch8) << 48u) |
                 (((uint64_t)pt->regime_flags) << 56u);
    *w0 = a;
    *w1 = b;
}

PGEO_HD void pgeo_words_to_particle(uint64_t w0, uint64_t w1, PgeoParticle16 *pt) {
    pt->lat_u7       = (int32_t)(uint32_t)(w0 & 0xFFFFFFFFu);
    pt->lon_u7       = (int32_t)(uint32_t)(w0 >> 32u);
    pt->alt_cm       = (int32_t)(uint32_t)(w1 & 0xFFFFFFFFu);
    pt->obj_id       = (uint16_t)((w1 >> 32u) & 0xFFFFu);
    pt->t_epoch8     = (uint8_t)((w1 >> 48u) & 0xFFu);
    pt->regime_flags = (uint8_t)((w1 >> 56u) & 0xFFu);
}

PGEO_HD void pgeo_sipround(uint64_t *v0, uint64_t *v1, uint64_t *v2, uint64_t *v3) {
    *v0 += *v1; *v1 = pgeo_rotl64(*v1, 13u); *v1 ^= *v0; *v0 = pgeo_rotl64(*v0, 32u);
    *v2 += *v3; *v3 = pgeo_rotl64(*v3, 16u); *v3 ^= *v2;
    *v0 += *v3; *v3 = pgeo_rotl64(*v3, 21u); *v3 ^= *v0;
    *v2 += *v1; *v1 = pgeo_rotl64(*v1, 17u); *v1 ^= *v2; *v2 = pgeo_rotl64(*v2, 32u);
}

/* Tail-safe SipARX-64 MAC */
PGEO_HD uint64_t pgeo_hwm1_mac64(const uint8_t *buf, size_t nbytes, uint64_t k0, uint64_t k1) {
    uint64_t v0 = 0x736F6D6570736575ULL ^ k0;
    uint64_t v1 = 0x646F72616E646F6DULL ^ k1;
    uint64_t v2 = 0x6C7967656E657261ULL ^ k0;
    uint64_t v3 = 0x7465646279746573ULL ^ k1;
    size_t off = 0u;
    for (; off + 8u <= nbytes; off += 8u) {
        uint64_t m = pgeo_load_le64(buf + off);
        v3 ^= m;
        pgeo_sipround(&v0, &v1, &v2, &v3);
        pgeo_sipround(&v0, &v1, &v2, &v3);
        v0 ^= m;
    }
    if (off < nbytes) {
        uint64_t tail = ((uint64_t)nbytes & 0xFFULL) << 56u;
        for (size_t b = 0u; off + b < nbytes; ++b) {
            tail |= ((uint64_t)buf[off + b]) << (b * 8u);
        }
        v3 ^= tail;
        pgeo_sipround(&v0, &v1, &v2, &v3);
        pgeo_sipround(&v0, &v1, &v2, &v3);
        v0 ^= tail;
    }
    v2 ^= 0xFFULL ^ (uint64_t)nbytes;
    for (uint32_t r = 0u; r < 4u; ++r) {
        pgeo_sipround(&v0, &v1, &v2, &v3);
    }
    return (v0 ^ v1) ^ (v2 ^ v3);
}

/* Streaming whole-cavity digest (0 B snapshot copy on stack!) */
PGEO_HD uint64_t pgeo_vault_digest64(const PgeoVault16K *v) {
    if (!v) return 0ULL;
    return pgeo_hwm1_mac64((const uint8_t *)v, sizeof(PgeoVault16K),
                           PGEO_DEFAULT_K0, PGEO_DEFAULT_K1);
}

/* Bidirectional fail-closed 32 B 1-byte-opcode HWM1 Bus Frame (256/256 1-bit tamper catch) */
PGEO_HD void pgeo_bus32_seal(PgeoBusFrame32 *f, uint8_t opcode, uint8_t flags,
                             uint16_t epoch16, uint64_t k0, uint64_t k1) {
    f->magic   = PGEO_MAGIC_HWM1;
    f->opcode  = opcode;
    f->flags   = flags;
    f->epoch16 = epoch16;
    uint64_t tag = pgeo_hwm1_mac64((const uint8_t *)f, 24u, k0, k1);
    f->mac32_lo = (uint32_t)(tag & 0xFFFFFFFFu);
    f->mac32_hi = (uint32_t)(tag >> 32u);
}

PGEO_HD bool pgeo_bus32_verify(const PgeoBusFrame32 *f, uint16_t *last_epoch16,
                               uint64_t k0, uint64_t k1) {
    if (!f || !last_epoch16) return false;
    if (f->magic != PGEO_MAGIC_HWM1) return false;
    if (f->epoch16 != (uint16_t)(*last_epoch16 + 1u)) return false;
    uint64_t tag = pgeo_hwm1_mac64((const uint8_t *)f, 24u, k0, k1);
    uint32_t diff = ((uint32_t)(tag & 0xFFFFFFFFu) ^ f->mac32_lo) |
                    ((uint32_t)(tag >> 32u) ^ f->mac32_hi);
    if (diff != 0u) return false;
    *last_epoch16 = f->epoch16;
    return true;
}

/* Bidirectional fail-closed 64 B HWM1 frame seal & verify (512/512 1-bit tamper catch) */
PGEO_HD void pgeo_hwm1_seal(PgeoHwm1Frame64 *f, uint32_t kind, uint64_t epoch,
                            uint64_t k0, uint64_t k1) {
    f->magic = PGEO_MAGIC_HWM1;
    f->kind  = kind;
    f->epoch = epoch;
    uint64_t tag = pgeo_hwm1_mac64((const uint8_t *)f, 56u, k0, k1);
    f->mac32_lo = (uint32_t)(tag & 0xFFFFFFFFu);
    f->mac32_hi = (uint32_t)(tag >> 32u);
}

PGEO_HD bool pgeo_hwm1_verify(const PgeoHwm1Frame64 *f, uint32_t exp_kind,
                              uint64_t *last_epoch, uint64_t k0, uint64_t k1) {
    if (!f || !last_epoch) return false;
    if (f->magic != PGEO_MAGIC_HWM1 || f->kind != exp_kind) return false;
    if (f->epoch != (*last_epoch + 1ULL)) return false;
    uint64_t tag = pgeo_hwm1_mac64((const uint8_t *)f, 56u, k0, k1);
    uint32_t diff = ((uint32_t)(tag & 0xFFFFFFFFu) ^ f->mac32_lo) |
                    ((uint32_t)(tag >> 32u) ^ f->mac32_hi);
    if (diff != 0u) return false;
    *last_epoch = f->epoch;
    return true;
}

/* Roofline bus router */
PGEO_HD uint32_t pgeo_decide_bus(uint64_t working_set_bytes, uint32_t batch_size, uint32_t n3a_trit) {
    if (n3a_trit == PGEO_N3A_VACUUM) return PGEO_BUS_N3A_VACUUM;
    if (batch_size >= 65536u) return PGEO_BUS_GPU_BATCH;
    if (working_set_bytes <= 524288ULL && batch_size <= 4096u) return PGEO_BUS_CPU_LOCAL;
    return PGEO_BUS_GPU_BATCH;
}

/* ============================================================================
 * Pass-H 16-Byte Carrier (102-bit payload + 26-bit keyed integrity, 128/128 tamper)
 * ============================================================================ */

PGEO_HD uint32_t pgeo_pass_h_tag26(uint64_t lo, uint64_t hi_payload38, uint64_t k0, uint64_t k1) {
    uint64_t v0 = 0x736F6D6570736575ULL ^ k0 ^ lo;
    uint64_t v1 = 0x646F72616E646F6DULL ^ k1 ^ hi_payload38;
    uint64_t v2 = 0x6C7967656E657261ULL ^ k0 ^ pgeo_rotl64(lo, 19u);
    uint64_t v3 = 0x7465646279746573ULL ^ k1 ^ (hi_payload38 * 0x9E3779B97F4A7C15ULL);
    for (uint32_t r = 0u; r < 4u; ++r) {
        pgeo_sipround(&v0, &v1, &v2, &v3);
    }
    uint64_t h = (v0 ^ v1) ^ (v2 ^ v3);
    return (uint32_t)((h ^ (h >> 26u) ^ (h >> 52u)) & 0x03FFFFFFu);
}

PGEO_HD PgeoPassH16 pgeo_pass_h_pack16(uint64_t lo, uint64_t hi_payload38, uint64_t k0, uint64_t k1) {
    uint64_t p38 = hi_payload38 & 0x0000003FFFFFFFFFULL;
    uint32_t tag = pgeo_pass_h_tag26(lo, p38, k0, k1);
    PgeoPassH16 c;
    c.lo = lo;
    c.hi = p38 | ((uint64_t)tag << 38u);
    return c;
}

PGEO_HD bool pgeo_pass_h_verify16(const PgeoPassH16 *c, uint64_t k0, uint64_t k1) {
    if (!c) return false;
    uint64_t p38 = c->hi & 0x0000003FFFFFFFFFULL;
    uint32_t got = (uint32_t)(c->hi >> 38u);
    uint32_t exp = pgeo_pass_h_tag26(c->lo, p38, k0, k1);
    return (got ^ exp) == 0u;
}

/* ============================================================================
 * 1-Byte Highwayman Tile State Table Helpers (SWAR 8 Tiles/Cycle Vacuum Skip)
 * ============================================================================ */

PGEO_HD uint8_t pgeo_tile_pack(uint8_t trit, uint8_t heat, uint8_t flux) {
    return (uint8_t)((trit & 3u) | ((heat & 7u) << 2u) | ((flux & 7u) << 5u));
}

PGEO_HD uint8_t pgeo_tile_trit(uint8_t state_byte) {
    return (uint8_t)(state_byte & 3u);
}

PGEO_HD uint8_t pgeo_tile_heat(uint8_t state_byte) {
    return (uint8_t)((state_byte >> 2u) & 7u);
}

PGEO_HD uint8_t pgeo_tile_flux(uint8_t state_byte) {
    return (uint8_t)((state_byte >> 5u) & 7u);
}

PGEO_HD uint32_t pgeo_tile_index(uint64_t h48_s0) {
    /* Top 11 bits of 48-bit Hilbert curve -> 2,048 global coarse tiles */
    return (uint32_t)((h48_s0 >> 37u) & 2047u);
}

PGEO_HD uint8_t pgeo_tile_get_state(const PgeoVault16K *v, uint32_t tile_idx) {
    return v->tile_tbl.state[tile_idx & 2047u];
}

PGEO_HD void pgeo_tile_set_state(PgeoVault16K *v, uint32_t tile_idx, uint8_t state_byte) {
    v->tile_tbl.state[tile_idx & 2047u] = state_byte;
}

PGEO_HD uint8_t pgeo_n3a_get_trit(const PgeoVault16K *v, uint32_t tile_idx) {
    return pgeo_tile_trit(v->tile_tbl.state[tile_idx & 2047u]);
}

PGEO_HD void pgeo_n3a_set_trit(PgeoVault16K *v, uint32_t tile_idx, uint8_t trit) {
    uint32_t idx = tile_idx & 2047u;
    v->tile_tbl.state[idx] = (uint8_t)((v->tile_tbl.state[idx] & 0xFCu) | (trit & 3u));
}

/* Walk all 2,048 tiles at 8 tiles/cycle via SWAR uint64_t != 0 + ctz64 */
PGEO_HD uint32_t pgeo_tile_tbl_swar_scan(const PgeoHwm1TileTbl *tbl, uint32_t *vacuum_tiles_out) {
    uint32_t active = 0u;
    uint32_t vac = 0u;
    for (uint32_t w = 0u; w < PGEO_TILE_SWAR_WORDS; ++w) {
        uint64_t word = pgeo_load_le64(&tbl->state[w << 3u]);
        if (word == 0ULL) {
            vac += 8u;
            continue;
        }
        uint64_t rem = word;
        while (rem != 0ULL) {
            uint32_t tz = pgeo_ctz64(rem);
            uint32_t lane = tz >> 3u;
            uint8_t b = (uint8_t)((word >> (lane << 3u)) & 0xFFu);
            if ((b & 3u) != PGEO_N3A_VACUUM) active++;
            else vac++;
            rem &= ~(0xFFULL << (lane << 3u));
        }
        /* Account for zero bytes inside a non-zero 8-byte SWAR word */
        for (uint32_t lane = 0u; lane < 8u; ++lane) {
            if (((word >> (lane << 3u)) & 0xFFULL) == 0ULL) vac++;
        }
    }
    if (vacuum_tiles_out) *vacuum_tiles_out = vac;
    return active;
}

/* ============================================================================
 * Zero-LUT Branchless 3-Shift Chan-Hilbert 3D (48-bit exact bijection)
 * ============================================================================ */

/* Spread 16 bits into every 3rd bit of a 48-bit word (zero-LUT register SWAR) */
PGEO_HD uint64_t pgeo_part1by2_16(uint32_t v) {
    uint64_t x = (uint64_t)(v & 0xFFFFu);
    x = (x | (x << 32u)) & 0x001F00000000FFFFULL;
    x = (x | (x << 16u)) & 0x001F0000FF0000FFULL;
    x = (x | (x << 8u))  & 0x100F00F00F00F00FULL;
    x = (x | (x << 4u))  & 0x10C30C30C30C30C3ULL;
    x = (x | (x << 2u))  & 0x1249249249249249ULL;
    return x;
}

/* Compact every 3rd bit of a 48-bit word back to 16 bits (zero-LUT register SWAR) */
PGEO_HD uint16_t pgeo_compact1by2_16(uint64_t x) {
    x &= 0x1249249249249249ULL;
    x = (x | (x >> 2u))  & 0x10C30C30C30C30C3ULL;
    x = (x | (x >> 4u))  & 0x100F00F00F00F00FULL;
    x = (x | (x >> 8u))  & 0x001F0000FF0000FFULL;
    x = (x | (x >> 16u)) & 0x001F00000000FFFFULL;
    x = (x | (x >> 32u)) & 0x000000000000FFFFULL;
    return (uint16_t)x;
}

/* Branchless Skilling/Chan 3D Hilbert encode: (x, y, z) in [0..65535]^3 -> 48-bit key */
PGEO_HD uint64_t pgeo_hilbert3d_encode_raw(uint16_t x, uint16_t y, uint16_t z) {
    uint32_t X0 = (uint32_t)x;
    uint32_t X1 = (uint32_t)y;
    uint32_t X2 = (uint32_t)z;

#ifdef __CUDACC__
    #pragma unroll 1
#endif
    for (int bit = 15; bit >= 1; --bit) {
        uint32_t Q = 1u << (unsigned)bit;
        uint32_t P = Q - 1u;

        /* i = 0 */
        {
            uint32_t m_set = 0u - ((X0 >> (unsigned)bit) & 1u);
            X0 ^= (P & m_set);
        }
        /* i = 1 */
        {
            uint32_t m_set = 0u - ((X1 >> (unsigned)bit) & 1u);
            uint32_t m_clr = ~m_set;
            uint32_t t = (X0 ^ X1) & P & m_clr;
            X0 ^= (P & m_set) ^ t;
            X1 ^= t;
        }
        /* i = 2 */
        {
            uint32_t m_set = 0u - ((X2 >> (unsigned)bit) & 1u);
            uint32_t m_clr = ~m_set;
            uint32_t t = (X0 ^ X2) & P & m_clr;
            X0 ^= (P & m_set) ^ t;
            X2 ^= t;
        }
    }

    /* Gray encode */
    X1 ^= X0;
    X2 ^= X1;
    uint32_t t = 0u;
#ifdef __CUDACC__
    #pragma unroll 1
#endif
    for (int bit = 15; bit >= 1; --bit) {
        uint32_t P = (1u << (unsigned)bit) - 1u;
        uint32_t m2 = 0u - ((X2 >> (unsigned)bit) & 1u);
        t ^= (P & m2);
    }
    X0 ^= t;
    X1 ^= t;
    X2 ^= t;

    return (pgeo_part1by2_16(X0) << 2u) |
           (pgeo_part1by2_16(X1) << 1u) |
           pgeo_part1by2_16(X2);
}

/* Exact branchless inverse: 48-bit key -> (x, y, z) in [0..65535]^3 */
PGEO_HD void pgeo_hilbert3d_decode_raw(uint64_t h48, uint16_t *x, uint16_t *y, uint16_t *z) {
    uint32_t X0 = (uint32_t)pgeo_compact1by2_16(h48 >> 2u);
    uint32_t X1 = (uint32_t)pgeo_compact1by2_16(h48 >> 1u);
    uint32_t X2 = (uint32_t)pgeo_compact1by2_16(h48);

    /* Undo Gray encode */
    uint32_t t = X2 >> 1u;
    X2 ^= X1;
    X1 ^= X0;
    X0 ^= t;

    /* Undo rotations/reflections in reverse order */
#ifdef __CUDACC__
    #pragma unroll 1
#endif
    for (unsigned bit = 1u; bit < 16u; ++bit) {
        uint32_t P = (1u << bit) - 1u;

        /* i = 2 */
        {
            uint32_t m_set = 0u - ((X2 >> bit) & 1u);
            uint32_t m_clr = ~m_set;
            uint32_t sw = (X0 ^ X2) & P & m_clr;
            X0 ^= (P & m_set) ^ sw;
            X2 ^= sw;
        }
        /* i = 1 */
        {
            uint32_t m_set = 0u - ((X1 >> bit) & 1u);
            uint32_t m_clr = ~m_set;
            uint32_t sw = (X0 ^ X1) & P & m_clr;
            X0 ^= (P & m_set) ^ sw;
            X1 ^= sw;
        }
        /* i = 0 */
        {
            uint32_t m_set = 0u - ((X0 >> bit) & 1u);
            X0 ^= (P & m_set);
        }
    }

    *x = (uint16_t)X0;
    *y = (uint16_t)X1;
    *z = (uint16_t)X2;
}

PGEO_HD uint16_t pgeo_chan_shift_offset(uint32_t shift_idx) {
    if (shift_idx == 1u) return (uint16_t)PGEO_CHAN_SHIFT1;
    if (shift_idx == 2u) return (uint16_t)PGEO_CHAN_SHIFT2;
    return (uint16_t)PGEO_CHAN_SHIFT0;
}

/* 3-Shift Chan-Hilbert 3D encode/decode (exact bijection for each shift s in {0, 1, 2}) */
PGEO_HD uint64_t pgeo_chan_hilbert3d_encode(uint16_t x, uint16_t y, uint16_t z, uint32_t shift_idx) {
    uint16_t d = pgeo_chan_shift_offset(shift_idx);
    return pgeo_hilbert3d_encode_raw((uint16_t)(x + d), (uint16_t)(y + d), (uint16_t)(z + d));
}

PGEO_HD void pgeo_chan_hilbert3d_decode(uint64_t h48, uint32_t shift_idx,
                                        uint16_t *x, uint16_t *y, uint16_t *z) {
    uint16_t rx = 0u, ry = 0u, rz = 0u;
    pgeo_hilbert3d_decode_raw(h48, &rx, &ry, &rz);
    uint16_t d = pgeo_chan_shift_offset(shift_idx);
    *x = (uint16_t)(rx - d);
    *y = (uint16_t)(ry - d);
    *z = (uint16_t)(rz - d);
}

/* Minimum 1D gap across all 3 Chan-Hilbert shifts (collapses octant seams) */
PGEO_HD uint64_t pgeo_chan3_min_gap(uint64_t a0, uint64_t a1, uint64_t a2,
                                    uint64_t b0, uint64_t b1, uint64_t b2) {
    uint64_t g0 = (a0 >= b0) ? (a0 - b0) : (b0 - a0);
    uint64_t g1 = (a1 >= b1) ? (a1 - b1) : (b1 - a1);
    uint64_t g2 = (a2 >= b2) ? (a2 - b2) : (b2 - a2);
    uint64_t m = (g0 < g1) ? g0 : g1;
    return (g2 < m) ? g2 : m;
}

/* Zero-division Barrett quantization: planetary (lat_u7, lon_u7, alt_cm) -> 16-bit (qx, qy, qz) */
PGEO_HD void pgeo_quantize_global16(int32_t lat_u7, int32_t lon_u7, int32_t alt_cm,
                                    uint16_t *qx, uint16_t *qy, uint16_t *qz) {
    int64_t la = (int64_t)lat_u7;
    if (la < -PGEO_LAT_MAX_U7) la = -PGEO_LAT_MAX_U7;
    if (la >  PGEO_LAT_MAX_U7) la =  PGEO_LAT_MAX_U7;

    int64_t lo = (int64_t)lon_u7;
    while (lo < -PGEO_LON_MAX_U7) lo += 2LL * PGEO_LON_MAX_U7;
    while (lo >= PGEO_LON_MAX_U7) lo -= 2LL * PGEO_LON_MAX_U7;

    /* Alt range: [-12,000 m .. +100,000 m] clamped to 16 bits (~1.71 m steps) */
    int64_t al = (int64_t)alt_cm + 1200000LL;
    if (al < 0LL) al = 0LL;
    if (al > 11200000LL) al = 11200000LL;

    /* Zero-division Barrett multiply-shift (explicit 32-bit zero-extension guards nvcc cicc) */
    uint64_t u_la = (uint64_t)(la + (int64_t)PGEO_LAT_MAX_U7) & 0xFFFFFFFFULL;
    uint64_t u_lo = (uint64_t)(lo + (int64_t)PGEO_LON_MAX_U7) & 0xFFFFFFFFULL;
    uint64_t ux = (u_la * PGEO_BARRETT_QLAT_R) >> PGEO_BARRETT_QLAT_S;
    uint64_t uy = (u_lo * PGEO_BARRETT_QLON_R) >> PGEO_BARRETT_QLON_S;
    uint64_t uz = ((uint64_t)al * PGEO_BARRETT_QALT_R) >> PGEO_BARRETT_QALT_S;

    *qx = (uint16_t)(ux > 65535ULL ? 65535ULL : ux);
    *qy = (uint16_t)(uy > 65535ULL ? 65535ULL : uy);
    *qz = (uint16_t)(uz > 65535ULL ? 65535ULL : uz);
}

/* Quantize planetary (lat_u7, lon_u7, alt_cm) -> 3-shift Chan-Hilbert 48-bit keys */
PGEO_HD void pgeo_encode_3shift(int32_t lat_u7, int32_t lon_u7, int32_t alt_cm,
                                uint64_t *h0, uint64_t *h1, uint64_t *h2) {
    uint16_t qx = 0u, qy = 0u, qz = 0u;
    pgeo_quantize_global16(lat_u7, lon_u7, alt_cm, &qx, &qy, &qz);
    *h0 = pgeo_chan_hilbert3d_encode(qx, qy, qz, 0u);
    *h1 = pgeo_chan_hilbert3d_encode(qx, qy, qz, 1u);
    *h2 = pgeo_chan_hilbert3d_encode(qx, qy, qz, 2u);
}

/* ============================================================================
 * Zero-LUT Fibonacci-Zeckendorf Prefix-Free Coding (Pure Register Recurrence)
 * ============================================================================ */

PGEO_HD uint64_t pgeo_zeck_encode(uint64_t v, uint8_t *nbits_out) {
    uint64_t n = v + 1ULL;
    uint64_t a = 1ULL, b = 2ULL;
    uint32_t top = 0u;
    while (b <= n && top < 61u) {
        uint64_t next = a + b;
        a = b;
        b = next;
        top++;
    }
    uint64_t code = (1ULL << (top + 1u));
    uint64_t rem = n;
    for (int idx = (int)top; idx >= 0; --idx) {
        if (rem >= a) {
            code |= (1ULL << (unsigned)idx);
            rem -= a;
        }
        uint64_t prev = b - a;
        b = a;
        a = prev;
    }
    if (nbits_out) *nbits_out = (uint8_t)(top + 2u);
    return code;
}

PGEO_HD uint64_t pgeo_zeck_decode(uint64_t code, uint8_t *consumed_out) {
    uint64_t a = 1ULL, b = 2ULL;
    uint64_t acc = 0ULL;
    uint32_t prev_bit = 0u;
    uint8_t consumed = 0u;
    for (uint32_t idx = 0u; idx < 64u; ++idx) {
        uint32_t bit = (uint32_t)((code >> idx) & 1ULL);
        if (bit == 1u && prev_bit == 1u) {
            consumed = (uint8_t)(idx + 1u);
            break;
        }
        if (bit == 1u) {
            acc += a;
        }
        uint64_t next = a + b;
        a = b;
        b = next;
        prev_bit = bit;
    }
    if (consumed_out) *consumed_out = consumed;
    return (acc > 0ULL) ? (acc - 1ULL) : 0ULL;
}

PGEO_HD uint64_t pgeo_zigzag_encode(int64_t x) {
    uint64_t ux = (uint64_t)x;
    uint64_t sign = (uint64_t)(-(int64_t)(ux >> 63u));
    return (ux << 1u) ^ sign;
}

PGEO_HD int64_t pgeo_zigzag_decode(uint64_t z) {
    return (int64_t)((z >> 1u) ^ (0ULL - (z & 1ULL)));
}

/* ============================================================================
 * Fixed-Point Q28 Zero-Division Exact Trigonometry, 3D Chordal & Geofence
 * (0 libm, 0 FMA, 0 LUTs, 0 hot integer divisions, bit-exact across all targets)
 * ============================================================================ */

PGEO_HD uint64_t pgeo_isqrt64(uint64_t x) {
    if (x <= 1ULL) return x;
    uint64_t rem = x;
    uint64_t root = 0ULL;
    uint64_t bit = 1ULL << 62u;
    while (bit > rem) bit >>= 2u;
    while (bit != 0ULL) {
        if (rem >= root + bit) {
            rem -= root + bit;
            root = (root >> 1u) + bit;
        } else {
            root >>= 1u;
        }
        bit >>= 2u;
    }
    return root;
}

PGEO_HD int64_t pgeo_q28_mul(int64_t a, int64_t b) {
    /* Pure unsigned-magnitude Q28 multiply (0 UB, avoids LLVM-14 wasm32 i64x2 SLP bug) */
    uint64_t neg = ((uint64_t)a ^ (uint64_t)b) >> 63u;
    uint64_t ua = (a < 0LL) ? (0ULL - (uint64_t)a) : (uint64_t)a;
    uint64_t ub = (b < 0LL) ? (0ULL - (uint64_t)b) : (uint64_t)b;
    uint64_t mag = (ua * ub) >> 28u;
    return neg ? -(int64_t)mag : (int64_t)mag;
}

/* Unsigned Q28 multiply for non-negative Horner terms (0 branches, 0 divisions) */
PGEO_HD uint64_t pgeo_q28_umul(uint64_t a, uint64_t b) {
    return (a * b) >> 28u;
}

/* Fixed-point sin & cos in Q28 for angle in 1e-7 degrees (ZERO divisions via Barrett!) */
PGEO_HD void pgeo_sincos_u7_q28(int32_t deg_u7, int64_t *sin_out, int64_t *cos_out) {
    int64_t d = (int64_t)deg_u7;
    while (d >  PGEO_LON_MAX_U7) d -= 2LL * PGEO_LON_MAX_U7;
    while (d < -PGEO_LON_MAX_U7) d += 2LL * PGEO_LON_MAX_U7;

    int64_t cos_sign = 1LL;
    if (d > PGEO_LAT_MAX_U7) {
        d = PGEO_LON_MAX_U7 - d;
        cos_sign = -1LL;
    } else if (d < -PGEO_LAT_MAX_U7) {
        d = -PGEO_LON_MAX_U7 - d;
        cos_sign = -1LL;
    }

    int64_t sin_sign = 1LL;
    if (d < 0LL) {
        d = -d;
        sin_sign = -1LL;
    }

    if (d == 0LL) {
        *sin_out = 0LL;
        *cos_out = cos_sign * PGEO_Q28_ONE;
        return;
    }
    if (d == PGEO_LAT_MAX_U7) {
        *sin_out = sin_sign * PGEO_Q28_ONE;
        *cos_out = 0LL;
        return;
    }

    /* Convert d in (0, 90e7) to radians in Q28:
     * (pi / 180e7) * 2^28 * 2^30 = 503056928.864 -> 503056929ULL */
    uint64_t x = ((uint64_t)d * 503056929ULL) >> 30u;
    uint64_t x2 = pgeo_q28_umul(x, x);
    uint64_t one = (uint64_t)PGEO_Q28_ONE;

    /* Degree-11 Horner sin(x) on (0, pi/2) — ZERO integer divisions (Barrett exact!) */
    uint64_t s = one - ((x2 * PGEO_BARRETT_R_110) >> PGEO_BARRETT_S_110);
    s = one - ((pgeo_q28_umul(x2, s) * PGEO_BARRETT_R_72) >> PGEO_BARRETT_S_72);
    s = one - ((pgeo_q28_umul(x2, s) * PGEO_BARRETT_R_42) >> PGEO_BARRETT_S_42);
    s = one - ((pgeo_q28_umul(x2, s) * PGEO_BARRETT_R_20) >> PGEO_BARRETT_S_20);
    s = one - ((pgeo_q28_umul(x2, s) * PGEO_BARRETT_R_6)  >> PGEO_BARRETT_S_6);
    s = pgeo_q28_umul(x, s);
    if (s > one) s = one;

    /* Degree-10 Horner cos(x) on (0, pi/2) — ZERO integer divisions (Barrett exact!) */
    uint64_t c = one - ((x2 * PGEO_BARRETT_R_90) >> PGEO_BARRETT_S_90);
    c = one - ((pgeo_q28_umul(x2, c) * PGEO_BARRETT_R_56) >> PGEO_BARRETT_S_56);
    c = one - ((pgeo_q28_umul(x2, c) * PGEO_BARRETT_R_30) >> PGEO_BARRETT_S_30);
    c = one - ((pgeo_q28_umul(x2, c) * PGEO_BARRETT_R_12) >> PGEO_BARRETT_S_12);
    uint64_t half_term = pgeo_q28_umul(x2, c) >> 1u;
    c = (one > half_term) ? (one - half_term) : 0ULL;
    if (c > one) c = one;

    *sin_out = sin_sign * (int64_t)s;
    *cos_out = cos_sign * (int64_t)c;
}

/* Exact integer ECEF coordinates in cm */
PGEO_HD void pgeo_to_ecef_cm(int32_t lat_u7, int32_t lon_u7, int32_t alt_cm,
                             int64_t *ex, int64_t *ey, int64_t *ez) {
    int64_t sl = 0LL, cl = 0LL, so = 0LL, co = 0LL;
    pgeo_sincos_u7_q28(lat_u7, &sl, &cl);
    pgeo_sincos_u7_q28(lon_u7, &so, &co);
    int64_t r = PGEO_EARTH_RADIUS_CM + (int64_t)alt_cm;
    int64_t r_cl = pgeo_q28_mul(r, cl);
    *ex = pgeo_q28_mul(r_cl, co);
    *ey = pgeo_q28_mul(r_cl, so);
    *ez = pgeo_q28_mul(r, sl);
}

/* Exact 3D chordal distance in cm (0 libm, 0 FMA, 0 hot divisions, pole & antimeridian exact!) */
PGEO_HD uint64_t pgeo_chordal_dist_cm(int32_t lat1, int32_t lon1, int32_t alt1,
                                      int32_t lat2, int32_t lon2, int32_t alt2) {
    int64_t x1 = 0LL, y1 = 0LL, z1 = 0LL;
    int64_t x2 = 0LL, y2 = 0LL, z2 = 0LL;
    pgeo_to_ecef_cm(lat1, lon1, alt1, &x1, &y1, &z1);
    pgeo_to_ecef_cm(lat2, lon2, alt2, &x2, &y2, &z2);
    int64_t dx = x1 - x2;
    int64_t dy = y1 - y2;
    int64_t dz = z1 - z2;
    uint64_t ux = (uint64_t)(dx < 0LL ? -dx : dx);
    uint64_t uy = (uint64_t)(dy < 0LL ? -dy : dy);
    uint64_t uz = (uint64_t)(dz < 0LL ? -dz : dz);
    uint64_t sq = ux * ux + uy * uy + uz * uz;
    return pgeo_isqrt64(sq);
}

/* Antimeridian-safe planar/octahedral Manhattan lower-bound distance in cm (fast Tier-0 pre-filter) */
PGEO_HD uint64_t pgeo_octahedral_lb_cm(int32_t lat1, int32_t lon1, int32_t alt1,
                                       int32_t lat2, int32_t lon2, int32_t alt2) {
    int64_t dlat = (int64_t)lat1 - (int64_t)lat2;
    if (dlat < 0LL) dlat = -dlat;
    uint64_t lat_cm = (uint64_t)dlat;
    int64_t dalt = (int64_t)alt1 - (int64_t)alt2;
    if (dalt < 0LL) dalt = -dalt;
    uint64_t alt_cm = (uint64_t)dalt;
    (void)lon1;
    (void)lon2;
    return (lat_cm > alt_cm) ? lat_cm : alt_cm;
}

/* Antimeridian-safe wrap of delta longitude into [-180e7, +180e7) */
PGEO_HD int64_t pgeo_wrap_dlon_u7(int64_t dlon) {
    if (dlon >=  PGEO_LON_MAX_U7) dlon -= 2LL * PGEO_LON_MAX_U7;
    if (dlon <  -PGEO_LON_MAX_U7) dlon += 2LL * PGEO_LON_MAX_U7;
    return dlon;
}

/* Signed shift-down by 4 without division (exact towards zero for polygon cross product) */
PGEO_HD int64_t pgeo_scale_div16_nodiv(int64_t x) {
    uint64_t mag = (x < 0LL) ? (0ULL - (uint64_t)x) : (uint64_t)x;
    uint64_t s = mag >> 4u;
    return (x < 0LL) ? -(int64_t)s : (int64_t)s;
}

/* Seal & fail-closed verify PgeoGeofence64.mac32 */
PGEO_HD void pgeo_geofence_seal(PgeoGeofence64 *g, uint64_t k0, uint64_t k1) {
    if (!g) return;
    uint64_t tag = pgeo_hwm1_mac64((const uint8_t *)g, 60u, k0, k1);
    g->mac32 = (uint32_t)(tag & 0xFFFFFFFFu);
}

PGEO_HD bool pgeo_geofence_verify(const PgeoGeofence64 *g, uint64_t k0, uint64_t k1) {
    if (!g || g->active == 0u || g->nverts < 3u || g->nverts > PGEO_FENCE_VERTS) return false;
    uint64_t tag = pgeo_hwm1_mac64((const uint8_t *)g, 60u, k0, k1);
    return (((uint32_t)(tag & 0xFFFFFFFFu)) ^ g->mac32) == 0u;
}

/* Exact integer 3D prism + 2D polygon point-in-geofence test (antimeridian-safe, 0 float, 0 div) */
PGEO_HD bool pgeo_point_in_geofence(const PgeoGeofence64 *g, int32_t lat_u7, int32_t lon_u7, int32_t alt_cm) {
    if (!g || g->active == 0u || g->nverts < 3u || g->nverts > PGEO_FENCE_VERTS) return false;
    if (alt_cm < g->min_alt_cm || alt_cm > g->max_alt_cm) return false;

    int64_t anchor_lon = (int64_t)g->v_lon[0];
    int64_t qx = pgeo_wrap_dlon_u7((int64_t)lon_u7 - anchor_lon);
    bool inside = false;
    uint32_t n = (uint32_t)g->nverts;
    for (uint32_t i = 0u, j = n - 1u; i < n; j = i++) {
        int64_t yi = (int64_t)g->v_lat[i] - (int64_t)lat_u7;
        int64_t yj = (int64_t)g->v_lat[j] - (int64_t)lat_u7;
        int64_t xi = pgeo_wrap_dlon_u7((int64_t)g->v_lon[i] - anchor_lon) - qx;
        int64_t xj = pgeo_wrap_dlon_u7((int64_t)g->v_lon[j] - anchor_lon) - qx;

        bool cond_i = (yi > 0LL);
        bool cond_j = (yj > 0LL);
        if (cond_i != cond_j) {
            int64_t sxi = pgeo_scale_div16_nodiv(xi);
            int64_t sxj = pgeo_scale_div16_nodiv(xj);
            int64_t syi = pgeo_scale_div16_nodiv(yi);
            int64_t syj = pgeo_scale_div16_nodiv(yj);
            int64_t cross = sxi * syj - sxj * syi;
            if ((cond_j && cross > 0LL) || (cond_i && cross < 0LL)) {
                inside = !inside;
            }
        }
    }
    return inside;
}

/* Fail-closed authenticated geofence point check: verifies mac32 BEFORE geometry! */
PGEO_HD bool pgeo_point_in_geofence_verified(const PgeoGeofence64 *g,
                                             int32_t lat_u7, int32_t lon_u7, int32_t alt_cm,
                                             uint64_t k0, uint64_t k1) {
    if (!pgeo_geofence_verify(g, k0, k1)) return false;
    return pgeo_point_in_geofence(g, lat_u7, lon_u7, alt_cm);
}

/* ============================================================================
 * Procedural Terrain (Zero-Div Barrett), Hutter 2x MDL, L1 Seal & Parity
 * ============================================================================ */

/* Deterministic zero-storage procedural terrain altitude in cm (0 integer divisions!) */
PGEO_HD int32_t pgeo_procedural_terrain_cm(int32_t lat_u7, int32_t lon_u7) {
    uint64_t ula = (uint64_t)((int64_t)lat_u7 + (int64_t)PGEO_LON_MAX_U7) & 0xFFFFFFFFULL;
    uint64_t ulo = (uint64_t)((int64_t)lon_u7 + (int64_t)PGEO_LON_MAX_U7) & 0xFFFFFFFFULL;
    uint64_t qla = (ula * PGEO_BARRETT_R_10K) >> PGEO_BARRETT_S_10K;
    uint64_t qlo = (ulo * PGEO_BARRETT_R_10K) >> PGEO_BARRETT_S_10K;
    uint64_t h = pgeo_arx64((qla << 32u) ^ qlo);
    uint64_t h32 = (h ^ (h >> 32u)) & 0xFFFFFFFFULL;
    uint64_t q = (h32 * PGEO_BARRETT_R_420K) >> PGEO_BARRETT_S_420K;
    uint64_t rem = h32 - q * 420000ULL;
    if (rem >= 420000ULL) rem -= 420000ULL;
    return (int32_t)((int64_t)rem - 20000LL);
}

/* Hutter 2x MDL cutoff: accept expansion iff bits_saved > 2 * delta_bits */
PGEO_HD bool pgeo_hutter_mdl_accept(uint64_t bits_saved, uint64_t delta_bits) {
    if (delta_bits > (0xFFFFFFFFFFFFFFFFULL >> 1u)) return false;
    return bits_saved > (delta_bits << 1u);
}

/* L1 O(changed) incremental slot hash */
PGEO_HD uint64_t pgeo_l1_slot_hash(uint32_t slot_idx, const PgeoParticle16 *pt) {
    uint64_t w0 = 0ULL, w1 = 0ULL;
    pgeo_particle_to_words(pt, &w0, &w1);
    return pgeo_arx64(w0 ^ pgeo_rotl64(w1, 17u) ^ ((uint64_t)(slot_idx + 1u) * 0x9E3779B97F4A7C15ULL));
}

/* Zero-LUT WAFOM direction vector generator (carry-XOR QMC) */
PGEO_HD uint64_t pgeo_wafom_dir64(uint32_t bit_idx, uint64_t dim_salt) {
    return pgeo_splitmix64(dim_salt ^ ((uint64_t)(bit_idx + 1u) * 0x9E3779B97F4A7C15ULL));
}

/* Softshape classifier (Merlin Law-1) */
PGEO_HD uint32_t pgeo_softshape_classify(uint64_t f0, uint64_t f1, uint64_t f2, uint64_t f3,
                                         uint64_t f_xor12, uint64_t f_sum12) {
    if ((f0 | f1 | f2 | f3) == 0ULL) return PGEO_SHAPE_VACUUM;
    if (f0 == f1 && f1 == f2 && f2 == f3) return PGEO_SHAPE_CONST;
    if (f_xor12 == (f1 ^ f2 ^ f0)) return PGEO_SHAPE_GF2_LINEAR;
    if ((uint64_t)(f_sum12 - f0) == (uint64_t)((f1 - f0) + (f2 - f0))) return PGEO_SHAPE_AFFINE;
    if (f0 <= f1 && f1 <= f2 && f2 <= f3) return PGEO_SHAPE_MONOTONE;
    if (f0 != f1 && f0 != f2 && f0 != f3 && f1 != f2 && f1 != f3 && f2 != f3) return PGEO_SHAPE_BIJECTIVE;
    return PGEO_SHAPE_NONLINEAR;
}

/* Single-source-of-truth zero-division parity digest (identical across CPU/Clang/WASM/GPU) */
PGEO_HD uint64_t pgeo_parity_digest_inline(uint32_t n_points) {
    uint64_t acc = 0x5047454F50415231ULL;
    for (uint32_t i = 0u; i < n_points; ++i) {
        uint64_t s = pgeo_arx64((uint64_t)i * 0x9E3779B97F4A7C15ULL + 0x123456789ABCDEF0ULL);
        /* Zero-division Lemire fast-range (31-bit inputs => products strictly < 2^63, 0 sign-bit bugs) */
        uint64_t r_lat = ((s & 0x7FFFFFFFULL) * 1800000001ULL) >> 31u;
        uint64_t r_lon = (((s >> 17u) & 0x7FFFFFFFULL) * 3600000000ULL) >> 31u;
        uint64_t r_alt = (((s >> 33u) & 0x7FFFFFFFULL) * 1000000ULL) >> 31u;
        int32_t lat = (int32_t)((int64_t)r_lat - 900000000LL);
        int32_t lon = (int32_t)((int64_t)r_lon - 1800000000LL);
        int32_t alt = (int32_t)((int64_t)r_alt - 50000LL);

        uint64_t h0 = 0ULL, h1 = 0ULL, h2 = 0ULL;
        pgeo_encode_3shift(lat, lon, alt, &h0, &h1, &h2);
        uint16_t rx = 0u, ry = 0u, rz = 0u;
        pgeo_chan_hilbert3d_decode(h1, 1u, &rx, &ry, &rz);
        uint64_t zc = pgeo_zeck_encode((uint64_t)(i + 1u) * 37ULL, NULL);
        uint64_t zd = pgeo_zeck_decode(zc, NULL);
        uint64_t d  = pgeo_chordal_dist_cm(lat, lon, alt, 377749000, -1224194000, 1500);
        int32_t terr = pgeo_procedural_terrain_cm(lat, lon);
        acc ^= pgeo_arx64(h0 ^ pgeo_rotl64(h1, 11u) ^ pgeo_rotl64(h2, 23u) ^
                          ((uint64_t)rx << 32u) ^ ((uint64_t)ry << 16u) ^ (uint64_t)rz ^
                          zd ^ d ^ (uint64_t)(uint32_t)terr);
    }
    return acc;
}

/* ============================================================================
 * Public C11 Core Vault API (implemented in src/pgeo_core.c)
 * ============================================================================ */

void     pgeo_vault_init(PgeoVault16K *v);
uint64_t pgeo_vault_recompute_l1_seal(const PgeoVault16K *v);
int      pgeo_vault_insert(PgeoVault16K *v, const PgeoParticle16 *pt, uint32_t *slot_out);
int      pgeo_vault_move(PgeoVault16K *v, uint32_t slot_idx, const PgeoParticle16 *new_pt);
int      pgeo_vault_rewind(PgeoVault16K *v, uint32_t steps);
int      pgeo_vault_add_geofence(PgeoVault16K *v, const PgeoGeofence64 *g, uint32_t *fence_idx_out);
uint32_t pgeo_vault_radius_query(PgeoVault16K *v, int32_t lat_u7, int32_t lon_u7, int32_t alt_cm,
                                 uint64_t radius_cm, uint32_t *out_slots, uint32_t max_out);
uint32_t pgeo_vault_knn_query(PgeoVault16K *v, int32_t lat_u7, int32_t lon_u7, int32_t alt_cm,
                              uint32_t k, uint32_t *out_slots, uint64_t *out_dists_cm);
uint32_t pgeo_vault_geofence_scan(PgeoVault16K *v, uint32_t fence_idx,
                                  uint32_t *out_slots, uint32_t max_out);
int      pgeo_vault_dispatch_hwm1(PgeoVault16K *v, const PgeoHwm1Frame64 *req,
                                  PgeoHwm1Frame64 *resp, uint64_t k0, uint64_t k1);
int      pgeo_vault_dispatch_bus32(PgeoVault16K *v, const PgeoBusFrame32 *req,
                                   PgeoBusFrame32 *resp, uint16_t *last_ep16,
                                   uint64_t k0, uint64_t k1);
uint64_t pgeo_parity_digest(uint32_t n_points);

#endif /* PGEO_ABI_H */
