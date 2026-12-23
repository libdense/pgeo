#!/usr/bin/env node
/*
 * pgeo.mjs — Zero-dependency Node CLI for Pure-Softspace pgeo (wasm32 0-import)
 * Uses async WebAssembly.instantiate (WASM_MAINTHREAD_SYNC_4K == 0).
 */

import { readFile } from "node:fs/promises";
import { fileURLToPath } from "node:url";
import { dirname, join } from "node:path";

const __dirname = dirname(fileURLToPath(import.meta.url));
const wasmPath = join(__dirname, "..", "wasm", "pgeo.wasm");

function degToU7(str) {
  const v = Number(str);
  if (!Number.isFinite(v)) {
    throw new Error(`Invalid coordinate: ${str}`);
  }
  return Math.round(v * 1e7);
}

function metersToCm(str) {
  const v = Number(str);
  if (!Number.isFinite(v)) {
    throw new Error(`Invalid meters value: ${str}`);
  }
  return Math.round(v * 100);
}

function hex64(bi) {
  const u = BigInt.asUintN(64, bi);
  return "0x" + u.toString(16).padStart(16, "0");
}

function hex48(bi) {
  const u = BigInt.asUintN(48, bi);
  return "0x" + u.toString(16).padStart(12, "0");
}

async function main() {
  const bytes = await readFile(wasmPath);
  const { instance } = await WebAssembly.instantiate(bytes, {});
  const ex = instance.exports;

  const args = process.argv.slice(2);
  const cmd = args[0] || "verify";

  if (cmd === "verify") {
    ex.pgeo_init();
    const s0 = ex.pgeo_l1_seal();
    const slot = ex.pgeo_insert(377749000, -1224194000, 1500, 42);
    const s1 = ex.pgeo_l1_seal();
    const rw = ex.pgeo_rewind(1);
    const s2 = ex.pgeo_l1_seal();
    const zc = ex.pgeo_zeck_enc(1337n);
    const zd = ex.pgeo_zeck_dec(zc);
    const mdlReject = ex.pgeo_mdl_accept(128n, 64n);
    const mdlAccept = ex.pgeo_mdl_accept(129n, 64n);
    const parity = ex.pgeo_parity(1024);
    const ok =
      slot === 0 &&
      s1 !== s0 &&
      rw === 0 &&
      s2 === s0 &&
      zd === 1337n &&
      mdlReject === 0 &&
      mdlAccept === 1;
    console.log(
      `pgeo_wasm_verify slot=${slot} rewind_seal_eq=${s2 === s0 ? 1 : 0} ` +
        `zeck_ok=${zd === 1337n ? 1 : 0} mdl_ok=${mdlReject === 0 && mdlAccept === 1 ? 1 : 0} ` +
        `parity=${hex64(parity)}`
    );
    console.log(ok ? "PASS" : "FAIL");
    process.exit(ok ? 0 : 1);
  }

  if (cmd === "encode" && args.length >= 4) {
    const lat = degToU7(args[1]);
    const lon = degToU7(args[2]);
    const alt = metersToCm(args[3]);
    const h0 = ex.pgeo_encode_shift(lat, lon, alt, 0);
    const h1 = ex.pgeo_encode_shift(lat, lon, alt, 1);
    const h2 = ex.pgeo_encode_shift(lat, lon, alt, 2);
    console.log(`lat_u7=${lat} lon_u7=${lon} alt_cm=${alt} h0=${hex48(h0)} h1=${hex48(h1)} h2=${hex48(h2)}`);
    return;
  }

  if (cmd === "probe" && args.length >= 7) {
    const d = ex.pgeo_dist_cm(
      degToU7(args[1]),
      degToU7(args[2]),
      metersToCm(args[3]),
      degToU7(args[4]),
      degToU7(args[5]),
      metersToCm(args[6])
    );
    const meters = Number(BigInt.asUintN(64, d)) / 100.0;
    console.log(`chordal_dist_cm=${BigInt.asUintN(64, d)} chordal_dist_m=${meters.toFixed(2)}`);
    return;
  }

  if (cmd === "parity") {
    const n = args[1] ? Number(args[1]) : 1024;
    console.log(`parity=${hex64(ex.pgeo_parity(n))}`);
    return;
  }

  console.log("Usage: pgeo.mjs <verify|encode lat lon alt_m|probe lat1 lon1 alt1 lat2 lon2 alt2|parity [n]>");
  process.exit(1);
}

main().catch((err) => {
  console.error(err);
  process.exit(1);
});
