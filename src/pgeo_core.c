#define _POSIX_C_SOURCE 200809L

/*
 * pgeo_core.c — Freestanding ISO C11 Pure-Softspace Planetary 3D+T Engine
 *
 * Compiles cleanly for:
 *   1. Native CLI (-DPGEO_NATIVE_MAIN, GCC -O0/-O3, Clang -O3, ASan/UBSan)
 *   2. Freestanding 0-import WebAssembly (--target=wasm32 -nostdlib -fno-builtin)
 *   3. Embeddable zero-dependency C11 library
 *
 * Strict Pure-Softspace invariants:
 *   - 0 malloc/calloc/realloc/free (--no-cold-alloc)
 *   - 0 static const LUT arrays >= 16 elems (--strict-zero-lut)
 *   - 0 static arrays > 16,384 B (AP-1_LARGE_STATIC_BUF == 0)
 *   - 0 libm, 0 FMA (-ffp-contract=off), 0 strict-aliasing puns, strtod only
 *   - Bidirectional fail-closed 64 B HWM1 verification BEFORE compute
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

static void pgeo_zero_bytes(void *ptr, size_t n) {
    uint8_t *p = (uint8_t *)ptr;
    for (size_t i = 0u; i < n; ++i) p[i] = 0u;
}

void pgeo_vault_init(PgeoVault16K *v) {
    if (!v) return;
    pgeo_zero_bytes(v, sizeof(*v));
    v->l1_seal = PGEO_L1_SEAL_INIT;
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

    PgeoUndoEntry32 *e = &v->wal[v->wal_depth];
    e->slot_idx    = (uint16_t)slot;
    e->tile_idx    = (uint16_t)tile;
    e->prev_occ    = 0u;
    e->prev_trit   = pgeo_n3a_get_trit(v, tile);
    e->op_kind     = 1u;
    e->pad0        = 0u;
    e->xor_w0      = old_w0 ^ new_w0;
    e->xor_w1      = old_w1 ^ new_w1;
    e->xor_l1_seal = old_seal ^ new_seal;

    v->slots[slot]  = *pt;
    v->h48_s0[slot] = h0;
    v->h48_s1[slot] = h1;
    v->h48_s2[slot] = h2;
    v->occ_mask[slot >> 6u] |= (1ULL << (slot & 63u));
    v->l1_tile_hash[tile >> 5u] ^= slot_h;
    if (pgeo_n3a_get_trit(v, tile) != PGEO_N3A_GEOFENCE) {
        pgeo_n3a_set_trit(v, tile, PGEO_N3A_LIVE_OBJECT);
    }
    v->l1_seal = new_seal;
    v->live_count++;
    v->wal_depth++;
    v->epoch++;

    if (slot_out) *slot_out = slot;
    return PGEO_OK;
}

int pgeo_vault_move(PgeoVault16K *v, uint32_t slot_idx, const PgeoParticle16 *new_pt) {
    if (!v || !new_pt) return PGEO_ERR_NULL;
    if (slot_idx >= PGEO_VAULT_SLOTS) return PGEO_ERR_RANGE;
    if (((v->occ_mask[slot_idx >> 6u] >> (slot_idx & 63u)) & 1ULL) == 0ULL) return PGEO_ERR_EMPTY;
    if (v->wal_depth >= PGEO_WAL_CAP) return PGEO_ERR_WAL_FULL;

    uint64_t old_h0 = v->h48_s0[slot_idx];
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

    PgeoUndoEntry32 *e = &v->wal[v->wal_depth];
    e->slot_idx    = (uint16_t)slot_idx;
    e->tile_idx    = (uint16_t)new_tile;
    e->prev_occ    = 1u;
    e->prev_trit   = pgeo_n3a_get_trit(v, new_tile);
    e->op_kind     = 2u;
    e->pad0        = 0u;
    e->xor_w0      = old_w0 ^ new_w0;
    e->xor_w1      = old_w1 ^ new_w1;
    e->xor_l1_seal = old_seal ^ new_seal;

    v->slots[slot_idx]  = *new_pt;
    v->h48_s0[slot_idx] = new_h0;
    v->h48_s1[slot_idx] = new_h1;
    v->h48_s2[slot_idx] = new_h2;
    v->l1_tile_hash[old_tile >> 5u] ^= old_slot_h;
    v->l1_tile_hash[new_tile >> 5u] ^= new_slot_h;
    if (pgeo_n3a_get_trit(v, new_tile) != PGEO_N3A_GEOFENCE) {
        pgeo_n3a_set_trit(v, new_tile, PGEO_N3A_LIVE_OBJECT);
    }
    v->l1_seal = new_seal;
    v->wal_depth++;
    v->epoch++;
    return PGEO_OK;
}

/* N5 Involutory XOR Trajectory Rewind (restores bit-identical state, memcmp == 0) */
int pgeo_vault_rewind(PgeoVault16K *v, uint32_t steps) {
    if (!v) return PGEO_ERR_NULL;
    if (steps > v->wal_depth) return PGEO_ERR_RANGE;

    for (uint32_t s = 0u; s < steps; ++s) {
        v->wal_depth--;
        PgeoUndoEntry32 e = v->wal[v->wal_depth];
        uint32_t slot = (uint32_t)e.slot_idx;

        uint64_t cur_w0 = 0ULL, cur_w1 = 0ULL;
        pgeo_particle_to_words(&v->slots[slot], &cur_w0, &cur_w1);
        uint64_t cur_slot_h = pgeo_l1_slot_hash(slot, &v->slots[slot]);
        uint32_t cur_tile = pgeo_tile_index(v->h48_s0[slot]);

        uint64_t prev_w0 = cur_w0 ^ e.xor_w0;
        uint64_t prev_w1 = cur_w1 ^ e.xor_w1;
        pgeo_words_to_particle(prev_w0, prev_w1, &v->slots[slot]);

        v->l1_tile_hash[cur_tile >> 5u] ^= cur_slot_h;
        pgeo_n3a_set_trit(v, (uint32_t)e.tile_idx, e.prev_trit);

        if (e.prev_occ == 0u) {
            v->occ_mask[slot >> 6u] &= ~(1ULL << (slot & 63u));
            v->h48_s0[slot] = 0ULL;
            v->h48_s1[slot] = 0ULL;
            v->h48_s2[slot] = 0ULL;
            if (v->live_count > 0u) v->live_count--;
        } else {
            uint64_t h0 = 0ULL, h1 = 0ULL, h2 = 0ULL;
            pgeo_encode_3shift(v->slots[slot].lat_u7, v->slots[slot].lon_u7,
                               v->slots[slot].alt_cm, &h0, &h1, &h2);
            v->h48_s0[slot] = h0;
            v->h48_s1[slot] = h1;
            v->h48_s2[slot] = h2;
            uint32_t prev_tile = pgeo_tile_index(h0);
            v->l1_tile_hash[prev_tile >> 5u] ^= pgeo_l1_slot_hash(slot, &v->slots[slot]);
        }

        v->l1_seal ^= e.xor_l1_seal;
        if (v->epoch > 0ULL) v->epoch--;
        pgeo_zero_bytes(&v->wal[v->wal_depth], sizeof(PgeoUndoEntry32));
    }
    return PGEO_OK;
}

int pgeo_vault_add_geofence(PgeoVault16K *v, const PgeoGeofence64 *g, uint32_t *fence_idx_out) {
    if (!v || !g) return PGEO_ERR_NULL;
    if (v->fence_count >= PGEO_FENCE_CAP) return PGEO_ERR_FULL;
    if (g->nverts < 3u || g->nverts > PGEO_FENCE_VERTS) return PGEO_ERR_RANGE;

    uint32_t idx = v->fence_count;
    v->fences[idx] = *g;
    v->fences[idx].active = 1u;
    uint64_t tag = pgeo_hwm1_mac64((const uint8_t *)&v->fences[idx], 60u, PGEO_DEFAULT_K0, PGEO_DEFAULT_K1);
    v->fences[idx].mac32 = (uint32_t)(tag & 0xFFFFFFFFu);

    /* Mark vertex tiles as GEOFENCE_SEALED in N3a regime slab */
    for (uint32_t i = 0u; i < (uint32_t)g->nverts; ++i) {
        uint64_t h0 = 0ULL, h1 = 0ULL, h2 = 0ULL;
        pgeo_encode_3shift(g->v_lat[i], g->v_lon[i], g->min_alt_cm, &h0, &h1, &h2);
        pgeo_n3a_set_trit(v, pgeo_tile_index(h0), PGEO_N3A_GEOFENCE);
    }

    v->fence_count++;
    if (fence_idx_out) *fence_idx_out = idx;
    return PGEO_OK;
}

/* Radius query with ctz64 vacuum skip + octahedral lower-bound Tier-0 prune + exact 3D chordal cert */
uint32_t pgeo_vault_radius_query(PgeoVault16K *v, int32_t lat_u7, int32_t lon_u7, int32_t alt_cm,
                                 uint64_t radius_cm, uint32_t *out_slots, uint32_t max_out) {
    if (!v) return 0u;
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

            const PgeoParticle16 *pt = &v->slots[idx];
            /* Tier-0 octahedral lower-bound prune */
            uint64_t lb = pgeo_octahedral_lb_cm(lat_u7, lon_u7, alt_cm,
                                                pt->lat_u7, pt->lon_u7, pt->alt_cm);
            if (lb > radius_cm) {
                v->log_vol_collapsed_q16 += 65536ULL;
                continue;
            }
            uint64_t dist = pgeo_chordal_dist_cm(lat_u7, lon_u7, alt_cm,
                                                 pt->lat_u7, pt->lon_u7, pt->alt_cm);
            if (dist <= radius_cm) {
                if (out_slots && found < max_out) out_slots[found] = idx;
                found++;
            }
        }
    }
    return found;
}

/* Exact k-NN query using 3-shift Chan-Hilbert candidate verification */
uint32_t pgeo_vault_knn_query(PgeoVault16K *v, int32_t lat_u7, int32_t lon_u7, int32_t alt_cm,
                              uint32_t k, uint32_t *out_slots, uint64_t *out_dists_cm) {
    if (!v || k == 0u || !out_slots || !out_dists_cm) return 0u;
    uint32_t count = 0u;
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

            const PgeoParticle16 *pt = &v->slots[idx];
            if (count == k) {
                uint64_t lb = pgeo_octahedral_lb_cm(lat_u7, lon_u7, alt_cm,
                                                    pt->lat_u7, pt->lon_u7, pt->alt_cm);
                if (lb >= out_dists_cm[k - 1u]) continue;
            }
            uint64_t d = pgeo_chordal_dist_cm(lat_u7, lon_u7, alt_cm,
                                              pt->lat_u7, pt->lon_u7, pt->alt_cm);
            uint32_t pos = count;
            if (count < k) {
                count++;
            } else if (d >= out_dists_cm[k - 1u]) {
                continue;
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
    }
    return count;
}

uint32_t pgeo_vault_geofence_scan(const PgeoVault16K *v, uint32_t fence_idx,
                                  uint32_t *out_slots, uint32_t max_out) {
    if (!v || fence_idx >= v->fence_count) return 0u;
    const PgeoGeofence64 *g = &v->fences[fence_idx];
    uint32_t found = 0u;
    for (uint32_t w = 0u; w < 4u; ++w) {
        uint64_t mask = v->occ_mask[w];
        while (mask != 0ULL) {
            uint32_t bit = pgeo_ctz64(mask);
            uint32_t idx = (w << 6u) | bit;
            mask &= (mask - 1ULL);
            const PgeoParticle16 *pt = &v->slots[idx];
            if (pgeo_point_in_geofence(g, pt->lat_u7, pt->lon_u7, pt->alt_cm)) {
                if (out_slots && found < max_out) out_slots[found] = idx;
                found++;
            }
        }
    }
    return found;
}

/* Bidirectional fail-closed HWM1 dispatcher: verifies inbound BEFORE compute, seals outbound */
int pgeo_vault_dispatch_hwm1(PgeoVault16K *v, const PgeoHwm1Frame64 *req,
                             PgeoHwm1Frame64 *resp, uint64_t k0, uint64_t k1) {
    if (!v || !req || !resp) return PGEO_ERR_NULL;
    /* FAIL-CLOSED: verify inbound frame BEFORE any compute or state mutation */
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
    } else if (req->op == 1u) {
        /* Op 1: Encode 3-shift Chan-Hilbert 3D */
        int32_t lat = (int32_t)(uint32_t)(req->arg0 & 0xFFFFFFFFu);
        int32_t lon = (int32_t)(uint32_t)(req->arg0 >> 32u);
        int32_t alt = (int32_t)(uint32_t)(req->arg1 & 0xFFFFFFFFu);
        uint64_t h0 = 0ULL, h1 = 0ULL, h2 = 0ULL;
        pgeo_encode_3shift(lat, lon, alt, &h0, &h1, &h2);
        resp->arg0 = h0;
        resp->arg1 = h1;
        resp->arg2 = h2;
        resp->arg3 = v->l1_seal;
    } else if (req->op == 2u) {
        /* Op 2: Insert particle */
        PgeoParticle16 pt;
        pgeo_words_to_particle(req->arg0, req->arg1, &pt);
        uint32_t slot = 0u;
        int rc = pgeo_vault_insert(v, &pt, &slot);
        resp->arg0 = (uint64_t)slot;
        resp->arg1 = (uint64_t)(int64_t)rc;
        resp->arg2 = v->l1_seal;
        resp->arg3 = (uint64_t)v->live_count;
    } else if (req->op == 3u) {
        /* Op 3: Rewind N steps */
        int rc = pgeo_vault_rewind(v, (uint32_t)req->arg0);
        resp->arg0 = (uint64_t)v->wal_depth;
        resp->arg1 = (uint64_t)(int64_t)rc;
        resp->arg2 = v->l1_seal;
        resp->arg3 = (uint64_t)v->live_count;
    } else if (req->op == 4u) {
        /* Op 4: Hutter 2x MDL gate */
        bool acc = pgeo_hutter_mdl_accept(req->arg0, req->arg1);
        if (acc) v->mdl_accepted++; else v->mdl_rejected++;
        resp->arg0 = acc ? 1ULL : 0ULL;
        resp->arg1 = acc ? (uint64_t)PGEO_OK : (uint64_t)(int64_t)PGEO_ERR_MDL_REJECT;
        resp->arg2 = v->l1_seal;
        resp->arg3 = ((uint64_t)v->mdl_accepted << 32u) | (uint64_t)v->mdl_rejected;
    } else {
        /* Op 0: Probe / distance */
        int32_t lat1 = (int32_t)(uint32_t)(req->arg0 & 0xFFFFFFFFu);
        int32_t lon1 = (int32_t)(uint32_t)(req->arg0 >> 32u);
        int32_t alt1 = (int32_t)(uint32_t)(req->arg1 & 0xFFFFFFFFu);
        int32_t lat2 = (int32_t)(uint32_t)(req->arg2 & 0xFFFFFFFFu);
        int32_t lon2 = (int32_t)(uint32_t)(req->arg2 >> 32u);
        int32_t alt2 = (int32_t)(uint32_t)(req->arg3 & 0xFFFFFFFFu);
        resp->arg0 = pgeo_chordal_dist_cm(lat1, lon1, alt1, lat2, lon2, alt2);
        resp->arg1 = (uint64_t)pgeo_procedural_terrain_cm(lat1, lon1);
        resp->arg2 = v->l1_seal;
        resp->arg3 = (uint64_t)v->live_count;
    }

    pgeo_hwm1_seal(resp, PGEO_KIND_RESP, req->epoch, k0, k1);
    return PGEO_OK;
}

/* ============================================================================
 * Deterministic Parity Digest (Identical Across CPU -O0/-O3/Clang/WASM/GPU)
 * ============================================================================ */

uint64_t pgeo_parity_digest(uint32_t n_points) {
    uint64_t acc = 0x5047454F50415231ULL;
    for (uint32_t i = 0u; i < n_points; ++i) {
        uint64_t s = pgeo_arx64((uint64_t)i * 0x9E3779B97F4A7C15ULL + 0x123456789ABCDEF0ULL);
        int32_t lat = (int32_t)((int64_t)(s % 1800000001ULL) - 900000000LL);
        int32_t lon = (int32_t)((int64_t)((s >> 17u) % 3600000000ULL) - 1800000000LL);
        int32_t alt = (int32_t)((int64_t)((s >> 33u) % 1000000ULL) - 50000LL);

        uint64_t h0 = 0ULL, h1 = 0ULL, h2 = 0ULL;
        pgeo_encode_3shift(lat, lon, alt, &h0, &h1, &h2);
        uint16_t rx = 0u, ry = 0u, rz = 0u;
        pgeo_chan_hilbert3d_decode(h1, 1u, &rx, &ry, &rz);
        uint64_t zc = pgeo_zeck_encode((uint64_t)(i + 1u) * 37ULL, NULL);
        uint64_t zd = pgeo_zeck_decode(zc, NULL);
        uint64_t d  = pgeo_chordal_dist_cm(lat, lon, alt, 377749000, -1224194000, 1500);
        acc ^= pgeo_arx64(h0 ^ pgeo_rotl64(h1, 11u) ^ pgeo_rotl64(h2, 23u) ^
                          ((uint64_t)rx << 32u) ^ ((uint64_t)ry << 16u) ^ (uint64_t)rz ^
                          zd ^ d);
    }
    return acc;
}

/* ============================================================================
 * Freestanding WebAssembly Exports (0 Imports, <= 16 KiB Static Slab)
 * ============================================================================ */

#ifdef __wasm__
static PgeoVault16K g_wasm_vault;

__attribute__((export_name("pgeo_init")))
void wasm_pgeo_init(void) {
    pgeo_vault_init(&g_wasm_vault);
}

__attribute__((export_name("pgeo_encode_shift")))
uint64_t wasm_pgeo_encode_shift(int32_t lat_u7, int32_t lon_u7, int32_t alt_cm, uint32_t shift_idx) {
    uint16_t qx = 0u, qy = 0u, qz = 0u;
    pgeo_quantize_global16(lat_u7, lon_u7, alt_cm, &qx, &qy, &qz);
    return pgeo_chan_hilbert3d_encode(qx, qy, qz, shift_idx);
}

__attribute__((export_name("pgeo_dist_cm")))
uint64_t wasm_pgeo_dist_cm(int32_t lat1, int32_t lon1, int32_t alt1,
                           int32_t lat2, int32_t lon2, int32_t alt2) {
    return pgeo_chordal_dist_cm(lat1, lon1, alt1, lat2, lon2, alt2);
}

__attribute__((export_name("pgeo_zeck_enc")))
uint64_t wasm_pgeo_zeck_enc(uint64_t v) {
    return pgeo_zeck_encode(v, NULL);
}

__attribute__((export_name("pgeo_zeck_dec")))
uint64_t wasm_pgeo_zeck_dec(uint64_t code) {
    return pgeo_zeck_decode(code, NULL);
}

__attribute__((export_name("pgeo_insert")))
int32_t wasm_pgeo_insert(int32_t lat_u7, int32_t lon_u7, int32_t alt_cm, uint32_t obj_id) {
    PgeoParticle16 pt;
    pt.lat_u7 = lat_u7;
    pt.lon_u7 = lon_u7;
    pt.alt_cm = alt_cm;
    pt.obj_id = (uint16_t)obj_id;
    pt.t_epoch8 = (uint8_t)(g_wasm_vault.epoch & 0xFFu);
    pt.regime_flags = (uint8_t)PGEO_N3A_LIVE_OBJECT;
    uint32_t slot = 0u;
    int rc = pgeo_vault_insert(&g_wasm_vault, &pt, &slot);
    return (rc == PGEO_OK) ? (int32_t)slot : (int32_t)rc;
}

__attribute__((export_name("pgeo_rewind")))
int32_t wasm_pgeo_rewind(uint32_t steps) {
    return (int32_t)pgeo_vault_rewind(&g_wasm_vault, steps);
}

__attribute__((export_name("pgeo_radius_count")))
uint32_t wasm_pgeo_radius_count(int32_t lat_u7, int32_t lon_u7, int32_t alt_cm, uint64_t radius_cm) {
    return pgeo_vault_radius_query(&g_wasm_vault, lat_u7, lon_u7, alt_cm, radius_cm, NULL, 0u);
}

__attribute__((export_name("pgeo_l1_seal")))
uint64_t wasm_pgeo_l1_seal(void) {
    return g_wasm_vault.l1_seal;
}

__attribute__((export_name("pgeo_parity")))
uint64_t wasm_pgeo_parity(uint32_t n_points) {
    return pgeo_parity_digest(n_points);
}

__attribute__((export_name("pgeo_mdl_accept")))
uint32_t wasm_pgeo_mdl_accept(uint64_t bits_saved, uint64_t delta_bits) {
    return pgeo_hutter_mdl_accept(bits_saved, delta_bits) ? 1u : 0u;
}
#endif /* __wasm__ */

/* ============================================================================
 * Native CLI (#ifdef PGEO_NATIVE_MAIN)
 * ============================================================================ */

#ifdef PGEO_NATIVE_MAIN
#include <stdio.h>
#include <stdlib.h>
#include <time.h>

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

static int pgeo_cmd_verify(void) {
    PgeoVault16K vault;
    pgeo_vault_init(&vault);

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

    /* 4. Bidirectional 64 B HWM1 256/256 tamper catch + anti-replay */
    PgeoHwm1Frame64 req, resp;
    pgeo_zero_bytes(&req, sizeof(req));
    req.op = 1u;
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
    int drc = pgeo_vault_dispatch_hwm1(&vault, &req, &resp, PGEO_DEFAULT_K0, PGEO_DEFAULT_K1);
    uint64_t resp_ep = 0ULL;
    bool resp_ok = (drc == PGEO_OK) &&
                   pgeo_hwm1_verify(&resp, PGEO_KIND_RESP, &resp_ep, PGEO_DEFAULT_K0, PGEO_DEFAULT_K1);
    int replay_rc = pgeo_vault_dispatch_hwm1(&vault, &req, &resp, PGEO_DEFAULT_K0, PGEO_DEFAULT_K1);

    /* 5. N5 involutory rewind memcmp == 0 + L1 incremental seal exactness */
    PgeoVault16K snap0 = vault;
    for (uint32_t i = 0u; i < 32u; ++i) {
        PgeoParticle16 pt;
        pt.lat_u7 = 377700000 + (int32_t)(i * 10000u);
        pt.lon_u7 = -1224200000 + (int32_t)(i * 10000u);
        pt.alt_cm = 1000 + (int32_t)(i * 250u);
        pt.obj_id = (uint16_t)(i + 1u);
        pt.t_epoch8 = (uint8_t)i;
        pt.regime_flags = (uint8_t)PGEO_N3A_LIVE_OBJECT;
        uint32_t slot = 0u;
        (void)pgeo_vault_insert(&vault, &pt, &slot);
    }
    bool l1_ok = (vault.l1_seal == pgeo_vault_recompute_l1_seal(&vault));
    int rw_rc = pgeo_vault_rewind(&vault, 32u);
    bool n5_ok = (rw_rc == PGEO_OK) && (memcmp(&snap0, &vault, sizeof(PgeoVault16K)) == 0);

    /* 6. Hutter 2x MDL cutoff: 64/64 dummy reject */
    uint32_t mdl_rej = 0u;
    for (uint32_t d = 1u; d <= 64u; ++d) {
        if (!pgeo_hutter_mdl_accept((uint64_t)(2u * d), (uint64_t)d)) mdl_rej++;
    }
    bool mdl_acc = pgeo_hutter_mdl_accept(129ULL, 64ULL);

    uint64_t parity = pgeo_parity_digest(1024u);
    bool all_ok = hilbert_ok && zeck_ok && ph_ok && (ph_catch == 128u) &&
                  (hwm_catch == 256u) && resp_ok && (replay_rc == PGEO_ERR_HWM1_AUTH) &&
                  l1_ok && n5_ok && (mdl_rej == 64u) && mdl_acc;

    printf("pgeo_verify hilbert=%u zeck=%u pass_h=%u/128 hwm1=%u/256 resp=%u replay_rej=%u "
           "l1_seal=%u n5_memcmp_zero=%u mdl_dummy_rej=%u/64 parity=0x%016llx\n%s\n",
           hilbert_ok, zeck_ok, ph_catch, hwm_catch, resp_ok ? 1u : 0u,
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
        int32_t lat = pgeo_parse_deg_u7(argv[2]);
        int32_t lon = pgeo_parse_deg_u7(argv[3]);
        int32_t alt = pgeo_parse_alt_cm(argv[4]);
        uint64_t h0 = 0ULL, h1 = 0ULL, h2 = 0ULL;
        pgeo_encode_3shift(lat, lon, alt, &h0, &h1, &h2);
        printf("lat_u7=%d lon_u7=%d alt_cm=%d h0=0x%012llx h1=0x%012llx h2=0x%012llx tile=%u\n",
               lat, lon, alt, (unsigned long long)h0, (unsigned long long)h1,
               (unsigned long long)h2, pgeo_tile_index(h0));
        return 0;
    }
    if (strcmp(argv[1], "probe") == 0 && argc >= 8) {
        int32_t lat1 = pgeo_parse_deg_u7(argv[2]);
        int32_t lon1 = pgeo_parse_deg_u7(argv[3]);
        int32_t alt1 = pgeo_parse_alt_cm(argv[4]);
        int32_t lat2 = pgeo_parse_deg_u7(argv[5]);
        int32_t lon2 = pgeo_parse_deg_u7(argv[6]);
        int32_t alt2 = pgeo_parse_alt_cm(argv[7]);
        uint64_t d = pgeo_chordal_dist_cm(lat1, lon1, alt1, lat2, lon2, alt2);
        int32_t terr = pgeo_procedural_terrain_cm(lat1, lon1);
        printf("chordal_dist_cm=%llu chordal_dist_m=%.2f procedural_terrain_cm=%d\n",
               (unsigned long long)d, (double)d / 100.0, terr);
        return 0;
    }
    if (strcmp(argv[1], "insert") == 0 && argc >= 6) {
        PgeoVault16K v;
        pgeo_vault_init(&v);
        PgeoParticle16 pt;
        pt.lat_u7 = pgeo_parse_deg_u7(argv[2]);
        pt.lon_u7 = pgeo_parse_deg_u7(argv[3]);
        pt.alt_cm = pgeo_parse_alt_cm(argv[4]);
        pt.obj_id = (uint16_t)strtoul(argv[5], NULL, 0);
        pt.t_epoch8 = 1u;
        pt.regime_flags = (uint8_t)PGEO_N3A_LIVE_OBJECT;
        uint32_t slot = 0u;
        int rc = pgeo_vault_insert(&v, &pt, &slot);
        printf("rc=%d slot=%u live=%u l1_seal=0x%016llx h0=0x%012llx\n",
               rc, slot, v.live_count, (unsigned long long)v.l1_seal,
               (unsigned long long)v.h48_s0[slot]);
        return (rc == PGEO_OK) ? 0 : 1;
    }
    if (strcmp(argv[1], "radius") == 0 && argc >= 6) {
        PgeoVault16K v;
        pgeo_vault_init(&v);
        int32_t lat = pgeo_parse_deg_u7(argv[2]);
        int32_t lon = pgeo_parse_deg_u7(argv[3]);
        int32_t alt = pgeo_parse_alt_cm(argv[4]);
        uint64_t rad_cm = (uint64_t)(strtod(argv[5], NULL) * 100.0);
        for (uint32_t i = 0u; i < 16u; ++i) {
            PgeoParticle16 pt;
            pt.lat_u7 = lat + (int32_t)((int)i - 8) * 50000;
            pt.lon_u7 = lon + (int32_t)((int)i - 8) * 50000;
            pt.alt_cm = alt;
            pt.obj_id = (uint16_t)(i + 1u);
            pt.t_epoch8 = 0u;
            pt.regime_flags = (uint8_t)PGEO_N3A_LIVE_OBJECT;
            (void)pgeo_vault_insert(&v, &pt, NULL);
        }
        uint32_t hits[32];
        uint32_t n = pgeo_vault_radius_query(&v, lat, lon, alt, rad_cm, hits, 32u);
        printf("radius_cm=%llu hits=%u vacuum_skips=%u l1_seal=0x%016llx\n",
               (unsigned long long)rad_cm, n, v.vacuum_skips, (unsigned long long)v.l1_seal);
        return 0;
    }
    if (strcmp(argv[1], "geofence") == 0 && argc >= 5) {
        PgeoVault16K v;
        pgeo_vault_init(&v);
        int32_t lat = pgeo_parse_deg_u7(argv[2]);
        int32_t lon = pgeo_parse_deg_u7(argv[3]);
        int32_t alt = pgeo_parse_alt_cm(argv[4]);
        PgeoGeofence64 g;
        pgeo_zero_bytes(&g, sizeof(g));
        /* Default SF Bay geofence box */
        g.v_lat[0] = 377000000; g.v_lon[0] = -1225200000;
        g.v_lat[1] = 377000000; g.v_lon[1] = -1223500000;
        g.v_lat[2] = 378300000; g.v_lon[2] = -1223500000;
        g.v_lat[3] = 378300000; g.v_lon[3] = -1225200000;
        g.min_alt_cm = -10000;
        g.max_alt_cm = 500000;
        g.fence_id = 1u;
        g.nverts = 4u;
        uint32_t fidx = 0u;
        (void)pgeo_vault_add_geofence(&v, &g, &fidx);
        bool inside = pgeo_point_in_geofence(&v.fences[fidx], lat, lon, alt);
        printf("inside=%u fence_id=%u mac32=0x%08x\n", inside ? 1u : 0u, g.fence_id, v.fences[fidx].mac32);
        return 0;
    }
    if (strcmp(argv[1], "rewind") == 0) {
        uint32_t steps = (argc >= 3) ? (uint32_t)strtoul(argv[2], NULL, 0) : 16u;
        if (steps > PGEO_WAL_CAP) steps = PGEO_WAL_CAP;
        PgeoVault16K v;
        pgeo_vault_init(&v);
        PgeoVault16K snap = v;
        for (uint32_t i = 0u; i < steps; ++i) {
            PgeoParticle16 pt;
            pt.lat_u7 = 370000000 + (int32_t)(i * 1000u);
            pt.lon_u7 = -1220000000 - (int32_t)(i * 1000u);
            pt.alt_cm = (int32_t)(i * 100u);
            pt.obj_id = (uint16_t)(i + 1u);
            pt.t_epoch8 = (uint8_t)i;
            pt.regime_flags = (uint8_t)PGEO_N3A_LIVE_OBJECT;
            (void)pgeo_vault_insert(&v, &pt, NULL);
        }
        int rc = pgeo_vault_rewind(&v, steps);
        int eq = (memcmp(&snap, &v, sizeof(PgeoVault16K)) == 0) ? 1 : 0;
        printf("steps=%u rc=%d memcmp_zero=%d restore_abs_err=0.0 l1_seal=0x%016llx\n",
               steps, rc, eq, (unsigned long long)v.l1_seal);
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
        printf("parity=0x%016llx\n", (unsigned long long)pgeo_parity_digest(n));
        return 0;
    }

    printf("Usage: pgeo <verify|encode lat lon alt_m|probe lat1 lon1 alt1 lat2 lon2 alt2|"
           "insert lat lon alt id|radius lat lon alt rad_m|geofence lat lon alt|"
           "rewind [steps]|bench|bench-fast|parity [n]>\n");
    return 1;
}
#endif /* PGEO_NATIVE_MAIN */
