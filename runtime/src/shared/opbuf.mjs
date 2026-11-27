// Op buffer writer + shadow nodes (document-model §4) using zero-boxing
// growable Uint8Array + DataView and module-level TextEncoder.encodeInto.
import { OP, OPS_MIN_COMPAT, ARGK, SINCE } from './ops.gen.mjs';
import { sanitizeFontDecl } from './fonts-tokens.mjs';

const ARG_NULL = 0, ARG_BOOL = 1, ARG_NUM = 2, ARG_STR = 3, ARG_NODE = 4;

const BRAND = Symbol('tsm.node');
export const isNode = (x) => x !== null && typeof x === 'object' && x[BRAND] === true;
const nodeValue = (fields) => Object.freeze(Object.assign(Object.create(null), fields, { [BRAND]: true }));

const UTF8_ENC = new TextEncoder();
const vintLen = (v) => {
  let n = 1, x = Math.floor(v);
  while (x > 127) { n++; x = Math.floor(x / 128); }
  return n;
};
const writeVint = (buf, p, v) => {
  let x = Math.floor(v);
  while (x > 127) {
    buf[p++] = (x & 127) | 128;
    x = Math.floor(x / 128);
  }
  buf[p++] = x;
  return p;
};

export class OpBuf {
  constructor() {
    this.buf = new Uint8Array(1024);
    this.dv = new DataView(this.buf.buffer);
    this.len = 0;
    this.strMap = new Map();
    this.strList = [];
    this.nextId = 0;
    this.opCount = 0;
    this.spans = new Map();
    this.rawmaps = new Map();
    this.textBytes = new Map();
    this.prov = new Map();
    this.version = OPS_MIN_COMPAT;
    this.declCount = 0;
    this.onDecl = null;
    this.sourceStack = [];
    this.nodeSources = new Map();
    this.declaredFonts = [];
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
    const str = String(s);
    this.opCount++;
    this.uses(SINCE.op[OP.MAKE_TEXT]);
    this.u8(OP.MAKE_TEXT);
    this.vint(this.strRef(str));
    const id = this.nextId++;
    this.textBytes.set(id, UTF8_ENC.encode(str).length);
    const node = nodeValue({ kind: 17 /* text */, args: Object.freeze({}), children: Object.freeze([]), opId: id, text: str });
    const cur = this.currentSource();
    if (cur) {
      this.source(node, cur.sourceId, cur.uri, cur.cs, cur.ce);
      this.nodeSources.set(id, cur.sourceId);
    }
    return node;
  }

  makeNode(kind, args = {}, children = []) {
    this.opCount++;
    this.uses(SINCE.op[OP.MAKE_NODE]);
    this.uses(SINCE.kind[kind] ?? OPS_MIN_COMPAT);
    this.u8(OP.MAKE_NODE);
    this.vint(kind);
    const keys = Object.keys(args).filter((k) => args[k] !== undefined);
    const hasExt = args.ext && typeof args.ext === 'object' && !Array.isArray(args.ext);
    const ext = hasExt ? Object.entries(args.ext).filter(([, v]) => v !== undefined) : [];
    this.vint(keys.length - (keys.includes('ext') ? 1 : 0) + ext.length);
    for (const k of keys) {
      const argk = Object.hasOwn(ARGK, k) ? ARGK[k] : undefined;
      if (argk === undefined) throw new Error(`unknown arg key: ${k}`);
      if (k === 'ext') {
        for (const [name, v] of ext) {
          this.uses(SINCE.attr[kind]?.[argk] ?? OPS_MIN_COMPAT);
          this.vint(argk);
          this.vint(this.strRef(name));
          this.value(v, k);
        }
        continue;
      }
      this.uses(SINCE.attr[kind]?.[argk] ?? OPS_MIN_COMPAT);
      this.vint(argk);
      this.value(args[k], k);
    }
    this.vint(children.length);
    for (const c of children) {
      if (!isNode(c)) throw new Error('a child is not a node value');
      this.vint(c.opId);
    }
    const id = this.nextId++;
    const node = nodeValue({ kind, args: Object.freeze({ ...args }), children: Object.freeze([...children]), opId: id });
    const cur = this.currentSource();
    if (cur) {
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
    this.opCount++;
    this.uses(SINCE.op[OP.SPAN]);
    this.u8(OP.SPAN);
    this.vint(shadow.opId);
    this.vint(s);
    this.vint(e);
    this.spans.set(shadow.opId, [s, e]);
  }

  at(target, s, e) {
    this.opCount++;
    this.uses(SINCE.op[OP.AT]);
    this.u8(OP.AT);
    this.vint(target.opId);
    this.vint(s);
    this.vint(e);
    const id = this.nextId++;
    this.spans.set(id, [s, e]);
    const alias = { kind: target.kind, args: target.args, children: target.children, opId: id };
    if (target.text !== undefined) alias.text = target.text;
    return nodeValue(alias);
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
