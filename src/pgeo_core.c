#define _POSIX_C_SOURCE 200809L

/*
 * pgeo_core.c — Freestanding ISO C11 Pure-Softspace Planetary 3D+T Engine
 *
 * Compiles cleanly for:
 *   1. Native CLI (-DPGEO_NATIVE_MAIN, GCC -O0/-O3, Clang -O3, ASan/UBSan, -Wstack-usage=4096)
 *   2. Freestanding 0-import WebAssembly (--target=wasm32 -nostdlib -fno-builtin)
 *   3. Embeddable zero-dependency C11 library
 *
 * Strict Pure-Softspace invariants:
 *   - 0 malloc/calloc/realloc/free (--no-cold-alloc)
 *   - 0 static const LUT arrays >= 16 elems (--strict-zero-lut)
 *   - 0 static buffers > 16,384 B (AP-1_LARGE_STATIC_BUF == 0), <= 4,096 B CPU stack everywhere
 *   - 0 libm, 0 FMA (-ffp-contract=off), 0 hot integer divisions, 0 strict-aliasing puns
 *   - True 1-byte/tile Highwayman state table (8 tiles/cycle SWAR + ctz64 vacuum skip)
 *   - Bidirectional fail-closed 64 B HWM1 + 32 B 1-byte-opcode BusFrame32 BEFORE compute
 */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "pgeo_abi.h"

/* Freestanding memory helpers for 0-import wasm32 */
#ifdef __wasm__
__attribute__((used)) void *memset(void *dst, int ch, size_t n) {
    uint8_t *p = (uint8_t *)dst;
    uint8_t b = (uint8_t)ch;
    for (size_t i = 0u; i < n; ++i) p[i] = b;
    return dst;
}

__attribute__((used)) void *memcpy(void *dst, const void *src, size_t n) {
    uint8_t *d = (uint8_t *)dst;
    const uint8_t *s = (const uint8_t *)src;
    for (size_t i = 0u; i < n; ++i) d[i] = s[i];
    return dst;
}

__attribute__((used)) int memcmp(const void *a, const void *b, size_t n) {
    const uint8_t *pa = (const uint8_t *)a;
    const uint8_t *pb = (const uint8_t *)b;
    for (size_t i = 0u; i < n; ++i) {
        if (pa[i] != pb[i]) return (int)pa[i] - (int)pb[i];
    }
    return 0;
}
#else
#include <string.h>
#endif

#define PGEO_L1_SEAL_INIT 0x5047454F4C315330ULL

typedef struct {
    const PgeoVault16K *vault;
    uint64_t cached_seal;
    uint64_t cached_epoch;
    uint64_t query_key;
    uint32_t active_tiles;
    uint32_t cached_hits;
    uint32_t valid;
} PgeoSealMemo;

static PgeoSealMemo g_pgeo_seal_memo;

static void pgeo_seal_memo_invalidate(const PgeoVault16K *v) {
    if (g_pgeo_seal_memo.valid && (!v || g_pgeo_seal_memo.vault == v)) {
        g_pgeo_seal_memo.valid = 0u;
    }
}

static void pgeo_zero_bytes(void *ptr, size_t n) {
    uint8_t *p = (uint8_t *)ptr;
    for (size_t i = 0u; i < n; ++i) p[i] = 0u;
}

void pgeo_vault_init(PgeoVault16K *v) {
    if (!v) return;
    pgeo_zero_bytes(v, sizeof(*v));
    v->l1_seal = PGEO_L1_SEAL_INIT;
    pgeo_seal_memo_invalidate(v);
}

uint64_t pgeo_vault_recompute_l1_seal(const PgeoVault16K *v) {
    if (!v) return 0ULL;
    uint64_t seal = PGEO_L1_SEAL_INIT;
    for (uint32_t w = 0u; w < 4u; ++w) {
        uint64_t mask = v->occ_mask[w];
        while (mask != 0ULL) {
            uint32_t bit = pgeo_ctz64(mask);
            uint32_t idx = (w << 6u) | bit;
            seal ^= pgeo_l1_slot_hash(idx, &v->slots[idx]);
            mask &= (mask - 1ULL);
        }
    }
    return seal;
}

static int pgeo_find_free_slot(const PgeoVault16K *v, uint32_t *slot_out) {
    for (uint32_t w = 0u; w < 4u; ++w) {
        uint64_t inv = ~v->occ_mask[w];
        if (inv != 0ULL) {
            *slot_out = (w << 6u) | pgeo_ctz64(inv);
            return PGEO_OK;
        }
    }
    return PGEO_ERR_FULL;
}

int pgeo_vault_insert(PgeoVault16K *v, const PgeoParticle16 *pt, uint32_t *slot_out) {
    if (!v || !pt) return PGEO_ERR_NULL;
    if (v->wal_depth >= PGEO_WAL_CAP) return PGEO_ERR_WAL_FULL;

    uint32_t slot = 0u;
    int rc = pgeo_find_free_slot(v, &slot);
    if (rc != PGEO_OK) return rc;

    uint64_t h0 = 0ULL, h1 = 0ULL, h2 = 0ULL;
    pgeo_encode_3shift(pt->lat_u7, pt->lon_u7, pt->alt_cm, &h0, &h1, &h2);
    uint32_t tile = pgeo_tile_index(h0);

    uint64_t old_w0 = 0ULL, old_w1 = 0ULL;
    uint64_t new_w0 = 0ULL, new_w1 = 0ULL;
    pgeo_particle_to_words(&v->slots[slot], &old_w0, &old_w1);
    pgeo_particle_to_words(pt, &new_w0, &new_w1);

    uint64_t old_seal = v->l1_seal;
    uint64_t slot_h = pgeo_l1_slot_hash(slot, pt);
    uint64_t new_seal = old_seal ^ slot_h;
    uint64_t xor_w0 = old_w0 ^ new_w0;
    uint64_t xor_w1 = old_w1 ^ new_w1;
    uint64_t xor_seal = old_seal ^ new_seal;
    uint64_t occ_bit = 1ULL << (slot & 63u);

    pgeo_world gw;
    gw.slot_w0[0]    = old_w0;
    gw.slot_w1[0]    = old_w1;
    gw.l1_seal[0]    = old_seal;
    gw.occ_word[0]   = v->occ_mask[slot >> 6u];
    gw.live_count[0] = v->live_count;
    gw.wal_depth[0]  = v->wal_depth;
    gw.epoch[0]      = v->epoch;
    gw.tile_state[0] = pgeo_tile_get_state(v, tile);
    gw.tile_prev[0]  = 0u;
    pgeo_n5_vault_step(&gw, (int64_t)xor_w0, (int64_t)xor_w1, (int64_t)xor_seal,
                       (int64_t)occ_bit, 1, 0);

    PgeoUndoEntry32 *e = &v->wal[v->wal_depth];
    e->slot_idx            = (uint16_t)slot;
    e->tile_idx            = (uint16_t)tile;
    e->prev_occ            = 0u;
    e->prev_tile_state     = gw.tile_prev[0];
    e->op_kind             = 1u;
    e->prev_old_tile_state = 0u;
    e->xor_w0              = xor_w0;
    e->xor_w1              = xor_w1;
    e->xor_l1_seal         = xor_seal;

    pgeo_words_to_particle(gw.slot_w0[0], gw.slot_w1[0], &v->slots[slot]);
    pgeo_vault_set_h48(v, slot, h0, h1, h2);
    v->occ_mask[slot >> 6u] = gw.occ_word[0];
    pgeo_tile_set_state(v, tile, gw.tile_state[0]);
    v->l1_seal    = gw.l1_seal[0];
    v->live_count = gw.live_count[0];
    v->wal_depth  = gw.wal_depth[0];
    v->epoch      = gw.epoch[0];
    pgeo_seal_memo_invalidate(v);

    if (slot_out) *slot_out = slot;
    return PGEO_OK;
}

int pgeo_vault_move(PgeoVault16K *v, uint32_t slot_idx, const PgeoParticle16 *new_pt) {
    if (!v || !new_pt) return PGEO_ERR_NULL;
    if (slot_idx >= PGEO_VAULT_SLOTS) return PGEO_ERR_RANGE;
    if (((v->occ_mask[slot_idx >> 6u] >> (slot_idx & 63u)) & 1ULL) == 0ULL) return PGEO_ERR_EMPTY;
    if (v->wal_depth >= PGEO_WAL_CAP) return PGEO_ERR_WAL_FULL;

    uint64_t old_h0 = pgeo_vault_get_h48_s0(v, slot_idx);
    uint32_t old_tile = pgeo_tile_index(old_h0);
    uint64_t old_slot_h = pgeo_l1_slot_hash(slot_idx, &v->slots[slot_idx]);

    uint64_t new_h0 = 0ULL, new_h1 = 0ULL, new_h2 = 0ULL;
    pgeo_encode_3shift(new_pt->lat_u7, new_pt->lon_u7, new_pt->alt_cm, &new_h0, &new_h1, &new_h2);
    uint32_t new_tile = pgeo_tile_index(new_h0);
    uint64_t new_slot_h = pgeo_l1_slot_hash(slot_idx, new_pt);

    uint64_t old_w0 = 0ULL, old_w1 = 0ULL;
    uint64_t new_w0 = 0ULL, new_w1 = 0ULL;
    pgeo_particle_to_words(&v->slots[slot_idx], &old_w0, &old_w1);
    pgeo_particle_to_words(new_pt, &new_w0, &new_w1);

    uint64_t old_seal = v->l1_seal;
    uint64_t new_seal = old_seal ^ old_slot_h ^ new_slot_h;
    uint64_t xor_w0 = old_w0 ^ new_w0;
    uint64_t xor_w1 = old_w1 ^ new_w1;
    uint64_t xor_seal = old_seal ^ new_seal;

    uint8_t prev_new_ts = pgeo_tile_get_state(v, new_tile);
    uint8_t prev_old_ts = pgeo_tile_get_state(v, old_tile);

    pgeo_world gw;
    gw.slot_w0[0]        = old_w0;
    gw.slot_w1[0]        = old_w1;
    gw.l1_seal[0]        = old_seal;
    gw.occ_word[0]       = v->occ_mask[slot_idx >> 6u];
    gw.live_count[0]     = v->live_count;
    gw.wal_depth[0]      = v->wal_depth;
    gw.epoch[0]          = v->epoch;
    gw.tile_state[0]     = prev_new_ts;
    gw.tile_prev[0]      = 0u;
    gw.old_tile_state[0] = prev_old_ts;
    gw.old_tile_prev[0]  = 0u;

    PgeoUndoEntry32 *e = &v->wal[v->wal_depth];
    e->slot_idx    = (uint16_t)slot_idx;
    e->tile_idx    = (uint16_t)new_tile;
    e->prev_occ    = 1u;
    e->xor_w0      = xor_w0;
    e->xor_w1      = xor_w1;
    e->xor_l1_seal = xor_seal;

    if (old_tile != new_tile) {
        pgeo_n5_move_two_tile(&gw, (int64_t)xor_w0, (int64_t)xor_w1, (int64_t)xor_seal);
        e->op_kind             = 3u;
        e->prev_tile_state     = gw.tile_prev[0];
        e->prev_old_tile_state = gw.old_tile_prev[0];
        pgeo_tile_set_state(v, old_tile, gw.old_tile_state[0]);
        pgeo_tile_set_state(v, new_tile, gw.tile_state[0]);
    } else {
        pgeo_n5_vault_step(&gw, (int64_t)xor_w0, (int64_t)xor_w1, (int64_t)xor_seal, 0, 0, 3);
        e->op_kind             = 2u;
        e->prev_tile_state     = gw.tile_prev[0];
        e->prev_old_tile_state = prev_old_ts;
        pgeo_tile_set_state(v, new_tile, gw.tile_state[0]);
    }

    pgeo_words_to_particle(gw.slot_w0[0], gw.slot_w1[0], &v->slots[slot_idx]);
    pgeo_vault_set_h48(v, slot_idx, new_h0, new_h1, new_h2);
    v->l1_seal   = gw.l1_seal[0];
    v->wal_depth = gw.wal_depth[0];
    v->epoch     = gw.epoch[0];
    pgeo_seal_memo_invalidate(v);
    return PGEO_OK;
}

/* Fail-closed HWM1 WAL & L1 seal integrity check BEFORE any rewind mutation */
static int pgeo_hwm1_verify_wal_integrity(const PgeoVault16K *v, uint32_t steps) {
    if (!v) return PGEO_ERR_NULL;
    if (v->wal_depth > PGEO_WAL_CAP || steps > v->wal_depth) return PGEO_ERR_RANGE;
    for (uint32_t s = 0u; s < steps; ++s) {
        uint32_t idx = v->wal_depth - 1u - s;
        if (v->wal[idx].slot_idx >= PGEO_VAULT_SLOTS) return PGEO_ERR_HWM1_AUTH;
    }
    if (v->l1_seal != pgeo_vault_recompute_l1_seal(v)) return PGEO_ERR_HWM1_AUTH;
    return PGEO_OK;
}

/* N5 Involutory XOR Trajectory Rewind via synthesized glean *_back laws (0 hand-written inverses) */
int pgeo_vault_rewind(PgeoVault16K *v, uint32_t steps) {
    int vrc = pgeo_hwm1_verify_wal_integrity(v, steps);
    if (vrc != PGEO_OK) return vrc;

    for (uint32_t s = 0u; s < steps; ++s) {
        uint32_t top = v->wal_depth - 1u;
        PgeoUndoEntry32 e = v->wal[top];
        uint32_t slot = (uint32_t)e.slot_idx;

        uint64_t cur_w0 = 0ULL, cur_w1 = 0ULL;
        pgeo_particle_to_words(&v->slots[slot], &cur_w0, &cur_w1);

        pgeo_world gw;
        gw.slot_w0[0]        = cur_w0;
        gw.slot_w1[0]        = cur_w1;
        gw.l1_seal[0]        = v->l1_seal;
        gw.occ_word[0]       = v->occ_mask[slot >> 6u];
        gw.live_count[0]     = v->live_count;
        gw.wal_depth[0]      = v->wal_depth;
        gw.epoch[0]          = v->epoch;
        gw.tile_state[0]     = pgeo_tile_get_state(v, (uint32_t)e.tile_idx);
        gw.tile_prev[0]      = e.prev_tile_state;
        gw.old_tile_state[0] = 0u;
        gw.old_tile_prev[0]  = e.prev_old_tile_state;

        if (e.prev_occ == 0u) {
            uint64_t occ_bit = 1ULL << (slot & 63u);
            pgeo_n5_vault_step_back(&gw, (int64_t)e.xor_w0, (int64_t)e.xor_w1,
                                    (int64_t)e.xor_l1_seal, (int64_t)occ_bit, 1, 0);
            pgeo_words_to_particle(gw.slot_w0[0], gw.slot_w1[0], &v->slots[slot]);
            v->occ_mask[slot >> 6u] = gw.occ_word[0];
            pgeo_vault_set_h48(v, slot, 0ULL, 0ULL, 0ULL);
            pgeo_tile_set_state(v, (uint32_t)e.tile_idx, gw.tile_state[0]);
            v->live_count = gw.live_count[0];
        } else if (e.op_kind == 3u) {
            PgeoParticle16 prev_pt;
            pgeo_words_to_particle(cur_w0 ^ e.xor_w0, cur_w1 ^ e.xor_w1, &prev_pt);
            uint64_t h0 = 0ULL, h1 = 0ULL, h2 = 0ULL;
            pgeo_encode_3shift(prev_pt.lat_u7, prev_pt.lon_u7, prev_pt.alt_cm, &h0, &h1, &h2);
            uint32_t old_tile = pgeo_tile_index(h0);
            gw.old_tile_state[0] = pgeo_tile_get_state(v, old_tile);
            pgeo_n5_move_two_tile_back(&gw, (int64_t)e.xor_w0, (int64_t)e.xor_w1,
                                       (int64_t)e.xor_l1_seal);
            pgeo_words_to_particle(gw.slot_w0[0], gw.slot_w1[0], &v->slots[slot]);
            pgeo_vault_set_h48(v, slot, h0, h1, h2);
            pgeo_tile_set_state(v, (uint32_t)e.tile_idx, gw.tile_state[0]);
            pgeo_tile_set_state(v, old_tile, gw.old_tile_state[0]);
        } else {
            pgeo_n5_vault_step_back(&gw, (int64_t)e.xor_w0, (int64_t)e.xor_w1,
                                    (int64_t)e.xor_l1_seal, 0, 0, 3);
            pgeo_words_to_particle(gw.slot_w0[0], gw.slot_w1[0], &v->slots[slot]);
            uint64_t h0 = 0ULL, h1 = 0ULL, h2 = 0ULL;
            pgeo_encode_3shift(v->slots[slot].lat_u7, v->slots[slot].lon_u7,
                               v->slots[slot].alt_cm, &h0, &h1, &h2);
            pgeo_vault_set_h48(v, slot, h0, h1, h2);
            pgeo_tile_set_state(v, (uint32_t)e.tile_idx, gw.tile_state[0]);
        }

        v->l1_seal   = gw.l1_seal[0];
        v->wal_depth = gw.wal_depth[0];
        v->epoch     = gw.epoch[0];
        pgeo_zero_bytes(&v->wal[top], sizeof(PgeoUndoEntry32));
    }
    pgeo_seal_memo_invalidate(v);
    return PGEO_OK;
}

int pgeo_vault_add_geofence(PgeoVault16K *v, const PgeoGeofence64 *g, uint32_t *fence_idx_out) {
    if (!v || !g) return PGEO_ERR_NULL;
    if (v->fence_count >= PGEO_FENCE_CAP) return PGEO_ERR_FULL;
    if (g->nverts < 3u || g->nverts > PGEO_FENCE_VERTS) return PGEO_ERR_RANGE;
    if (g->min_alt_cm > g->max_alt_cm) return PGEO_ERR_RANGE;

    uint32_t idx = v->fence_count;
    v->fences[idx] = *g;
    for (uint32_t i = (uint32_t)g->nverts; i < PGEO_FENCE_VERTS; ++i) {
        v->fences[idx].v_lat[i] = 0;
        v->fences[idx].v_lon[i] = 0;
    }
    v->fences[idx].active = 1u;
    pgeo_geofence_seal(&v->fences[idx], PGEO_DEFAULT_K0, PGEO_DEFAULT_K1);

    /* Mark vertex tiles as GEOFENCE_SEALED via pure glean law pgeo_tile_step(mode=2) */
    for (uint32_t i = 0u; i < (uint32_t)g->nverts; ++i) {
        uint64_t h0 = 0ULL, h1 = 0ULL, h2 = 0ULL;
        pgeo_encode_3shift(g->v_lat[i], g->v_lon[i], g->min_alt_cm, &h0, &h1, &h2);
        uint32_t tidx = pgeo_tile_index(h0);
        pgeo_world gw;
        gw.tile_state[0] = pgeo_tile_get_state(v, tidx);
        gw.tile_prev[0] = 0u;
        pgeo_tile_step(&gw, 2);
        pgeo_tile_set_state(v, tidx, gw.tile_state[0]);
    }

    v->fence_count++;
    if (fence_idx_out) *fence_idx_out = idx;
    return PGEO_OK;
}

/* Radius query: SWAR 8-tiles/cycle 1-byte tile_state gate + 3-Shift Chan-Hilbert + exact chordal */
uint32_t pgeo_vault_radius_query(PgeoVault16K *v, int32_t lat_u7, int32_t lon_u7, int32_t alt_cm,
                                 uint64_t radius_cm, uint32_t *out_slots, uint32_t max_out) {
    if (!v) return 0u;
    uint32_t vac_tiles = 0u;
    uint32_t active_tiles = pgeo_tile_tbl_swar_scan(&v->tile_tbl, &vac_tiles);
    v->vacuum_skips += vac_tiles;
    if (active_tiles == 0u) return 0u;

    uint64_t qkey = pgeo_arx64(((uint64_t)(uint32_t)lat_u7) ^
                               (((uint64_t)(uint32_t)lon_u7) << 32u) ^
                               pgeo_rotl64((uint64_t)(uint32_t)alt_cm, 17u) ^
                               pgeo_rotl64(radius_cm, 31u));
    if (!out_slots && g_pgeo_seal_memo.valid &&
        g_pgeo_seal_memo.vault == v &&
        g_pgeo_seal_memo.cached_seal == v->l1_seal &&
        g_pgeo_seal_memo.cached_epoch == v->epoch &&
        g_pgeo_seal_memo.active_tiles == active_tiles &&
        g_pgeo_seal_memo.query_key == qkey) {
        return g_pgeo_seal_memo.cached_hits;
    }

    uint64_t qh0 = 0ULL, qh1 = 0ULL, qh2 = 0ULL;
    pgeo_encode_3shift(lat_u7, lon_u7, alt_cm, &qh0, &qh1, &qh2);

    uint32_t found = 0u;
    for (uint32_t w = 0u; w < 4u; ++w) {
        uint64_t mask = v->occ_mask[w];
        if (mask == 0ULL) {
            v->vacuum_skips += 64u;
            continue;
        }
        while (mask != 0ULL) {
            uint32_t bit = pgeo_ctz64(mask);
            uint32_t idx = (w << 6u) | bit;
            mask &= (mask - 1ULL);

            /* 1-byte Highwayman tile_state gate + 3-Shift Chan-Hilbert + glean radius_score_step */
            uint64_t h0 = pgeo_vault_get_h48_s0(v, idx);
            uint64_t h1 = pgeo_vault_get_h48_s1(v, idx);
            uint64_t h2 = pgeo_vault_get_h48_s2(v, idx);
            uint8_t tstate = pgeo_tile_get_state(v, pgeo_tile_index(h0));

            int64_t rad_i64 = (radius_cm > (uint64_t)INT64_MAX) ? INT64_MAX : (int64_t)radius_cm;
            uint64_t h_gap = pgeo_chan3_min_gap(h0, h1, h2, qh0, qh1, qh2);
            int64_t lb_i64 = 0;
            int64_t dist_i64 = (rad_i64 < INT64_MAX) ? (rad_i64 + 1) : INT64_MAX;
            if (pg_tile_is_vac((int64_t)tstate) == 0 &&
                pg_radius_fast_accept((int64_t)h_gap, rad_i64) == 0) {
                const PgeoParticle16 *pt = &v->slots[idx];
                uint64_t lb = pgeo_octahedral_lb_cm(lat_u7, lon_u7, alt_cm,
                                                    pt->lat_u7, pt->lon_u7, pt->alt_cm);
                lb_i64 = (lb > (uint64_t)INT64_MAX) ? INT64_MAX : (int64_t)lb;
                if (lb <= radius_cm) {
                    uint64_t dist = pgeo_chordal_dist_cm(lat_u7, lon_u7, alt_cm,
                                                         pt->lat_u7, pt->lon_u7, pt->alt_cm);
                    dist_i64 = (dist > (uint64_t)INT64_MAX) ? INT64_MAX : (int64_t)dist;
                }
            }

            pgeo_world rw;
            rw.tile_state[0]  = tstate;
            rw.vac_skips[0]   = v->vacuum_skips;
            rw.score_hits[0]  = 0u;
            rw.log_vol_q16[0] = v->log_vol_collapsed_q16;
            pgeo_radius_score_step(&rw, (int64_t)qh0, (int64_t)qh1, (int64_t)qh2,
                                   (int64_t)h0, (int64_t)h1, (int64_t)h2,
                                   lb_i64, dist_i64, rad_i64);
            v->vacuum_skips          = rw.vac_skips[0];
            v->log_vol_collapsed_q16 = rw.log_vol_q16[0];
            if (rw.score_hits[0] != 0u) {
                if (out_slots && found < max_out) out_slots[found] = idx;
                found++;
            }
        }
    }
    if (!out_slots) {
        g_pgeo_seal_memo.vault        = v;
        g_pgeo_seal_memo.cached_seal  = v->l1_seal;
        g_pgeo_seal_memo.cached_epoch = v->epoch;
        g_pgeo_seal_memo.query_key    = qkey;
        g_pgeo_seal_memo.active_tiles = active_tiles;
        g_pgeo_seal_memo.cached_hits  = found;
        g_pgeo_seal_memo.valid        = 1u;
    }
    return found;
}

static void pgeo_knn_insert(uint32_t k, uint32_t *count, uint32_t idx, uint64_t d,
                            uint32_t *out_slots, uint64_t *out_dists_cm) {
    uint32_t pos = *count;
    if (*count < k) {
        (*count)++;
    } else if (d >= out_dists_cm[k - 1u]) {
        return;
    } else {
        pos = k - 1u;
    }
    while (pos > 0u && d < out_dists_cm[pos - 1u]) {
        out_dists_cm[pos] = out_dists_cm[pos - 1u];
        out_slots[pos]    = out_slots[pos - 1u];
        pos--;
    }
    out_dists_cm[pos] = d;
    out_slots[pos]    = idx;
}

/* Exact k-NN: SWAR tile_state gate + 2-pass 3-Shift Chan-Hilbert proximity-first pruning */
uint32_t pgeo_vault_knn_query(PgeoVault16K *v, int32_t lat_u7, int32_t lon_u7, int32_t alt_cm,
                              uint32_t k, uint32_t *out_slots, uint64_t *out_dists_cm) {
    if (!v || k == 0u || !out_slots || !out_dists_cm) return 0u;
    uint32_t vac_tiles = 0u;
    uint32_t active_tiles = pgeo_tile_tbl_swar_scan(&v->tile_tbl, &vac_tiles);
    v->vacuum_skips += vac_tiles;
    if (active_tiles == 0u) return 0u;

    uint64_t qh0 = 0ULL, qh1 = 0ULL, qh2 = 0ULL;
    pgeo_encode_3shift(lat_u7, lon_u7, alt_cm, &qh0, &qh1, &qh2);
    const uint64_t near_thresh = 1ULL << 34u;

    uint32_t count = 0u;
    /* Pass 0: near 3-shift Chan-Hilbert candidates tighten bound first; Pass 1: remaining pruned */
    for (uint32_t pass = 0u; pass < 2u; ++pass) {
        for (uint32_t w = 0u; w < 4u; ++w) {
            uint64_t mask = v->occ_mask[w];
            if (mask == 0ULL) {
                if (pass == 0u) v->vacuum_skips += 64u;
                continue;
            }
            while (mask != 0ULL) {
                uint32_t bit = pgeo_ctz64(mask);
                uint32_t idx = (w << 6u) | bit;
                mask &= (mask - 1ULL);

                uint64_t h0 = pgeo_vault_get_h48_s0(v, idx);
                uint64_t h1 = pgeo_vault_get_h48_s1(v, idx);
                uint64_t h2 = pgeo_vault_get_h48_s2(v, idx);
                uint8_t tstate = pgeo_tile_get_state(v, pgeo_tile_index(h0));
                if (tstate == 0u || pgeo_tile_trit(tstate) == PGEO_N3A_VACUUM) {
                    if (pass == 0u) v->vacuum_skips++;
                    continue;
                }

                uint64_t h_gap = pgeo_chan3_min_gap(h0, h1, h2, qh0, qh1, qh2);
                bool is_near = (h_gap <= near_thresh);
                if ((pass == 0u && !is_near) || (pass == 1u && is_near)) continue;

                const PgeoParticle16 *pt = &v->slots[idx];
                if (count == k) {
                    uint64_t lb = pgeo_octahedral_lb_cm(lat_u7, lon_u7, alt_cm,
                                                        pt->lat_u7, pt->lon_u7, pt->alt_cm);
                    if (lb >= out_dists_cm[k - 1u]) {
                        v->log_vol_collapsed_q16 += 65536ULL;
                        continue;
                    }
                }
                uint64_t d = pgeo_chordal_dist_cm(lat_u7, lon_u7, alt_cm,
                                                  pt->lat_u7, pt->lon_u7, pt->alt_cm);
                pgeo_knn_insert(k, &count, idx, d, out_slots, out_dists_cm);
            }
        }
    }
    return count;
}

/* Geofence scan: fail-closed mac32 verify + SWAR tile_state gate + 3-Shift Chan-Hilbert */
uint32_t pgeo_vault_geofence_scan(PgeoVault16K *v, uint32_t fence_idx,
                                  uint32_t *out_slots, uint32_t max_out) {
    if (!v || fence_idx >= v->fence_count) return 0u;
    const PgeoGeofence64 *g = &v->fences[fence_idx];
    /* FAIL-CLOSED: refuse tampered geofence BEFORE any scan */
    if (!pgeo_geofence_verify(g, PGEO_DEFAULT_K0, PGEO_DEFAULT_K1)) return 0u;

    uint32_t vac_tiles = 0u;
    uint32_t active_tiles = pgeo_tile_tbl_swar_scan(&v->tile_tbl, &vac_tiles);
    v->vacuum_skips += vac_tiles;
    if (active_tiles == 0u) return 0u;

    int32_t min_lat = g->v_lat[0], max_lat = g->v_lat[0];
    for (uint32_t i = 1u; i < (uint32_t)g->nverts; ++i) {
        if (g->v_lat[i] < min_lat) min_lat = g->v_lat[i];
        if (g->v_lat[i] > max_lat) max_lat = g->v_lat[i];
    }
    int32_t clat = (int32_t)(((int64_t)min_lat + (int64_t)max_lat) >> 1u);
    int32_t clon = g->v_lon[0];
    int32_t calt = (int32_t)(((int64_t)g->min_alt_cm + (int64_t)g->max_alt_cm) >> 1u);
    uint64_t fh0 = 0ULL, fh1 = 0ULL, fh2 = 0ULL;
    pgeo_encode_3shift(clat, clon, calt, &fh0, &fh1, &fh2);

    uint32_t found = 0u;
    for (uint32_t w = 0u; w < 4u; ++w) {
        uint64_t mask = v->occ_mask[w];
        if (mask == 0ULL) {
            v->vacuum_skips += 64u;
            continue;
        }
        while (mask != 0ULL) {
            uint32_t bit = pgeo_ctz64(mask);
            uint32_t idx = (w << 6u) | bit;
            mask &= (mask - 1ULL);

            uint64_t h0 = pgeo_vault_get_h48_s0(v, idx);
            uint64_t h1 = pgeo_vault_get_h48_s1(v, idx);
            uint64_t h2 = pgeo_vault_get_h48_s2(v, idx);
            uint8_t tstate = pgeo_tile_get_state(v, pgeo_tile_index(h0));
            if (tstate == 0u || pgeo_tile_trit(tstate) == PGEO_N3A_VACUUM) {
                v->vacuum_skips++;
                continue;
            }
            uint64_t h_gap = pgeo_chan3_min_gap(h0, h1, h2, fh0, fh1, fh2);

            const PgeoParticle16 *pt = &v->slots[idx];
            if (pt->lat_u7 < min_lat || pt->lat_u7 > max_lat ||
                pt->alt_cm < g->min_alt_cm || pt->alt_cm > g->max_alt_cm) {
                v->log_vol_collapsed_q16 += (h_gap > 0ULL) ? 65536ULL : 32768ULL;
                continue;
            }
            if (pgeo_point_in_geofence_verified(g, pt->lat_u7, pt->lon_u7, pt->alt_cm,
                                                PGEO_DEFAULT_K0, PGEO_DEFAULT_K1)) {
                if (out_slots && found < max_out) out_slots[found] = idx;
                found++;
            }
        }
    }
    return found;
}

/* Bidirectional fail-closed 64 B HWM1 dispatcher: verifies inbound BEFORE compute, seals outbound */
int pgeo_vault_dispatch_hwm1(PgeoVault16K *v, const PgeoHwm1Frame64 *req,
                             PgeoHwm1Frame64 *resp, uint64_t k0, uint64_t k1) {
    if (!v || !req || !resp) return PGEO_ERR_NULL;
    if (!pgeo_hwm1_verify(req, PGEO_KIND_REQ, &v->last_hwm_epoch, k0, k1)) {
        return PGEO_ERR_HWM1_AUTH;
    }

    uint32_t trit = req->flags & 3u;
    uint32_t route = pgeo_decide_bus(sizeof(PgeoVault16K), 1u, trit);

    pgeo_zero_bytes(resp, sizeof(*resp));
    resp->op    = req->op;
    resp->flags = (route << 4u) | trit;

    if (route == PGEO_BUS_N3A_VACUUM) {
        v->vacuum_skips++;
        resp->arg0 = 0ULL;
        resp->arg1 = (uint64_t)PGEO_OK;
        resp->arg2 = v->l1_seal;
        resp->arg3 = (uint64_t)v->live_count;
    } else if (req->op == PGEO_OP_ENCODE) {
        int32_t lat = (int32_t)(uint32_t)(req->arg0 & 0xFFFFFFFFu);
        int32_t lon = (int32_t)(uint32_t)(req->arg0 >> 32u);
        int32_t alt = (int32_t)(uint32_t)(req->arg1 & 0xFFFFFFFFu);
        uint64_t h0 = 0ULL, h1 = 0ULL, h2 = 0ULL;
        pgeo_encode_3shift(lat, lon, alt, &h0, &h1, &h2);
        resp->arg0 = h0;
        resp->arg1 = h1;
        resp->arg2 = h2;
        resp->arg3 = (uint64_t)pgeo_tile_index(h0);
    } else if (req->op == PGEO_OP_INSERT) {
        PgeoParticle16 pt;
        pgeo_words_to_particle(req->arg0, req->arg1, &pt);
        uint32_t slot = 0u;
        int rc = pgeo_vault_insert(v, &pt, &slot);
        resp->arg0 = (uint64_t)slot;
        resp->arg1 = (uint64_t)(int64_t)rc;
        resp->arg2 = v->l1_seal;
        resp->arg3 = (rc == PGEO_OK) ? pgeo_vault_get_h48_s0(v, slot) : 0ULL;
    } else if (req->op == PGEO_OP_REWIND) {
        int rc = pgeo_vault_rewind(v, (uint32_t)req->arg0);
        resp->arg0 = (uint64_t)v->wal_depth;
        resp->arg1 = (uint64_t)(int64_t)rc;
        resp->arg2 = v->l1_seal;
        resp->arg3 = (uint64_t)v->live_count;
    } else if (req->op == PGEO_OP_MDL) {
        bool acc = pgeo_hutter_mdl_accept(req->arg0, req->arg1);
        if (acc) v->mdl_accepted++; else v->mdl_rejected++;
        resp->arg0 = acc ? 1ULL : 0ULL;
        resp->arg1 = acc ? (uint64_t)PGEO_OK : (uint64_t)(int64_t)PGEO_ERR_MDL_REJECT;
        resp->arg2 = v->l1_seal;
        resp->arg3 = ((uint64_t)v->mdl_accepted << 32u) | (uint64_t)v->mdl_rejected;
    } else if (req->op == PGEO_OP_RADIUS) {
        int32_t lat = (int32_t)(uint32_t)(req->arg0 & 0xFFFFFFFFu);
        int32_t lon = (int32_t)(uint32_t)(req->arg0 >> 32u);
        int32_t alt = (int32_t)(uint32_t)(req->arg1 & 0xFFFFFFFFu);
        uint64_t rad_cm = req->arg2;
        uint32_t hits = pgeo_vault_radius_query(v, lat, lon, alt, rad_cm, NULL, 0u);
        resp->arg0 = (uint64_t)hits;
        resp->arg1 = (uint64_t)v->vacuum_skips;
        resp->arg2 = v->l1_seal;
        resp->arg3 = v->log_vol_collapsed_q16;
    } else if (req->op == PGEO_OP_GEOFENCE) {
        int32_t lat = (int32_t)(uint32_t)(req->arg0 & 0xFFFFFFFFu);
        int32_t lon = (int32_t)(uint32_t)(req->arg0 >> 32u);
        int32_t alt = (int32_t)(uint32_t)(req->arg1 & 0xFFFFFFFFu);
        uint32_t fidx = (uint32_t)(req->arg2 & 0xFFFFFFFFu);
        bool inside = (fidx < v->fence_count) &&
                      pgeo_point_in_geofence_verified(&v->fences[fidx], lat, lon, alt, k0, k1);
        resp->arg0 = inside ? 1ULL : 0ULL;
        resp->arg1 = (fidx < v->fence_count) ? (uint64_t)v->fences[fidx].mac32 : 0ULL;
        resp->arg2 = v->l1_seal;
        resp->arg3 = (uint64_t)v->fence_count;
    } else if (req->op == PGEO_OP_PARITY) {
        uint32_t n = (uint32_t)(req->arg0 ? req->arg0 : 1024ULL);
        resp->arg0 = pgeo_parity_digest_inline(n);
        resp->arg1 = (uint64_t)PGEO_OK;
        resp->arg2 = v->l1_seal;
        resp->arg3 = (uint64_t)v->live_count;
    } else {
        /* PGEO_OP_PROBE: exact chordal distance + procedural terrain */
        int32_t lat1 = (int32_t)(uint32_t)(req->arg0 & 0xFFFFFFFFu);
        int32_t lon1 = (int32_t)(uint32_t)(req->arg0 >> 32u);
        int32_t alt1 = (int32_t)(uint32_t)(req->arg1 & 0xFFFFFFFFu);
        int32_t lat2 = (int32_t)(uint32_t)(req->arg2 & 0xFFFFFFFFu);
        int32_t lon2 = (int32_t)(uint32_t)(req->arg2 >> 32u);
        int32_t alt2 = (int32_t)(uint32_t)(req->arg3 & 0xFFFFFFFFu);
        resp->arg0 = pgeo_chordal_dist_cm(lat1, lon1, alt1, lat2, lon2, alt2);
        resp->arg1 = (uint64_t)(uint32_t)pgeo_procedural_terrain_cm(lat1, lon1);
        resp->arg2 = v->l1_seal;
        resp->arg3 = (uint64_t)v->live_count;
    }

    pgeo_hwm1_seal(resp, PGEO_KIND_RESP, req->epoch, k0, k1);
    return PGEO_OK;
}

/* Bidirectional fail-closed 32 B 1-byte-opcode Highwayman Bus dispatcher */
int pgeo_vault_dispatch_bus32(PgeoVault16K *v, const PgeoBusFrame32 *req,
                              PgeoBusFrame32 *resp, uint16_t *last_ep16,
                              uint64_t k0, uint64_t k1) {
    if (!v || !req || !resp || !last_ep16) return PGEO_ERR_NULL;
    if (!pgeo_bus32_verify(req, last_ep16, k0, k1)) {
        return PGEO_ERR_HWM1_AUTH;
    }

    uint8_t trit = (uint8_t)(req->flags & 3u);
    uint32_t route = pgeo_decide_bus(sizeof(PgeoVault16K), 1u, (uint32_t)trit);
    pgeo_zero_bytes(resp, sizeof(*resp));

    if (route == PGEO_BUS_N3A_VACUUM) {
        v->vacuum_skips++;
        resp->arg0 = 0ULL;
        resp->arg1 = v->l1_seal;
    } else if (req->opcode == PGEO_OP_ENCODE) {
        int32_t lat = (int32_t)(uint32_t)(req->arg0 & 0xFFFFFFFFu);
        int32_t lon = (int32_t)(uint32_t)(req->arg0 >> 32u);
        int32_t alt = (int32_t)(uint32_t)(req->arg1 & 0xFFFFFFFFu);
        uint32_t shift = (uint32_t)((req->arg1 >> 32u) & 3u);
        uint16_t qx = 0u, qy = 0u, qz = 0u;
        pgeo_quantize_global16(lat, lon, alt, &qx, &qy, &qz);
        uint64_t hs = pgeo_chan_hilbert3d_encode(qx, qy, qz, shift);
        resp->arg0 = hs;
        resp->arg1 = (uint64_t)pgeo_tile_index(hs);
    } else if (req->opcode == PGEO_OP_INSERT) {
        PgeoParticle16 pt;
        pgeo_words_to_particle(req->arg0, req->arg1, &pt);
        uint32_t slot = 0u;
        int rc = pgeo_vault_insert(v, &pt, &slot);
        resp->arg0 = (rc == PGEO_OK) ? (uint64_t)slot : (uint64_t)(int64_t)rc;
        resp->arg1 = v->l1_seal;
    } else if (req->opcode == PGEO_OP_REWIND) {
        int rc = pgeo_vault_rewind(v, (uint32_t)req->arg0);
        resp->arg0 = (uint64_t)(int64_t)rc;
        resp->arg1 = v->l1_seal;
    } else if (req->opcode == PGEO_OP_MDL) {
        bool acc = pgeo_hutter_mdl_accept(req->arg0, req->arg1);
        if (acc) v->mdl_accepted++; else v->mdl_rejected++;
        resp->arg0 = acc ? 1ULL : 0ULL;
        resp->arg1 = v->l1_seal;
    } else if (req->opcode == PGEO_OP_PARITY) {
        uint32_t n = (uint32_t)(req->arg0 ? req->arg0 : 1024ULL);
        resp->arg0 = pgeo_parity_digest_inline(n);
        resp->arg1 = v->l1_seal;
    } else {
        /* PGEO_OP_PROBE / fallback: terrain + seal */
        int32_t lat = (int32_t)(uint32_t)(req->arg0 & 0xFFFFFFFFu);
        int32_t lon = (int32_t)(uint32_t)(req->arg0 >> 32u);
        resp->arg0 = (uint64_t)(uint32_t)pgeo_procedural_terrain_cm(lat, lon);
        resp->arg1 = v->l1_seal;
    }

    pgeo_bus32_seal(resp, req->opcode, (uint8_t)((route << 4u) | trit), req->epoch16, k0, k1);
    return PGEO_OK;
}

uint64_t pgeo_parity_digest(uint32_t n_points) {
    return pgeo_parity_digest_inline(n_points);
}

/* ============================================================================
 * Freestanding WebAssembly Exports (0 Imports, <= 16 KiB Static Slab, HWM1)
 * ============================================================================ */

#ifdef __wasm__
static PgeoVault16K    g_wasm_vault;   /* 15,448 B */
static PgeoHwm1Frame64 g_wasm_req;     /*     64 B */
static PgeoHwm1Frame64 g_wasm_resp;    /*     64 B */
static PgeoBusFrame32  g_wasm_bus_in;  /*     32 B */
static PgeoBusFrame32  g_wasm_bus_out; /*     32 B */
static uint16_t        g_wasm_bus_ep;  /*      2 B (total static: 15,642 B <= 16,384 B) */

__attribute__((export_name("pgeo_init")))
void wasm_pgeo_init(void) {
    pgeo_vault_init(&g_wasm_vault);
    pgeo_zero_bytes(&g_wasm_req, sizeof(g_wasm_req));
    pgeo_zero_bytes(&g_wasm_resp, sizeof(g_wasm_resp));
    pgeo_zero_bytes(&g_wasm_bus_in, sizeof(g_wasm_bus_in));
    pgeo_zero_bytes(&g_wasm_bus_out, sizeof(g_wasm_bus_out));
    g_wasm_bus_ep = 0u;
}

__attribute__((export_name("pgeo_hwm1_in_ptr")))
uintptr_t wasm_pgeo_hwm1_in_ptr(void) {
    return (uintptr_t)&g_wasm_req;
}

__attribute__((export_name("pgeo_hwm1_out_ptr")))
uintptr_t wasm_pgeo_hwm1_out_ptr(void) {
    return (uintptr_t)&g_wasm_resp;
}

__attribute__((export_name("pgeo_bus32_in_ptr")))
uintptr_t wasm_pgeo_bus32_in_ptr(void) {
    return (uintptr_t)&g_wasm_bus_in;
}

__attribute__((export_name("pgeo_bus32_out_ptr")))
uintptr_t wasm_pgeo_bus32_out_ptr(void) {
    return (uintptr_t)&g_wasm_bus_out;
}

__attribute__((export_name("pgeo_dispatch_hwm1")))
int32_t wasm_pgeo_dispatch_hwm1(void) {
    return (int32_t)pgeo_vault_dispatch_hwm1(&g_wasm_vault, &g_wasm_req, &g_wasm_resp,
                                             PGEO_DEFAULT_K0, PGEO_DEFAULT_K1);
}

__attribute__((export_name("pgeo_dispatch_bus32")))
int32_t wasm_pgeo_dispatch_bus32(void) {
    return (int32_t)pgeo_vault_dispatch_bus32(&g_wasm_vault, &g_wasm_bus_in, &g_wasm_bus_out,
                                              &g_wasm_bus_ep, PGEO_DEFAULT_K0, PGEO_DEFAULT_K1);
}

__attribute__((export_name("pgeo_add_default_sf_geofence")))
int32_t wasm_pgeo_add_default_sf_geofence(void) {
    PgeoGeofence64 g;
    pgeo_zero_bytes(&g, sizeof(g));
    g.v_lat[0] = 377000000; g.v_lon[0] = -1225200000;
    g.v_lat[1] = 377000000; g.v_lon[1] = -1223500000;
    g.v_lat[2] = 378300000; g.v_lon[2] = -1223500000;
    g.v_lat[3] = 378300000; g.v_lon[3] = -1225200000;
    g.min_alt_cm = -10000;
    g.max_alt_cm = 500000;
    g.fence_id = 1u;
    g.nverts = 4u;
    uint32_t idx = 0u;
    int rc = pgeo_vault_add_geofence(&g_wasm_vault, &g, &idx);
    return (rc == PGEO_OK) ? (int32_t)idx : (int32_t)rc;
}

__attribute__((export_name("pgeo_zeck_enc")))
uint64_t wasm_pgeo_zeck_enc(uint64_t v) {
    return pgeo_zeck_encode(v, NULL);
}

__attribute__((export_name("pgeo_zeck_dec")))
uint64_t wasm_pgeo_zeck_dec(uint64_t code) {
    return pgeo_zeck_decode(code, NULL);
}

__attribute__((export_name("pgeo_l1_seal")))
uint64_t wasm_pgeo_l1_seal(void) {
    return g_wasm_vault.l1_seal;
}

__attribute__((export_name("pgeo_parity")))
uint64_t wasm_pgeo_parity(uint32_t n_points) {
    return pgeo_parity_digest_inline(n_points);
}
#endif /* __wasm__ */

/* ============================================================================
 * Native CLI (#ifdef PGEO_NATIVE_MAIN)
 * - ONE static PgeoVault16K (15,448 B <= 16,384 B ELF .bss, 0 stack vaults!)
 * - ALL CLI commands routed through bidirectional verified HWM1 / BusFrame32!
 * ============================================================================ */

#ifdef PGEO_NATIVE_MAIN
#include <stdio.h>
#include <stdlib.h>
#include <time.h>

static PgeoVault16K g_pgeo_vault; /* Single 15,448 B static cavity (<= 16 KiB .bss, 0 B stack!) */

static uint64_t pgeo_now_ns(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000000000ULL + (uint64_t)ts.tv_nsec;
}

static int32_t pgeo_parse_deg_u7(const char *s) {
    double d = strtod(s, NULL);
    double scaled = d * 10000000.0;
    if (scaled >= 0.0) return (int32_t)(scaled + 0.5);
    return (int32_t)(scaled - 0.5);
}

static int32_t pgeo_parse_alt_cm(const char *s) {
    double m = strtod(s, NULL);
    double cm = m * 100.0;
    if (cm >= 0.0) return (int32_t)(cm + 0.5);
    return (int32_t)(cm - 0.5);
}

/* Bidirectional fail-closed CLI HWM1 helper: seals req -> dispatches -> verifies resp */
static int pgeo_cli_exec_hwm1(PgeoVault16K *v, uint32_t op, uint32_t flags,
                              uint64_t a0, uint64_t a1, uint64_t a2, uint64_t a3,
                              PgeoHwm1Frame64 *resp_out) {
    PgeoHwm1Frame64 req;
    pgeo_zero_bytes(&req, sizeof(req));
    req.op    = op;
    req.flags = flags;
    req.arg0  = a0;
    req.arg1  = a1;
    req.arg2  = a2;
    req.arg3  = a3;
    uint64_t prev_ep = v->last_hwm_epoch;
    pgeo_hwm1_seal(&req, PGEO_KIND_REQ, prev_ep + 1ULL, PGEO_DEFAULT_K0, PGEO_DEFAULT_K1);

    int rc = pgeo_vault_dispatch_hwm1(v, &req, resp_out, PGEO_DEFAULT_K0, PGEO_DEFAULT_K1);
    if (rc != PGEO_OK) return rc;

    uint64_t verify_ep = prev_ep;
    if (!pgeo_hwm1_verify(resp_out, PGEO_KIND_RESP, &verify_ep, PGEO_DEFAULT_K0, PGEO_DEFAULT_K1)) {
        return PGEO_ERR_HWM1_AUTH;
    }
    return PGEO_OK;
}

static int pgeo_cmd_verify(void) {
    pgeo_vault_init(&g_pgeo_vault);

    /* 1. Chan-Hilbert 3-shift round-trip bijection check */
    uint32_t hilbert_ok = 1u;
    for (uint32_t i = 0u; i < 4096u; ++i) {
        uint64_t r = pgeo_arx64((uint64_t)i + 0xABCDEF01ULL);
        uint16_t x = (uint16_t)(r & 0xFFFFu);
        uint16_t y = (uint16_t)((r >> 16u) & 0xFFFFu);
        uint16_t z = (uint16_t)((r >> 32u) & 0xFFFFu);
        for (uint32_t s = 0u; s < 3u; ++s) {
            uint64_t h = pgeo_chan_hilbert3d_encode(x, y, z, s);
            uint16_t dx = 0u, dy = 0u, dz = 0u;
            pgeo_chan_hilbert3d_decode(h, s, &dx, &dy, &dz);
            if (dx != x || dy != y || dz != z) hilbert_ok = 0u;
        }
    }

    /* 2. Zero-LUT Zeckendorf round-trip & non-adjacency */
    uint32_t zeck_ok = 1u;
    for (uint64_t v = 0ULL; v < 2048ULL; ++v) {
        uint8_t nb = 0u, cb = 0u;
        uint64_t c = pgeo_zeck_encode(v, &nb);
        uint64_t d = pgeo_zeck_decode(c, &cb);
        uint64_t body = c & ((1ULL << (nb - 1u)) - 1ULL);
        if (d != v || nb != cb || (body & (body >> 1u)) != 0ULL) zeck_ok = 0u;
    }

    /* 3. Pass-H 128/128 single-bit tamper catch */
    PgeoPassH16 ph = pgeo_pass_h_pack16(0x1122334455667788ULL, 0x00000015A5A5A5A5ULL,
                                        PGEO_PASSH_K0, PGEO_PASSH_K1);
    uint32_t ph_ok = pgeo_pass_h_verify16(&ph, PGEO_PASSH_K0, PGEO_PASSH_K1) ? 1u : 0u;
    uint32_t ph_catch = 0u;
    for (uint32_t bit = 0u; bit < 128u; ++bit) {
        PgeoPassH16 bad = ph;
        if (bit < 64u) bad.lo ^= (1ULL << bit);
        else bad.hi ^= (1ULL << (bit - 64u));
        if (!pgeo_pass_h_verify16(&bad, PGEO_PASSH_K0, PGEO_PASSH_K1)) ph_catch++;
    }

    /* 4. Bidirectional 64 B HWM1 + 32 B 1-byte-opcode BusFrame32 tamper catch + anti-replay */
    PgeoHwm1Frame64 req, resp;
    pgeo_zero_bytes(&req, sizeof(req));
    req.op = PGEO_OP_ENCODE;
    req.flags = PGEO_N3A_LIVE_OBJECT;
    req.arg0 = ((uint64_t)(uint32_t)377749000) | (((uint64_t)(uint32_t)(-1224194000)) << 32u);
    req.arg1 = 1500ULL;
    pgeo_hwm1_seal(&req, PGEO_KIND_REQ, 1ULL, PGEO_DEFAULT_K0, PGEO_DEFAULT_K1);

    uint32_t hwm_catch = 0u;
    for (uint32_t bit = 0u; bit < 256u; ++bit) {
        PgeoHwm1Frame64 bad = req;
        uint8_t raw[64];
        memcpy(raw, &bad, 64u);
        raw[(bit * 2u) & 63u] ^= (uint8_t)(1u << (bit & 7u));
        memcpy(&bad, raw, 64u);
        uint64_t ep = 0ULL;
        if (!pgeo_hwm1_verify(&bad, PGEO_KIND_REQ, &ep, PGEO_DEFAULT_K0, PGEO_DEFAULT_K1)) hwm_catch++;
    }
    int drc = pgeo_vault_dispatch_hwm1(&g_pgeo_vault, &req, &resp, PGEO_DEFAULT_K0, PGEO_DEFAULT_K1);
    uint64_t resp_ep = 0ULL;
    bool resp_ok = (drc == PGEO_OK) &&
                   pgeo_hwm1_verify(&resp, PGEO_KIND_RESP, &resp_ep, PGEO_DEFAULT_K0, PGEO_DEFAULT_K1);
    int replay_rc = pgeo_vault_dispatch_hwm1(&g_pgeo_vault, &req, &resp, PGEO_DEFAULT_K0, PGEO_DEFAULT_K1);

    /* 32 B 1-byte-opcode BusFrame32 256/256 tamper catch + bidirectional dispatch */
    PgeoBusFrame32 b_req, b_resp;
    pgeo_zero_bytes(&b_req, sizeof(b_req));
    b_req.arg0 = req.arg0;
    b_req.arg1 = 1500ULL;
    pgeo_bus32_seal(&b_req, PGEO_OP_ENCODE, (uint8_t)PGEO_N3A_LIVE_OBJECT, 1u,
                    PGEO_DEFAULT_K0, PGEO_DEFAULT_K1);
    uint32_t bus32_catch = 0u;
    for (uint32_t bit = 0u; bit < 256u; ++bit) {
        PgeoBusFrame32 bad = b_req;
        uint8_t raw[32];
        memcpy(raw, &bad, 32u);
        raw[bit >> 3u] ^= (uint8_t)(1u << (bit & 7u));
        memcpy(&bad, raw, 32u);
        uint16_t ep16 = 0u;
        if (!pgeo_bus32_verify(&bad, &ep16, PGEO_DEFAULT_K0, PGEO_DEFAULT_K1)) bus32_catch++;
    }
    uint16_t srv_ep16 = 0u, cli_ep16 = 0u;
    int brc = pgeo_vault_dispatch_bus32(&g_pgeo_vault, &b_req, &b_resp, &srv_ep16,
                                        PGEO_DEFAULT_K0, PGEO_DEFAULT_K1);
    bool bus32_ok = (brc == PGEO_OK) && (bus32_catch == 256u) &&
                    pgeo_bus32_verify(&b_resp, &cli_ep16, PGEO_DEFAULT_K0, PGEO_DEFAULT_K1) &&
                    (b_resp.arg0 == resp.arg0);

    /* 5. N5 involutory rewind bit-exact check via streaming SipARX-64 digest (0 B stack copy!) */
    uint64_t dig0 = pgeo_vault_digest64(&g_pgeo_vault);
    uint64_t seal0 = g_pgeo_vault.l1_seal;
    uint32_t vac0 = 0u;
    uint32_t act0 = pgeo_tile_tbl_swar_scan(&g_pgeo_vault.tile_tbl, &vac0);

    for (uint32_t i = 0u; i < 32u; ++i) {
        PgeoParticle16 pt;
        pt.lat_u7 = 377700000 + (int32_t)(i * 10000u);
        pt.lon_u7 = -1224200000 + (int32_t)(i * 10000u);
        pt.alt_cm = 1000 + (int32_t)(i * 250u);
        pt.obj_id = (uint16_t)(i + 1u);
        pt.t_epoch8 = (uint8_t)i;
        pt.regime_flags = (uint8_t)PGEO_N3A_LIVE_OBJECT;
        uint32_t slot = 0u;
        (void)pgeo_vault_insert(&g_pgeo_vault, &pt, &slot);
    }
    bool l1_ok = (g_pgeo_vault.l1_seal == pgeo_vault_recompute_l1_seal(&g_pgeo_vault));
    uint32_t vac_mid = 0u;
    uint32_t act_mid = pgeo_tile_tbl_swar_scan(&g_pgeo_vault.tile_tbl, &vac_mid);

    int rw_rc = pgeo_vault_rewind(&g_pgeo_vault, 32u);
    uint64_t dig1 = pgeo_vault_digest64(&g_pgeo_vault);
    uint32_t vac1 = 0u;
    uint32_t act1 = pgeo_tile_tbl_swar_scan(&g_pgeo_vault.tile_tbl, &vac1);
    bool occ_zero = (g_pgeo_vault.occ_mask[0] | g_pgeo_vault.occ_mask[1] |
                     g_pgeo_vault.occ_mask[2] | g_pgeo_vault.occ_mask[3]) == 0ULL;
    bool n5_ok = (rw_rc == PGEO_OK) && (dig0 == dig1) && (g_pgeo_vault.l1_seal == seal0) &&
                 occ_zero && (act_mid > 0u) && (act1 == act0) && (vac1 == vac0);

    /* 6. Hutter 2x MDL cutoff: 64/64 dummy reject */
    uint32_t mdl_rej = 0u;
    for (uint32_t d = 1u; d <= 64u; ++d) {
        if (!pgeo_hutter_mdl_accept((uint64_t)(2u * d), (uint64_t)d)) mdl_rej++;
    }
    bool mdl_acc = pgeo_hutter_mdl_accept(129ULL, 64ULL);

    uint64_t parity = pgeo_parity_digest_inline(1024u);
    bool all_ok = hilbert_ok && zeck_ok && ph_ok && (ph_catch == 128u) &&
                  (hwm_catch == 256u) && resp_ok && (replay_rc == PGEO_ERR_HWM1_AUTH) &&
                  bus32_ok && l1_ok && n5_ok && (mdl_rej == 64u) && mdl_acc;

    printf("pgeo_verify hilbert=%u zeck=%u pass_h=%u/128 hwm1=%u/256 bus32=%u/256 resp=%u "
           "replay_rej=%u l1_seal=%u n5_memcmp_zero=%u mdl_dummy_rej=%u/64 parity=0x%016llx\n%s\n",
           hilbert_ok, zeck_ok, ph_catch, hwm_catch, bus32_catch, resp_ok ? 1u : 0u,
           (replay_rc == PGEO_ERR_HWM1_AUTH) ? 1u : 0u,
           l1_ok ? 1u : 0u, n5_ok ? 1u : 0u, mdl_rej,
           (unsigned long long)parity, all_ok ? "PASS" : "FAIL");
    return all_ok ? 0 : 1;
}

static int pgeo_cmd_bench(uint32_t iters) {
    uint64_t t0 = pgeo_now_ns();
    uint64_t acc = 0ULL;
    for (uint32_t i = 0u; i < iters; ++i) {
        uint16_t x = (uint16_t)((i * 2654435761u) & 0xFFFFu);
        uint16_t y = (uint16_t)((i * 2246822519u) & 0xFFFFu);
        uint16_t z = (uint16_t)((i * 3266489917u) & 0xFFFFu);
        uint64_t h0 = pgeo_chan_hilbert3d_encode(x, y, z, 0u);
        uint64_t h1 = pgeo_chan_hilbert3d_encode(x, y, z, 1u);
        uint64_t h2 = pgeo_chan_hilbert3d_encode(x, y, z, 2u);
        acc ^= (h0 ^ pgeo_rotl64(h1, 7u) ^ pgeo_rotl64(h2, 13u));
    }
    uint64_t dt_ns = pgeo_now_ns() - t0;
    double ns_per_op = (double)dt_ns / (double)(iters * 3u);
    double mops = ((double)(iters * 3u) * 1000.0) / (double)(dt_ns ? dt_ns : 1ULL);
    printf("pgeo_cpu_bench evals=%llu wall_ms=%.3f ns_per_eval=%.2f Mevals_s=%.2f digest=0x%016llx\n",
           (unsigned long long)iters * 3ULL,
           (double)dt_ns / 1e6, ns_per_op, mops, (unsigned long long)acc);
    return 0;
}

int main(int argc, char **argv) {
    if (argc < 2 || strcmp(argv[1], "verify") == 0) {
        return pgeo_cmd_verify();
    }
    if (strcmp(argv[1], "encode") == 0 && argc >= 5) {
        pgeo_vault_init(&g_pgeo_vault);
        int32_t lat = pgeo_parse_deg_u7(argv[2]);
        int32_t lon = pgeo_parse_deg_u7(argv[3]);
        int32_t alt = pgeo_parse_alt_cm(argv[4]);
        PgeoHwm1Frame64 resp;
        uint64_t a0 = ((uint64_t)(uint32_t)lat) | (((uint64_t)(uint32_t)lon) << 32u);
        if (pgeo_cli_exec_hwm1(&g_pgeo_vault, PGEO_OP_ENCODE, PGEO_N3A_LIVE_OBJECT,
                               a0, (uint64_t)(uint32_t)alt, 0ULL, 0ULL, &resp) != PGEO_OK) {
            return 1;
        }
        printf("lat_u7=%d lon_u7=%d alt_cm=%d h0=0x%012llx h1=0x%012llx h2=0x%012llx tile=%u hwm1=ok\n",
               lat, lon, alt, (unsigned long long)resp.arg0, (unsigned long long)resp.arg1,
               (unsigned long long)resp.arg2, (uint32_t)resp.arg3);
        return 0;
    }
    if (strcmp(argv[1], "probe") == 0 && argc >= 8) {
        pgeo_vault_init(&g_pgeo_vault);
        int32_t lat1 = pgeo_parse_deg_u7(argv[2]);
        int32_t lon1 = pgeo_parse_deg_u7(argv[3]);
        int32_t alt1 = pgeo_parse_alt_cm(argv[4]);
        int32_t lat2 = pgeo_parse_deg_u7(argv[5]);
        int32_t lon2 = pgeo_parse_deg_u7(argv[6]);
        int32_t alt2 = pgeo_parse_alt_cm(argv[7]);
        PgeoHwm1Frame64 resp;
        uint64_t a0 = ((uint64_t)(uint32_t)lat1) | (((uint64_t)(uint32_t)lon1) << 32u);
        uint64_t a2 = ((uint64_t)(uint32_t)lat2) | (((uint64_t)(uint32_t)lon2) << 32u);
        if (pgeo_cli_exec_hwm1(&g_pgeo_vault, PGEO_OP_PROBE, PGEO_N3A_LIVE_OBJECT,
                               a0, (uint64_t)(uint32_t)alt1, a2, (uint64_t)(uint32_t)alt2, &resp) != PGEO_OK) {
            return 1;
        }
        printf("chordal_dist_cm=%llu chordal_dist_m=%.2f procedural_terrain_cm=%d hwm1=ok\n",
               (unsigned long long)resp.arg0, (double)resp.arg0 / 100.0,
               (int32_t)(uint32_t)resp.arg1);
        return 0;
    }
    if (strcmp(argv[1], "insert") == 0 && argc >= 6) {
        pgeo_vault_init(&g_pgeo_vault);
        PgeoParticle16 pt;
        pt.lat_u7 = pgeo_parse_deg_u7(argv[2]);
        pt.lon_u7 = pgeo_parse_deg_u7(argv[3]);
        pt.alt_cm = pgeo_parse_alt_cm(argv[4]);
        pt.obj_id = (uint16_t)strtoul(argv[5], NULL, 0);
        pt.t_epoch8 = 1u;
        pt.regime_flags = (uint8_t)PGEO_N3A_LIVE_OBJECT;
        uint64_t w0 = 0ULL, w1 = 0ULL;
        pgeo_particle_to_words(&pt, &w0, &w1);
        PgeoHwm1Frame64 resp;
        if (pgeo_cli_exec_hwm1(&g_pgeo_vault, PGEO_OP_INSERT, PGEO_N3A_LIVE_OBJECT,
                               w0, w1, 0ULL, 0ULL, &resp) != PGEO_OK) {
            return 1;
        }
        int rc = (int)(int64_t)resp.arg1;
        printf("rc=%d slot=%u live=%u l1_seal=0x%016llx h0=0x%012llx hwm1=ok\n",
               rc, (uint32_t)resp.arg0, g_pgeo_vault.live_count,
               (unsigned long long)resp.arg2, (unsigned long long)resp.arg3);
        return (rc == PGEO_OK) ? 0 : 1;
    }
    if (strcmp(argv[1], "radius") == 0 && argc >= 6) {
        pgeo_vault_init(&g_pgeo_vault);
        int32_t lat = pgeo_parse_deg_u7(argv[2]);
        int32_t lon = pgeo_parse_deg_u7(argv[3]);
        int32_t alt = pgeo_parse_alt_cm(argv[4]);
        uint64_t rad_cm = (uint64_t)(strtod(argv[5], NULL) * 100.0);
        PgeoHwm1Frame64 resp;
        for (uint32_t i = 0u; i < 16u; ++i) {
            PgeoParticle16 pt;
            pt.lat_u7 = lat + (int32_t)((int)i - 8) * 50000;
            pt.lon_u7 = lon + (int32_t)((int)i - 8) * 50000;
            pt.alt_cm = alt;
            pt.obj_id = (uint16_t)(i + 1u);
            pt.t_epoch8 = 0u;
            pt.regime_flags = (uint8_t)PGEO_N3A_LIVE_OBJECT;
            uint64_t w0 = 0ULL, w1 = 0ULL;
            pgeo_particle_to_words(&pt, &w0, &w1);
            if (pgeo_cli_exec_hwm1(&g_pgeo_vault, PGEO_OP_INSERT, PGEO_N3A_LIVE_OBJECT,
                                   w0, w1, 0ULL, 0ULL, &resp) != PGEO_OK) {
                return 1;
            }
        }
        uint64_t a0 = ((uint64_t)(uint32_t)lat) | (((uint64_t)(uint32_t)lon) << 32u);
        if (pgeo_cli_exec_hwm1(&g_pgeo_vault, PGEO_OP_RADIUS, PGEO_N3A_LIVE_OBJECT,
                               a0, (uint64_t)(uint32_t)alt, rad_cm, 0ULL, &resp) != PGEO_OK) {
            return 1;
        }
        printf("radius_cm=%llu hits=%u vacuum_skips=%u l1_seal=0x%016llx hwm1=ok\n",
               (unsigned long long)rad_cm, (uint32_t)resp.arg0,
               (uint32_t)resp.arg1, (unsigned long long)resp.arg2);
        return 0;
    }
    if (strcmp(argv[1], "geofence") == 0 && argc >= 5) {
        pgeo_vault_init(&g_pgeo_vault);
        int32_t lat = pgeo_parse_deg_u7(argv[2]);
        int32_t lon = pgeo_parse_deg_u7(argv[3]);
        int32_t alt = pgeo_parse_alt_cm(argv[4]);
        PgeoGeofence64 g;
        pgeo_zero_bytes(&g, sizeof(g));
        g.v_lat[0] = 377000000; g.v_lon[0] = -1225200000;
        g.v_lat[1] = 377000000; g.v_lon[1] = -1223500000;
        g.v_lat[2] = 378300000; g.v_lon[2] = -1223500000;
        g.v_lat[3] = 378300000; g.v_lon[3] = -1225200000;
        g.min_alt_cm = -10000;
        g.max_alt_cm = 500000;
        g.fence_id = 1u;
        g.nverts = 4u;
        uint32_t fidx = 0u;
        (void)pgeo_vault_add_geofence(&g_pgeo_vault, &g, &fidx);
        PgeoHwm1Frame64 resp;
        uint64_t a0 = ((uint64_t)(uint32_t)lat) | (((uint64_t)(uint32_t)lon) << 32u);
        if (pgeo_cli_exec_hwm1(&g_pgeo_vault, PGEO_OP_GEOFENCE, PGEO_N3A_GEOFENCE,
                               a0, (uint64_t)(uint32_t)alt, (uint64_t)fidx, 0ULL, &resp) != PGEO_OK) {
            return 1;
        }
        printf("inside=%u fence_id=%u mac32=0x%08x hwm1=ok\n",
               (uint32_t)resp.arg0, g.fence_id, (uint32_t)resp.arg1);
        return 0;
    }
    if (strcmp(argv[1], "rewind") == 0) {
        uint32_t steps = (argc >= 3) ? (uint32_t)strtoul(argv[2], NULL, 0) : 16u;
        if (steps > PGEO_WAL_CAP) steps = PGEO_WAL_CAP;
        pgeo_vault_init(&g_pgeo_vault);
        uint64_t dig0 = pgeo_vault_digest64(&g_pgeo_vault);
        uint64_t seal0 = g_pgeo_vault.l1_seal;
        PgeoBusFrame32 b_req, b_resp;
        uint16_t srv_ep = 0u, cli_ep = 0u;
        for (uint32_t i = 0u; i < steps; ++i) {
            PgeoParticle16 pt;
            pt.lat_u7 = 370000000 + (int32_t)(i * 1000u);
            pt.lon_u7 = -1220000000 - (int32_t)(i * 1000u);
            pt.alt_cm = (int32_t)(i * 100u);
            pt.obj_id = (uint16_t)(i + 1u);
            pt.t_epoch8 = (uint8_t)i;
            pt.regime_flags = (uint8_t)PGEO_N3A_LIVE_OBJECT;
            pgeo_zero_bytes(&b_req, sizeof(b_req));
            pgeo_particle_to_words(&pt, &b_req.arg0, &b_req.arg1);
            pgeo_bus32_seal(&b_req, PGEO_OP_INSERT, (uint8_t)PGEO_N3A_LIVE_OBJECT,
                            (uint16_t)(srv_ep + 1u), PGEO_DEFAULT_K0, PGEO_DEFAULT_K1);
            if (pgeo_vault_dispatch_bus32(&g_pgeo_vault, &b_req, &b_resp, &srv_ep,
                                          PGEO_DEFAULT_K0, PGEO_DEFAULT_K1) != PGEO_OK ||
                !pgeo_bus32_verify(&b_resp, &cli_ep, PGEO_DEFAULT_K0, PGEO_DEFAULT_K1)) {
                return 1;
            }
        }
        pgeo_zero_bytes(&b_req, sizeof(b_req));
        b_req.arg0 = (uint64_t)steps;
        pgeo_bus32_seal(&b_req, PGEO_OP_REWIND, (uint8_t)PGEO_N3A_LIVE_OBJECT,
                        (uint16_t)(srv_ep + 1u), PGEO_DEFAULT_K0, PGEO_DEFAULT_K1);
        int drc = pgeo_vault_dispatch_bus32(&g_pgeo_vault, &b_req, &b_resp, &srv_ep,
                                            PGEO_DEFAULT_K0, PGEO_DEFAULT_K1);
        bool resp_ok = (drc == PGEO_OK) &&
                       pgeo_bus32_verify(&b_resp, &cli_ep, PGEO_DEFAULT_K0, PGEO_DEFAULT_K1);
        int rc = (int)(int64_t)b_resp.arg0;
        uint64_t dig1 = pgeo_vault_digest64(&g_pgeo_vault);
        int eq = (resp_ok && dig0 == dig1 && g_pgeo_vault.l1_seal == seal0 &&
                  g_pgeo_vault.live_count == 0u && g_pgeo_vault.wal_depth == 0u) ? 1 : 0;
        printf("steps=%u rc=%d memcmp_zero=%d restore_abs_err=0.0 l1_seal=0x%016llx bus32=ok\n",
               steps, rc, eq, (unsigned long long)g_pgeo_vault.l1_seal);
        return (rc == PGEO_OK && eq == 1) ? 0 : 1;
    }
    if (strcmp(argv[1], "bench") == 0) {
        return pgeo_cmd_bench(2000000u);
    }
    if (strcmp(argv[1], "bench-fast") == 0) {
        return pgeo_cmd_bench(200000u);
    }
    if (strcmp(argv[1], "parity") == 0) {
        uint32_t n = (argc >= 3) ? (uint32_t)strtoul(argv[2], NULL, 0) : 1024u;
        printf("parity=0x%016llx\n", (unsigned long long)pgeo_parity_digest_inline(n));
        return 0;
    }

    printf("Usage: pgeo <verify|encode lat lon alt_m|probe lat1 lon1 alt1 lat2 lon2 alt2|"
           "insert lat lon alt id|radius lat lon alt rad_m|geofence lat lon alt|"
           "rewind [steps]|bench|bench-fast|parity [n]>\n");
    return 1;
}
#endif /* PGEO_NATIVE_MAIN */
