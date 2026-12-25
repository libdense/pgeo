#!/usr/bin/env node
/*
 * pgeo.mjs — Zero-dependency Node CLI for Pure-Softspace pgeo (wasm32 0-import)
 * Uses async WebAssembly.instantiate (WASM_MAINTHREAD_SYNC_4K == 0) and full
 * bidirectional SipARX-64 Highwayman HWM1 (64 B) + BusFrame32 (32 B 1-byte opcode) framing.
 */

import { readFile } from "node:fs/promises";
import { fileURLToPath } from "node:url";
import { dirname, join } from "node:path";

const __dirname = dirname(fileURLToPath(import.meta.url));
const wasmPath = join(__dirname, "..", "wasm", "pgeo.wasm");

const MASK64 = 0xffffffffffffffffn;
const PGEO_MAGIC_HWM1 = 0x314d5748;
const PGEO_KIND_REQ = 0x30514750;
const PGEO_KIND_RESP = 0x30524750;
const PGEO_DEFAULT_K0 = 0x5047454f33445431n;
const PGEO_DEFAULT_K1 = 0x534f465453504143n;

const PGEO_OP_PROBE = 0;
const PGEO_OP_ENCODE = 1;
const PGEO_OP_INSERT = 2;
const PGEO_OP_REWIND = 3;
const PGEO_OP_MDL = 4;
const PGEO_OP_RADIUS = 5;
const PGEO_OP_GEOFENCE = 6;
const PGEO_OP_PARITY = 7;

const PGEO_N3A_LIVE_OBJECT = 2;
const PGEO_N3A_GEOFENCE = 3;

function rotl64(x, r) {
  const s = BigInt(r & 63);
  return ((x << s) | (x >> (64n - s))) & MASK64;
}

function sipRound(s) {
  s[0] = (s[0] + s[1]) & MASK64; s[1] = rotl64(s[1], 13); s[1] ^= s[0]; s[0] = rotl64(s[0], 32);
  s[2] = (s[2] + s[3]) & MASK64; s[3] = rotl64(s[3], 16); s[3] ^= s[2];
  s[0] = (s[0] + s[3]) & MASK64; s[3] = rotl64(s[3], 21); s[3] ^= s[0];
  s[2] = (s[2] + s[1]) & MASK64; s[1] = rotl64(s[1], 17); s[1] ^= s[2]; s[2] = rotl64(s[2], 32);
}

function hwm1Mac64(bytes, nbytes, k0, k1) {
  const s = [
    0x736f6d6570736575n ^ k0,
    0x646f72616e646f6dn ^ k1,
    0x6c7967656e657261n ^ k0,
    0x7465646279746573n ^ k1,
  ];
  let off = 0;
  while (off + 8 <= nbytes) {
    let m = 0n;
    for (let b = 0; b < 8; b++) m |= BigInt(bytes[off + b]) << BigInt(b * 8);
    s[3] ^= m;
    sipRound(s);
    sipRound(s);
    s[0] ^= m;
    off += 8;
  }
  if (off < nbytes) {
    let tail = (BigInt(nbytes) & 0xffn) << 56n;
    for (let b = 0; off + b < nbytes; b++) tail |= BigInt(bytes[off + b]) << BigInt(b * 8);
    s[3] ^= tail;
    sipRound(s);
    sipRound(s);
    s[0] ^= tail;
  }
  s[2] ^= 0xffn ^ BigInt(nbytes);
  for (let r = 0; r < 4; r++) sipRound(s);
  return ((s[0] ^ s[1]) ^ (s[2] ^ s[3])) & MASK64;
}

function degToU7(str) {
  const v = Number(str);
  if (!Number.isFinite(v)) throw new Error(`Invalid coordinate: ${str}`);
  return Math.round(v * 1e7);
}

function metersToCm(str) {
  const v = Number(str);
  if (!Number.isFinite(v)) throw new Error(`Invalid meters value: ${str}`);
  return Math.round(v * 100);
}

function packI32Pair(lo, hi) {
  return BigInt(lo >>> 0) | (BigInt(hi >>> 0) << 32n);
}

function hex64(bi) {
  const u = BigInt.asUintN(64, bi);
  return "0x" + u.toString(16).padStart(16, "0");
}

function hex48(bi) {
  const u = BigInt.asUintN(48, bi);
  return "0x" + u.toString(16).padStart(12, "0");
}

function verifyHwm1Frame(bytes, bodyLen, gotMacLo, gotMacHi, k0, k1) {
  const expMac = hwm1Mac64(bytes, bodyLen, k0, k1);
  return (
    gotMacLo === Number(expMac & 0xffffffffn) &&
    gotMacHi === Number((expMac >> 32n) & 0xffffffffn)
  );
}

class Hwm1WasmSession {
  constructor(ex) {
    this.ex = ex;
    this.mem = ex.memory;
    this.ep64 = 0n;
    this.ep16 = 0;
  }

  init() {
    this.ex.pgeo_init();
    this.ep64 = 0n;
    this.ep16 = 0;
  }

  dispatchHwm64(op, flags, a0 = 0n, a1 = 0n, a2 = 0n, a3 = 0n) {
    const inPtr = this.ex.pgeo_hwm1_in_ptr();
    const outPtr = this.ex.pgeo_hwm1_out_ptr();
    const dv = new DataView(this.mem.buffer);
    const u8 = new Uint8Array(this.mem.buffer);

    this.ep64 = (this.ep64 + 1n) & MASK64;
    dv.setUint32(inPtr + 0, PGEO_MAGIC_HWM1, true);
    dv.setUint32(inPtr + 4, PGEO_KIND_REQ, true);
    dv.setBigUint64(inPtr + 8, this.ep64, true);
    dv.setUint32(inPtr + 16, op >>> 0, true);
    dv.setUint32(inPtr + 20, flags >>> 0, true);
    dv.setBigUint64(inPtr + 24, BigInt.asUintN(64, a0), true);
    dv.setBigUint64(inPtr + 32, BigInt.asUintN(64, a1), true);
    dv.setBigUint64(inPtr + 40, BigInt.asUintN(64, a2), true);
    dv.setBigUint64(inPtr + 48, BigInt.asUintN(64, a3), true);
    const mac = hwm1Mac64(u8.subarray(inPtr, inPtr + 56), 56, PGEO_DEFAULT_K0, PGEO_DEFAULT_K1);
    dv.setUint32(inPtr + 56, Number(mac & 0xffffffffn), true);
    dv.setUint32(inPtr + 60, Number((mac >> 32n) & 0xffffffffn), true);

    const rc = this.ex.pgeo_dispatch_hwm1();
    if (rc !== 0) throw new Error(`HWM1 inbound dispatch rejected: rc=${rc}`);

    const outMagic = dv.getUint32(outPtr + 0, true);
    const outKind = dv.getUint32(outPtr + 4, true);
    const outEpoch = dv.getBigUint64(outPtr + 8, true);
    const outMacLo = dv.getUint32(outPtr + 56, true);
    const outMacHi = dv.getUint32(outPtr + 60, true);
    if (
      outMagic !== PGEO_MAGIC_HWM1 ||
      outKind !== PGEO_KIND_RESP ||
      outEpoch !== this.ep64 ||
      !verifyHwm1Frame(u8.subarray(outPtr, outPtr + 56), 56, outMacLo, outMacHi, PGEO_DEFAULT_K0, PGEO_DEFAULT_K1)
    ) {
      throw new Error("HWM1 outbound MAC verification failed");
    }
    return {
      arg0: dv.getBigUint64(outPtr + 24, true),
      arg1: dv.getBigUint64(outPtr + 32, true),
      arg2: dv.getBigUint64(outPtr + 40, true),
      arg3: dv.getBigUint64(outPtr + 48, true),
    };
  }

  dispatchBus32(opcode, flags, a0 = 0n, a1 = 0n) {
    const inPtr = this.ex.pgeo_bus32_in_ptr();
    const outPtr = this.ex.pgeo_bus32_out_ptr();
    const dv = new DataView(this.mem.buffer);
    const u8 = new Uint8Array(this.mem.buffer);

    this.ep16 = (this.ep16 + 1) & 0xffff;
    dv.setUint32(inPtr + 0, PGEO_MAGIC_HWM1, true);
    dv.setUint8(inPtr + 4, opcode & 0xff);
    dv.setUint8(inPtr + 5, flags & 0xff);
    dv.setUint16(inPtr + 6, this.ep16, true);
    dv.setBigUint64(inPtr + 8, BigInt.asUintN(64, a0), true);
    dv.setBigUint64(inPtr + 16, BigInt.asUintN(64, a1), true);
    const mac = hwm1Mac64(u8.subarray(inPtr, inPtr + 24), 24, PGEO_DEFAULT_K0, PGEO_DEFAULT_K1);
    dv.setUint32(inPtr + 24, Number(mac & 0xffffffffn), true);
    dv.setUint32(inPtr + 28, Number((mac >> 32n) & 0xffffffffn), true);

    const rc = this.ex.pgeo_dispatch_bus32();
    if (rc !== 0) throw new Error(`Bus32 inbound dispatch rejected: rc=${rc}`);

    const outMagic = dv.getUint32(outPtr + 0, true);
    const outEp = dv.getUint16(outPtr + 6, true);
    const outMacLo = dv.getUint32(outPtr + 24, true);
    const outMacHi = dv.getUint32(outPtr + 28, true);
    if (
      outMagic !== PGEO_MAGIC_HWM1 ||
      outEp !== this.ep16 ||
      !verifyHwm1Frame(u8.subarray(outPtr, outPtr + 24), 24, outMacLo, outMacHi, PGEO_DEFAULT_K0, PGEO_DEFAULT_K1)
    ) {
      throw new Error("Bus32 outbound MAC verification failed");
    }
    return {
      arg0: dv.getBigUint64(outPtr + 8, true),
      arg1: dv.getBigUint64(outPtr + 16, true),
    };
  }
}

async function main() {
  const bytes = await readFile(wasmPath);
  const { instance } = await WebAssembly.instantiate(bytes, {});
  const ex = instance.exports;
  const sess = new Hwm1WasmSession(ex);

  const args = process.argv.slice(2);
  const cmd = args[0] || "verify";

  if (cmd === "verify") {
    sess.init();
    const s0 = ex.pgeo_l1_seal();
    const w0 = packI32Pair(377749000, -1224194000);
    const w1 = BigInt(1500 >>> 0) | (42n << 32n) | (BigInt(PGEO_N3A_LIVE_OBJECT) << 56n);
    const ins = sess.dispatchHwm64(PGEO_OP_INSERT, PGEO_N3A_LIVE_OBJECT, w0, w1);
    const s1 = ex.pgeo_l1_seal();
    const rw = sess.dispatchBus32(PGEO_OP_REWIND, PGEO_N3A_LIVE_OBJECT, 1n, 0n);
    const s2 = ex.pgeo_l1_seal();
    const zc = ex.pgeo_zeck_enc(1337n);
    const zd = ex.pgeo_zeck_dec(zc);
    const mdlRej = sess.dispatchBus32(PGEO_OP_MDL, PGEO_N3A_LIVE_OBJECT, 128n, 64n);
    const mdlAcc = sess.dispatchBus32(PGEO_OP_MDL, PGEO_N3A_LIVE_OBJECT, 129n, 64n);
    const parResp = sess.dispatchHwm64(PGEO_OP_PARITY, PGEO_N3A_LIVE_OBJECT, 1024n);
    const ok =
      ins.arg0 === 0n &&
      ins.arg1 === 0n &&
      s1 !== s0 &&
      rw.arg0 === 0n &&
      s2 === s0 &&
      zd === 1337n &&
      mdlRej.arg0 === 0n &&
      mdlAcc.arg0 === 1n;
    console.log(
      `pgeo_wasm_verify slot=${ins.arg0} rewind_seal_eq=${s2 === s0 ? 1 : 0} ` +
        `zeck_ok=${zd === 1337n ? 1 : 0} mdl_ok=${mdlRej.arg0 === 0n && mdlAcc.arg0 === 1n ? 1 : 0} ` +
        `hwm1_bus32=ok parity=${hex64(parResp.arg0)}`
    );
    console.log(ok ? "PASS" : "FAIL");
    process.exit(ok ? 0 : 1);
  }

  if (cmd === "encode" && args.length >= 4) {
    sess.init();
    const lat = degToU7(args[1]);
    const lon = degToU7(args[2]);
    const alt = metersToCm(args[3]);
    const r = sess.dispatchHwm64(PGEO_OP_ENCODE, PGEO_N3A_LIVE_OBJECT, packI32Pair(lat, lon), BigInt(alt >>> 0));
    console.log(`lat_u7=${lat} lon_u7=${lon} alt_cm=${alt} h0=${hex48(r.arg0)} h1=${hex48(r.arg1)} h2=${hex48(r.arg2)} tile=${r.arg3} hwm1=ok`);
    return;
  }

  if (cmd === "probe" && args.length >= 7) {
    sess.init();
    const r = sess.dispatchHwm64(
      PGEO_OP_PROBE,
      PGEO_N3A_LIVE_OBJECT,
      packI32Pair(degToU7(args[1]), degToU7(args[2])),
      BigInt(metersToCm(args[3]) >>> 0),
      packI32Pair(degToU7(args[4]), degToU7(args[5])),
      BigInt(metersToCm(args[6]) >>> 0)
    );
    const meters = Number(r.arg0) / 100.0;
    console.log(`chordal_dist_cm=${r.arg0} chordal_dist_m=${meters.toFixed(2)} hwm1=ok`);
    return;
  }

  if (cmd === "geofence" && args.length >= 4) {
    sess.init();
    const fidx = ex.pgeo_add_default_sf_geofence();
    const lat = degToU7(args[1]);
    const lon = degToU7(args[2]);
    const alt = metersToCm(args[3]);
    const r = sess.dispatchHwm64(
      PGEO_OP_GEOFENCE,
      PGEO_N3A_GEOFENCE,
      packI32Pair(lat, lon),
      BigInt(alt >>> 0),
      BigInt(fidx >>> 0)
    );
    console.log(`inside=${r.arg0} mac32=0x${r.arg1.toString(16).padStart(8, "0")} hwm1=ok`);
    return;
  }

  if (cmd === "parity") {
    sess.init();
    const n = args[1] ? BigInt(Number(args[1])) : 1024n;
    const r = sess.dispatchBus32(PGEO_OP_PARITY, PGEO_N3A_LIVE_OBJECT, n, 0n);
    console.log(`parity=${hex64(r.arg0)} bus32=ok`);
    return;
  }

  console.log("Usage: pgeo.mjs <verify|encode lat lon alt_m|probe lat1 lon1 alt1 lat2 lon2 alt2|geofence lat lon alt|parity [n]>");
  process.exit(1);
}

main().catch((err) => {
  console.error(err);
  process.exit(1);
});
