// The LowerProgram interpreter (plan P2-02; design T2 S5; v2 Phase 1B).
// Decodes TSLP v2 binaries (including PCALL pure-data calls, LConst::Object,
// LConst::Content fragments, and inline FENCE/REGION pure args) with explicit
// bounds checks matching engine/src/codegen/lower.h.
import {
  LOP, LCONST, LBLOCK, BFLAG, CFLAG, PCFLAG, LOP_ASYNC, PROGRAM_ABI, LOWER_VERSION,
} from './lower.gen.mjs';
import { EMPTY_ARGS, EMPTY_KIDS } from './opbuf.mjs';

export const STUB = Object.freeze({ stub: 'syntax' });
export const SCOPED = Symbol('scoped-rules');
export const isScoped = (x) => x !== null && typeof x === 'object' && SCOPED in x;
const EMPTY_SEPS = Object.freeze([]);
const isWsCode = (c) =>
  c === 32 || (c >= 9 && c <= 13) ||
  (c >= 0xa0 && (c === 0xa0 || c === 0x1680 || (c >= 0x2000 && c <= 0x200a) ||
   c === 0x2028 || c === 0x2029 || c === 0x202f || c === 0x205f || c === 0x3000 || c === 0xfeff));
const needsTextProv = (s) => {
  const n = s.length;
  if (n === 0) return false;
  return isWsCode(s.charCodeAt(0)) || isWsCode(s.charCodeAt(n - 1)) || s.indexOf('\n') !== -1;
};

const MAX_CONST_DEPTH = 32;
const MAX_COLLECTION_LEN = 65536;
const MAX_STRING_BYTES = 4 * 1024 * 1024;
const MAX_FRAGMENT_REFS = 65536;
const MAX_VALUE_DEPTH = 4096;

const BAD_PATH_KEY = new Set(['__proto__', 'prototype', 'constructor']);
const utf8 = new TextDecoder();
const utf8enc = new TextEncoder();

export function decodeProgram(bytes) {
  const bad = (why) => { throw new Error(`LowerProgram: ${why}`); };
  if (!(bytes instanceof Uint8Array)) bad('expected Uint8Array');
  const b = bytes;
  let p = 0;
  const u = () => {
    let v = 0, mul = 1;
    for (let i = 0; i < 5; i++) {
      if (p >= b.length) bad('truncated');
      const c = b[p++];
      if (i === 4 && (c & 0xf0)) bad('varint overflow');
      v += (c & 127) * mul;
      if (!(c & 128)) return v;
      mul *= 128;
    }
    return bad('varint too long');
  };
  if (b.length < 17 || b[0] !== 0x54 || b[1] !== 0x53 || b[2] !== 0x4c || b[3] !== 0x50) bad('not a LowerProgram');
  if (b[4] !== LOWER_VERSION) bad(`version ${b[4]}, runtime reads ${LOWER_VERSION}`);
  const abi = (b[5] | b[6] << 8 | b[7] << 16 | b[8] << 24) >>> 0;
  if (abi !== PROGRAM_ABI) bad(`ABI ${abi.toString(16)}, runtime ${PROGRAM_ABI.toString(16)}`);
  let hash = '';
  for (let i = 16; i >= 9; i--) hash += b[i].toString(16).padStart(2, '0');
  p = 17;
  const modFlag = u();
  if (modFlag > 1) bad('truncated header');
  const module = modFlag === 1;
  const docEnd = u();
  const nStr = u();
  if (nStr > (b.length - p) / 2) bad('bad string count');
  const lens = new Array(nStr);
  let blob = 0;
  for (let i = 0; i < nStr; i++) {
    const bl = u();
    if (bl > MAX_STRING_BYTES) bad('string too large');
    lens[i] = u();
    blob += bl;
    if (blob > b.length - p) bad('string blob out of range');
  }
  const all = utf8.decode(b.subarray(p, p + blob));
  p += blob;
  const strs = new Array(nStr);
  let at = 0;
  for (let i = 0; i < nStr; i++) {
    if (at + lens[i] > all.length) bad('string UTF-16 length differs');
    strs[i] = all.slice(at, at + lens[i]);
    at += lens[i];
  }
  if (at !== all.length) bad('string UTF-16 length differs');

  const nCtor = u();
  if (nCtor > b.length - p) bad('bad ctor count');
  const ctors = new Array(nCtor);
  for (let i = 0; i < nCtor; i++) {
    const r = u();
    if (r >= nStr) bad('ctor name out of range');
    ctors[i] = strs[r];
  }

  const nBlock = u();
  if (nBlock > (b.length - p) / 7) bad('bad block count');
  const blocks = new Array(nBlock);
  for (let i = 0; i < nBlock; i++) {
    if (p + 2 > b.length) bad('truncated block table');
    const kind = b[p++], flags = b[p++];
    blocks[i] = { kind, flags, s: u(), e: u(), holeLo: u(), holeHi: u(), pc: u() };
  }

  const nContent = u();
  if (nContent > (b.length - p) / 5) bad('bad content count');
  const contents = new Array(nContent);
  for (let i = 0; i < nContent; i++) {
    if (p >= b.length) bad('truncated content table');
    const flags = b[p++];
    if (flags & ~BFLAG.Async) bad('unknown content flags');
    contents[i] = { flags, s: u(), e: u(), nHoles: u(), pc: u() };
  }

  const holes = u();
  const nPiece = u();
  if (nPiece > (b.length - p) / 4) bad('bad piece count');
  const pieces = new Array(nPiece);
  for (let i = 0; i < nPiece; i++) {
    if (p >= b.length) bad('truncated piece table');
    const kind = b[p++];
    pieces[i] = { kind, ref: u(), js0: u(), js1: u() };
  }
  const bodyLen = u();
  if (p + bodyLen !== b.length) bad('body length differs');
  for (const blk of blocks) {
    if (blk.kind > LBLOCK.Verbatim || blk.s > blk.e || blk.e > docEnd || blk.pc > bodyLen) bad('block out of range');
  }
  for (const cr of contents) {
    if (cr.s > cr.e || cr.e > docEnd || cr.pc > bodyLen) bad('content span out of range');
  }
  return { abi, hash, module, docEnd, strs, ctors, blocks, contents, holes, pieces, body: b.subarray(p) };
}

export function fragmentRequest(texts, bases, clamp) {
  const bs = texts.map((t) => utf8enc.encode(String(t)));
  const out = new Uint8Array(13 + bs.reduce((n, b) => n + 8 + b.length, 0));
  const dv = new DataView(out.buffer);
  dv.setUint32(0, bs.length, true);
  out[4] = clamp ? 1 : 0;
  dv.setUint32(5, clamp ? Math.max(0, clamp[0] >>> 0) : 0, true);
  dv.setUint32(9, clamp ? Math.max(clamp[0] >>> 0, clamp[1] >>> 0) : 0, true);
  let p = 13;
  bs.forEach((b, i) => {
    dv.setUint32(p, bases ? Math.max(0, Math.floor(Number(bases[i]) || 0)) >>> 0 : 0, true);
    dv.setUint32(p + 4, b.length, true);
    out.set(b, p + 8);
    p += 8 + b.length;
  });
  return out;
}

export function fragmentResponse(res) {
  if (!(res instanceof Uint8Array) || res.byteLength < 8) {
    throw new Error('fragmentResponse: truncated header');
  }
  const dv = new DataView(res.buffer, res.byteOffset, res.byteLength);
  const pl = dv.getUint32(0, true);
  if (4 + pl + 4 > res.byteLength) throw new Error('fragmentResponse: program out of range');
  const jl = dv.getUint32(4 + pl, true);
  if (8 + pl + jl > res.byteLength) throw new Error('fragmentResponse: json out of range');
  return { program: res.subarray(4, 4 + pl), info: JSON.parse(utf8.decode(res.subarray(8 + pl, 8 + pl + jl))) };
}

export class Lowering {
  constructor(prog, env = {}, state = null) {
    this.prog = prog;
    this.env = env;
    this.b = prog.body;
    this.S = prog.strs;
    if (state) {
      this.state = state;
    } else {
      const segStart = [0];
      prog.blocks.forEach((blk, i) => { if (blk.kind === LBLOCK.Verbatim) segStart.push(i + 1); });
      const C = prog.ctors.map((name) => {
        if (env?.std && typeof env.std[name] !== 'function') throw new Error(`LowerProgram: no constructor ${name}`);
        return name;
      });
      this.state = {
        fragRefs: 0,
        contentDepth: 0,
        nestedDepth: 0,
        valueDepth: 0,
        hasScoped: false,
        dv: new DataView(prog.body.buffer, prog.body.byteOffset, prog.body.byteLength),
        C,
        segStart,
      };
    }
    this.dv = this.state.dv;
    this.C = this.state.C;
    this.segStart = this.state.segStart;
    this.p = 0;
    this.h = [];
    this.seg = 0;
    this.running = false;
  }

  childCursor(pc, h) {
    const c = new Lowering(this.prog, this.env, this.state);
    c.p = pc;
    c.h = h ?? [];
    return c;
  }

  isNested() {
    return this.state.nestedDepth > 0;
  }

  strRef() {
    const r = this.u();
    if (r >= this.S.length) throw new Error('LowerProgram: string ref out of range');
    return this.S[r];
  }

  optStrRef() {
    const r = this.u();
    if (r === 0) return '';
    if (r > this.S.length) throw new Error('LowerProgram: string ref out of range');
    return this.S[r - 1];
  }

  ctorRef() {
    const r = this.u();
    if (r >= this.C.length) throw new Error('LowerProgram: ctor ref out of range');
    return this.C[r];
  }

  count(max = MAX_COLLECTION_LEN, mult = 1) {
    const n = this.u();
    if (n > max || n * mult > this.b.length - this.p) throw new Error('LowerProgram: count out of range');
    return n;
  }

  u() {
    const b = this.b;
    const len = b.length;
    let p = this.p;
    if (p >= len) throw new Error('LowerProgram: truncated');
    let c = b[p++];
    if (c < 128) { this.p = p; return c; }
    let v = c & 127;
    if (p >= len) throw new Error('LowerProgram: truncated');
    c = b[p++];
    if (c < 128) { this.p = p; return v | (c << 7); }
    v |= (c & 127) << 7;
    if (p >= len) throw new Error('LowerProgram: truncated');
    c = b[p++];
    if (c < 128) { this.p = p; return v | (c << 14); }
    v |= (c & 127) << 14;
    if (p >= len) throw new Error('LowerProgram: truncated');
    c = b[p++];
    if (c < 128) { this.p = p; return v | (c << 21); }
    v |= (c & 127) << 21;
    if (p >= len) throw new Error('LowerProgram: truncated');
    c = b[p++];
    if (c & 0xf0) throw new Error('LowerProgram: varint overflow');
    this.p = p;
    return v + c * 268435456;
  }

  kScalar(tag) {
    switch (tag) {
      case LCONST.Null: return null;
      case LCONST.False: return false;
      case LCONST.True: return true;
      case LCONST.Uint: return this.u();
      case LCONST.F64: {
        if (this.p + 8 > this.b.length) throw new Error('LowerProgram: truncated f64');
        const v = this.dv.getFloat64(this.p, true);
        this.p += 8;
        return v;
      }
      case LCONST.Str: return this.strRef();
    }
    throw new Error('LowerProgram: bad constant');
  }

  k(depth = 0) {
    if (depth >= MAX_CONST_DEPTH) throw new Error('LowerProgram: constant nesting');
    if (this.p >= this.b.length) throw new Error('LowerProgram: truncated constant');
    const tag = this.b[this.p++];
    switch (tag) {
      case LCONST.Array: {
        const n = this.u();
        if (n > MAX_COLLECTION_LEN || n > this.b.length - this.p) throw new Error('LowerProgram: array length out of range');
        const a = new Array(n);
        for (let i = 0; i < n; i++) a[i] = this.k(depth + 1);
        return a;
      }
      case LCONST.Object: {
        const n = this.u();
        if (n > MAX_COLLECTION_LEN || n > ((this.b.length - this.p) >> 1)) throw new Error('LowerProgram: object length out of range');
        const o = Object.create(null);
        for (let i = 0; i < n; i++) {
          const key = this.strRef();
          o[key] = this.k(depth + 1);
        }
        return o;
      }
      case LCONST.Content: {
        const idx = this.u();
        return this.content(idx);
      }
      default:
        return this.kScalar(tag);
    }
  }

  async ka(depth = 0) {
    if (depth >= MAX_CONST_DEPTH) throw new Error('LowerProgram: constant nesting');
    if (this.p >= this.b.length) throw new Error('LowerProgram: truncated constant');
    const tag = this.b[this.p++];
    switch (tag) {
      case LCONST.Array: {
        const n = this.u();
        if (n > MAX_COLLECTION_LEN || n > this.b.length - this.p) throw new Error('LowerProgram: array length out of range');
        const a = new Array(n);
        for (let i = 0; i < n; i++) a[i] = await this.ka(depth + 1);
        return a;
      }
      case LCONST.Object: {
        const n = this.u();
        if (n > MAX_COLLECTION_LEN || n > ((this.b.length - this.p) >> 1)) throw new Error('LowerProgram: object length out of range');
        const o = Object.create(null);
        for (let i = 0; i < n; i++) {
          const key = this.strRef();
          o[key] = await this.ka(depth + 1);
        }
        return o;
      }
      case LCONST.Content: {
        const idx = this.u();
        return await this.content(idx);
      }
      default:
        return this.kScalar(tag);
    }
  }

  skipK(depth = 0) {
    if (depth >= MAX_CONST_DEPTH) throw new Error('LowerProgram: constant nesting');
    if (this.p >= this.b.length) throw new Error('LowerProgram: truncated constant');
    const tag = this.b[this.p++];
    switch (tag) {
      case LCONST.Array: {
        const n = this.u();
        if (n > MAX_COLLECTION_LEN || n > this.b.length - this.p) throw new Error('LowerProgram: array length out of range');
        for (let i = 0; i < n; i++) this.skipK(depth + 1);
        return;
      }
      case LCONST.Object: {
        const n = this.u();
        if (n > MAX_COLLECTION_LEN || n > ((this.b.length - this.p) >> 1)) throw new Error('LowerProgram: object length out of range');
        for (let i = 0; i < n; i++) {
          this.u();
          this.skipK(depth + 1);
        }
        return;
      }
      case LCONST.Content:
        this.u();
        return;
      default:
        this.kScalar(tag);
    }
  }

  attrs() {
    const n = this.u();
    if (n === 0) return EMPTY_ARGS;
    if (n > MAX_COLLECTION_LEN || n > this.b.length - this.p) throw new Error('LowerProgram: attrs length out of range');
    const a = Object.create(null);
    for (let i = 0; i < n; i++) {
      const key = this.strRef();
      a[key] = this.k(0);
    }
    return a;
  }

  hole(i) {
    const f = this.h[i];
    if (typeof f !== 'function') throw STUB;
    return f;
  }

  content(idx, table = []) {
    const contents = this.prog.contents;
    if (!Array.isArray(contents) || idx < 0 || idx >= contents.length) {
      throw new Error(`LowerProgram: content ref ${idx} out of range`);
    }
    const row = contents[idx];
    const args = table ?? [];
    if (args.length !== row.nHoles) {
      throw new Error(`LowerProgram: content ${idx} expected ${row.nHoles} holes, got ${args.length}`);
    }
    if (++this.state.fragRefs > MAX_FRAGMENT_REFS) {
      throw new Error('LowerProgram: content ref budget exceeded');
    }
    if (this.state.contentDepth >= MAX_CONST_DEPTH) {
      throw new Error('LowerProgram: constant nesting');
    }
    this.state.contentDepth++;
    this.state.nestedDepth++;
    const child = this.childCursor(row.pc, args);
    if (row.flags & BFLAG.Async) {
      return (async () => {
        try { return await child.va(); }
        finally {
          this.state.nestedDepth--;
          this.state.contentDepth--;
        }
      })();
    }
    try { return child.v(); }
    finally {
      this.state.nestedDepth--;
      this.state.contentDepth--;
    }
  }

  resolveStdPath(path) {
    const parts = String(path).split('.');
    let cur = this.env.std, parent = null;
    for (let i = 0; i < parts.length; i++) {
      const key = parts[i];
      if (BAD_PATH_KEY.has(key) || cur === null || (typeof cur !== 'object' && typeof cur !== 'function') || !Object.hasOwn(cur, key)) {
        return null;
      }
      parent = cur;
      cur = cur[key];
    }
    return { parent, fn: cur };
  }

  async run(h, seg) {
    if (this.running) throw new Error('__rt.run: re-entered');
    if (seg !== this.seg || seg >= this.segStart.length) throw new Error('__rt.run: segment out of order');
    this.running = true;
    this.h = h ?? [];
    const { env } = this;
    const blocks = this.prog.blocks;
    const end = seg + 1 < this.segStart.length ? this.segStart[seg + 1] - 1 : blocks.length;
    try {
      for (let i = this.segStart[seg]; i < end; i++) {
        const blk = blocks[i];
        const async = blk.flags & BFLAG.Async;
        if (blk.flags & BFLAG.User) env.setCurrent(i);
        env.here.s = blk.s;
        env.here.e = blk.e;
        this.p = blk.pc;
        if (!(blk.flags & BFLAG.Framed)) {
          env.emit(async ? await this.va() : this.v());
          continue;
        }
        const h0 = env.height();
        try {
          if (blk.kind === LBLOCK.Stmt) {
            if (this.p >= this.b.length || (this.b[this.p] & 0x7f) !== LOP.STMT) throw new Error('LowerProgram: bad stmt block op');
            this.p++;
            const r = this.hole(this.u())();
            if (async) await r;
          } else {
            env.emit(async ? await this.va() : this.v());
          }
        } catch (err) {
          env.failBlock(err, h0, i);
        }
      }
      if (end < blocks.length) env.setCurrent(end);
    } finally {
      this.running = false;
      this.seg++;
    }
  }

  fragment(i, h) {
    const blk = this.prog.blocks[i];
    this.h = h;
    this.p = blk.pc;
    return blk.flags & BFLAG.Async ? this.va() : this.v();
  }

  v() {
    if (this.state.valueDepth > MAX_VALUE_DEPTH) throw new Error('LowerProgram: nesting too deep');
    this.state.valueDepth++;
    try {
      if (this.p >= this.b.length) throw new Error('LowerProgram: truncated op');
      const op = this.b[this.p++];
      const { env } = this;
      switch (op) {
        case LOP.TEXT: {
          const str = this.strRef();
          const n = env.ob.makeText(str);
          const s = this.u(), e = this.u();
          env.ob.span(n, s, e);
          const nm = this.count(MAX_COLLECTION_LEN, 2);
          let m = null;
          if (nm) {
            m = new Array(2 * nm);
            for (let k = 0; k < m.length; k++) m[k] = this.u();
            env.ob.rawmap(n, m);
          }
          const ns = this.count();
          let seps = EMPTY_SEPS;
          if (ns) {
            seps = new Array(ns);
            for (let k = 0; k < ns; k++) seps[k] = this.u();
          }
          if (ns || needsTextProv(str)) env.ob.prov.set(n.opId, { s, e, map: m, seps });
          return n;
        }
        case LOP.CALL: {
          if (this.p >= this.b.length) throw new Error('LowerProgram: truncated op');
          const fl = this.b[this.p++], f = this.ctorRef();
          let s = 0, e = 0;
          if (fl & CFLAG.Spanned) { s = this.u(); e = this.u(); }
          const attrs = this.attrs();
          const fresh = env.ob.nextId;
          const nk = this.count();
          let kids;
          if (nk === 0) {
            kids = EMPTY_KIDS;
          } else {
            const topPara = f === 'para' && this.state.valueDepth === 1;
            kids = [];
            let pushedNested = false;
            if (!topPara) {
              this.state.nestedDepth++;
              pushedNested = true;
            }
            try {
              let sawSubstantive = false;
              for (let n = nk; n > 0; n--) {
                if (topPara && !pushedNested && sawSubstantive) {
                  this.state.nestedDepth++;
                  pushedNested = true;
                }
                const x = this.v();
                if (x !== undefined) {
                  kids.push(x);
                  if (topPara && !sawSubstantive && !(env.isBlankContent?.(x) ?? false)) sawSubstantive = true;
                }
              }
            } finally {
              if (pushedNested) this.state.nestedDepth--;
            }
          }
          const node = env.call(f, attrs, this.state.hasScoped && kids.length ? this.withRules(kids) : kids);
          return fl & CFLAG.Spanned ? env.at(node, s, e, fresh) : node;
        }
        case LOP.PCALL: {
          const path = this.strRef();
          if (this.p >= this.b.length) throw new Error('LowerProgram: truncated op');
          const fl = this.b[this.p++];
          if (fl & ~(PCFLAG.Call | PCFLAG.Named)) throw new Error('LowerProgram: unknown PCALL flags');
          const s = this.u(), e = this.u();
          const na = this.count();
          if ((fl & PCFLAG.Named) && (!(fl & PCFLAG.Call) || na !== 1 || this.p >= this.b.length || this.b[this.p] !== LCONST.Object)) {
            throw new Error('LowerProgram: bad named PCALL');
          }
          if (!(fl & PCFLAG.Call) && na !== 0) throw new Error('LowerProgram: non-call PCALL cannot take args');
          const { here } = env, ps = here.s, pe = here.e;
          here.s = s;
          here.e = e;
          const fresh = env.ob.nextId;
          try {
            const args = new Array(na);
            this.state.nestedDepth++;
            try {
              for (let i = 0; i < na; i++) args[i] = this.k(0);
            } finally {
              this.state.nestedDepth--;
            }
            const nk = this.count();
            const rawKids = [];
            this.state.nestedDepth++;
            try {
              for (let i = 0; i < nk; i++) {
                const x = this.v();
                if (x !== undefined) rawKids.push(x);
              }
            } finally {
              this.state.nestedDepth--;
            }
            const kids = this.withRules(rawKids);
            const resolved = this.resolveStdPath(path);
            if (!resolved) throw new TypeError(`${path} is not defined`);
            let out;
            if (fl & PCFLAG.Call) {
              if (typeof resolved.fn !== 'function') throw new TypeError(`${path} is not a function`);
              out = resolved.parent ? resolved.fn.apply(resolved.parent, [...args, ...kids]) : resolved.fn(...args, ...kids);
            } else {
              out = resolved.fn;
            }
            return env.at(env.val(out), s, e, fresh);
          } finally {
            here.s = ps;
            here.e = pe;
          }
        }
        case LOP.HOLE: {
          const f = this.hole(this.u());
          const s = this.u(), e = this.u();
          const nk = this.count();
          const { here } = env, ps = here.s, pe = here.e;
          here.s = s;
          here.e = e;
          const fresh = env.ob.nextId;
          try {
            return env.at(env.val(nk ? this.callHole(f, nk, false) : f()), s, e, fresh);
          } finally {
            here.s = ps;
            here.e = pe;
          }
        }
        case LOP.FRAME: {
          const s = this.u(), e = this.u();
          this.u(); this.u();
          const h0 = env.height(), p0 = this.p;
          const { here } = env, ps = here.s, pe = here.e;
          here.s = s;
          here.e = e;
          this.state.nestedDepth++;
          try {
            return this.v();
          } catch (err) {
            this.p = p0;
            this.skipValue();
            return env.fail(err, h0, s, e);
          } finally {
            this.state.nestedDepth--;
            here.s = ps;
            here.e = pe;
          }
        }
        case LOP.STMT: {
          const h0 = env.height();
          this.hole(this.u())();
          if (env.height() > h0) {
            const sc = env.styleInValue(h0);
            if (sc !== undefined) this.state.hasScoped = true;
            return sc;
          }
          return undefined;
        }
        case LOP.LET: {
          const f = this.hole(this.u());
          f(this.v());
          return undefined;
        }
        case LOP.IF: {
          let r, taken = false;
          this.state.nestedDepth++;
          try {
            for (let n = this.count(); n > 0; n--) {
              const c = this.u();
              if (!taken && (c === 0 || this.hole(c - 1)())) {
                taken = true;
                r = this.v();
              } else {
                this.skipValue();
              }
            }
          } finally {
            this.state.nestedDepth--;
          }
          return r;
        }
        case LOP.SCOPE: {
          const f = this.hole(this.u());
          this.u();
          const pc = this.p;
          this.state.nestedDepth++;
          try {
            const r = f((table) => this.scoped(table, pc));
            this.p = pc;
            this.skipValue();
            return r;
          } finally {
            this.state.nestedDepth--;
          }
        }
        case LOP.LOOP: {
          const f = this.hole(this.u());
          this.u();
          const s = this.u(), e = this.u();
          const pc = this.p, fresh = env.ob.nextId;
          this.state.nestedDepth++;
          try {
            const r = f((table) => this.scoped(table, pc));
            this.p = pc;
            this.skipValue();
            return env.at(env.loop(r), s, e, fresh);
          } finally {
            this.state.nestedDepth--;
          }
        }
      }
      throw new Error(`LowerProgram: op ${op} at ${this.p - 1}`);
    } finally {
      this.state.valueDepth--;
    }
  }

  scoped(table, pc) {
    return this.childCursor(pc, table).v();
  }

  async scopedAsync(table, pc) {
    return await this.childCursor(pc, table).va();
  }

  async va() {
    if (this.state.valueDepth > MAX_VALUE_DEPTH) throw new Error('LowerProgram: nesting too deep');
    if (this.p >= this.b.length) throw new Error('LowerProgram: truncated op');
    const op = this.b[this.p];
    if (!(op & LOP_ASYNC)) return this.v();
    this.state.valueDepth++;
    try {
      this.p++;
      const { env } = this;
      switch (op & 0x7f) {
        case LOP.CALL: {
          if (this.p >= this.b.length) throw new Error('LowerProgram: truncated op');
          const fl = this.b[this.p++], f = this.ctorRef();
          let s = 0, e = 0;
          if (fl & CFLAG.Spanned) { s = this.u(); e = this.u(); }
          const attrs = this.attrs();
          const fresh = env.ob.nextId;
          const nk = this.count();
          const topPara = f === 'para' && this.state.valueDepth === 1;
          const kids = [];
          let pushedNested = false;
          if (!topPara) {
            this.state.nestedDepth++;
            pushedNested = true;
          }
          try {
            let sawSubstantive = false;
            for (let n = nk; n > 0; n--) {
              if (topPara && !pushedNested && sawSubstantive) {
                this.state.nestedDepth++;
                pushedNested = true;
              }
              const x = await this.va();
              if (x !== undefined) {
                kids.push(x);
                if (topPara && !sawSubstantive && !(env.isBlankContent?.(x) ?? false)) sawSubstantive = true;
              }
            }
          } finally {
            if (pushedNested) this.state.nestedDepth--;
          }
          const node = env.call(f, attrs, this.withRules(kids));
          return fl & CFLAG.Spanned ? env.at(node, s, e, fresh) : node;
        }
        case LOP.PCALL: {
          const path = this.strRef();
          if (this.p >= this.b.length) throw new Error('LowerProgram: truncated op');
          const fl = this.b[this.p++];
          if (fl & ~(PCFLAG.Call | PCFLAG.Named)) throw new Error('LowerProgram: unknown PCALL flags');
          const s = this.u(), e = this.u();
          const na = this.count();
          if ((fl & PCFLAG.Named) && (!(fl & PCFLAG.Call) || na !== 1 || this.p >= this.b.length || this.b[this.p] !== LCONST.Object)) {
            throw new Error('LowerProgram: bad named PCALL');
          }
          if (!(fl & PCFLAG.Call) && na !== 0) throw new Error('LowerProgram: non-call PCALL cannot take args');
          const { here } = env, ps = here.s, pe = here.e;
          here.s = s;
          here.e = e;
          const fresh = env.ob.nextId;
          try {
            const args = new Array(na);
            this.state.nestedDepth++;
            try {
              for (let i = 0; i < na; i++) args[i] = await this.ka(0);
            } finally {
              this.state.nestedDepth--;
            }
            const nk = this.count();
            const rawKids = [];
            this.state.nestedDepth++;
            try {
              for (let i = 0; i < nk; i++) {
                const x = await this.va();
                if (x !== undefined) rawKids.push(x);
              }
            } finally {
              this.state.nestedDepth--;
            }
            const kids = this.withRules(rawKids);
            const resolved = this.resolveStdPath(path);
            if (!resolved) throw new TypeError(`${path} is not defined`);
            let out;
            if (fl & PCFLAG.Call) {
              if (typeof resolved.fn !== 'function') throw new TypeError(`${path} is not a function`);
              out = await (resolved.parent ? resolved.fn.apply(resolved.parent, [...args, ...kids]) : resolved.fn(...args, ...kids));
            } else {
              out = await resolved.fn;
            }
            return env.at(env.val(out), s, e, fresh);
          } finally {
            here.s = ps;
            here.e = pe;
          }
        }
        case LOP.HOLE: {
          const f = this.hole(this.u());
          const s = this.u(), e = this.u();
          const nk = this.count();
          const { here } = env, ps = here.s, pe = here.e;
          here.s = s;
          here.e = e;
          const fresh = env.ob.nextId;
          try {
            return env.at(env.val(await (nk ? this.callHole(f, nk, true) : f())), s, e, fresh);
          } finally {
            here.s = ps;
            here.e = pe;
          }
        }
        case LOP.FRAME: {
          const s = this.u(), e = this.u();
          this.u(); this.u();
          const h0 = env.height(), p0 = this.p;
          const { here } = env, ps = here.s, pe = here.e;
          here.s = s;
          here.e = e;
          this.state.nestedDepth++;
          try {
            return await this.va();
          } catch (err) {
            this.p = p0;
            this.skipValue();
            return env.fail(err, h0, s, e);
          } finally {
            this.state.nestedDepth--;
            here.s = ps;
            here.e = pe;
          }
        }
        case LOP.FENCE: {
          const lang = this.strRef(), a = this.u();
          let args;
          if (a === 0) args = Object.create(null);
          else if (a === 1) {
            if (this.p >= this.b.length || this.b[this.p] !== LCONST.Object) throw new Error('LowerProgram: pure args must be object');
            args = await this.ka(0);
          } else {
            args = this.hole((a >>> 1) - 1)();
            if (a & 1) args = await args;
          }
          const label = this.optStrRef(), info = this.optStrRef();
          const body = this.strRef(), off = this.u(), end = this.u();
          const lines = await this.ka(0), s = this.u(), e = this.u();
          const fresh = env.ob.nextId;
          if (label) args = Object.assign(Object.create(null), { label }, args);
          const { here } = env, ps = here.s, pe = here.e;
          here.s = s;
          here.e = e;
          this.state.nestedDepth++;
          try {
            return env.at(env.val(await env.fence(lang, args, body, off, lines, end, info)), s, e, fresh);
          } finally {
            this.state.nestedDepth--;
            here.s = ps;
            here.e = pe;
          }
        }
        case LOP.REGION: {
          const name = this.strRef(), a = this.u();
          let args;
          if (a === 0) args = Object.create(null);
          else if (a === 1) {
            if (this.p >= this.b.length || this.b[this.p] !== LCONST.Object) throw new Error('LowerProgram: pure args must be object');
            args = await this.ka(0);
          } else {
            args = this.hole((a >>> 1) - 1)();
            if (a & 1) args = await args;
          }
          const label = this.optStrRef(), s = this.u(), e = this.u();
          const fresh = env.ob.nextId;
          if (label) args = Object.assign(Object.create(null), { label }, args);
          const items = [];
          this.state.nestedDepth++;
          try {
            for (let n = this.count(); n > 0; n--) {
              const x = await this.va();
              if (x !== undefined) items.push(x);
            }
            return env.at(await this.region(name, args, this.withRules(items), s, e), s, e, fresh);
          } finally {
            this.state.nestedDepth--;
          }
        }
        case LOP.STMT: {
          const h0 = env.height();
          await this.hole(this.u())();
          if (env.height() > h0) {
            const sc = env.styleInValue(h0);
            if (sc !== undefined) this.state.hasScoped = true;
            return sc;
          }
          return undefined;
        }
        case LOP.LET: {
          const f = this.hole(this.u());
          f(await this.va());
          return undefined;
        }
        case LOP.IF: {
          let r, taken = false;
          this.state.nestedDepth++;
          try {
            for (let n = this.count(); n > 0; n--) {
              const c = this.u();
              if (!taken && (c === 0 || await this.hole(c - 1)())) {
                taken = true;
                r = await this.va();
              } else {
                this.skipValue();
              }
            }
          } finally {
            this.state.nestedDepth--;
          }
          return r;
        }
        case LOP.SCOPE: {
          const f = this.hole(this.u());
          this.u();
          const pc = this.p;
          this.state.nestedDepth++;
          try {
            const r = await f((table) => this.scopedAsync(table, pc));
            this.p = pc;
            this.skipValue();
            return r;
          } finally {
            this.state.nestedDepth--;
          }
        }
        case LOP.LOOP: {
          const f = this.hole(this.u());
          this.u();
          const s = this.u(), e = this.u();
          const pc = this.p, fresh = env.ob.nextId;
          this.state.nestedDepth++;
          try {
            const r = await f((table) => this.scopedAsync(table, pc));
            this.p = pc;
            this.skipValue();
            return env.at(env.loop(r), s, e, fresh);
          } finally {
            this.state.nestedDepth--;
          }
        }
      }
      throw new Error(`LowerProgram: op ${op} at ${this.p - 1}`);
    } finally {
      this.state.valueDepth--;
    }
  }

  async region(name, args, items, s, e) {
    const { here } = this.env, ps = here.s, pe = here.e;
    here.s = s;
    here.e = e;
    try {
      return await this.env.region(name, args, items);
    } finally {
      here.s = ps;
      here.e = pe;
    }
  }

  callHole(f, nk, async) {
    const kp = this.p;
    for (let i = 0; i < nk; i++) this.skipValue();
    const endPc = this.p;
    let got, live = true;
    const k = () => {
      if (!live) throw new Error('content arguments are evaluated during their call only');
      if (got === undefined) {
        this.state.nestedDepth++;
        try {
          got = this.childCursor(kp, this.h).kids(nk);
        } finally {
          this.state.nestedDepth--;
        }
      }
      return got;
    };
    const finish = () => {
      live = false;
      this.p = endPc;
    };
    if (!async) {
      try { return f(k); } finally { finish(); }
    }
    return (async () => {
      try { return await f(k); } finally { finish(); }
    })();
  }

  kids(nk) {
    const out = [];
    for (let i = 0; i < nk; i++) {
      if (this.b[this.p] & LOP_ASYNC) return this.kidsAsync(out, nk - i);
      const x = this.v();
      if (x !== undefined) out.push(x);
    }
    return this.withRules(out);
  }

  async kidsAsync(out, n) {
    for (let i = 0; i < n; i++) {
      const x = await this.va();
      if (x !== undefined) out.push(x);
    }
    return this.withRules(out);
  }

  withRules(items) {
    if (!this.state.hasScoped || items.length === 0) return items;
    let m = -1;
    for (let i = 0; i < items.length; i++) {
      if (isScoped(items[i])) { m = i; break; }
    }
    if (m < 0) return items;
    const rest = this.withRules(items.slice(m + 1));
    if (rest.length === 0) return items.slice(0, m);
    let inner = rest;
    const rules = items[m][SCOPED];
    for (let k = rules.length; k-- > 0;) inner = [this.env.where(rules[k], inner)];
    return [...items.slice(0, m), ...inner];
  }

  skipValue(depth = 0) {
    if (depth > MAX_VALUE_DEPTH) throw new Error('LowerProgram: nesting too deep');
    if (this.p >= this.b.length) throw new Error('LowerProgram: truncated op');
    const b = this.b;
    switch (b[this.p++] & 0x7f) {
      case LOP.TEXT: {
        this.u(); this.u(); this.u();
        for (let n = 2 * this.count(MAX_COLLECTION_LEN, 2); n > 0; n--) this.u();
        for (let n = this.count(); n > 0; n--) this.u();
        return;
      }
      case LOP.CALL: {
        if (this.p >= this.b.length) throw new Error('LowerProgram: truncated op');
        const fl = b[this.p++];
        this.u();
        if (fl & CFLAG.Spanned) { this.u(); this.u(); }
        for (let n = this.count(); n > 0; n--) { this.u(); this.skipK(); }
        for (let n = this.count(); n > 0; n--) this.skipValue(depth + 1);
        return;
      }
      case LOP.PCALL: {
        this.u();
        if (this.p >= this.b.length) throw new Error('LowerProgram: truncated op');
        this.p++;
        this.u(); this.u();
        for (let n = this.count(); n > 0; n--) this.skipK();
        for (let n = this.count(); n > 0; n--) this.skipValue(depth + 1);
        return;
      }
      case LOP.HOLE: {
        this.u(); this.u(); this.u();
        for (let n = this.count(); n > 0; n--) this.skipValue(depth + 1);
        return;
      }
      case LOP.FRAME: this.u(); this.u(); this.u(); this.u(); this.skipValue(depth + 1); return;
      case LOP.FENCE: {
        this.u();
        const a = this.u();
        if (a === 1) this.skipK();
        this.u(); this.u(); this.u(); this.u(); this.u(); this.skipK(); this.u(); this.u();
        return;
      }
      case LOP.REGION: {
        this.u();
        const a = this.u();
        if (a === 1) this.skipK();
        this.u(); this.u(); this.u();
        for (let n = this.count(); n > 0; n--) this.skipValue(depth + 1);
        return;
      }
      case LOP.STMT: this.u(); return;
      case LOP.LET: this.u(); this.skipValue(depth + 1); return;
      case LOP.IF:
        for (let n = this.count(); n > 0; n--) { this.u(); this.skipValue(depth + 1); }
        return;
      case LOP.SCOPE: this.u(); this.u(); this.skipValue(depth + 1); return;
      case LOP.LOOP: this.u(); this.u(); this.u(); this.u(); this.skipValue(depth + 1); return;
    }
    throw new Error('LowerProgram: bad op');
  }
}

// Inspect compiled top-level Content blocks for an actual `#template(...)` PCALL
// without executing or touching mutable Lowering cursor state.
export function hasTopLevelTemplateCall(prog) {
  const c = new Lowering(prog, {});
  const checkNode = () => {
    if (c.p >= c.b.length) return false;
    const op = c.b[c.p] & 0x7f;
    if (op === LOP.PCALL) {
      c.p++;
      const path = c.strRef();
      if (path === 'template') return true;
      if (c.p >= c.b.length) return false;
      c.p++; // fl
      c.u(); c.u(); // s, e
      for (let i = c.count(); i > 0; i--) c.skipK();
      for (let i = c.count(); i > 0; i--) c.skipValue();
      return false;
    }
    if (op === LOP.CALL) {
      c.p++;
      if (c.p >= c.b.length) return false;
      const fl = c.b[c.p++];
      const ctor = c.ctorRef();
      if (fl & CFLAG.Spanned) { c.u(); c.u(); }
      for (let i = c.count(); i > 0; i--) { c.u(); c.skipK(); }
      const nk = c.count();
      if (ctor !== 'para') {
        for (let i = 0; i < nk; i++) c.skipValue();
        return false;
      }
      for (let i = 0; i < nk; i++) {
        if (checkNode()) return true;
      }
      return false;
    }
    c.skipValue();
    return false;
  };
  for (const blk of prog.blocks) {
    if (blk.kind !== LBLOCK.Content) continue;
    c.p = blk.pc;
    if (checkNode()) return true;
  }
  return false;
}
