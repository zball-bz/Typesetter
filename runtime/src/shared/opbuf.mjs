// Op buffer writer + shadow nodes (document-model §4) using zero-boxing
// growable Uint8Array + DataView and module-level TextEncoder.encodeInto.
import { OP, OPS_MIN_COMPAT, ARGK, SINCE } from './ops.gen.mjs';
import { sanitizeFontDecl } from './fonts-tokens.mjs';

const ARG_NULL = 0, ARG_BOOL = 1, ARG_NUM = 2, ARG_STR = 3, ARG_NODE = 4;

const BRAND = Symbol('tsm.node');
export const EMPTY_ARGS = Object.freeze(Object.create(null));
export const EMPTY_KIDS = Object.freeze([]);
const NODE_PROTO = Object.freeze(Object.assign(Object.create(null), { [BRAND]: true }));

function TextNode(opId, text) {
  this.kind = 17; /* text */
  this.args = EMPTY_ARGS;
  this.children = EMPTY_KIDS;
  this.opId = opId;
  this.text = text;
}
TextNode.prototype = NODE_PROTO;

function ElemNode(kind, args, children, opId) {
  this.kind = kind;
  this.args = args;
  this.children = children;
  this.opId = opId;
}
ElemNode.prototype = NODE_PROTO;

export const isNode = (x) => x !== null && typeof x === 'object' && x[BRAND] === true;

const UTF8_ENC = new TextEncoder();
const utf8ByteLen = (s) => {
  const len = s.length;
  let b = 0;
  for (let i = 0; i < len; i++) {
    const c = s.charCodeAt(i);
    if (c < 0x80) b += 1;
    else if (c < 0x800) b += 2;
    else if (c >= 0xd800 && c <= 0xdbff && i + 1 < len) {
      const next = s.charCodeAt(i + 1);
      if (next >= 0xdc00 && next <= 0xdfff) { b += 4; i++; }
      else b += 3;
    } else b += 3;
  }
  return b;
};
const vintLen = (v) => {
  if (v < 128) return 1;
  if (v < 16384) return 2;
  if (v < 2097152) return 3;
  if (v < 268435456) return 4;
  let n = 1, x = Math.floor(v);
  while (x > 127) { n++; x = Math.floor(x / 128); }
  return n;
};
const writeVint = (buf, p, v) => {
  if (v < 128) { buf[p++] = v; return p; }
  if (v <= 0x7fffffff) {
    let x = v | 0;
    while (x > 127) {
      buf[p++] = (x & 127) | 128;
      x >>>= 7;
    }
    buf[p++] = x;
    return p;
  }
  let x = Math.floor(v);
  while (x > 127) {
    buf[p++] = (x & 127) | 128;
    x = Math.floor(x / 128);
  }
  buf[p++] = x;
  return p;
};

const NO_SPAN = 0xffffffff;

export class OpBuf {
  constructor(initialCap = 1024) {
    const cap = initialCap > 1024 ? initialCap : 1024;
    const spanCap = Math.max(256, cap >> 3);
    this.buf = new Uint8Array(cap);
    this.dv = new DataView(this.buf.buffer);
    this.len = 0;
    this.strMap = new Map();
    this.strList = [];
    this.nextId = 0;
    this.opCount = 0;
    this.spanS = new Uint32Array(spanCap).fill(NO_SPAN);
    this.spanE = new Uint32Array(spanCap);
    this.rawmaps = new Map();
    this.textStrs = [];
    this.prov = new Map();
    this.version = OPS_MIN_COMPAT;
    this.declCount = 0;
    this.onDecl = null;
    this.sourceStack = [];
    this.nodeSources = new Map();
    this.declaredFonts = [];
  }

  hasSpan(id) {
    return id < this.spanS.length && this.spanS[id] !== NO_SPAN;
  }

  spanStart(id) {
    if (id >= this.spanS.length) return -1;
    const s = this.spanS[id];
    return s === NO_SPAN ? -1 : s;
  }

  spanEnd(id) {
    return id < this.spanE.length ? this.spanE[id] : 0;
  }

  _setSpan(id, s, e) {
    if (id >= this.spanS.length) {
      let cap = this.spanS.length;
      while (cap <= id) cap *= 2;
      const ns = new Uint32Array(cap);
      ns.fill(NO_SPAN, this.spanS.length);
      ns.set(this.spanS);
      this.spanS = ns;
      const ne = new Uint32Array(cap);
      ne.set(this.spanE);
      this.spanE = ne;
    }
    this.spanS[id] = s;
    this.spanE[id] = e;
  }

  textByteLen(id) {
    const s = this.textStrs[id];
    return s === undefined ? undefined : utf8ByteLen(s);
  }

  pushSource(sourceId, uri = '', cs = 0, ce = cs) {
    const a = Math.max(0, Math.floor(cs));
    this.sourceStack.push({ sourceId, uri: String(uri ?? ''), cs: a, ce: Math.max(a, Math.floor(ce)) });
  }

  popSource() {
    return this.sourceStack.pop();
  }

  currentSource() {
    return this.sourceStack.length ? this.sourceStack[this.sourceStack.length - 1] : null;
  }

  uses(since) {
    if (since > this.version) this.version = since;
  }

  ensure(n) {
    if (this.len + n <= this.buf.length) return;
    let cap = this.buf.length;
    while (cap < this.len + n) cap *= 2;
    const next = new Uint8Array(cap);
    next.set(this.buf.subarray(0, this.len));
    this.buf = next;
    this.dv = new DataView(next.buffer);
  }

  u8(b) {
    if (this.len >= this.buf.length) this.ensure(1);
    this.buf[this.len++] = b;
  }

  vint(v) {
    if (v >= 0 && v < 128 && (v | 0) === v) {
      if (this.len >= this.buf.length) this.ensure(1);
      this.buf[this.len++] = v;
      return;
    }
    if (!Number.isSafeInteger(v) || v < 0) throw new Error(`bad varint ${v}`);
    this.ensure(10);
    this.len = writeVint(this.buf, this.len, v);
  }

  f64(v) {
    this.ensure(8);
    this.dv.setFloat64(this.len, v, true);
    this.len += 8;
  }

  strRef(s) {
    let r = this.strMap.get(s);
    if (r === undefined) {
      r = this.strList.length;
      this.strMap.set(s, r);
      this.strList.push(s);
    }
    return r;
  }

  makeText(s) {
    const str = typeof s === 'string' ? s : String(s);
    this.opCount++;
    const since = SINCE.op[OP.MAKE_TEXT];
    if (since > this.version) this.version = since;
    const sr = this.strRef(str);
    this.ensure(11);
    let p = this.len;
    this.buf[p++] = OP.MAKE_TEXT;
    this.len = writeVint(this.buf, p, sr);
    const id = this.nextId++;
    this.textStrs[id] = str;
    const node = Object.freeze(new TextNode(id, str));
    if (this.sourceStack.length > 0) {
      const cur = this.sourceStack[this.sourceStack.length - 1];
      this.source(node, cur.sourceId, cur.uri, cur.cs, cur.ce);
      this.nodeSources.set(id, cur.sourceId);
    }
    return node;
  }

  makeNode(kind, args = EMPTY_ARGS, children = EMPTY_KIDS) {
    if (!Number.isSafeInteger(kind) || kind < 0) throw new Error(`bad varint ${kind}`);
    this.opCount++;
    const opSince = SINCE.op[OP.MAKE_NODE];
    if (opSince > this.version) this.version = opSince;
    const kindSince = SINCE.kind[kind];
    if (kindSince !== undefined && kindSince > this.version) this.version = kindSince;
    this.ensure(12);
    let p = this.len;
    this.buf[p++] = OP.MAKE_NODE;
    this.len = writeVint(this.buf, p, kind);

    let frozenArgs;
    if (args === EMPTY_ARGS) {
      this.u8(0);
      frozenArgs = EMPTY_ARGS;
    } else {
      let attrCount = 0;
      let ownCount = 0;
      let hasExt = false;
      for (const k in args) {
        if (!Object.hasOwn(args, k)) continue;
        ownCount++;
        const v = args[k];
        if (v === undefined) continue;
        if (k === 'ext') {
          if (v && typeof v === 'object' && !Array.isArray(v)) {
            hasExt = true;
            for (const ek in v) {
              if (Object.hasOwn(v, ek) && v[ek] !== undefined) attrCount++;
            }
          }
        } else {
          attrCount++;
        }
      }
      if (attrCount === 0) {
        this.u8(0);
        frozenArgs = ownCount === 0 ? EMPTY_ARGS : (Object.isFrozen(args) ? args : Object.freeze({ ...args }));
      } else {
        this.vint(attrCount);
        const attrSinceTable = SINCE.attr[kind];
        for (const k in args) {
          if (!Object.hasOwn(args, k)) continue;
          const v = args[k];
          if (v === undefined) continue;
          const argk = Object.hasOwn(ARGK, k) ? ARGK[k] : undefined;
          if (argk === undefined) throw new Error(`unknown arg key: ${k}`);
          if (k === 'ext') {
            if (hasExt) {
              const extSince = attrSinceTable?.[argk] ?? OPS_MIN_COMPAT;
              if (extSince > this.version) this.version = extSince;
              for (const ek in v) {
                if (!Object.hasOwn(v, ek) || v[ek] === undefined) continue;
                this.vint(argk);
                this.vint(this.strRef(ek));
                this.value(v[ek], k);
              }
            }
            continue;
          }
          const aSince = attrSinceTable?.[argk] ?? OPS_MIN_COMPAT;
          if (aSince > this.version) this.version = aSince;
          this.vint(argk);
          this.value(v, k);
        }
        frozenArgs = Object.isFrozen(args) ? args : Object.freeze({ ...args });
      }
    }

    const nKids = children.length;
    let frozenKids;
    if (nKids === 0) {
      this.u8(0);
      frozenKids = EMPTY_KIDS;
    } else {
      this.vint(nKids);
      this.ensure(nKids * 5);
      for (let i = 0; i < nKids; i++) {
        const c = children[i];
        if (!isNode(c)) throw new Error('a child is not a node value');
        this.len = writeVint(this.buf, this.len, c.opId);
      }
      frozenKids = Object.freeze(children.slice());
    }
    const id = this.nextId++;
    const node = Object.freeze(new ElemNode(kind, frozenArgs, frozenKids, id));
    if (this.sourceStack.length > 0) {
      const cur = this.sourceStack[this.sourceStack.length - 1];
      this.source(node, cur.sourceId, cur.uri, cur.cs, cur.ce);
      this.nodeSources.set(id, cur.sourceId);
    }
    return node;
  }

  value(v, k) {
    if (v === null) this.u8(ARG_NULL);
    else if (typeof v === 'boolean') { this.ensure(2); this.buf[this.len++] = ARG_BOOL; this.buf[this.len++] = v ? 1 : 0; }
    else if (typeof v === 'number') { this.u8(ARG_NUM); this.f64(v); }
    else if (typeof v === 'string') { this.u8(ARG_STR); this.vint(this.strRef(v)); }
    else if (isNode(v)) { this.u8(ARG_NODE); this.vint(v.opId); }
    else throw new Error(`bad arg value for ${k}`);
  }

  decl(type, s, e, name, ext, templates) {
    this.opCount++;
    this.uses(SINCE.op[OP.DECL]);
    this.u8(OP.DECL);
    this.vint(type);
    this.vint(s);
    this.vint(e);
    const data = Object.entries(ext).filter(([, v]) => v !== undefined);
    this.vint(1 + data.length);
    this.vint(ARGK.name);
    this.value(String(name), 'name');
    for (const [k, v] of data) {
      this.vint(ARGK.ext);
      this.vint(this.strRef(k));
      this.value(v, 'ext');
    }
    this.vint(templates.length);
    for (const t of templates) {
      if (!isNode(t)) throw new Error('a template is not a node value');
      this.vint(t.opId);
    }
    const declId = this.declCount++;
    this.onDecl?.(type, declId);
    return declId;
  }

  emitNode(shadow) {
    this.opCount++;
    this.uses(SINCE.op[OP.EMIT]);
    this.u8(OP.EMIT);
    this.vint(shadow.opId);
  }

  stylePush(delta) {
    if (!isNode(delta)) throw new Error('stylePush takes a delta node');
    this.opCount++;
    this.uses(SINCE.op[OP.STYLE_PUSH]);
    this.u8(OP.STYLE_PUSH);
    this.vint(delta.opId);
  }

  stylePopTo(h) {
    this.opCount++;
    this.uses(SINCE.op[OP.STYLE_POP_TO]);
    this.u8(OP.STYLE_POP_TO);
    this.vint(h);
  }

  span(shadow, s, e) {
    const id = shadow.opId;
    if (!Number.isSafeInteger(s) || s < 0) throw new Error(`bad varint ${s}`);
    if (!Number.isSafeInteger(e) || e < 0) throw new Error(`bad varint ${e}`);
    this.opCount++;
    const since = SINCE.op[OP.SPAN];
    if (since > this.version) this.version = since;
    this.ensure(31);
    let p = this.len;
    this.buf[p++] = OP.SPAN;
    p = writeVint(this.buf, p, id);
    p = writeVint(this.buf, p, s);
    this.len = writeVint(this.buf, p, e);
    this._setSpan(id, s, e);
  }

  at(target, s, e) {
    this.opCount++;
    this.uses(SINCE.op[OP.AT]);
    this.u8(OP.AT);
    this.vint(target.opId);
    this.vint(s);
    this.vint(e);
    const id = this.nextId++;
    this._setSpan(id, s, e);
    if (target.text !== undefined) {
      this.textStrs[id] = target.text;
      if (target.kind === 17 && target.args === EMPTY_ARGS && target.children === EMPTY_KIDS) {
        return Object.freeze(new TextNode(id, target.text));
      }
      const n = new ElemNode(target.kind, target.args, target.children, id);
      n.text = target.text;
      return Object.freeze(n);
    }
    return Object.freeze(new ElemNode(target.kind, target.args, target.children, id));
  }

  rawmap(text, pairs) {
    this.opCount++;
    this.uses(SINCE.op[OP.RAWMAP]);
    this.u8(OP.RAWMAP);
    this.vint(text.opId);
    this.vint(pairs.length / 2);
    for (const x of pairs) this.vint(x);
    this.rawmaps.set(text.opId, pairs);
  }

  diag(sev, code, message, s = 0, e = s) {
    this.opCount++;
    this.uses(SINCE.op[OP.DIAG]);
    this.ensure(2);
    this.buf[this.len++] = OP.DIAG;
    this.buf[this.len++] = sev;
    const origA = Math.max(0, Math.floor(s));
    const origB = Math.max(origA, Math.floor(e));
    const cur = this.currentSource();
    let msgStr = String(message);
    let a = origA, b = origB;
    if (cur) {
      if (!msgStr.includes('[origin ')) {
        msgStr += ` [origin ${cur.uri}:${origA}..${origB}]`;
      }
      a = cur.cs;
      b = cur.ce;
    }
    this.vint(this.strRef(String(code)));
    this.vint(this.strRef(msgStr));
    this.vint(a);
    this.vint(b);
  }

  setting(tier, json, s = 0, e = s) {
    this.opCount++;
    this.uses(SINCE.op[OP.SETTING]);
    this.u8(OP.SETTING);
    this.u8(tier ? 1 : 0);
    this.vint(this.strRef(typeof json === 'string' ? json : (JSON.stringify(json ?? {}) ?? '{}')));
    const a = Math.max(0, Math.floor(s));
    this.vint(a);
    this.vint(Math.max(a, Math.floor(e)));
  }

  font(decl, s = 0, e = s) {
    const f = decl && typeof decl === 'object' ? decl : {};
    const family = String(f.family ?? '').trim();
    const src = f.src != null ? String(f.src).trim() : '';
    const weight = f.weight != null ? String(f.weight).trim() : '';
    const style = f.style != null ? String(f.style).trim() : '';
    const role = f.role != null ? String(f.role).trim() : '';
    const metricsUrl = String(f.metricsUrl ?? f.metrics ?? '').trim();
    this.opCount++;
    this.uses(SINCE.op[OP.FONT]);
    this.u8(OP.FONT);
    this.vint(this.strRef(family));
    this.vint(this.strRef(src));
    this.vint(this.strRef(weight));
    this.vint(this.strRef(style));
    this.vint(this.strRef(role));
    this.vint(this.strRef(metricsUrl));
    const a = Math.max(0, Math.floor(s));
    this.vint(a);
    this.vint(Math.max(a, Math.floor(e)));
    const safeDecl = sanitizeFontDecl(f);
    if (safeDecl) this.declaredFonts.push(safeDecl);
  }

  token(tier, name, value, s = 0, e = s) {
    this.opCount++;
    this.uses(SINCE.op[OP.TOKEN]);
    this.u8(OP.TOKEN);
    this.u8(tier ? 1 : 0);
    this.vint(this.strRef(String(name ?? '')));
    this.vint(this.strRef(String(value ?? '')));
    const a = Math.max(0, Math.floor(s));
    this.vint(a);
    this.vint(Math.max(a, Math.floor(e)));
  }

  source(shadow, sourceId, uri = '', cs = 0, ce = cs) {
    if (!isNode(shadow)) throw new Error('source takes a node value');
    this.opCount++;
    this.uses(SINCE.op[OP.SOURCE]);
    this.u8(OP.SOURCE);
    this.vint(shadow.opId);
    this.vint(Math.max(0, Math.floor(sourceId)));
    this.vint(this.strRef(String(uri ?? '')));
    const a = Math.max(0, Math.floor(cs));
    this.vint(a);
    this.vint(Math.max(a, Math.floor(ce)));
  }

  finalize() {
    const nStr = this.strList.length;
    let maxBlob = 0;
    for (let i = 0; i < nStr; i++) maxBlob += this.strList[i].length * 3;
    const blobTmp = maxBlob ? new Uint8Array(maxBlob) : new Uint8Array(0);
    const cumOffs = new Uint32Array(nStr);
    let blobLen = 0;
    for (let i = 0; i < nStr; i++) {
      const { written } = UTF8_ENC.encodeInto(this.strList[i], blobTmp.subarray(blobLen));
      blobLen += written;
      cumOffs[i] = blobLen;
    }

    let offBytes = 0;
    for (let i = 0; i < nStr; i++) offBytes += vintLen(cumOffs[i]);
    const headLen = 5 + vintLen(nStr) + vintLen(blobLen) + vintLen(this.opCount);
    const total = headLen + blobLen + offBytes + this.len;

    const out = new Uint8Array(total);
    out[0] = 0x54; out[1] = 0x53; out[2] = 0x4f; out[3] = 0x50; out[4] = this.version;
    let p = 5;
    p = writeVint(out, p, nStr);
    p = writeVint(out, p, blobLen);
    p = writeVint(out, p, this.opCount);
    if (blobLen) {
      out.set(blobTmp.subarray(0, blobLen), p);
      p += blobLen;
    }
    for (let i = 0; i < nStr; i++) p = writeVint(out, p, cumOffs[i]);
    out.set(this.buf.subarray(0, this.len), p);
    return out;
  }
}
