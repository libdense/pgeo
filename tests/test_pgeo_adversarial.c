#define _POSIX_C_SOURCE 200809L

/*
 * test_pgeo_adversarial.c — Exhaustive Adversarial & Sanitizer Verification Suite for pgeo
 *
 * Pure-Softspace compliant (Round 4 Hardened):
 *   - 0 malloc/calloc/realloc/free (--no-cold-alloc)
 *   - 0 static const LUT arrays >= 16 elems (--strict-zero-lut)
 *   - 0 static buffers > 16,384 B (AP-1_LARGE_STATIC_BUF == 0), <= 4,096 B CPU stack everywhere
 *   - 0 libm, 0 FMA, 0 hot integer divisions, 0 strict-aliasing puns
 *   - Verifies: 128/128 Pass-H tamper, 512/512 HWM1 tamper + replay, 256/256 BusFrame32 tamper + replay,
 *     tampered Geofence64.mac32 100% rejection, 1-byte PgeoHwm1TileTbl SWAR & heat/flux/vacuum gating,
 *     Barrett zero-div soundness, 3-shift Chan-Hilbert seam escape, poles/antimeridian, N5 rewind
 *     digest-exact & WAL overflow safety, Hutter 2x MDL 64/64, exact radius/k-NN recall.
 */

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "pgeo_abi.h"

static PgeoVault16K g_adv_vault; /* Single 15,448 B static cavity (<= 16 KiB .bss, 0 B stack!) */
static uint64_t g_adv_cached_seal = 0ULL;
static uint64_t g_adv_cached_epoch = 0xFFFFFFFFFFFFFFFFULL;

static bool adv_verify_l1_seal_memo(const PgeoVault16K *v) {
    if (g_adv_cached_epoch == v->epoch && g_adv_cached_seal == v->l1_seal) {
        return true;
    }
    uint64_t recomp = pgeo_vault_recompute_l1_seal(v);
    if (recomp != v->l1_seal) return false;
    g_adv_cached_seal = recomp;
    g_adv_cached_epoch = v->epoch;
    return true;
}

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

static bool test_hwm1_512_and_bus32_256_tamper(void) {
    pgeo_vault_init(&g_adv_vault);

    PgeoHwm1Frame64 req, resp;
    memset(&req, 0, sizeof(req));
    req.op = PGEO_OP_ENCODE;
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
        if (!pgeo_hwm1_verify(&bad, PGEO_KIND_REQ, &ep, PGEO_DEFAULT_K0, PGEO_DEFAULT_K1)) caught++;
    }
    if (caught != 512u) return false;

    PgeoHwm1Frame64 bad_req = req;
    bad_req.arg0 ^= 1ULL;
    uint64_t seal_before = g_adv_vault.l1_seal;
    int bad_rc = pgeo_vault_dispatch_hwm1(&g_adv_vault, &bad_req, &resp, PGEO_DEFAULT_K0, PGEO_DEFAULT_K1);
    if (bad_rc != PGEO_ERR_HWM1_AUTH || g_adv_vault.last_hwm_epoch != 0ULL || g_adv_vault.l1_seal != seal_before) {
        return false;
    }

    int ok_rc = pgeo_vault_dispatch_hwm1(&g_adv_vault, &req, &resp, PGEO_DEFAULT_K0, PGEO_DEFAULT_K1);
    uint64_t resp_ep = 0ULL;
    if (ok_rc != PGEO_OK) return false;
    if (!pgeo_hwm1_verify(&resp, PGEO_KIND_RESP, &resp_ep, PGEO_DEFAULT_K0, PGEO_DEFAULT_K1)) return false;

    int rep_rc = pgeo_vault_dispatch_hwm1(&g_adv_vault, &req, &resp, PGEO_DEFAULT_K0, PGEO_DEFAULT_K1);
    if (rep_rc != PGEO_ERR_HWM1_AUTH) return false;

    /* 32 B 1-byte-opcode PgeoBusFrame32: 256/256 single-bit tamper + replay rejection */
    PgeoBusFrame32 b_req, b_resp;
    memset(&b_req, 0, sizeof(b_req));
    b_req.arg0 = req.arg0;
    b_req.arg1 = 2500ULL;
    pgeo_bus32_seal(&b_req, PGEO_OP_ENCODE, (uint8_t)PGEO_N3A_LIVE_OBJECT, 1u,
                    PGEO_DEFAULT_K0, PGEO_DEFAULT_K1);
    uint32_t b_caught = 0u;
    for (uint32_t bit = 0u; bit < 256u; ++bit) {
        PgeoBusFrame32 bad = b_req;
        uint8_t raw[32];
        memcpy(raw, &bad, 32u);
        raw[bit >> 3u] ^= (uint8_t)(1u << (bit & 7u));
        memcpy(&bad, raw, 32u);
        uint16_t ep16 = 0u;
        if (!pgeo_bus32_verify(&bad, &ep16, PGEO_DEFAULT_K0, PGEO_DEFAULT_K1)) b_caught++;
    }
    if (b_caught != 256u) return false;

    uint16_t srv_ep = 0u, cli_ep = 0u;
    if (pgeo_vault_dispatch_bus32(&g_adv_vault, &b_req, &b_resp, &srv_ep,
                                  PGEO_DEFAULT_K0, PGEO_DEFAULT_K1) != PGEO_OK) return false;
    if (!pgeo_bus32_verify(&b_resp, &cli_ep, PGEO_DEFAULT_K0, PGEO_DEFAULT_K1)) return false;
    if (b_resp.arg0 != resp.arg0) return false;
    return pgeo_vault_dispatch_bus32(&g_adv_vault, &b_req, &b_resp, &srv_ep,
                                     PGEO_DEFAULT_K0, PGEO_DEFAULT_K1) == PGEO_ERR_HWM1_AUTH;
}

static bool test_chan_hilbert_seam_and_bijection(void) {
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

    uint64_t a0 = pgeo_chan_hilbert3d_encode(32767u, 32767u, 32767u, 0u);
    uint64_t b0 = pgeo_chan_hilbert3d_encode(32768u, 32768u, 32768u, 0u);
    uint64_t gap0 = (a0 > b0) ? (a0 - b0) : (b0 - a0);

    uint64_t a1 = pgeo_chan_hilbert3d_encode(32767u, 32767u, 32767u, 1u);
    uint64_t b1 = pgeo_chan_hilbert3d_encode(32768u, 32768u, 32768u, 1u);
    uint64_t a2 = pgeo_chan_hilbert3d_encode(32767u, 32767u, 32767u, 2u);
    uint64_t b2 = pgeo_chan_hilbert3d_encode(32768u, 32768u, 32768u, 2u);

    uint64_t best_shifted = pgeo_chan3_min_gap(a0, a1, a2, b0, b1, b2);
    return (gap0 > 1000000ULL) && (best_shifted < 64ULL);
}

static bool test_poles_antimeridian_and_geofence_mac_tamper(void) {
    uint64_t np_d = pgeo_chordal_dist_cm(900000000, 0, 500, 900000000, 1800000000, 500);
    uint64_t sp_d = pgeo_chordal_dist_cm(-900000000, -450000000, 1200, -900000000, 1350000000, 1200);
    if (np_d != 0ULL || sp_d != 0ULL) return false;

    uint64_t am_d = pgeo_chordal_dist_cm(0, 1799999000, 0, 0, -1799999000, 0);
    if (am_d < 2000ULL || am_d > 2500ULL) return false;

    uint64_t alt_d = pgeo_chordal_dist_cm(377749000, -1224194000, 0, 377749000, -1224194000, 100000);
    if (alt_d < 99990ULL || alt_d > 100010ULL) return false;

    pgeo_vault_init(&g_adv_vault);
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
    if (pgeo_vault_add_geofence(&g_adv_vault, &g, &fidx) != PGEO_OK) return false;

    PgeoParticle16 pt;
    pt.lat_u7 = 0; pt.lon_u7 = 1798000000; pt.alt_cm = 5000;
    pt.obj_id = 1u; pt.t_epoch8 = 0u; pt.regime_flags = (uint8_t)PGEO_N3A_LIVE_OBJECT;
    if (pgeo_vault_insert(&g_adv_vault, &pt, NULL) != PGEO_OK) return false;

    bool in_east  = pgeo_point_in_geofence_verified(&g_adv_vault.fences[fidx], 0,  1798000000, 5000,
                                                    PGEO_DEFAULT_K0, PGEO_DEFAULT_K1);
    bool in_west  = pgeo_point_in_geofence_verified(&g_adv_vault.fences[fidx], 0, -1798000000, 5000,
                                                    PGEO_DEFAULT_K0, PGEO_DEFAULT_K1);
    bool out_alt  = pgeo_point_in_geofence_verified(&g_adv_vault.fences[fidx], 0,  1798000000, 20000,
                                                    PGEO_DEFAULT_K0, PGEO_DEFAULT_K1);
    bool out_lon  = pgeo_point_in_geofence_verified(&g_adv_vault.fences[fidx], 0,           0, 5000,
                                                    PGEO_DEFAULT_K0, PGEO_DEFAULT_K1);
    bool out_near = pgeo_point_in_geofence_verified(&g_adv_vault.fences[fidx], 0,  1780000000, 5000,
                                                    PGEO_DEFAULT_K0, PGEO_DEFAULT_K1);
    if (!(in_east && in_west && !out_alt && !out_lon && !out_near)) return false;

    uint32_t scan_hits = pgeo_vault_geofence_scan(&g_adv_vault, fidx, NULL, 0u);
    if (scan_hits != 1u) return false;

    /* Tamper Geofence64 (vertex & mac32) -> MUST fail closed (0 hits, false verified)! */
    PgeoGeofence64 orig_fence = g_adv_vault.fences[fidx];
    uint32_t tamper_rej = 0u;
    for (uint32_t byte_i = 0u; byte_i < 64u; ++byte_i) {
        g_adv_vault.fences[fidx] = orig_fence;
        uint8_t raw[64];
        memcpy(raw, &g_adv_vault.fences[fidx], 64u);
        raw[byte_i] ^= 0x01u;
        memcpy(&g_adv_vault.fences[fidx], raw, 64u);
        bool v_ok = pgeo_point_in_geofence_verified(&g_adv_vault.fences[fidx], 0, 1798000000, 5000,
                                                    PGEO_DEFAULT_K0, PGEO_DEFAULT_K1);
        uint32_t s_ok = pgeo_vault_geofence_scan(&g_adv_vault, fidx, NULL, 0u);
        if (!v_ok && s_ok == 0u) tamper_rej++;
    }
    return tamper_rej == 64u;
}

static bool test_tile_tbl_1byte_hwm1_state_and_swar(void) {
    pgeo_vault_init(&g_adv_vault);
    uint32_t vac0 = 0u;
    uint32_t act0 = pgeo_tile_tbl_swar_scan(&g_adv_vault.tile_tbl, &vac0);
    if (act0 != 0u || vac0 != PGEO_TILES) return false;

    /* Empty vault radius query MUST short-circuit via SWAR tile scan */
    uint32_t empty_hits = pgeo_vault_radius_query(&g_adv_vault, 377749000, -1224194000, 1500, 500000ULL, NULL, 0u);
    if (empty_hits != 0u || g_adv_vault.vacuum_skips < PGEO_TILES) return false;

    /* Insert 3 particles in the same tile -> heat rises 1 -> 2 -> 3, trit == LIVE_OBJECT */
    PgeoParticle16 pt;
    pt.lat_u7 = 377749000; pt.lon_u7 = -1224194000; pt.alt_cm = 1500;
    pt.obj_id = 1u; pt.t_epoch8 = 0u; pt.regime_flags = (uint8_t)PGEO_N3A_LIVE_OBJECT;
    uint32_t s0 = 0u;
    for (uint32_t i = 0u; i < 3u; ++i) {
        pt.obj_id = (uint16_t)(i + 1u);
        if (pgeo_vault_insert(&g_adv_vault, &pt, &s0) != PGEO_OK) return false;
    }
    uint32_t tile = pgeo_tile_index(pgeo_vault_get_h48_s0(&g_adv_vault, 0u));
    uint8_t st = pgeo_tile_get_state(&g_adv_vault, tile);
    if (pgeo_tile_trit(st) != PGEO_N3A_LIVE_OBJECT || pgeo_tile_heat(st) != 3u) return false;

    uint32_t vac1 = 0u;
    uint32_t act1 = pgeo_tile_tbl_swar_scan(&g_adv_vault.tile_tbl, &vac1);
    if (act1 != 1u || vac1 != (PGEO_TILES - 1u)) return false;

    /* Genuinely verify tile_state == 0 gates radius query (0 hits if tile forced to VACUUM) */
    uint8_t saved = pgeo_tile_get_state(&g_adv_vault, tile);
    pgeo_tile_set_state(&g_adv_vault, tile, 0u);
    uint32_t gated_hits = pgeo_vault_radius_query(&g_adv_vault, 377749000, -1224194000, 1500, 500000ULL, NULL, 0u);
    pgeo_tile_set_state(&g_adv_vault, tile, saved);
    uint32_t live_hits = pgeo_vault_radius_query(&g_adv_vault, 377749000, -1224194000, 1500, 500000ULL, NULL, 0u);
    return (gated_hits == 0u) && (live_hits == 3u);
}

static bool test_barrett_zero_div_exactness(void) {
    /* Verify quantize boundaries & monotonicity */
    uint16_t qx0 = 0u, qy0 = 0u, qz0 = 0u;
    uint16_t qx1 = 0u, qy1 = 0u, qz1 = 0u;
    pgeo_quantize_global16(-900000000, -1800000000, -1200000, &qx0, &qy0, &qz0);
    pgeo_quantize_global16( 900000000,  1799999999, 10000000, &qx1, &qy1, &qz1);
    if (qx0 != 0u || qy0 != 0u || qz0 != 0u || qx1 != 65535u || qy1 < 65534u || qz1 != 65535u) {
        return false;
    }

    /* Verify Barrett constants match exact integer division with 0 ULP error across test domain */
    for (uint64_t u = 0ULL; u <= 662337941ULL; u += 131071ULL) {
        if (((u * PGEO_BARRETT_R_110) >> PGEO_BARRETT_S_110) != (u / 110ULL)) return false;
        if (((u * PGEO_BARRETT_R_72)  >> PGEO_BARRETT_S_72)  != (u / 72ULL))  return false;
        if (((u * PGEO_BARRETT_R_42)  >> PGEO_BARRETT_S_42)  != (u / 42ULL))  return false;
        if (((u * PGEO_BARRETT_R_20)  >> PGEO_BARRETT_S_20)  != (u / 20ULL))  return false;
        if (((u * PGEO_BARRETT_R_6)   >> PGEO_BARRETT_S_6)   != (u / 6ULL))   return false;
        if (((u * PGEO_BARRETT_R_90)  >> PGEO_BARRETT_S_90)  != (u / 90ULL))  return false;
        if (((u * PGEO_BARRETT_R_56)  >> PGEO_BARRETT_S_56)  != (u / 56ULL))  return false;
        if (((u * PGEO_BARRETT_R_30)  >> PGEO_BARRETT_S_30)  != (u / 30ULL))  return false;
        if (((u * PGEO_BARRETT_R_12)  >> PGEO_BARRETT_S_12)  != (u / 12ULL))  return false;
    }

    /* Verify trig identity sin^2 + cos^2 == 1 within <= 64 LSB in Q28 (< 2.4e-7) across full circle */
    for (int32_t deg = -180; deg <= 180; deg += 7) {
        int64_t s = 0LL, c = 0LL;
        pgeo_sincos_u7_q28(deg * 10000000, &s, &c);
        int64_t norm = pgeo_q28_mul(s, s) + pgeo_q28_mul(c, c);
        int64_t err = norm - PGEO_Q28_ONE;
        if (err < 0LL) err = -err;
        if (err > 64LL) return false;
    }

    /* Verify terrain stays in [-20000, +400000] cm */
    for (int64_t i = 0LL; i < 256LL; ++i) {
        int32_t la = (int32_t)(-900000000LL + i * 7000000LL);
        int32_t lo = (int32_t)(-1800000000LL + i * 14000000LL);
        int32_t t = pgeo_procedural_terrain_cm(la, lo);
        if (t < -20000 || t > 400000) return false;
    }
    return true;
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
    pgeo_vault_init(&g_adv_vault);
    uint64_t dig0 = pgeo_vault_digest64(&g_adv_vault);
    uint64_t seal0 = g_adv_vault.l1_seal;

    /* Insert 64 objects, then move 64 times (crossing tiles!) -> fills WAL (128 entries) */
    for (uint32_t i = 0u; i < 64u; ++i) {
        PgeoParticle16 pt;
        pt.lat_u7 = 370000000 + (int32_t)(i * 100000u);
        pt.lon_u7 = -1220000000 - (int32_t)(i * 100000u);
        pt.alt_cm = (int32_t)(i * 50u);
        pt.obj_id = (uint16_t)(i + 1u);
        pt.t_epoch8 = (uint8_t)i;
        pt.regime_flags = (uint8_t)PGEO_N3A_LIVE_OBJECT;
        uint32_t slot = 0u;
        if (pgeo_vault_insert(&g_adv_vault, &pt, &slot) != PGEO_OK) return false;
        if (!adv_verify_l1_seal_memo(&g_adv_vault)) return false;
    }
    for (uint32_t i = 0u; i < 64u; ++i) {
        PgeoParticle16 moved = g_adv_vault.slots[i];
        moved.lat_u7 += 50000000; /* Force cross-tile move to test old+new tile_tbl rewind! */
        moved.lon_u7 -= 50000000;
        moved.alt_cm += 10000;
        moved.t_epoch8 = (uint8_t)(moved.t_epoch8 + 1u);
        if (pgeo_vault_move(&g_adv_vault, i, &moved) != PGEO_OK) return false;
        if (!adv_verify_l1_seal_memo(&g_adv_vault)) return false;
    }

    /* 129th operation MUST fail closed with PGEO_ERR_WAL_FULL without corrupting vault! */
    uint64_t dig_full = pgeo_vault_digest64(&g_adv_vault);
    PgeoParticle16 extra = g_adv_vault.slots[0];
    extra.lat_u7 += 1;
    int ov_ins = pgeo_vault_insert(&g_adv_vault, &extra, NULL);
    int ov_mov = pgeo_vault_move(&g_adv_vault, 0u, &extra);
    if (ov_ins != PGEO_ERR_WAL_FULL || ov_mov != PGEO_ERR_WAL_FULL) return false;
    if (pgeo_vault_digest64(&g_adv_vault) != dig_full) return false;

    if (pgeo_vault_rewind(&g_adv_vault, 129u) != PGEO_ERR_RANGE) return false;

    /* Full 128-step involutory rewind MUST restore bit-exact cavity (digest + seal + 2048 vacuum tiles) */
    if (pgeo_vault_rewind(&g_adv_vault, 128u) != PGEO_OK) return false;
    uint32_t vac_after = 0u;
    uint32_t act_after = pgeo_tile_tbl_swar_scan(&g_adv_vault.tile_tbl, &vac_after);
    return (pgeo_vault_digest64(&g_adv_vault) == dig0) &&
           (g_adv_vault.l1_seal == seal0) &&
           (g_adv_vault.l1_seal == pgeo_vault_recompute_l1_seal(&g_adv_vault)) &&
           (act_after == 0u) && (vac_after == PGEO_TILES);
}

static bool test_hutter_2x_mdl_64_dummy(void) {
    for (uint64_t d = 1ULL; d <= 64ULL; ++d) {
        if (pgeo_hutter_mdl_accept(0ULL, d)) return false;
        if (pgeo_hutter_mdl_accept(d, d)) return false;
        if (pgeo_hutter_mdl_accept(2ULL * d, d)) return false;
        if (!pgeo_hutter_mdl_accept(2ULL * d + 1ULL, d)) return false;
    }
    if (pgeo_hutter_mdl_accept(0xFFFFFFFFFFFFFFFFULL, 0x8000000000000000ULL)) return false;
    return true;
}

static bool test_radius_and_knn_exact_recall(void) {
    pgeo_vault_init(&g_adv_vault);
    for (uint32_t i = 0u; i < 64u; ++i) {
        uint64_t r = pgeo_arx64((uint64_t)i + 0x55AA1234ULL);
        uint64_t dlat = ((r & 0xFFFFFFFFULL) * 2000000ULL) >> 32u;
        uint64_t dlon = (((r >> 20u) & 0xFFFFFFFFULL) * 2000000ULL) >> 32u;
        uint64_t dalt = (((r >> 32u) & 0xFFFFFFFFULL) * 50000ULL) >> 32u;
        PgeoParticle16 pt;
        pt.lat_u7 = 377700000 + (int32_t)((int64_t)dlat - 1000000LL);
        pt.lon_u7 = -1224200000 + (int32_t)((int64_t)dlon - 1000000LL);
        pt.alt_cm = (int32_t)dalt;
        pt.obj_id = (uint16_t)(i + 1u);
        pt.t_epoch8 = 0u;
        pt.regime_flags = (uint8_t)PGEO_N3A_LIVE_OBJECT;
        if (pgeo_vault_insert(&g_adv_vault, &pt, NULL) != PGEO_OK) return false;
    }

    int32_t qlat = 377749000, qlon = -1224194000, qalt = 10000;
    uint64_t rad_cm = 500000ULL; /* 5 km */
    uint32_t hits[64];
    uint32_t got = pgeo_vault_radius_query(&g_adv_vault, qlat, qlon, qalt, rad_cm, hits, 64u);

    uint32_t brute = 0u;
    for (uint32_t i = 0u; i < 64u; ++i) {
        uint64_t d = pgeo_chordal_dist_cm(qlat, qlon, qalt,
                                          g_adv_vault.slots[i].lat_u7,
                                          g_adv_vault.slots[i].lon_u7,
                                          g_adv_vault.slots[i].alt_cm);
        if (d <= rad_cm) brute++;
    }
    if (got != brute) return false;
    if (g_adv_vault.vacuum_skips < 2000u) return false;

    uint32_t knn_slots[8];
    uint64_t knn_dists[8];
    uint32_t kn = pgeo_vault_knn_query(&g_adv_vault, qlat, qlon, qalt, 8u, knn_slots, knn_dists);
    if (kn != 8u) return false;
    for (uint32_t i = 1u; i < kn; ++i) {
        if (knn_dists[i] < knn_dists[i - 1u]) return false;
    }
    /* Verify k-NN 8th distance matches brute-force 8th smallest distance */
    uint32_t strictly_closer = 0u;
    for (uint32_t i = 0u; i < 64u; ++i) {
        uint64_t d = pgeo_chordal_dist_cm(qlat, qlon, qalt,
                                          g_adv_vault.slots[i].lat_u7,
                                          g_adv_vault.slots[i].lon_u7,
                                          g_adv_vault.slots[i].alt_cm);
        if (d < knn_dists[7]) strictly_closer++;
    }
    return strictly_closer < 8u;
}

static bool test_c2_antipodal_lb_epoch_wrap_zeck_and_rewind_tamper(void) {
    /* 1. Pole-to-pole & antipodal chordal lower-bound soundness (no false pruning) */
    uint64_t np_sp_dist = pgeo_chordal_dist_cm(900000000, 0, -1200000, -900000000, 0, -1200000);
    uint64_t np_sp_lb   = pgeo_octahedral_lb_cm(900000000, 0, -1200000, -900000000, 0, -1200000);
    if (np_sp_lb > np_sp_dist) return false;

    pgeo_vault_init(&g_adv_vault);
    PgeoParticle16 sp;
    sp.lat_u7 = -900000000; sp.lon_u7 = 0; sp.alt_cm = 0;
    sp.obj_id = 99u; sp.t_epoch8 = 0u; sp.regime_flags = (uint8_t)PGEO_N3A_LIVE_OBJECT;
    if (pgeo_vault_insert(&g_adv_vault, &sp, NULL) != PGEO_OK) return false;
    uint64_t exact_d = pgeo_chordal_dist_cm(900000000, 0, 0, -900000000, 0, 0);
    uint32_t hits = pgeo_vault_radius_query(&g_adv_vault, 900000000, 0, 0, exact_d, NULL, 0u);
    if (hits != 1u) return false;
    /* Second identical count query exercises L1 seal memoization */
    uint32_t hits_memo = pgeo_vault_radius_query(&g_adv_vault, 900000000, 0, 0, exact_d, NULL, 0u);
    if (hits_memo != 1u) return false;

    /* 2. HWM1 64-bit & Bus32 16-bit epoch wrap-around (UINT64_MAX -> 0, UINT16_MAX -> 0) */
    g_adv_vault.last_hwm_epoch = 0xFFFFFFFFFFFFFFFFULL;
    PgeoHwm1Frame64 req, resp;
    memset(&req, 0, sizeof(req));
    req.op = PGEO_OP_MDL; req.flags = PGEO_N3A_LIVE_OBJECT;
    req.arg0 = 129ULL; req.arg1 = 64ULL;
    pgeo_hwm1_seal(&req, PGEO_KIND_REQ, 0ULL, PGEO_DEFAULT_K0, PGEO_DEFAULT_K1);
    if (pgeo_vault_dispatch_hwm1(&g_adv_vault, &req, &resp, PGEO_DEFAULT_K0, PGEO_DEFAULT_K1) != PGEO_OK) {
        return false;
    }
    uint64_t cli_ep = 0xFFFFFFFFFFFFFFFFULL;
    if (!pgeo_hwm1_verify(&resp, PGEO_KIND_RESP, &cli_ep, PGEO_DEFAULT_K0, PGEO_DEFAULT_K1)) return false;
    if (cli_ep != 0ULL || g_adv_vault.last_hwm_epoch != 0ULL) return false;

    uint16_t srv_ep16 = 0xFFFFu, cli_ep16 = 0xFFFFu;
    PgeoBusFrame32 breq, bresp;
    memset(&breq, 0, sizeof(breq));
    breq.arg0 = 129ULL; breq.arg1 = 64ULL;
    pgeo_bus32_seal(&breq, PGEO_OP_MDL, (uint8_t)PGEO_N3A_LIVE_OBJECT, 0u, PGEO_DEFAULT_K0, PGEO_DEFAULT_K1);
    if (pgeo_vault_dispatch_bus32(&g_adv_vault, &breq, &bresp, &srv_ep16, PGEO_DEFAULT_K0, PGEO_DEFAULT_K1) != PGEO_OK) {
        return false;
    }
    if (!pgeo_bus32_verify(&bresp, &cli_ep16, PGEO_DEFAULT_K0, PGEO_DEFAULT_K1) || cli_ep16 != 0u) return false;

    /* 3. Zeckendorf UINT64_MAX overflow guard */
    uint8_t nb = 0u, cb = 0u;
    uint64_t zmax = pgeo_zeck_encode(0xFFFFFFFFFFFFFFFFULL, &nb);
    uint64_t zdec = pgeo_zeck_decode(zmax, &cb);
    if (nb == 0u || cb != nb || zdec != 10610209857721ULL) return false;

    /* 4. Geofence inverted altitude rejection & deterministic MAC with dirty unused vertices */
    PgeoGeofence64 bad_g;
    memset(&bad_g, 0, sizeof(bad_g));
    bad_g.nverts = 3u;
    bad_g.min_alt_cm = 5000;
    bad_g.max_alt_cm = 1000;
    if (pgeo_vault_add_geofence(&g_adv_vault, &bad_g, NULL) != PGEO_ERR_RANGE) return false;

    PgeoGeofence64 g_clean, g_dirty;
    memset(&g_clean, 0, sizeof(g_clean));
    g_clean.v_lat[0] = 0; g_clean.v_lon[0] = 0;
    g_clean.v_lat[1] = 0; g_clean.v_lon[1] = 1000000;
    g_clean.v_lat[2] = 1000000; g_clean.v_lon[2] = 0;
    g_clean.min_alt_cm = 0; g_clean.max_alt_cm = 1000; g_clean.nverts = 3u; g_clean.fence_id = 5u;
    g_dirty = g_clean;
    g_dirty.v_lat[4] = 1234567; g_dirty.v_lon[5] = -7654321;
    uint32_t fi0 = 0u, fi1 = 0u;
    if (pgeo_vault_add_geofence(&g_adv_vault, &g_clean, &fi0) != PGEO_OK) return false;
    if (pgeo_vault_add_geofence(&g_adv_vault, &g_dirty, &fi1) != PGEO_OK) return false;
    if (g_adv_vault.fences[fi0].mac32 != g_adv_vault.fences[fi1].mac32) return false;

    /* 5. Rewind fail-closed on tampered l1_seal BEFORE any state mutation */
    uint64_t orig_seal = g_adv_vault.l1_seal;
    uint32_t orig_wal  = g_adv_vault.wal_depth;
    g_adv_vault.l1_seal ^= 1ULL;
    int trc = pgeo_vault_rewind(&g_adv_vault, 1u);
    g_adv_vault.l1_seal = orig_seal;
    if (trc != PGEO_ERR_HWM1_AUTH || g_adv_vault.wal_depth != orig_wal) return false;
    return pgeo_vault_rewind(&g_adv_vault, 1u) == PGEO_OK;
}

int main(void) {
    check_gate("pass_h_128_128_tamper_catch", test_pass_h_128_tamper());
    check_gate("hwm1_512_and_bus32_256_tamper_and_replay", test_hwm1_512_and_bus32_256_tamper());
    check_gate("chan_hilbert_3shift_seam_and_bijection", test_chan_hilbert_seam_and_bijection());
    check_gate("poles_antimeridian_and_geofence_mac_tamper_64_64", test_poles_antimeridian_and_geofence_mac_tamper());
    check_gate("tile_tbl_1byte_hwm1_state_and_swar_gating", test_tile_tbl_1byte_hwm1_state_and_swar());
    check_gate("barrett_zero_div_exactness", test_barrett_zero_div_exactness());
    check_gate("zero_lut_zeckendorf_and_zigzag", test_zeckendorf_and_zigzag());
    check_gate("n5_rewind_digest_zero_and_wal_overflow_safety", test_n5_rewind_and_wal_overflow_safety());
    check_gate("hutter_2x_mdl_64_64_dummy_reject", test_hutter_2x_mdl_64_dummy());
    check_gate("radius_and_knn_exact_recall_and_vacuum_skip", test_radius_and_knn_exact_recall());
    check_gate("c2_antipodal_lb_epoch_wrap_zeck_rewind_tamper", test_c2_antipodal_lb_epoch_wrap_zeck_and_rewind_tamper());

    uint64_t parity = pgeo_parity_digest(1024u);
    printf("adversarial_summary passed=%d failed=%d parity=0x%016llx\n%s\n",
           g_pass, g_fail, (unsigned long long)parity, g_fail == 0 ? "PASS" : "FAIL");
    return g_fail == 0 ? 0 : 1;
}
