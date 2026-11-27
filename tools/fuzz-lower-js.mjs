#!/usr/bin/env node
// Fast property/mutation fuzz smoke for JS LowerProgram decoding + OpBuf + Lowering.
// Valid seeds run through genuine unmodified `Lowering` and must emit valid ops;
// mutated/random byte streams run under `BoundedLowering` so corrupted varints or
// counts terminate safely without mutating Uint8Array buffer semantics.
import { execFileSync } from 'node:child_process';
import { accessSync, constants, readdirSync, statSync } from 'node:fs';
import { dirname, join } from 'node:path';
import { fileURLToPath } from 'node:url';
import { decodeProgram, Lowering, STUB } from '../runtime/src/shared/lower.mjs';
import { OpBuf } from '../runtime/src/shared/opbuf.mjs';
import { createStd } from '../runtime/src/shared/stdlib.mjs';

const root = join(dirname(fileURLToPath(import.meta.url)), '..');

function resolveTsrc() {
  if (process.env.TSRC) return process.env.TSRC;
  for (const rel of ['engine/build/tsrc', 'engine/build-fuzz/tsrc', '.v1-freeze/tsrc-v1']) {
    const candidate = join(root, rel);
    try {
      accessSync(candidate, constants.X_OK);
      return candidate;
    } catch { /* try next candidate */ }
  }
  throw new Error('fuzz-lower-js: no executable tsrc binary found');
}

const tsrc = resolveTsrc();

function* walk(dir) {
  for (const e of readdirSync(dir).sort()) {
    const p = join(dir, e);
    if (statSync(p).isDirectory()) yield* walk(p);
    else if (p.endsWith('.tsm')) yield p;
  }
}

function makeEnv() {
  const ob = new OpBuf();
  const here = { s: 0, e: 0 };
  const S = createStd({ ob, here, height: () => 0, popTo: () => {}, fragments: () => [], load: async () => '' });
  return {
    ob,
    here,
    std: S.std,
    call: S.call,
    region: S.region,
    fence: S.fence,
    val: S.std.val,
    emit: (n) => { for (const x of S.toContent(n)) ob.emitNode(x); },
    loop: () => undefined,
    at: (n) => n,
    height: () => 0,
    styleInValue: () => undefined,
    where: (_r, k) => k,
    setCurrent: () => {},
    failBlock: () => {},
    fail: () => ob.makeText(''),
  };
}

// Bounds/budget-enforcing subclass over a real Uint8Array so DataView works natively.
class BoundedLowering extends Lowering {
  constructor(prog, env, maxSteps = 20000, sharedState = null) {
    super(prog, env, sharedState);
    this.maxSteps = maxSteps;
    if (!sharedState) this.state.steps = 0;
  }
  childCursor(pc, h) {
    const c = new BoundedLowering(this.prog, this.env, this.maxSteps, this.state);
    c.p = pc;
    c.h = h ?? [];
    return c;
  }
  step() {
    if (++this.state.steps > this.maxSteps) throw new Error('LowerProgram: step budget');
    if (this.p < 0 || this.p >= this.b.length) throw new Error('LowerProgram: body oob');
  }
  u() {
    this.step();
    return super.u();
  }
  k(depth = 0) {
    this.step();
    return super.k(depth);
  }
  ka(depth = 0) {
    this.step();
    return super.ka(depth);
  }
  skipK(depth = 0) {
    this.step();
    return super.skipK(depth);
  }
  v() {
    this.step();
    return super.v();
  }
  va() {
    this.step();
    return super.va();
  }
  skipValue(depth = 0) {
    this.step();
    return super.skipValue(depth);
  }
}

// Deterministic PRNG for reproducible fuzz smoke
let seed = 0x5f3759df;
const nextU32 = () => {
  seed ^= seed << 13;
  seed ^= seed >>> 17;
  seed ^= seed << 5;
  return seed >>> 0;
};

const seeds = [];
const seedFiles = [
  ...walk(join(root, 'test/fixtures/math')),
  ...walk(join(root, 'test/fixtures/inline')),
  ...walk(join(root, 'test/fixtures/doc')),
].filter((f) => !f.includes('diag')).slice(0, 40);
for (const f of seedFiles) {
  try {
    const buf = new Uint8Array(execFileSync(tsrc, ['--stage=program', f], { timeout: 5000 }));
    if (buf.length > 0) seeds.push(buf);
  } catch { /* ignore unsupported fixture in smoke seed scan */ }
}
if (!seeds.length) throw new Error('fuzz-lower-js: no seed programs found');

let checked = 0;
let validExecuted = 0;

async function testOne(raw, { expectValid = false } = {}) {
  checked++;
  if (expectValid) {
    const prog = decodeProgram(raw);
    if (!prog.module && prog.holes === 0) {
      const env = makeEnv();
      const L = new Lowering(prog, env);
      await L.run([], 0);
      const ops = env.ob.finalize();
      if (!(ops instanceof Uint8Array) || ops.length <= 8) {
        throw new Error('fuzz-lower-js: valid seed emitted empty ops');
      }
      validExecuted++;
    }
    return;
  }

  let prog;
  try {
    prog = decodeProgram(raw);
  } catch (e) {
    if (e instanceof Error && e.message.startsWith('LowerProgram:')) return;
    throw e;
  }
  try {
    const env = makeEnv();
    const L = new BoundedLowering(prog, env);
    if (!prog.module) {
      const holes = Array.from({ length: Math.min(prog.holes || 0, 64) }, () => () => '');
      await L.run(holes, 0);
    }
  } catch (e) {
    if (e instanceof Error || e === STUB) return;
    throw e;
  }
}

// Valid seeds first (must decode and lower cleanly), then truncations, bit-flips, and random bytes
for (const s of seeds) {
  await testOne(s, { expectValid: true });
  await testOne(s.subarray(0, Math.min(s.length, 16)));
  for (let k = 0; k < 25; k++) {
    const mut = new Uint8Array(s);
    const flips = 1 + (nextU32() % 4);
    for (let j = 0; j < flips; j++) {
      const idx = nextU32() % mut.length;
      mut[idx] ^= 1 << (nextU32() % 8);
    }
    await testOne(mut);
  }
}
for (let k = 0; k < 200; k++) {
  const len = nextU32() % 128;
  const buf = new Uint8Array(len);
  for (let i = 0; i < len; i++) buf[i] = nextU32() & 0xff;
  await testOne(buf);
}
if (validExecuted < 5) {
  throw new Error(`fuzz-lower-js: expected >= 5 valid seed executions, got ${validExecuted}`);
}
// Explicit regression: LOP.TEXT with huge nm/ns throws bounded LowerProgram error (never RangeError/OOM)
{
  const s0 = seeds.find((s) => !decodeProgram(s).module);
  if (s0) {
    const p = decodeProgram(s0);
    // Craft a minimal valid TSLP v2 body with LOP.TEXT + huge nm=0x0fffffff
    const hdr = new Uint8Array([0x54, 0x53, 0x4c, 0x50, s0[4], s0[5], s0[6], s0[7], s0[8],
      0, 0, 0, 0, 0, 0, 0, 0, // hash
      0, 1, // mod=0, docEnd=1
      1, 1, 1, 0x61, // 1 str: "a"
      0, // 0 ctors
      1, 0, 0, 0, 1, 0, 0, 0, // 1 block: pc=0
      0, 0, 0, // nContent=0, holes=0, nPiece=0
      10, // bodyLen=10
      1, 0, 0, 1, 0xff, 0xff, 0xff, 0x7f, 0, 0]);
    const dp = decodeProgram(hdr);
    let caught = '';
    try { await new Lowering(dp, makeEnv()).run([], 0); }
    catch (e) { caught = e?.message ?? String(e); }
    if (!caught.startsWith('LowerProgram:')) {
      throw new Error(`fuzz-lower-js: expected LowerProgram count error, got ${caught}`);
    }
  }
}
console.log(`fuzz-lower-js: ${checked} cases ok (${validExecuted} valid seeds lowered)`);
