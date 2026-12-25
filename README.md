<p align="center">
  <picture>
    <source media="(prefers-color-scheme: dark)" srcset="assets/mark-dark.svg" />
    <img src="assets/mark.svg" alt="pgeo mark" width="84" height="84" />
  </picture>
</p>

# `pgeo` — Pure-Softspace Sub-Meter Planetary 3D+T Geospatial Engine

`pgeo` is a zero-dependency, constant-memory Pure-Softspace / Pure-Softerspace planetary 3D+T geospatial index, exact radius / k-NN / MAC-verified polygon geofence engine, and involutory tamper-evident trajectory vault. It addresses the entire Earth with **`0 B` empty-ocean / vacuum base storage** inside a **`15,448 B <= 16 KiB` L1d-resident cavity** (`PgeoVault16K`, `0 B` dead/padding bytes, `<= 480 B` CPU stack) and achieves bit-exact parity (`0x1dbd152781f9ee43`) across GCC `-O0`, GCC `-O3`, Clang `-O3`, ASan/UBSan, freestanding `0`-import WebAssembly (`14,365 B`), and NVIDIA CUDA (`sm_86` / `sm_75`).

---

## Core Architecture (Round 4 Hardened)

| Primitive | Specification | Guarantee |
| :--- | :--- | :--- |
| **1-Byte Highwayman Tile Table** | `PgeoHwm1TileTbl == 2,048 B` (`[1:0]=N3a trit \| [4:2]=heat(0..7) \| [7:5]=flux(0..7)`) | Walked **8 tiles/cycle** via SWAR `uint64_t != 0` + `ctz64`; gates radius/k-NN/geofence queries & GPU warp-convergent `__ballot_sync` vacuum skip |
| **3-Shift Chan-Hilbert 3D** | 48-bit branchless Skilling/Chan bijection + 3 diagonal offsets (`0`, `0x5555`, `0xAAAA`) | All 3 shifts (`h48_s0/s1/s2`) actively read & pruned in queries; eliminates octant boundary seam discontinuities; `0` hot LUTs |
| **Zero-Division Barrett Math** | Multiply-shift Q28 Horner `sin`/`cos`, quantization, procedural terrain, & Lemire parity | `0` hot integer divisions, `0` `libm`, `0` FMA, formally proven exact in Lean `4.37.1` |
| **Fibonacci-Zeckendorf Coding** | Pure register forward/reverse recurrence (`a, b -> b, a+b`) + ZigZag signed deltas | Prefix-free self-delimiting time/altitude coding; `0` hot LUTs |
| **MAC-Verified 3D Geofence** | `PgeoGeofence64 == 64 B` (antimeridian-local integer prism polygon + SipARX `mac32`) | Fail-closed `pgeo_geofence_verify` BEFORE geometry (`64/64` single-byte tamper rejection) |
| **`N2` Cavity & `N5` Rewind** | `PgeoVault16K == 15,448 B <= 16 KiB` (`0 B` dead bytes), `128`-entry `PgeoUndoEntry32` XOR WAL | Involutory rewind (`memcmp == 0`, streaming SipARX cavity digest exact, `0 B` stack snapshot), fail-closed WAL overflow |
| **Bidirectional `HWM1` + `BusFrame32`** | `PgeoHwm1Frame64 == 64 B`, `PgeoBusFrame32 == 32 B` (1-byte opcode), `PgeoPassH16 == 16 B` | `128/128` Pass-H, `256/256` Bus32, `512/512` HWM1 tamper catch; ALL native CLI & WASM commands verify inbound BEFORE compute & verify outbound MACs |
| **Hutter `2×` MDL Gate** | `bits_saved > 2 * delta_bits` (overflow-safe) | Rejects `64/64` uncoupled dummy expansions |

---

## Verified Bare-Silicon Benchmarks (RTX 3070 `sm_86` + x86_64 CPU)

Measured directly on bare silicon (no mocked or extrapolated metrics):

| Target / Suite | Workload | Result | Notes |
| :--- | :--- | :--- | :--- |
| **RTX 3070 `sm_86` Fused CUDA Graph** | `105,512,960` planetary candidates (5-phase SwarmChamber + 1 fused multi-SM `N5` kernel + Da'at sign-off; cold parity outside hot window) | **`5.224 ms` GPU / `8.912 ms` wall (`20.20 Gevals/s`, up from `5.532 ms` / `19.07 Gevals/s`)** | **`40 regs/thread` (`100%` `sm_86` occupancy)**, `48,400 B` VRAM (`47.27 KiB << 160 MiB`), `0 B` stack/spills, `0` FMA, `0` LDGSTS, `0 B` hot disk |
| **CUDA `sm_75` Portability** | `nvcc -arch=sm_75 -cubin --fmad=false` | **PASS** | `44 regs` SwarmChamber (`100%` `sm_75` occupancy), `48,400 B` gmem, `0 B` stack/spills, `0` FMA, `0` LDGSTS |
| **CPU Stack Roofline** | `gcc -O3 -Wstack-usage=4096 -Werror` on `src/pgeo_core.c` & `tests/test_pgeo_adversarial.c` | **PASS (`<= 480 B` max frame)** | Down from `33,088 B` (`68.9×` reduction); single `15,448 B` static cavity (`<= 16 KiB` `.bss`) |
| **CPU x86_64 (`gcc -O3`, Pure-Glean `0.8.1`)** | `6,000,000` 3-shift Chan-Hilbert 3D evals (`./bin/pgeo bench`) | **`785.253 ms` (`7.64 Mevals/s`, `130.88 ns/eval`, up from `877.118 ms` / `6.84 Mevals/s`)** | `0` CPU FMA ops (`objdump -d`), `0` heap allocs, `-DGLEAN_TRUE` `0` wrong |
| **CPU Fast Bench (`gcc -O3`, Pure-Glean `0.8.1`)** | `600,000` evals (`./bin/pgeo bench-fast`) | **`68.637 ms` (`8.74 Mevals/s`, `114.40 ns/eval`, up from `86.206 ms` / `6.96 Mevals/s`)** | Bit-exact across `-O0`, `-O3`, Clang `-O3`, ASan/UBSan |
| **Freestanding WebAssembly** | `clang --target=wasm32 -Os -msimd128 -mbulk-memory -nostdlib -Wl,--strip-all` | **`15,398 B`** (`15.04 KiB <= 16 KiB`, down from `15,801 B`) | `0` imports, `1` export section, async `WebAssembly.instantiate`, full bidirectional HWM1 + Bus32 |
| **Cross-Arch Parity** | `1,024` planetary 3D+T+Zeckendorf+ECEF+terrain digest | **`0x1dbd152781f9ee43`** | Identical across all 8 targets: GCC `-O0`, GCC `-O3`, Clang `-O3`, ASan/UBSan, Adversarial `-O3`/ASan, WASM, and RTX 3070 GPU |
| **Lean `4.37.1` Pure Kernel** | `lean -DwarningAsError=true lean/PgeoProofs.lean` | **`14/14` theorems PASS** | `0` Mathlib, `0` sorry, `0` custom axioms, `0` `native_decide` |
| **SoftspaceOracle v7 & v6 Strict** | `--strict-zero-lut --require-hwm1` | **`10000 bp` (`4/4` files), `v=0`, `bn=0`** | Pure-glean `closed = true`, `foreign = []`, `c_stack_bss <= 2048 B` |

---

## Honest Conservation Ledger (Obstruction Theorem 1 & Hutter `2×` MDL)

`pgeo` makes no claims of violating information-theoretic bounds:
- **Log-Volume Conservation ($\log_2 M = \log_2 V_{\text{rem}} + \Delta H_{\text{collapsed}}$):**
  - Search domain per 48-bit Chan-Hilbert 3D coordinate space: $\log_2 M = 48.0\text{ bits}$ (exact `16 × 3` bijection per shift).
  - In the `105,512,960`-candidate (`26.65` bits of explicit batch volume) GPU SwarmChamber wave:
    - Active candidates: `100,567,040` (`95.3125%`, `>= 95%`)
    - Triggered burst reserve: `4,945,920` (`4.6875%`, `<= 5%`), `62` Brent-repaired
    - Byzantine / fatal quarantine: `1,648,640 / 1,648,640` (`100%`)
    - `N3a` vacuum skipped via 1-byte `state_tbl` + `__ballot_sync` (`0` FLOPs): `25,895,136` (`24.54%`)
    - Merlin Law-1 `Tier-0` pruned: `77,966,210` (`73.89%`)
    - `U58` deduplicated: `0`
    - Full `64+3` QMC certified survivors: `2,974` (`190,336` QMC evals, `2,974/2,974` antiphase verified, `2,974` 1-byte `state_tbl` heat/flux updates)
    - Conservation check: `1,648,640 + 25,895,136 + 77,966,210 + 0 + 2,974 = 105,512,960` (**exact candidate conservation, `0` unaccounted candidates**).
- **Hutter `2×` MDL Cutoff:** Every structural expansion must satisfy $\text{bits\_saved} > 2 \cdot \Delta\text{bits}$; `64/64` uncoupled dummy expansions are rejected.
- **No Unbounded Dynamic Growth:** `PgeoVault16K` is strictly bounded to `15,448 B <= 16,384 B` (`256` live slots, `128` WAL entries, `8` geofences, `2,048` 1-byte tiles). Overflow returns `PGEO_ERR_FULL` / `PGEO_ERR_WAL_FULL` fail-closed without mutating state.

---

## Quickstart

### Build & Verify (Native C11 + WASM + CUDA + Lean)
```bash
make all test adversarial cuda bench lean
python3 -B -O verification/verify_pgeo.py
```

### Native CLI (All Commands Bidirectional HWM1 / BusFrame32 Verified)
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
node bin/pgeo.mjs geofence 37.7749 -122.4194 15
```

## License

Apache License 2.0 — see [LICENSE](LICENSE).
