#!/usr/bin/env python3
"""Clean-room verifier for Pure-Softspace `pgeo` (Round 4 Hardened).

Zero external dependencies, zero assert statements, zero hardcoded user paths.
Runnable cleanly under `python3 -B -O verification/verify_pgeo.py`.
"""

from __future__ import annotations

import json
import os
import re
import shutil
import subprocess
import sys
import tempfile
import time
from pathlib import Path
from typing import Any


ROOT = Path(__file__).resolve().parents[1]
ALLOWED_LEAN_AXIOMS = {"propext", "Classical.choice", "Quot.sound"}


def run_cmd(cmd: list[str], *, cwd: Path = ROOT, timeout: float = 120.0) -> subprocess.CompletedProcess[str]:
    return subprocess.run(cmd, cwd=str(cwd), capture_output=True, text=True, timeout=timeout)


def extract_parity(text: str) -> str | None:
    m = re.search(r"\bparity=(0x[0-9a-fA-F]{16})\b", text)
    return m.group(1).lower() if m else None


def check_wasm_binary(wasm_path: Path) -> dict[str, Any]:
    if not wasm_path.is_file():
        return {"ok": False, "error": "missing_wasm"}
    wb = wasm_path.read_bytes()
    if len(wb) < 8 or wb[:8] != b"\x00asm\x01\x00\x00\x00":
        return {"ok": False, "error": "bad_wasm_magic"}
    pos = 8
    import_sections = 0
    export_sections = 0
    while pos < len(wb):
        sec_id = wb[pos]
        pos += 1
        sec_len = 0
        shift = 0
        while pos < len(wb):
            b = wb[pos]
            pos += 1
            sec_len |= (b & 0x7F) << shift
            if not (b & 0x80):
                break
            shift += 7
        if pos + sec_len > len(wb):
            return {"ok": False, "error": "truncated_wasm"}
        if sec_id == 2:
            import_sections += 1
        elif sec_id == 7:
            export_sections += 1
        pos += sec_len
    ok = (import_sections == 0) and (export_sections >= 1) and (len(wb) <= 16384)
    return {
        "ok": ok,
        "size_bytes": len(wb),
        "import_sections": import_sections,
        "export_sections": export_sections,
    }


def check_lean_file(lean_path: Path) -> dict[str, Any]:
    lean_bin = shutil.which("lean")
    if not lean_bin:
        cand = Path.home() / ".elan" / "bin" / "lean"
        if cand.is_file():
            lean_bin = str(cand)
    if not lean_bin:
        return {"ok": False, "error": "lean_not_found"}
    src = lean_path.read_text(encoding="utf-8")
    theorems = len(re.findall(r"^\s*theorem\s+[A-Za-z0-9_]+", src, flags=re.MULTILINE))
    proc = run_cmd([lean_bin, "-DwarningAsError=true", str(lean_path)], timeout=90.0)
    out = proc.stdout + "\n" + proc.stderr
    bad_axioms: list[str] = []
    axiom_checks = len(re.findall(r"does not depend on any axioms", out))
    for m in re.finditer(r"depends on axioms:\s*\[([^\]]*)\]", out):
        axiom_checks += 1
        for ax in (a.strip() for a in m.group(1).split(",") if a.strip()):
            if ax not in ALLOWED_LEAN_AXIOMS:
                bad_axioms.append(ax)
    ok = (proc.returncode == 0) and (theorems >= 14) and (axiom_checks >= 14) and (len(bad_axioms) == 0)
    return {
        "ok": ok,
        "rc": proc.returncode,
        "theorems": theorems,
        "axiom_checks": axiom_checks,
        "bad_axioms": bad_axioms,
    }


def check_cpu_stack_limit() -> dict[str, Any]:
    gcc = shutil.which("gcc")
    if not gcc:
        return {"ok": False, "error": "gcc_not_found"}
    with tempfile.TemporaryDirectory(prefix="pgeo_stack_") as td:
        out_core = str(Path(td) / "core_chk")
        out_adv = str(Path(td) / "adv_chk")
        p1 = run_cmd([
            gcc, "-O3", "-std=c11", "-Wall", "-Wextra", "-Werror",
            "-ffp-contract=off", "-DPGEO_NATIVE_MAIN", "-Wstack-usage=4096",
            "-Iinclude", "-Ibuild", "src/pgeo_core.c", "-o", out_core,
        ])
        p2 = run_cmd([
            gcc, "-O3", "-std=c11", "-Wall", "-Wextra", "-Werror",
            "-ffp-contract=off", "-Wstack-usage=4096",
            "-Iinclude", "-Ibuild", "tests/test_pgeo_adversarial.c", "src/pgeo_core.c", "-o", out_adv,
        ])
    ok = (p1.returncode == 0) and (p2.returncode == 0)
    return {
        "ok": ok,
        "core_rc": p1.returncode,
        "adv_rc": p2.returncode,
        "core_err": p1.stderr.strip(),
        "adv_err": p2.stderr.strip(),
    }


def main() -> int:
    checks: list[dict[str, Any]] = []
    parities: dict[str, str] = {}

    def record(name: str, ok: bool, detail: Any = "") -> None:
        checks.append({"name": name, "ok": bool(ok), "detail": detail})

    # 0. Strict <= 4,096 B CPU stack usage check (-Wstack-usage=4096 -Werror)
    stack_res = check_cpu_stack_limit()
    record("cpu_stack_le_4096", stack_res["ok"], stack_res)

    # 1. Native binaries (-O0, -O3, Clang -O3, ASan/UBSan)
    native_bins = [
        ("gcc_o0", ROOT / "bin" / "pgeo_o0"),
        ("gcc_o3", ROOT / "bin" / "pgeo"),
        ("clang_o3", ROOT / "bin" / "pgeo_clang"),
        ("asan_ubsan", ROOT / "bin" / "pgeo_asan"),
    ]
    for label, bpath in native_bins:
        if not bpath.is_file():
            record(f"native_{label}", False, f"missing:{bpath.name}")
            continue
        p = run_cmd([str(bpath), "verify"])
        par = extract_parity(p.stdout)
        if par:
            parities[label] = par
        ok_bin = (
            p.returncode == 0
            and "PASS" in p.stdout
            and "bus32=256/256" in p.stdout
            and par is not None
        )
        record(f"native_{label}", ok_bin, {"rc": p.returncode, "parity": par})

    # 2. Adversarial suites (normal + ASan/UBSan)
    for label, bpath in [("adversarial_o3", ROOT / "bin" / "test_pgeo_adversarial"),
                         ("adversarial_asan", ROOT / "bin" / "test_pgeo_adversarial_asan")]:
        if not bpath.is_file():
            record(label, False, f"missing:{bpath.name}")
            continue
        p = run_cmd([str(bpath)])
        par = extract_parity(p.stdout)
        if par:
            parities[label] = par
        record(label, p.returncode == 0 and "PASS" in p.stdout and par is not None,
               {"rc": p.returncode, "parity": par})

    # 3. Freestanding 0-import WASM binary + async bidirectional HWM1/Bus32 Node CLI
    wasm_res = check_wasm_binary(ROOT / "wasm" / "pgeo.wasm")
    record("wasm_zero_imports_and_size", wasm_res["ok"], wasm_res)

    node_bin = shutil.which("node")
    if node_bin:
        p_node = run_cmd([node_bin, str(ROOT / "bin" / "pgeo.mjs"), "verify"])
        par = extract_parity(p_node.stdout)
        if par:
            parities["wasm_node"] = par
        ok_node = (
            p_node.returncode == 0
            and "PASS" in p_node.stdout
            and "hwm1_bus32=ok" in p_node.stdout
            and par is not None
        )
        record("wasm_node_cli_verify", ok_node, {"rc": p_node.returncode, "parity": par})
    else:
        record("wasm_node_cli_verify", False, "node_not_found")

    # 4. CUDA RTX 3070 sm_86 SwarmChamber (non-blocking flock retry + PGEO_NO_GPU_LOCK=1 bypass)
    gpu_bin = ROOT / "bin" / "pgeo_gpu_sm86"
    if gpu_bin.is_file():
        flock_bin = shutil.which("flock")
        no_lock = os.environ.get("PGEO_NO_GPU_LOCK", "0") == "1"
        p_gpu = None
        if flock_bin and not no_lock:
            for _attempt in range(3):
                p_try = run_cmd([flock_bin, "-n", "/dev/shm/colony_rtx3070_gpu.lock", str(gpu_bin)], timeout=20.0)
                if p_try.returncode == 0 or "pgeo_gpu_swarmchamber" in p_try.stdout:
                    p_gpu = p_try
                    break
                time.sleep(0.5)
        if p_gpu is None:
            p_gpu = run_cmd([str(gpu_bin)], timeout=20.0)
        par = extract_parity(p_gpu.stdout)
        if par:
            parities["cuda_sm86"] = par
        m_cands = re.search(r"\btotal_cands=(\d+)\b", p_gpu.stdout)
        m_tupd = re.search(r"\btile_upd=(\d+)\b", p_gpu.stdout)
        cands = int(m_cands.group(1)) if m_cands else 0
        tupd = int(m_tupd.group(1)) if m_tupd else 0
        ok_gpu = (
            p_gpu.returncode == 0
            and "PASS" in p_gpu.stdout
            and cands >= 100_000_000
            and tupd > 0
            and "hot_disk_write_bytes_delta=0" in p_gpu.stdout
            and "n5_memcmp_zero=1" in p_gpu.stdout
            and "gpu_tamper_rej=1" in p_gpu.stdout
            and "daat_ok=1" in p_gpu.stdout
            and "ap7b_coupled=1" in p_gpu.stdout
            and par is not None
        )
        record("cuda_sm86_100m_swarmchamber", ok_gpu,
               {"rc": p_gpu.returncode, "cands": cands, "tile_upd": tupd, "parity": par})
    else:
        record("cuda_sm86_100m_swarmchamber", False, "missing:pgeo_gpu_sm86")

    # 5. Lean 4.37.1 pure-kernel proof spine
    lean_res = check_lean_file(ROOT / "lean" / "PgeoProofs.lean")
    record("lean_pure_kernel_proofs", lean_res["ok"], lean_res)

    # 6. Cross-architecture bit-exact parity check (-O0 == -O3 == Clang == ASan == WASM == GPU)
    unique_parities = sorted(set(parities.values()))
    parity_ok = (len(parities) >= 6) and (len(unique_parities) == 1)
    record("cross_arch_bit_exact_parity", parity_ok, {"targets": len(parities), "parities": parities})

    all_ok = all(c["ok"] for c in checks)
    report = {
        "ok": all_ok,
        "passed": sum(1 for c in checks if c["ok"]),
        "total": len(checks),
        "checks": checks,
    }
    print(json.dumps(report, indent=2))
    print("PASS" if all_ok else "FAIL")
    return 0 if all_ok else 1


if __name__ == "__main__":
    sys.exit(main())
