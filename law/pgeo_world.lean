import glean.speak
open glean

/-!
  pgeo / law/pgeo_world.lean
  Closed-world, proof-carrying pure glean 0.8.1 Planetary 3D+T Geospatial World:
    - `pgeo_hilbert3d_axes` / `_back`   : Branchless constant-time Skilling/Chan 3D Hilbert axes transform
    - `pgeo_hilbert48_encode` / `_back` : 3-Shift Chan-Hilbert 3D + reversible 48-bit key pack/unpack
    - `pgeo_tile_step` / `_back`        : `PgeoHwm1TileTbl` reversible 1-byte [2b N3a|3b heat|3b flux] transition
    - `pgeo_radius_score_step` / `_back`: N3a vacuum-skip + 3-shift Chan-Hilbert + octahedral LB + chordal radius scoring
    - `pgeo_geofence_edge` / `_back`    : Antimeridian-safe 2D polygon ray-cast edge-crossing parity step
    - `pgeo_geofence_score` / `_back`   : Fail-closed MAC + 3D altitude prism + polygon parity geofence hit commit
    - `pgeo_n5_vault_step` / `_back`    : Involutory N5 XOR trajectory insert/update + L1 seal + tile transition & auto rewind
    - `pgeo_n5_move_two_tile` / `_back` : Involutory N5 XOR cross-tile trajectory move (old+new tiles) + L1 seal & auto rewind

  ZERO hand-written inverses, ZERO foreign calls (`closed = true`, `foreign = []`),
  ZERO hot LUTs, ZERO FMA, ZERO libm, ZERO struct padding bytes (88 B exact).
-/

world pgeo_world closed where
  registers
    h48[z < 1]            : u64       -- 48-bit 3D Chan-Hilbert key
    slot_w0[z < 1]        : u64       -- packed PgeoParticle16 word 0 (lat_u7 | lon_u7)
    slot_w1[z < 1]        : u64       -- packed PgeoParticle16 word 1 (alt_cm | obj_id | epoch | flags)
    l1_seal[z < 1]        : u64       -- L1 O(changed) incremental XOR seal
    occ_word[z < 1]       : u64       -- 64-bit vault occupancy mask word
    epoch[z < 1]          : u64       -- monotonic vault trajectory epoch
    log_vol_q16[z < 1]    : u64       -- effective log-volume collapsed accumulator (Q16)
    live_count[z < 1]     : u32       -- active live particle count
    wal_depth[z < 1]      : u32       -- N5 trajectory WAL depth
    score_hits[z < 1]     : u32       -- radius / geofence scoring hit counter
    vac_skips[z < 1]      : u32       -- N3a vacuum skip counter
    fence_parity[z < 1]   : u32       -- 2D polygon ray-cast parity accumulator
    x0[z < 1]             : u16       -- 16-bit quantized X / lat axis
    x1[z < 1]             : u16       -- 16-bit quantized Y / lon axis
    x2[z < 1]             : u16       -- 16-bit quantized Z / alt axis
    hpad[z < 1]           : u16       -- explicit 2-byte alignment register (0 padding)
    tile_state[z < 1]     : u8        -- PgeoHwm1TileTbl active tile [2b N3a|3b heat|3b flux]
    tile_prev[z < 1]      : u8        -- reversible N5 tile undo byte (0 before op, prev after)
    old_tile_state[z < 1] : u8        -- previous tile state on cross-tile trajectory move
    old_tile_prev[z < 1]  : u8        -- reversible N5 old-tile undo byte
    bbit[k]               : u32 lent  -- branchless constant-time Hilbert bit-select lent wire
    swp[k]                : u32 lent  -- branchless constant-time Hilbert swap-mask lent wire
  fns
    pg_u16(x) = x & 65535
    pg_u32(x) = x & 4294967295
    pg_mask(b) = subl(0, b)

    -- O(1) parallel prefix-XOR of (x >> 1) for 16-bit Gray->binary inverse (4 XORs vs 15-iter loop)
    pg_px1(x) = x ^ shrl(x, 1)
    pg_px2(x) = x ^ shrl(x, 2)
    pg_px4(x) = x ^ shrl(x, 4)
    pg_px8(x) = x ^ shrl(x, 8)
    pg_prefix_xor_shr1(x) = pg_px8(pg_px4(pg_px2(pg_px1(shrl(x, 1)))))

    -- Zero-LUT 16-bit <-> 48-bit 1-by-2 Morton/Hilbert bit spread & compact
    pg_p1(x) = (x | shll(x, 16)) & 4278190335
    pg_p2(x) = (x | shll(x, 8)) & 1031043870735
    pg_p3(x) = (x | shll(x, 4)) & 13403570319555
    pg_p4(x) = (x | shll(x, 2)) & 40210710958665
    pg_part1by2(v) = pg_p4(pg_p3(pg_p2(pg_p1(v & 65535))))
    pg_interleave48(a, b, c) = shll(pg_part1by2(a), 2) | shll(pg_part1by2(b), 1) | pg_part1by2(c)

    pg_c1(x) = x & 40210710958665
    pg_c2(x) = (x | shrl(x, 2)) & 13403570319555
    pg_c3(x) = (x | shrl(x, 4)) & 1031043870735
    pg_c4(x) = (x | shrl(x, 8)) & 4278190335
    pg_compact1by2(x) = (pg_c4(pg_c3(pg_c2(pg_c1(x)))) | shrl(pg_c4(pg_c3(pg_c2(pg_c1(x)))), 16)) & 65535

    -- PgeoHwm1TileTbl 1-byte [2b N3a trit | 3b heat | 3b flux] pure transitions
    pg_tile_trit(b) = b & 3
    pg_tile_heat(b) = shrl(b, 2) & 7
    pg_tile_flux(b) = shrl(b, 5) & 7
    pg_tile_pack(tr, ht, fl) = (tr & 3) | shll(ht & 7, 2) | shll(fl & 7, 5)
    pg_tile_bump_live(b) = pg_tile_pack((pg_tile_trit(b) ^ 3) ? 2 : 3, pg_tile_heat(b) < 7 ? pg_tile_heat(b) + 1 : 7, (pg_tile_flux(b) + 1) & 7)
    pg_tile_drop_live(b) = (pg_tile_trit(b) ^ 2) ? pg_tile_pack(pg_tile_trit(b), 0 < pg_tile_heat(b) ? pg_tile_heat(b) - 1 : 0, (pg_tile_flux(b) + 1) & 7) : (pg_tile_heat(b) < 2 ? 0 : pg_tile_pack(2, pg_tile_heat(b) - 1, (pg_tile_flux(b) + 1) & 7))
    pg_tile_seal_fence(b) = pg_tile_pack(3, pg_tile_heat(b), pg_tile_flux(b) < 7 ? pg_tile_flux(b) + 1 : 7)
    pg_tile_flux_tick(b) = pg_tile_pack(pg_tile_trit(b), pg_tile_heat(b), (pg_tile_flux(b) + 1) & 7)
    pg_tile_next(b, m) = m < 1 ? pg_tile_bump_live(b) : (m < 2 ? pg_tile_drop_live(b) : (m < 3 ? pg_tile_seal_fence(b) : pg_tile_flux_tick(b)))

    -- 3-Shift Chan-Hilbert minimum gap & radius scoring pure helpers
    pg_abs_diff(a, b) = a < b ? subl(b, a) : subl(a, b)
    pg_min2(a, b) = a < b ? a : b
    pg_chan3_min_gap(a0, a1, a2, b0, b1, b2) = pg_min2(pg_min2(pg_abs_diff(a0, b0), pg_abs_diff(a1, b1)), pg_abs_diff(a2, b2))
    pg_tile_is_vac(b) = (b & 3) ? 0 : 1
    pg_radius_fast_accept(h_gap, rad) = h_gap ? 0 : (69999 < rad ? 1 : 0)
    pg_radius_hit(b, h_gap, lb, dist, rad) = pg_tile_is_vac(b) ? 0 : (pg_radius_fast_accept(h_gap, rad) ? 1 : (rad < lb ? 0 : (rad < dist ? 0 : 1)))
    pg_radius_logvol(b, h_gap, lb, rad) = pg_tile_is_vac(b) ? 0 : (pg_radius_fast_accept(h_gap, rad) ? 65536 : (rad < lb ? 65536 : 0))

    -- Zero-division exact geofence polygon edge-crossing & fail-closed MAC gate
    pg_scale_div16(x) = x < 0 ? subl(0, shrl(subl(0, x), 4)) : shrl(x, 4)
    pg_fence_cross(yi, yj, xi, xj) = subl(mull(pg_scale_div16(xi), pg_scale_div16(yj)), mull(pg_scale_div16(xj), pg_scale_div16(yi)))
    pg_fence_edge_toggle(yi, yj, xi, xj) = (0 < yi) ? ((0 < yj) ? 0 : (pg_fence_cross(yi, yj, xi, xj) < 0 ? 1 : 0)) : ((0 < yj) ? (0 < pg_fence_cross(yi, yj, xi, xj) ? 1 : 0) : 0)
    pg_geofence_hit(mac_got, mac_exp, alt_cm, min_alt, max_alt, parity) = (mac_got ^ mac_exp) ? 0 : (alt_cm < min_alt ? 0 : (max_alt < alt_cm ? 0 : (parity & 1)))

/-- 1. Branchless constant-time Skilling/Chan 3D Hilbert axes transform (`_back` = exact raw decode). -/
law pgeo_hilbert3d_axes() of pgeo_world {
  each step < 15 {
    let s = 15 - step
    let P = subl(shll(1, s), 1)
    -- i = 0
    borrow bbit[1] {
      bbit[0] ^= shrl(x0[0], s) & 1
      x0[0] ^= P & pg_mask(bbit[0])
      bbit[0] ^= shrl(x0[0], s) & 1
    }
    -- i = 1
    borrow bbit[1] {
      bbit[0] ^= shrl(x1[0], s) & 1
      {
        let m1 = pg_mask(bbit[0])
        x0[0] ^= P & m1
        borrow swp[1] {
          swp[0] ^= (x0[0] ^ x1[0]) & P & (~m1)
          x0[0] ^= swp[0]
          x1[0] ^= swp[0]
          swp[0] ^= (x0[0] ^ x1[0]) & P & (~m1)
        }
      }
      bbit[0] ^= shrl(x1[0], s) & 1
    }
    -- i = 2
    borrow bbit[1] {
      bbit[0] ^= shrl(x2[0], s) & 1
      {
        let m2 = pg_mask(bbit[0])
        x0[0] ^= P & m2
        borrow swp[1] {
          swp[0] ^= (x0[0] ^ x2[0]) & P & (~m2)
          x0[0] ^= swp[0]
          x2[0] ^= swp[0]
          swp[0] ^= (x0[0] ^ x2[0]) & P & (~m2)
        }
      }
      bbit[0] ^= shrl(x2[0], s) & 1
    }
  }
  -- Gray encode + O(1) parallel prefix XOR (4 XORs; exact uncompute via shrl(x2[0], 1))
  x1[0] ^= x0[0]
  x2[0] ^= x1[0]
  borrow bbit[1] {
    bbit[0] ^= pg_prefix_xor_shr1(x2[0])
    x0[0] ^= bbit[0]
    x1[0] ^= bbit[0]
    x2[0] ^= bbit[0]
    bbit[0] ^= shrl(x2[0], 1)
  }
}

/-- 2. Complete 3-Shift Chan-Hilbert 3D encode + 48-bit key pack (`_back` = exact unpack + decode + unshift). -/
law pgeo_hilbert48_encode(shift_off) of pgeo_world {
  x0[0] += pg_u16(shift_off)
  x1[0] += pg_u16(shift_off)
  x2[0] += pg_u16(shift_off)
  do pgeo_hilbert3d_axes
  h48[0] ^= pg_interleave48(x0[0], x1[0], x2[0])
  x0[0] ^= pg_compact1by2(shrl(h48[0], 2))
  x1[0] ^= pg_compact1by2(shrl(h48[0], 1))
  x2[0] ^= pg_compact1by2(h48[0])
}

/-- 3. Reversible PgeoHwm1TileTbl 1-byte state transition (0=bump_live, 1=drop_live, 2=seal_fence, 3=flux_tick). -/
law pgeo_tile_step(tile_mode) of pgeo_world {
  tile_prev[0] ^= pg_tile_next(tile_state[0], tile_mode)
  tile_state[0] <-> tile_prev[0]
}

/-- 4. Radius scoring step: N3a vacuum-skip + 3-shift Chan-Hilbert fast-accept + octahedral LB prune + chordal check. -/
law pgeo_radius_score_step(qh0, qh1, qh2, h0, h1, h2, lb_cm, dist_cm, radius_cm) of pgeo_world {
  let h_gap = pg_chan3_min_gap(h0, h1, h2, qh0, qh1, qh2)
  vac_skips[0]   += pg_tile_is_vac(tile_state[0])
  score_hits[0]  += pg_radius_hit(tile_state[0], h_gap, lb_cm, dist_cm, radius_cm)
  log_vol_q16[0] += pg_radius_logvol(tile_state[0], h_gap, lb_cm, radius_cm)
}

/-- 5. Geofence polygon ray-cast edge-crossing parity toggle (`_back` = exact parity untoggle). -/
law pgeo_geofence_edge(yi, yj, xi, xj) of pgeo_world {
  fence_parity[0] ^= pg_fence_edge_toggle(yi, yj, xi, xj)
}

/-- 6. Fail-closed MAC-verified geofence 3D prism scoring commit (`_back` = exact hit undo). -/
law pgeo_geofence_score(mac_got, mac_exp, alt_cm, min_alt, max_alt) of pgeo_world {
  score_hits[0] += pg_geofence_hit(mac_got, mac_exp, alt_cm, min_alt, max_alt, fence_parity[0])
}

/-- 7. Involutory N5 XOR trajectory vault insert/same-tile update + L1 seal + tile transition (`_back` = exact rewind). -/
law pgeo_n5_vault_step(xor_w0, xor_w1, xor_seal, occ_bit_mask, live_delta, tile_mode) of pgeo_world {
  slot_w0[0]    ^= xor_w0
  slot_w1[0]    ^= xor_w1
  l1_seal[0]    ^= xor_seal
  occ_word[0]   ^= occ_bit_mask
  live_count[0] += live_delta
  wal_depth[0]  += 1
  epoch[0]      += 1
  tile_prev[0]  ^= pg_tile_next(tile_state[0], tile_mode)
  tile_state[0] <-> tile_prev[0]
}

/-- 8. Involutory N5 XOR cross-tile trajectory move (old tile drop_live + new tile bump_live + L1 seal + `_back` rewind). -/
law pgeo_n5_move_two_tile(xor_w0, xor_w1, xor_seal) of pgeo_world {
  slot_w0[0]        ^= xor_w0
  slot_w1[0]        ^= xor_w1
  l1_seal[0]        ^= xor_seal
  wal_depth[0]      += 1
  epoch[0]          += 1
  old_tile_prev[0]  ^= pg_tile_drop_live(old_tile_state[0])
  old_tile_state[0] <-> old_tile_prev[0]
  tile_prev[0]      ^= pg_tile_bump_live(tile_state[0])
  tile_state[0]     <-> tile_prev[0]
}

def main : IO Unit := speak "" pgeo_world [
  pgeo_hilbert3d_axes.c,
  pgeo_hilbert48_encode.c,
  pgeo_tile_step.c,
  pgeo_radius_score_step.c,
  pgeo_geofence_edge.c,
  pgeo_geofence_score.c,
  pgeo_n5_vault_step.c,
  pgeo_n5_move_two_tile.c
]
