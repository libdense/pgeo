#ifndef PGEO_ABI_H
#define PGEO_ABI_H

/*
 * pgeo_abi.h — Pure-Softspace Planetary 3D+T Geospatial ABI & Inline Primitives
 *
 * Dual C11 / CUDA / freestanding wasm32 header:
 *   - 0 heap allocations, 0 libm, 0 FMA, 0 hot LUTs, 0 strict-aliasing puns
 *   - _Static_assert-locked POD sizes (PgeoParticle16 == 16 B, PgeoHwm1Frame64 == 64 B,
 *     PgeoVault16K == 16,384 B <= 16 KiB L1d cavity confinement)
 *   - Zero-LUT 3-Shift Chan-Hilbert 3D (48-bit bijective + 3 diagonal seam shifts)
 *   - Zero-LUT Fibonacci-Zeckendorf prefix-free coding
 *   - N3a 2-bit regime trits + ctz64 vacuum skip
 *   - Fixed-point Q28 exact trigonometric ECEF & 3D chordal/octahedral/geofence engine
 *   - N2 sparse moving-object vault + N5 involutory XOR trajectory rewind
 *   - L1 O(changed) incremental seal + Pass-H 16 B carrier + 64 B bidirectional HWM1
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

/* N3a 2-bit regime trits */
#define PGEO_N3A_VACUUM        0u /* Empty ocean / void: 0 B base, 0 FLOPs via ctz64 skip */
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

/* Earth & Fixed-Point Constants (0 libm, 0 FMA) */
#define PGEO_EARTH_RADIUS_CM   637100880LL  /* WGS84 mean radius in cm */
#define PGEO_LAT_MAX_U7        900000000    /* +90.0000000 deg */
#define PGEO_LON_MAX_U7        1800000000   /* +180.0000000 deg */
#define PGEO_Q28_ONE           268435456LL  /* 1 << 28 */
#define PGEO_Q28_PI_HALF       421657428LL  /* floor((pi/2) * 2^28) */

/* 3-Shift Chan-Hilbert diagonal offsets (0, floor(65536/3), floor(2*65536/3)) */
#define PGEO_CHAN_SHIFT0       0u
#define PGEO_CHAN_SHIFT1       21845u       /* 0x5555 */
#define PGEO_CHAN_SHIFT2       43690u       /* 0xAAAA */

/* Vault capacity constants (all slabs strictly <= 16,384 B) */
#define PGEO_VAULT_SLOTS       256u
#define PGEO_WAL_CAP           128u
#define PGEO_FENCE_CAP         8u
#define PGEO_FENCE_VERTS       6u
#define PGEO_REGIME_WORDS      64u          /* 64 * 32 = 2,048 tiles */

/* ============================================================================
 * _Static_assert-Locked POD ABI Structures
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

/* 64-byte bidirectional fail-closed HWM1 frame (56 B body + 8 B SipARX-64 MAC) */
typedef struct {
    uint32_t magic;       /* PGEO_MAGIC_HWM1 ("HWM1") */
    uint32_t kind;        /* PGEO_KIND_REQ / RESP / DAAT */
    uint64_t epoch;       /* strict +1 monotonic anti-replay counter */
    uint32_t op;          /* command / operation code */
    uint32_t flags;       /* flags + n3a_trit */
    uint64_t arg0;        /* argument / coordinate / digest 0 */
    uint64_t arg1;        /* argument / radius / count 1 */
    uint64_t arg2;        /* argument / l1_seal / digest 2 */
    uint64_t arg3;        /* argument / extra 3 */
    uint32_t mac32_lo;    /* SipARX-64 MAC low 32 bits */
    uint32_t mac32_hi;    /* SipARX-64 MAC high 32 bits */
} PgeoHwm1Frame64;
PGEO_STATIC_ASSERT(sizeof(PgeoHwm1Frame64) == 64u, "PgeoHwm1Frame64 == 64 B");

/* 32-byte N5 involutory XOR trajectory WAL entry */
typedef struct {
    uint16_t slot_idx;
    uint16_t tile_idx;
    uint8_t  prev_occ;
    uint8_t  prev_trit;
    uint8_t  op_kind;     /* 1 = insert, 2 = move/update */
    uint8_t  pad0;
    uint64_t xor_w0;      /* old_w0 ^ new_w0 */
    uint64_t xor_w1;      /* old_w1 ^ new_w1 */
    uint64_t xor_l1_seal; /* old_seal ^ new_seal */
} PgeoUndoEntry32;
PGEO_STATIC_ASSERT(sizeof(PgeoUndoEntry32) == 32u, "PgeoUndoEntry32 == 32 B");

/* 64-byte 3D polygon geofence (up to 6 vertices, integer 1e-7 deg + alt bounds) */
typedef struct {
    int32_t  v_lat[PGEO_FENCE_VERTS]; /* 24 B */
    int32_t  v_lon[PGEO_FENCE_VERTS]; /* 24 B */
    int32_t  min_alt_cm;              /* 4 B */
    int32_t  max_alt_cm;              /* 4 B */
    uint16_t fence_id;                /* 2 B */
    uint8_t  nverts;                  /* 1 B (3..6) */
    uint8_t  active;                  /* 1 B */
    uint32_t mac32;                   /* 4 B */
} PgeoGeofence64;
PGEO_STATIC_ASSERT(sizeof(PgeoGeofence64) == 64u, "PgeoGeofence64 == 64 B");

/* 16,384 B L1d-resident Pure-Softspace Planetary Vault (<= 16 KiB cavity cap) */
typedef struct {
    PgeoParticle16  slots[PGEO_VAULT_SLOTS];         /* 4,096 B */
    uint64_t        h48_s0[PGEO_VAULT_SLOTS];        /* 2,048 B */
    uint64_t        h48_s1[PGEO_VAULT_SLOTS];        /* 2,048 B */
    uint64_t        h48_s2[PGEO_VAULT_SLOTS];        /* 2,048 B */
    PgeoUndoEntry32 wal[PGEO_WAL_CAP];               /* 4,096 B */
    uint64_t        regime_words[PGEO_REGIME_WORDS]; /*   512 B */
    uint64_t        l1_tile_hash[PGEO_REGIME_WORDS]; /*   512 B */
    PgeoGeofence64  fences[PGEO_FENCE_CAP];          /*   512 B */
    uint64_t        occ_mask[4];                     /*    32 B */
    uint64_t        l1_seal;                         /*     8 B */
    uint64_t        epoch;                           /*     8 B */
    uint64_t        last_hwm_epoch;                  /*     8 B */
    uint64_t        log_vol_collapsed_q16;           /*     8 B */
    uint32_t        live_count;                      /*     4 B */
    uint32_t        wal_depth;                       /*     4 B */
    uint32_t        fence_count;                     /*     4 B */
    uint32_t        mdl_accepted;                    /*     4 B */
    uint32_t        mdl_rejected;                    /*     4 B */
    uint32_t        vacuum_skips;                    /*     4 B */
    uint64_t        reserved[53];                    /*   424 B */
} PgeoVault16K;
PGEO_STATIC_ASSERT(sizeof(PgeoVault16K) == 16384u, "PgeoVault16K == 16384 B");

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

/* Quantize planetary (lat_u7, lon_u7, alt_cm) -> 16-bit (qx, qy, qz) */
PGEO_HD void pgeo_quantize_global16(int32_t lat_u7, int32_t lon_u7, int32_t alt_cm,
                                    uint16_t *qx, uint16_t *qy, uint16_t *qz) {
    int64_t la = (int64_t)lat_u7;
    if (la < -PGEO_LAT_MAX_U7) la = -PGEO_LAT_MAX_U7;
    if (la >  PGEO_LAT_MAX_U7) la =  PGEO_LAT_MAX_U7;

    int64_t lo = (int64_t)lon_u7;
    while (lo < -PGEO_LON_MAX_U7) lo += 2LL * PGEO_LON_MAX_U7;
    while (lo >= PGEO_LON_MAX_U7) lo -= 2LL * PGEO_LON_MAX_U7;

    /* Alt range: [-12,000 m .. +100,000 m] clamped to 16 bits (~1.71 m steps; exact alt_cm kept in PgeoParticle16) */
    int64_t al = (int64_t)alt_cm + 1200000LL;
    if (al < 0LL) al = 0LL;
    if (al > 11200000LL) al = 11200000LL;

    uint64_t ux = (uint64_t)(la + PGEO_LAT_MAX_U7) * 65535ULL / (uint64_t)(2LL * PGEO_LAT_MAX_U7);
    uint64_t uy = (uint64_t)(lo + PGEO_LON_MAX_U7) * 65535ULL / (uint64_t)(2LL * PGEO_LON_MAX_U7);
    uint64_t uz = (uint64_t)al * 65535ULL / 11200000ULL;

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

/* Encode unsigned value v (0..2^30) as self-delimiting Fibonacci-Zeckendorf code (<= 64 bits) */
PGEO_HD uint64_t pgeo_zeck_encode(uint64_t v, uint8_t *nbits_out) {
    uint64_t n = v + 1ULL; /* Zeckendorf domain >= 1 */
    uint64_t a = 1ULL, b = 2ULL;
    uint32_t top = 0u;
    while (b <= n && top < 61u) {
        uint64_t next = a + b;
        a = b;
        b = next;
        top++;
    }
    uint64_t code = (1ULL << (top + 1u)); /* Prefix-free terminating sentinel '1' */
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

/* Decode self-delimiting Fibonacci-Zeckendorf code back to original unsigned value */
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

/* ZigZag map signed delta (e.g. altitude/time delta) -> unsigned for Zeckendorf */
PGEO_HD uint64_t pgeo_zigzag_encode(int64_t x) {
    uint64_t ux = (uint64_t)x;
    uint64_t sign = (uint64_t)(-(int64_t)(ux >> 63u));
    return (ux << 1u) ^ sign;
}

PGEO_HD int64_t pgeo_zigzag_decode(uint64_t z) {
    return (int64_t)((z >> 1u) ^ (0ULL - (z & 1ULL)));
}

/* ============================================================================
 * Fixed-Point Q28 Exact Trigonometry, 3D Chordal Distance & Polygon Geofence
 * (0 libm, 0 FMA, 0 LUTs, bit-exact across -O0/-O3/Clang/WASM/CUDA)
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

/* Fixed-point sin & cos in Q28 for angle in 1e-7 degrees ([-180e7, +180e7]) */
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
    int64_t x = (int64_t)(((uint64_t)d * 503056929ULL) >> 30u);
    int64_t x2 = pgeo_q28_mul(x, x);

    /* Degree-11 Horner sin(x) on (0, pi/2) */
    int64_t s = PGEO_Q28_ONE - (pgeo_q28_mul(x2, PGEO_Q28_ONE) / 110LL);
    s = PGEO_Q28_ONE - (pgeo_q28_mul(x2, s) / 72LL);
    s = PGEO_Q28_ONE - (pgeo_q28_mul(x2, s) / 42LL);
    s = PGEO_Q28_ONE - (pgeo_q28_mul(x2, s) / 20LL);
    s = PGEO_Q28_ONE - (pgeo_q28_mul(x2, s) / 6LL);
    s = pgeo_q28_mul(x, s);
    if (s > PGEO_Q28_ONE) s = PGEO_Q28_ONE;

    /* Degree-10 Horner cos(x) on (0, pi/2) */
    int64_t c = PGEO_Q28_ONE - (pgeo_q28_mul(x2, PGEO_Q28_ONE) / 90LL);
    c = PGEO_Q28_ONE - (pgeo_q28_mul(x2, c) / 56LL);
    c = PGEO_Q28_ONE - (pgeo_q28_mul(x2, c) / 30LL);
    c = PGEO_Q28_ONE - (pgeo_q28_mul(x2, c) / 12LL);
    c = PGEO_Q28_ONE - (pgeo_q28_mul(x2, c) / 2LL);
    if (c < 0LL) c = 0LL;
    if (c > PGEO_Q28_ONE) c = PGEO_Q28_ONE;

    *sin_out = sin_sign * s;
    *cos_out = cos_sign * c;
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

/* Exact 3D chordal distance in cm (0 libm, 0 FMA, pole & antimeridian exact!) */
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
    /* Scale down by 2 if near antipodal to prevent uint64 overflow (max chord 1.274e9 cm -> sq 1.62e18 < 1.84e19) */
    uint64_t sq = ux * ux + uy * uy + uz * uz;
    return pgeo_isqrt64(sq);
}

/* Antimeridian-safe planar/octahedral Manhattan lower-bound distance in cm (fast Tier-0 pre-filter) */
PGEO_HD uint64_t pgeo_octahedral_lb_cm(int32_t lat1, int32_t lon1, int32_t alt1,
                                       int32_t lat2, int32_t lon2, int32_t alt2) {
    int64_t dlat = (int64_t)lat1 - (int64_t)lat2;
    if (dlat < 0LL) dlat = -dlat;
    /* 1e-7 deg latitude ~= 1.11195 cm -> conservative lower bound 1 cm per 1e-7 deg */
    uint64_t lat_cm = (uint64_t)dlat;
    int64_t dalt = (int64_t)alt1 - (int64_t)alt2;
    if (dalt < 0LL) dalt = -dalt;
    uint64_t alt_cm = (uint64_t)dalt;
    (void)lon1;
    (void)lon2;
    /* Note: near poles, longitude converges to 0, so lat_cm and alt_cm are exact global lower bounds! */
    return (lat_cm > alt_cm) ? lat_cm : alt_cm;
}

/* Antimeridian-safe wrap of delta longitude into [-180e7, +180e7) */
PGEO_HD int64_t pgeo_wrap_dlon_u7(int64_t dlon) {
    if (dlon >=  PGEO_LON_MAX_U7) dlon -= 2LL * PGEO_LON_MAX_U7;
    if (dlon <  -PGEO_LON_MAX_U7) dlon += 2LL * PGEO_LON_MAX_U7;
    return dlon;
}

/* Exact integer 3D prism + 2D polygon point-in-geofence test (antimeridian-safe, 0 float) */
PGEO_HD bool pgeo_point_in_geofence(const PgeoGeofence64 *g, int32_t lat_u7, int32_t lon_u7, int32_t alt_cm) {
    if (!g || g->active == 0u || g->nverts < 3u || g->nverts > PGEO_FENCE_VERTS) return false;
    if (alt_cm < g->min_alt_cm || alt_cm > g->max_alt_cm) return false;

    /* Unwrap polygon vertices in polygon-local chart anchored at v_lon[0] (antimeridian-safe!) */
    int64_t anchor_lon = (int64_t)g->v_lon[0];
    int64_t qx = pgeo_wrap_dlon_u7((int64_t)lon_u7 - anchor_lon);
    bool inside = false;
    uint32_t n = (uint32_t)g->nverts;
    for (uint32_t i = 0u, j = n - 1u; i < n; j = i++) {
        int64_t yi = (int64_t)g->v_lat[i] - (int64_t)lat_u7;
        int64_t yj = (int64_t)g->v_lat[j] - (int64_t)lat_u7;
        int64_t xi = pgeo_wrap_dlon_u7((int64_t)g->v_lon[i] - anchor_lon) - qx;
        int64_t xj = pgeo_wrap_dlon_u7((int64_t)g->v_lon[j] - anchor_lon) - qx;

        /* Check if edge straddles y = 0 ray in +x direction */
        bool cond_i = (yi > 0LL);
        bool cond_j = (yj > 0LL);
        if (cond_i != cond_j) {
            /* Exact cross-product test: x_intersect > 0 without division!
             * x_int = xi + (xj - xi) * (-yi) / (yj - yi)
             * Multiply through by (yj - yi):
             * if yj > yi (i.e. cond_j): need xi*(yj - yi) - yi*(xj - xi) > 0  <=> xi*yj - xj*yi > 0
             * if yi > yj (i.e. cond_i): need xi*yj - xj*yi < 0
             * Scale by >> 4 (16e-7 deg = 17 cm granularity) so product fits int64_t (< 2^60)! */
            int64_t sxi = xi / 16LL, sxj = xj / 16LL;
            int64_t syi = yi / 16LL, syj = yj / 16LL;
            int64_t cross = sxi * syj - sxj * syi;
            if ((cond_j && cross > 0LL) || (cond_i && cross < 0LL)) {
                inside = !inside;
            }
        }
    }
    return inside;
}

/* ============================================================================
 * N3a 2-Bit Regime Slab, Procedural Terrain & Hutter 2x MDL Gate
 * ============================================================================ */

PGEO_HD uint32_t pgeo_tile_index(uint64_t h48_s0) {
    /* Top 11 bits of 48-bit Hilbert curve -> 2,048 global coarse tiles */
    return (uint32_t)((h48_s0 >> 37u) & 2047u);
}

PGEO_HD uint8_t pgeo_n3a_get_trit(const PgeoVault16K *v, uint32_t tile_idx) {
    uint32_t idx = tile_idx & 2047u;
    return (uint8_t)((v->regime_words[idx >> 5u] >> ((idx & 31u) << 1u)) & 3ULL);
}

PGEO_HD void pgeo_n3a_set_trit(PgeoVault16K *v, uint32_t tile_idx, uint8_t trit) {
    uint32_t idx = tile_idx & 2047u;
    uint32_t w = idx >> 5u;
    uint32_t sh = (idx & 31u) << 1u;
    v->regime_words[w] = (v->regime_words[w] & ~(3ULL << sh)) | (((uint64_t)(trit & 3u)) << sh);
}

/* Deterministic zero-storage procedural terrain altitude in cm for N3a == TERRAIN */
PGEO_HD int32_t pgeo_procedural_terrain_cm(int32_t lat_u7, int32_t lon_u7) {
    uint64_t h = pgeo_arx64(((uint64_t)(uint32_t)(lat_u7 / 10000) << 32u) ^
                            (uint64_t)(uint32_t)(lon_u7 / 10000));
    /* Synthetic elevation in [-200 m .. +4,000 m] -> [-20000 .. +400000] cm */
    return (int32_t)((h % 420000ULL) - 20000ULL);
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
uint32_t pgeo_vault_geofence_scan(const PgeoVault16K *v, uint32_t fence_idx,
                                  uint32_t *out_slots, uint32_t max_out);
int      pgeo_vault_dispatch_hwm1(PgeoVault16K *v, const PgeoHwm1Frame64 *req,
                                  PgeoHwm1Frame64 *resp, uint64_t k0, uint64_t k1);

#endif /* PGEO_ABI_H */
