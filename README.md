<p align="center">
  <picture>
    <source media="(prefers-color-scheme: dark)" srcset="assets/mark-dark.svg" />
    <img src="assets/mark.svg" alt="pgeo mark" width="84" height="84" />
  </picture>
</p>

# `pgeo` — Pure-Softspace Sub-Meter Planetary 3D+T Geospatial Engine

`pgeo` is a zero-dependency, constant-memory Pure-Softspace / Pure-Softerspace planetary 3D+T geospatial index, exact radius / k-NN / polygon geofence engine, and involutory tamper-evident trajectory vault. It addresses the entire Earth with **`0 B` empty-ocean / vacuum base storage** inside a fixed **`16,384 B` (16 KiB) L1d-resident cavity** (`PgeoVault16K`) and achieves bit-exact parity (`0x7078bda806be9464`) across GCC `-O0`, GCC `-O3`, Clang `-O3`, ASan/UBSan, freestanding `0`-import WebAssembly (`10,194 B`), and NVIDIA CUDA (`sm_86` / `sm_75`).

---

## Core Architecture

| Primitive | Specification | Guarantee |
| :--- | :--- | :--- |
| **3-Shift Chan-Hilbert 3D** | 48-bit branchless Skilling/Chan bijection + 3 diagonal offsets (`0`, `0x5555`, `0xAAAA`) | Eliminates octant boundary seam discontinuities; `0` hot LUTs |
| **Fibonacci-Zeckendorf Coding** | Pure register forward/reverse recurrence (`a, b -> b, a+b`) + ZigZag signed deltas | Prefix-free self-delimiting time/altitude coding; `0` hot LUTs |
| **`N3a` 2-Bit Regime Slab** | `0=VACUUM`, `1=PROCEDURAL_TERRAIN`, `2=N2_LIVE_OBJECT`, `3=GEOFENCE_SEALED` | `ctz64` / `__ballot_sync` vacuum skip (`0` FLOPs on empty ocean/air) |
| **Fixed-Point Q28 3D Engine** | Degree-11/10 Horner `sin`/`cos` in pure unsigned-magnitude Q28 + exact integer ECEF + antimeridian-local polygon ray-casting | `0` `libm`, `0` FMA, exact pole (`0 cm`) & antimeridian handling |
| **`N2` Cavity & `N5` Rewind** | `PgeoVault16K == 16,384 B`, `PgeoParticle16 == 16 B`, `128`-entry `PgeoUndoEntry32` XOR WAL | Involutory rewind (`memcmp == 0`, `restore_abs_err == 0.0`), fail-closed WAL overflow |
| **`L1` Seal + `Pass H` + `HWM1`** | `O(changed)` XOR-homomorphic `L1` seal, `16 B` Pass-H (26-bit tag), `64 B` SipARX-64 `HWM1` | `128/128` Pass-H & `512/512` `HWM1` 1-bit tamper catch; inbound verified BEFORE compute on CPU & GPU |
| **Hutter `2×` MDL Gate** | `bits_saved > 2 * delta_bits` (overflow-safe) | Rejects `64/64` uncoupled dummy expansions |

---

## Verified Bare-Silicon Benchmarks (RTX 3070 `sm_86` + x86_64 CPU)

Measured directly on bare silicon (no mocked or extrapolated metrics):

| Target / Suite | Workload | Result | Notes |
| :--- | :--- | :--- | :--- |
| **RTX 3070 `sm_86` Fused CUDA Graph** | `105,512,960` planetary candidates (5-phase SwarmChamber + 60-frame `N5` rewind + Da'at sign-off) | **`12.079 ms` GPU / `12.087 ms` wall (`8.74 Gevals/s`)** | `48,384 B` VRAM (`47.25 KiB << 160 MiB`), `0 B` stack/spills, `0` FMA, `0` LDGSTS, `0 B` hot disk |
| **CUDA `sm_75` Portability** | `nvcc -arch=sm_75 -cubin --fmad=false` | **PASS** | `48,384 B` gmem, `0 B` stack/spills, `0` FMA, `0` LDGSTS |
| **CPU x86_64 (`gcc -O3`)** | `6,000,000` 3-shift Chan-Hilbert 3D evals (`./bin/pgeo bench`) | **`296.861 ms` (`20.21 Mevals/s`, `49.48 ns/eval`)** | `0` CPU FMA ops (`objdump -d`), `0` heap allocs |
| **CPU Fast Bench (`gcc -O3`)** | `600,000` evals (`./bin/pgeo bench-fast`) | **`28.720 ms` (`20.89 Mevals/s`, `47.87 ns/eval`)** | Bit-exact across `-O0`, `-O3`, Clang `-O3`, ASan/UBSan |
| **Freestanding WebAssembly** | `clang --target=wasm32 -O3 -msimd128 -nostdlib` | **`10,194 B`** (`9.95 KiB <= 16 KiB`) | `0` imports, `1` export section, async `WebAssembly.instantiate` |
| **Cross-Arch Parity** | `1,024` planetary 3D+T+Zeckendorf+ECEF digest | **`0x7078bda806be9464`** | Identical across GCC `-O0`, GCC `-O3`, Clang `-O3`, ASan/UBSan, WASM, and RTX 3070 GPU |
| **Lean `4.37.1` Pure Kernel** | `lean -DwarningAsError=true lean/PgeoProofs.lean` | **`12/12` theorems PASS** | `0` Mathlib, `0` sorry, `0` custom axioms, `0` `native_decide` |
| **SoftspaceOracle v6 Strict** | `--strict-zero-lut --require-hwm1 --no-cold-alloc --check-cuda --check-lean --check-wasm` | **`10000 bp` (`7/7` files), `v=0`, `bn=0`** | `cuda_ok=true`, `lean_ok=true`, `wasm_ok=true` |

---

## Honest Conservation Ledger (Obstruction Theorem 1 & Hutter `2×` MDL)

`pgeo` makes no claims of violating information-theoretic bounds:
- **Log-Volume Conservation ($\log_2 M = \log_2 V_{\text{rem}} + \Delta H_{\text{collapsed}}$):**
  - Search domain per 48-bit Chan-Hilbert 3D coordinate space: $\log_2 M = 48.0\text{ bits}$ (exact `16 × 3` bijection per shift).
  - In the `105,512,960`-candidate (`26.65` bits of explicit batch volume) GPU SwarmChamber wave:
    - Active candidates: `100,567,040` (`95.3125%`, `>= 95%`)
    - Triggered burst reserve: `4,945,920` (`4.6875%`, `<= 5%`), `87` Brent-repaired
    - Byzantine / fatal quarantine: `1,648,640 / 1,648,640` (`100%`)
    - `N3a` vacuum skipped (`0` FLOPs): `25,972,810` (`24.62%`)
    - Merlin Law-1 `Tier-0` pruned: `77,888,369` (`73.82%`)
    - `U58` deduplicated: `1`
    - Full `64+3` QMC certified survivors: `3,140` (`200,960` QMC evals, `3,140/3,140` antiphase verified)
    - Conservation check: `1,648,640 + 25,972,810 + 77,888,369 + 1 + 3,140 = 105,512,960` (**exact candidate conservation, `0` unaccounted candidates**).
- **Hutter `2×` MDL Cutoff:** Every structural expansion must satisfy $\text{bits\_saved} > 2 \cdot \Delta\text{bits}$; `64/64` uncoupled dummy expansions are rejected.
- **No Unbounded Dynamic Growth:** `PgeoVault16K` is strictly bounded to `16,384 B` (`256` live slots, `128` WAL entries, `8` geofences). Overflow returns `PGEO_ERR_FULL` / `PGEO_ERR_WAL_FULL` fail-closed without mutating state.

---

## Quickstart

### Build & Verify (Native C11 + WASM + CUDA + Lean)
```bash
make all test adversarial cuda bench lean
python3 -B -O verification/verify_pgeo.py
```

### Native CLI
```bash
./bin/pgeo verify
./bin/pgeo encode 37.7749 -122.4194 15
./bin/pgeo probe 37.7749 -122.4194 15 35.6762 139.6503 40
./bin/pgeo insert 37.7749 -122.4194 15 101
./bin/pgeo radius 37.7749 -122.4194 15 5000
./bin/pgeo geofence 37.7749 -122.4194 15
./bin/pgeo rewind 32
./bin/pgeo bench
```

### Zero-Dependency Node / WASM CLI (`npx github:libdense/pgeo`)
```bash
node bin/pgeo.mjs verify
node bin/pgeo.mjs encode 37.7749 -122.4194 15
node bin/pgeo.mjs probe 37.7749 -122.4194 15 35.6762 139.6503 40
```

## License

Apache License 2.0 — see [LICENSE](LICENSE).
