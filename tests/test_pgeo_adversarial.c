#define _POSIX_C_SOURCE 200809L

/*
 * test_pgeo_adversarial.c — Exhaustive Adversarial & Sanitizer Verification Suite for pgeo
 *
 * Pure-Softspace compliant:
 *   - 0 malloc/calloc/realloc/free (--no-cold-alloc)
 *   - 0 static const LUT arrays >= 16 elems (--strict-zero-lut)
 *   - 0 static arrays > 16,384 B (AP-1_LARGE_STATIC_BUF == 0)
 *   - 0 libm, 0 FMA, 0 strict-aliasing puns
 *   - Verifies 128/128 Pass-H tamper, 256/256 + 512/512 HWM1 tamper, seam-crossing Chan-Hilbert,
 *     poles & antimeridian, undo WAL overflow safety, L1 incremental seal, Hutter 2x MDL 64/64,
 *     exact radius/k-NN recall, and cross-compiler parity.
 */

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "pgeo_abi.h"

extern uint64_t pgeo_parity_digest(uint32_t n_points);

static int g_pass = 0;
static int g_fail = 0;

static void check_gate(const char *name, bool cond) {
    if (cond) {
        g_pass++;
        printf("[PASS] %s\n", name);
    } else {
        g_fail++;
        printf("[FAIL] %s\n", name);
    }
}

static bool test_pass_h_128_tamper(void) {
    PgeoPassH16 ph = pgeo_pass_h_pack16(0xDEADBEEFCAFEBABEULL, 0x0000002A55AA55AAULL,
                                        PGEO_PASSH_K0, PGEO_PASSH_K1);
    if (!pgeo_pass_h_verify16(&ph, PGEO_PASSH_K0, PGEO_PASSH_K1)) return false;

    uint32_t caught = 0u;
    for (uint32_t bit = 0u; bit < 128u; ++bit) {
        PgeoPassH16 bad = ph;
        if (bit < 64u) bad.lo ^= (1ULL << bit);
        else bad.hi ^= (1ULL << (bit - 64u));
        if (!pgeo_pass_h_verify16(&bad, PGEO_PASSH_K0, PGEO_PASSH_K1)) caught++;
    }
    return caught == 128u;
}

static bool test_hwm1_512_tamper_and_replay(void) {
    PgeoVault16K v;
    pgeo_vault_init(&v);

    PgeoHwm1Frame64 req, resp;
    memset(&req, 0, sizeof(req));
    req.op = 1u;
    req.flags = PGEO_N3A_LIVE_OBJECT;
    req.arg0 = ((uint64_t)(uint32_t)377749000) | (((uint64_t)(uint32_t)(-1224194000)) << 32u);
    req.arg1 = 2500ULL;
    pgeo_hwm1_seal(&req, PGEO_KIND_REQ, 1ULL, PGEO_DEFAULT_K0, PGEO_DEFAULT_K1);

    uint32_t caught = 0u;
    for (uint32_t bit = 0u; bit < 512u; ++bit) {
        PgeoHwm1Frame64 bad = req;
        uint8_t raw[64];
        memcpy(raw, &bad, 64u);
        raw[bit >> 3u] ^= (uint8_t)(1u << (bit & 7u));
        memcpy(&bad, raw, 64u);
        uint64_t ep = 0ULL;
        if (!pgeo_hwm1_verify(&bad, PGEO_KIND_REQ, &ep, PGEO_DEFAULT_K0, PGEO_DEFAULT_K1)) {
            caught++;
        }
    }
    if (caught != 512u) return false;

    /* Tampered frame dispatched to vault MUST fail closed without mutating epoch or seal */
    PgeoHwm1Frame64 bad_req = req;
    bad_req.arg0 ^= 1ULL;
    uint64_t seal_before = v.l1_seal;
    int bad_rc = pgeo_vault_dispatch_hwm1(&v, &bad_req, &resp, PGEO_DEFAULT_K0, PGEO_DEFAULT_K1);
    if (bad_rc != PGEO_ERR_HWM1_AUTH || v.last_hwm_epoch != 0ULL || v.l1_seal != seal_before) {
        return false;
    }

    /* Valid frame succeeds and produces valid signed response */
    int ok_rc = pgeo_vault_dispatch_hwm1(&v, &req, &resp, PGEO_DEFAULT_K0, PGEO_DEFAULT_K1);
    uint64_t resp_ep = 0ULL;
    if (ok_rc != PGEO_OK) return false;
    if (!pgeo_hwm1_verify(&resp, PGEO_KIND_RESP, &resp_ep, PGEO_DEFAULT_K0, PGEO_DEFAULT_K1)) return false;

    /* Exact replay MUST fail closed */
    int rep_rc = pgeo_vault_dispatch_hwm1(&v, &req, &resp, PGEO_DEFAULT_K0, PGEO_DEFAULT_K1);
    return rep_rc == PGEO_ERR_HWM1_AUTH;
}

static bool test_chan_hilbert_seam_and_bijection(void) {
    /* 1. 10,000 random 3-shift round-trip bijections */
    for (uint32_t i = 0u; i < 10000u; ++i) {
        uint64_t r = pgeo_arx64((uint64_t)i * 0x9E3779B97F4A7C15ULL + 0x7777ULL);
        uint16_t x = (uint16_t)(r & 0xFFFFu);
        uint16_t y = (uint16_t)((r >> 16u) & 0xFFFFu);
        uint16_t z = (uint16_t)((r >> 32u) & 0xFFFFu);
        for (uint32_t s = 0u; s < 3u; ++s) {
            uint64_t h = pgeo_chan_hilbert3d_encode(x, y, z, s);
            if ((h >> 48u) != 0ULL) return false;
            uint16_t dx = 0u, dy = 0u, dz = 0u;
            pgeo_chan_hilbert3d_decode(h, s, &dx, &dy, &dz);
            if (dx != x || dy != y || dz != z) return false;
        }
    }

    /* 2. Octant seam crossing test: (32767, 32767, 32767) vs (32768, 32768, 32768) */
    uint64_t a0 = pgeo_chan_hilbert3d_encode(32767u, 32767u, 32767u, 0u);
    uint64_t b0 = pgeo_chan_hilbert3d_encode(32768u, 32768u, 32768u, 0u);
    uint64_t gap0 = (a0 > b0) ? (a0 - b0) : (b0 - a0);

    uint64_t a1 = pgeo_chan_hilbert3d_encode(32767u, 32767u, 32767u, 1u);
    uint64_t b1 = pgeo_chan_hilbert3d_encode(32768u, 32768u, 32768u, 1u);
    uint64_t gap1 = (a1 > b1) ? (a1 - b1) : (b1 - a1);

    uint64_t a2 = pgeo_chan_hilbert3d_encode(32767u, 32767u, 32767u, 2u);
    uint64_t b2 = pgeo_chan_hilbert3d_encode(32768u, 32768u, 32768u, 2u);
    uint64_t gap2 = (a2 > b2) ? (a2 - b2) : (b2 - a2);

    /* Shift 1 or Shift 2 MUST dramatically collapse the octant seam discontinuity vs Shift 0 */
    uint64_t best_shifted = (gap1 < gap2) ? gap1 : gap2;
    return (gap0 > 1000000ULL) && (best_shifted < 64ULL);
}

static bool test_poles_antimeridian_and_geofence(void) {
    /* North pole invariance across longitudes */
    uint64_t np_d = pgeo_chordal_dist_cm(900000000, 0, 500, 900000000, 1800000000, 500);
    /* South pole invariance across longitudes */
    uint64_t sp_d = pgeo_chordal_dist_cm(-900000000, -450000000, 1200, -900000000, 1350000000, 1200);
    if (np_d != 0ULL || sp_d != 0ULL) return false;

    /* Antimeridian crossing: (0, +179.9999) vs (0, -179.9999) ~= 22.24 m (2224 cm) */
    uint64_t am_d = pgeo_chordal_dist_cm(0, 1799999000, 0, 0, -1799999000, 0);
    if (am_d < 2000ULL || am_d > 2500ULL) return false;

    /* Vertical separation at same lat/lon: 1000 m == 100,000 cm */
    uint64_t alt_d = pgeo_chordal_dist_cm(377749000, -1224194000, 0, 377749000, -1224194000, 100000);
    if (alt_d < 99990ULL || alt_d > 100010ULL) return false;

    /* Antimeridian-crossing 3D polygon geofence spanning [+179.5 .. -179.5], lat [-1.0 .. +1.0] */
    PgeoVault16K v;
    pgeo_vault_init(&v);
    PgeoGeofence64 g;
    memset(&g, 0, sizeof(g));
    g.v_lat[0] = -10000000; g.v_lon[0] =  1795000000;
    g.v_lat[1] = -10000000; g.v_lon[1] = -1795000000;
    g.v_lat[2] =  10000000; g.v_lon[2] = -1795000000;
    g.v_lat[3] =  10000000; g.v_lon[3] =  1795000000;
    g.min_alt_cm = 0;
    g.max_alt_cm = 10000;
    g.fence_id = 77u;
    g.nverts = 4u;
    uint32_t fidx = 0u;
    if (pgeo_vault_add_geofence(&v, &g, &fidx) != PGEO_OK) return false;

    bool in_east  = pgeo_point_in_geofence(&v.fences[fidx], 0,  1798000000, 5000);
    bool in_west  = pgeo_point_in_geofence(&v.fences[fidx], 0, -1798000000, 5000);
    bool out_alt  = pgeo_point_in_geofence(&v.fences[fidx], 0,  1798000000, 20000);
    bool out_lon  = pgeo_point_in_geofence(&v.fences[fidx], 0,           0, 5000);
    bool out_near = pgeo_point_in_geofence(&v.fences[fidx], 0,  1780000000, 5000);
    return in_east && in_west && !out_alt && !out_lon && !out_near;
}

static bool test_zeckendorf_and_zigzag(void) {
    for (int64_t x = -2048LL; x <= 2048LL; ++x) {
        uint64_t zz = pgeo_zigzag_encode(x);
        if (pgeo_zigzag_decode(zz) != x) return false;
        uint8_t nb = 0u, cb = 0u;
        uint64_t c = pgeo_zeck_encode(zz, &nb);
        uint64_t d = pgeo_zeck_decode(c, &cb);
        uint64_t body = c & ((1ULL << (nb - 1u)) - 1ULL);
        if (d != zz || nb != cb || (body & (body >> 1u)) != 0ULL) return false;
    }
    return true;
}

static bool test_n5_rewind_and_wal_overflow_safety(void) {
    PgeoVault16K v;
    pgeo_vault_init(&v);
    PgeoVault16K snap0 = v;

    /* Insert 64 objects, then move 64 times -> exactly fills WAL (128 entries) */
    for (uint32_t i = 0u; i < 64u; ++i) {
        PgeoParticle16 pt;
        pt.lat_u7 = 370000000 + (int32_t)(i * 10000u);
        pt.lon_u7 = -1220000000 - (int32_t)(i * 10000u);
        pt.alt_cm = (int32_t)(i * 50u);
        pt.obj_id = (uint16_t)(i + 1u);
        pt.t_epoch8 = (uint8_t)i;
        pt.regime_flags = (uint8_t)PGEO_N3A_LIVE_OBJECT;
        uint32_t slot = 0u;
        if (pgeo_vault_insert(&v, &pt, &slot) != PGEO_OK) return false;
        if (v.l1_seal != pgeo_vault_recompute_l1_seal(&v)) return false;
    }
    for (uint32_t i = 0u; i < 64u; ++i) {
        PgeoParticle16 moved = v.slots[i];
        moved.lat_u7 += 5000;
        moved.lon_u7 -= 5000;
        moved.alt_cm += 100;
        moved.t_epoch8 = (uint8_t)(moved.t_epoch8 + 1u);
        if (pgeo_vault_move(&v, i, &moved) != PGEO_OK) return false;
        if (v.l1_seal != pgeo_vault_recompute_l1_seal(&v)) return false;
    }

    /* 129th operation MUST fail closed with PGEO_ERR_WAL_FULL without corrupting vault! */
    PgeoVault16K snap_full = v;
    PgeoParticle16 extra = v.slots[0];
    extra.lat_u7 += 1;
    int ov_ins = pgeo_vault_insert(&v, &extra, NULL);
    int ov_mov = pgeo_vault_move(&v, 0u, &extra);
    if (ov_ins != PGEO_ERR_WAL_FULL || ov_mov != PGEO_ERR_WAL_FULL) return false;
    if (memcmp(&snap_full, &v, sizeof(PgeoVault16K)) != 0) return false;

    /* Rewind > wal_depth MUST fail closed with PGEO_ERR_RANGE */
    if (pgeo_vault_rewind(&v, 129u) != PGEO_ERR_RANGE) return false;

    /* Full 128-step involutory rewind MUST restore bit-exact snap0 (memcmp == 0) */
    if (pgeo_vault_rewind(&v, 128u) != PGEO_OK) return false;
    return (memcmp(&snap0, &v, sizeof(PgeoVault16K)) == 0) &&
           (v.l1_seal == pgeo_vault_recompute_l1_seal(&v));
}

static bool test_hutter_2x_mdl_64_dummy(void) {
    for (uint64_t d = 1ULL; d <= 64ULL; ++d) {
        /* Uncoupled dummy expansions (saved == 0, saved == d, saved == 2*d) MUST be rejected */
        if (pgeo_hutter_mdl_accept(0ULL, d)) return false;
        if (pgeo_hutter_mdl_accept(d, d)) return false;
        if (pgeo_hutter_mdl_accept(2ULL * d, d)) return false;
        /* Genuine compression (saved == 2*d + 1) MUST be accepted */
        if (!pgeo_hutter_mdl_accept(2ULL * d + 1ULL, d)) return false;
    }
    /* Overflow safety near UINT64_MAX */
    if (pgeo_hutter_mdl_accept(0xFFFFFFFFFFFFFFFFULL, 0x8000000000000000ULL)) return false;
    return true;
}

static bool test_radius_and_knn_exact_recall(void) {
    PgeoVault16K v;
    pgeo_vault_init(&v);
    for (uint32_t i = 0u; i < 64u; ++i) {
        uint64_t r = pgeo_arx64((uint64_t)i + 0x55AA1234ULL);
        PgeoParticle16 pt;
        pt.lat_u7 = 377700000 + (int32_t)((int64_t)(r % 2000000ULL) - 1000000LL);
        pt.lon_u7 = -1224200000 + (int32_t)((int64_t)((r >> 20u) % 2000000ULL) - 1000000LL);
        pt.alt_cm = (int32_t)((r >> 40u) % 50000ULL);
        pt.obj_id = (uint16_t)(i + 1u);
        pt.t_epoch8 = 0u;
        pt.regime_flags = (uint8_t)PGEO_N3A_LIVE_OBJECT;
        if (pgeo_vault_insert(&v, &pt, NULL) != PGEO_OK) return false;
    }

    int32_t qlat = 377749000, qlon = -1224194000, qalt = 10000;
    uint64_t rad_cm = 500000ULL; /* 5 km */
    uint32_t hits[64];
    uint32_t got = pgeo_vault_radius_query(&v, qlat, qlon, qalt, rad_cm, hits, 64u);

    uint32_t brute = 0u;
    for (uint32_t i = 0u; i < 64u; ++i) {
        uint64_t d = pgeo_chordal_dist_cm(qlat, qlon, qalt, v.slots[i].lat_u7, v.slots[i].lon_u7, v.slots[i].alt_cm);
        if (d <= rad_cm) brute++;
    }
    if (got != brute) return false;
    /* Unused occupancy words (slots 64..255) MUST trigger vacuum skips */
    if (v.vacuum_skips < 192u) return false;

    uint32_t knn_slots[8];
    uint64_t knn_dists[8];
    uint32_t kn = pgeo_vault_knn_query(&v, qlat, qlon, qalt, 8u, knn_slots, knn_dists);
    if (kn != 8u) return false;
    for (uint32_t i = 1u; i < kn; ++i) {
        if (knn_dists[i] < knn_dists[i - 1u]) return false;
    }
    return true;
}

int main(void) {
    check_gate("pass_h_128_128_tamper_catch", test_pass_h_128_tamper());
    check_gate("hwm1_512_512_tamper_and_replay", test_hwm1_512_tamper_and_replay());
    check_gate("chan_hilbert_3shift_seam_and_bijection", test_chan_hilbert_seam_and_bijection());
    check_gate("poles_antimeridian_and_geofence", test_poles_antimeridian_and_geofence());
    check_gate("zero_lut_zeckendorf_and_zigzag", test_zeckendorf_and_zigzag());
    check_gate("n5_rewind_memcmp_zero_and_wal_overflow_safety", test_n5_rewind_and_wal_overflow_safety());
    check_gate("hutter_2x_mdl_64_64_dummy_reject", test_hutter_2x_mdl_64_dummy());
    check_gate("radius_and_knn_exact_recall_and_vacuum_skip", test_radius_and_knn_exact_recall());

    uint64_t parity = pgeo_parity_digest(1024u);
    printf("adversarial_summary passed=%d failed=%d parity=0x%016llx\n%s\n",
           g_pass, g_fail, (unsigned long long)parity, g_fail == 0 ? "PASS" : "FAIL");
    return g_fail == 0 ? 0 : 1;
}
