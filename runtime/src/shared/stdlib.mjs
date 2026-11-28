// The constructor ABI (plan P2-03; design T2 S6; v2 Phase 1B hardened).
import { KIND, DECLS, SLOTS } from './ops.gen.mjs';
import { STD_ALIASES } from './ctors.gen.mjs';
import { isNode, EMPTY_ARGS, EMPTY_KIDS } from './opbuf.mjs';
import { validDomain } from './props.gen.mjs';
import { Registry } from './registry.mjs';
import {
  NULLARY, CONTENT, BODY, isSafeKey,
  styleAttrs, isStyleKey, matchAttrs, ruleAttrs,
  SPECS, staticManifest, describe, USER_SPEC, BODY_SPEC, SCHEMA_LEVEL,
  isBody, isPlainObject, isScalar, accepts, softJoin, formatEntryDefault,
  ordered, byteAt, parseExt, supplementOf, eventAttrs,
  tableAttrs, tableCells, tableRows,
  counterRow, elementRow, collectorRow,
} from './stdlib-pure.mjs';
import { BODY_NODE, defineTemplate, definePackage } from './templates/core.mjs';
import { validCssTokenName, validCssTokenValue } from './fonts-tokens.mjs';

export {
  NULLARY, CONTENT, styleAttrs, isStyleKey, matchAttrs, ruleAttrs,
  SPECS, staticManifest, isBody, softJoin, formatEntryDefault,
  tableRows, counterRow, elementRow, collectorRow,
  defineTemplate, definePackage,
};

const isThenable = (x) => x !== null && (typeof x === 'object' || typeof x === 'function') && typeof x.then === 'function';

export function createStd(host) {
  const { ob, here } = host;
  const allowRawHtml = host.allowRawHtml === true;
  const diag = (sev, code, msg) => ob.diag(sev, code, msg, here.s, here.e);

  const rawBlocked = () => {
    const msg = 'raw HTML nodes are disabled (set render.allowRawHtml: true to enable)';
    diag(2, 'raw-disabled', msg);
    return ob.makeNode(KIND.error, { message: msg, code: 'raw-disabled' }, []);
  };

  const toContent = (x, out = []) => {
    if (isNode(x)) out.push(x);
    else if (typeof x === 'string' || typeof x === 'number' || typeof x === 'bigint') out.push(ob.makeText(String(x)));
    else if (x === null || x === undefined || x === false) { /* nothing */ }
    else if (Array.isArray(x)) for (const v of x) toContent(v, out);
    else if (typeof x === 'function') {
      if (x[NULLARY]) toContent(x(), out);
      else {
        const msg = `a function is not content${x.name ? ` (${x.name})` : ''}: call it`;
        out.push(ob.makeNode(KIND.error, { message: msg, code: 'splice-function' }, []));
        diag(2, 'splice-function', msg);
      }
    } else if (typeof x === 'object' && typeof x[CONTENT] === 'function') {
      const r = x[CONTENT]();
      if (isThenable(r)) {
        r.catch(() => {});
        throw new TypeError('async [CONTENT]() cannot be used synchronously');
      }
      toContent(r, out);
    } else if (typeof x === 'object' && typeof x[Symbol.iterator] === 'function') {
      for (const v of x) toContent(v, out);
    } else {
      diag(0, 'splice-object', `an object spliced as text: ${String(x)}`);
      out.push(ob.makeText(String(x)));
    }
    return out;
  };

  const toContentAsync = async (x, out = []) => {
    if (isThenable(x)) x = await x;
    if (isNode(x)) out.push(x);
    else if (typeof x === 'string' || typeof x === 'number' || typeof x === 'bigint') out.push(ob.makeText(String(x)));
    else if (x === null || x === undefined || x === false) { /* nothing */ }
    else if (Array.isArray(x)) {
      for (const v of x) await toContentAsync(v, out);
    } else if (typeof x === 'function') {
      if (x[NULLARY]) await toContentAsync(x(), out);
      else {
        const msg = `a function is not content${x.name ? ` (${x.name})` : ''}: call it`;
        out.push(ob.makeNode(KIND.error, { message: msg, code: 'splice-function' }, []));
        diag(2, 'splice-function', msg);
      }
    } else if (typeof x === 'object' && typeof x[CONTENT] === 'function') {
      await toContentAsync(await x[CONTENT](), out);
    } else if (typeof x === 'object' && typeof x[Symbol.iterator] === 'function') {
      for (const v of x) await toContentAsync(v, out);
    } else if (typeof x === 'object' && typeof x[Symbol.asyncIterator] === 'function') {
      for await (const v of x) await toContentAsync(v, out);
    } else {
      diag(0, 'splice-object', `an object spliced as text: ${String(x)}`);
      out.push(ob.makeText(String(x)));
    }
    return out;
  };

  const one = (x) => {
    if (isNode(x)) return x;
    if (typeof x === 'string' || typeof x === 'number' || typeof x === 'bigint') return ob.makeText(String(x));
    if (x === null || x === undefined || x === false) return ob.makeNode(KIND.seq, EMPTY_ARGS, EMPTY_KIDS);
    const xs = toContent(x);
    return xs.length === 1 ? xs[0] : ob.makeNode(KIND.seq, EMPTY_ARGS, xs);
  };
  const oneAsync = async (x) => {
    const xs = await toContentAsync(x);
    return xs.length === 1 ? xs[0] : ob.makeNode(KIND.seq, {}, xs);
  };
  const kidsOf = (kids) => kids.flatMap((k) => toContent(k));
  const plain = (x) => {
    if (x !== null && typeof x === 'object' && BODY_NODE in x) return plain(x[BODY_NODE]);
    if (isNode(x)) return x.text !== undefined ? softJoin(x.text) : x.children.map(plain).join('');
    if (typeof x === 'string' || typeof x === 'number' || typeof x === 'bigint') return String(x);
    if (Array.isArray(x)) return x.map(plain).join('');
    if (x !== null && typeof x === 'object' && typeof x[CONTENT] === 'function') return plain(x[CONTENT]());
    return '';
  };

  const slotOf = (k, kind) => {
    if (!isSafeKey(k) || !kind) return null;
    const s = Object.hasOwn(SLOTS, k) ? SLOTS[k] : null;
    if (!s) return null;
    return (s.on === 'block' ? SCHEMA_LEVEL[KIND[kind]] === 'block' : s.on.includes(kind)) ? k : null;
  };

  const bind = (name, spec, args) => {
    let attrs = EMPTY_ARGS;
    const setAttr = (k, v) => {
      if (attrs === EMPTY_ARGS) attrs = Object.create(null);
      attrs[k] = v;
    };
    const kids = [];
    let lines, body, options, style;
    let i = 0;
    const params = spec.params;
    for (let pi = 0; pi < params.length; pi++) {
      const p = params[pi];
      if (i >= args.length || !accepts(p, args[i])) break;
      const a = args[i++];
      if (p.k === 'attr') { if (a !== null && a !== undefined) setAttr(p.name, p.t === 'str' ? String(a) : a); }
      else if (p.k === 'projected') setAttr(p.name, plain(a));
      else if (p.k === 'text') kids.push(ob.makeText(String(a)));
      else if (p.k === 'lines') lines = a;
      else body = a;
    }
    if (i < args.length && isPlainObject(args[i])) options = args[i++];
    for (; i < args.length; i++) toContent(args[i], kids);
    let parts = null;
    if (options && spec.options !== 'raw') {
      const viaAlias = new Set();
      for (const [k0, v] of Object.entries(options)) {
        if (!isSafeKey(k0)) continue;
        if (k0 === 'style' && isPlainObject(v)) {
          style = v;
          continue;
        }
        if (k0 === 'ext' && spec.options.includes('ext')) {
          const ext = parseExt(name, v, diag);
          if (ext) setAttr('ext', ext);
          continue;
        }
        const alias = Object.hasOwn(STD_ALIASES, k0) ? STD_ALIASES[k0] : undefined;
        const k = alias && spec.options.includes(alias) ? alias : k0;
        if (!spec.options.includes(k) && slotOf(k, spec.kind)) {
          const part = [];
          toContent(v, part);
          if (!parts) parts = [];
          parts.push(ob.makeNode(KIND.seq, { slot: k }, part));
          continue;
        }
        if (!spec.options.includes(k)) {
          diag(1, 'ctor-arg', `${name}: unknown option ${k0}`);
          continue;
        }
        if (v === undefined || (viaAlias.has(k) && !alias)) continue;
        setAttr(k, v);
        if (alias) viaAlias.add(k);
      }
    } else if (options && name !== 'style' && name !== 'node' &&
               Object.hasOwn(options, 'style') && isPlainObject(options.style)) {
      style = options.style;
    }
    if (parts) kids.unshift(...parts);
    if (spec.body && !body) body = kidsBody(kids);
    return { attrs, kids, lines, body, options, style };
  };

  const regionBody = (items) => {
    let blocks;
    return Object.freeze({
      [BODY]: true,
      blocks: () => (blocks ??= items.flatMap((x) => toContent(x))),
      rows: () => tableRows(items, { paraRows, toContent }),
    });
  };
  const isBlock = (n) => SCHEMA_LEVEL[n.kind] === 'block' ||
    ((n.kind === KIND.seq || n.kind === KIND.styled) && n.children.some(isBlock));
  const kidsBody = (kids) => {
    let blocks;
    return Object.freeze({
      [BODY]: true,
      kids,
      blocks: () => (blocks ??= kids.length && !kids.some(isBlock) ? [ob.makeNode(KIND.para, {}, kids)] : kids),
      rows: () => null,
    });
  };

  const hasJoin = (n) => (n.text !== undefined ? n.text.includes('\n') : n.children.some(hasJoin));
  const paraRows = (para) => {
    const rows = [];
    let row, cell;
    const newCell = () => { cell = []; row.push(cell); };
    const newRow = () => { row = []; rows.push(row); newCell(); };
    newRow();
    for (const k of para.children) {
      const pv = k.text !== undefined ? ob.prov.get(k.opId) : undefined;
      if (!pv) {
        if (k.text === undefined && hasJoin(k)) diag(1, 'row-spans-markup', 'markup across a line of a table row stays in the row it starts');
        cell.push(k);
        continue;
      }
      const seps = new Set(pv.seps);
      const str = k.text;
      let from = 0;
      for (let i = 0, byte = 0; i < str.length;) {
        const cp = str.codePointAt(i);
        const units = cp > 0xffff ? 2 : 1;
        if (cp === 10 || (cp === 124 && seps.has(byte))) {
          if (i > from) cell.push({ src: k, pv, a: from, b: i });
          if (cp === 10) newRow();
          else newCell();
          from = i + 1;
        }
        byte += cp < 0x80 ? 1 : cp < 0x800 ? 2 : cp < 0x10000 ? 3 : 4;
        i += units;
      }
      if (from < str.length) cell.push({ src: k, pv, a: from, b: str.length });
    }
    return rows.map((r) => {
      const cells = r.map(finishCell);
      while (cells.length > 1 && !cells[0].length) cells.shift();
      while (cells.length > 1 && !cells.at(-1).length) cells.pop();
      return cells;
    });
  };
  const finishCell = (cell) => {
    const isPiece = (x) => !isNode(x);
    if (cell.length && isPiece(cell[0])) {
      const p = cell[0];
      while (p.a < p.b && p.src.text[p.a] === ' ') p.a++;
    }
    if (cell.length && isPiece(cell.at(-1))) {
      const p = cell.at(-1);
      while (p.b > p.a && p.src.text[p.b - 1] === ' ') p.b--;
    }
    return cell.filter((x) => !isPiece(x) || x.b > x.a).map((x) => (isPiece(x) ? piece(x) : x));
  };
  const piece = ({ src, pv, a, b }) => {
    const str = src.text;
    if (a === 0 && b === str.length) return src;
    const t = ob.makeText(str.slice(a, b));
    const aB = byteAt(str, a), bB = byteAt(str, b), totalB = byteAt(str, str.length);
    const map = pv.map;
    const rawOf = (c) => {
      if (!map) return c;
      let r = c;
      for (let k = 0; k + 1 < map.length && map[k] <= c; k += 2) r = map[k + 1] + (c - map[k]);
      return r;
    };
    const rawEnd = (c) => (c >= totalB ? pv.e - pv.s : rawOf(c));
    const r0 = rawOf(aB), r1 = Math.max(r0, rawEnd(bB));
    ob.span(t, pv.s + r0, pv.s + r1);
    if (map) {
      const m = [];
      let prev = -2;
      for (let c = aB; c < bB; c++) {
        const r = rawOf(c) - r0;
        if (c === aB || r !== prev + 1) m.push(c - aB, r);
        prev = r;
      }
      const n = bB - aB, end = r1 - r0;
      if (n === 0 || prev + 1 !== end) m.push(n, end);
      if (!(m.length === 2 && m[1] === 0 && n === end)) ob.rawmap(t, m);
    }
    return t;
  };

  const elementGroup = (name, o, kids) => {
    const ext = Object.create(null);
    for (const [k, v] of Object.entries(o ?? {})) {
      if (!isSafeKey(k) || k === 'label' || k === 'style' || k === 'role' || isStyleKey(k)) continue;
      if (k === 'ext' && isPlainObject(v)) {
        for (const [n, x] of Object.entries(v)) if (isSafeKey(n) && isScalar(x) && validDomain('extname', n)) ext[n] = x;
      } else if (isScalar(v) && validDomain('extname', k)) ext[k] = v;
    }
    return ob.makeNode(KIND.group, { role: o?.role ?? name, label: o?.label, ext: Object.keys(ext).length ? ext : undefined }, kids);
  };

  const kindFast = (spec) => {
    const kind = KIND[spec.kind];
    const ord = spec.order;
    return (kv, kids) => ob.makeNode(kind, kv === EMPTY_ARGS ? EMPTY_ARGS : ordered(ord, kv), kids);
  };
  const kindImpl = (spec) => {
    const fast = kindFast(spec);
    return (call) => fast(call.attrs, call.kids);
  };
  const styledFast = (attrs) => {
    const frozen = Object.freeze({ ...attrs });
    return (kv, kids) => ob.makeNode(KIND.styled, kv === EMPTY_ARGS ? frozen : { ...attrs, ...kv }, kids);
  };
  const styledBy = (attrs) => {
    const fast = styledFast(attrs);
    return (call) => fast(call.attrs, call.kids);
  };
  const styleKeyDiag = (who) => (k) => diag(1, 'ctor-arg', `${who}: unknown style key ${k}`);
  const withArgs = (node, extra) => {
    const n = ob.makeNode(node.kind, { ...node.args, ...extra }, node.children);
    const s = ob.spanStart(node.opId);
    if (s >= 0) ob.span(n, s, ob.spanEnd(node.opId));
    return n;
  };
  const withOwnStyle = (node, patch, who) => {
    const attrs = styleAttrs(patch, styleKeyDiag(who));
    if (!isNode(node) || node.text !== undefined) return ob.makeNode(KIND.styled, attrs, toContent(node));
    const prev = node.args.style;
    const merged = Object.assign(Object.create(null), prev ? prev.args : null, attrs);
    if (prev?.args.decoration && attrs.decoration) merged.decoration = prev.args.decoration | attrs.decoration;
    return withArgs(node, { style: ob.makeNode(KIND.styled, merged, []) });
  };
  const collect = (what) => () => ob.makeNode(KIND.collect, { what }, []);

  const impls = Object.assign(Object.create(null), {
    text: (call) => call.kids[0] ?? ob.makeText(''),
    error: (call) => ob.makeNode(KIND.error,
      { message: String(call.attrs.message), code: String(call.attrs.code) }, []),
    raw: (call) => (allowRawHtml ? kindImpl(SPECS.raw)(call) : rawBlocked()),
    codeblock: (call) => {
      const a = call.attrs;
      if (a.lineNo === true) a.lineNo = 1;
      if (Array.isArray(a.overlays)) a.overlays = a.overlays.map(String).join(' ');
      let kids = call.kids;
      if (Array.isArray(call.lines)) {
        kids = call.lines.map((line) => ob.makeNode(KIND.seq, {},
          kidsOf(Array.isArray(line) ? line : [line])));
      } else if (call.lines !== undefined) kids = [ob.makeText(String(call.lines))];
      return ob.makeNode(KIND.codeblock, ordered(SPECS.codeblock.order, a), kids);
    },
    table: (call) => {
      const body = call.body;
      const attrs = tableAttrs(call.attrs, diag);
      if (body?.kids) {
        const trows = body.kids.map((k) => (k.kind === KIND.trow ? k
          : ob.makeNode(KIND.trow, {}, [ob.makeNode(KIND.tcell, {}, [k])])));
        tableCells(attrs.cols, trows.map((r) => r.children.length), diag);
        return ob.makeNode(KIND.table, ordered(SPECS.table.order, attrs), trows);
      }
      const rows = body ? body.rows() : [];
      const cellOf = (c) => (c.length === 1 && isNode(c[0]) && c[0].kind === KIND.tcell ? c[0]
        : ob.makeNode(KIND.tcell, {}, c));
      const spans = rows.some((r) => r.some((c) => c.length === 1 && isNode(c[0]) && c[0].kind === KIND.tcell));
      const cols = attrs.cols ?? rows.reduce((m, r) => Math.max(m, r.length), 1);
      tableCells(attrs.cols, rows.map((r) => r.length), diag);
      const trows = rows.map((r) => {
        const cells = [...r];
        while (!spans && cells.length < cols) cells.push([]);
        return ob.makeNode(KIND.trow, {}, cells.map(cellOf));
      });
      return ob.makeNode(KIND.table, ordered(SPECS.table.order, { ...attrs, cols }), trows);
    },
    strong: styledBy({ weight: 700 }),
    em: styledBy({ italic: true }),
    style: (call) => ob.makeNode(KIND.styled, styleAttrs(call.options ?? {}, styleKeyDiag('style')), call.kids),
    figure: (call) => {
      const a = call.options ?? {};
      const kids = [];
      if (a.src !== undefined) {
        const o = {};
        for (const k of ['alt', 'w', 'h', 'scale', 'float', 'side']) if (Object.hasOwn(a, k) && a[k] !== undefined) o[k] = a[k];
        kids.push(base.image(a.src, o));
      }
      const pushCaption = (inlineKids, srcPara) => {
        let lo = 0, hi = inlineKids.length;
        while (lo < hi && inlineKids[lo].text !== undefined && !inlineKids[lo].text.trim()) lo++;
        while (hi > lo && inlineKids[hi - 1].text !== undefined && !inlineKids[hi - 1].text.trim()) hi--;
        if (lo >= hi) return;
        const slice = lo === 0 && hi === inlineKids.length ? inlineKids : inlineKids.slice(lo, hi);
        const cap = ob.makeNode(KIND.para, { ...srcPara.args, role: 'caption', slot: 'caption' }, slice);
        const s = ob.spanStart(srcPara.opId);
        if (s >= 0) ob.span(cap, s, ob.spanEnd(srcPara.opId));
        kids.push(cap);
      };
      for (const b of call.body.blocks()) {
        if (b.kind !== KIND.para) {
          kids.push(b);
          continue;
        }
        if (!b.children.some(isBlock)) {
          kids.push(withArgs(b, { role: 'caption', slot: 'caption' }));
          continue;
        }
        let run = [];
        for (const c of b.children) {
          if (isBlock(c)) {
            if (run.length) { pushCaption(run, b); run = []; }
            kids.push(c);
          } else {
            run.push(c);
          }
        }
        if (run.length) pushCaption(run, b);
      }
      const body = kids.filter((k) => !(k.kind === KIND.para && k.args.slot === 'caption'));
      const kind = a.kind ?? (body.length === 1 && body[0].kind === KIND.table ? 'table' : undefined);
      return ob.makeNode(KIND.group, { role: 'figure', label: a.label, kind }, kids);
    },
    toc: collect('toc'),
    glossary: collect('glossary'),
    lof: collect('lof'),
    lot: collect('lot'),
    index: collect('index'),
    notes: collect('notes'),
    linebreak: () => ob.makeNode(KIND.hardbreak, {}, []),
    attach: (call) => ob.makeNode(KIND.group, { attach: call.attrs.attach }, call.kids),
    pagebreak: () => ob.makeNode(KIND.group, { role: 'pagebreak',
      style: ob.makeNode(KIND.styled, styleAttrs({ break: { before: 'page' } }), []) }, []),
    bibliography: (call) => host.bibliography(call.attrs.src, call.options ?? {}, here.s, here.e),
    counterUpdate: (call) => {
      const n = ob.makeNode(KIND.event, eventAttrs(call.attrs.counter, call.options ?? {}, diag), []);
      ob.span(n, here.s, here.e);
      return n;
    },
    node: (call) => {
      const kind = call.attrs.kind;
      const spec = typeof kind === 'string' && isSafeKey(kind)
        ? Object.values(SPECS).find((s) => s.kind === kind && !s.derived)
        : null;
      if (!spec || kind === 'text') throw new TypeError(`node: no constructor for kind ${kind}`);
      if (kind === 'raw' && !allowRawHtml) return rawBlocked();
      const attrs = Object.create(null);
      for (const [k0, v] of Object.entries(call.options ?? {})) {
        if (!isSafeKey(k0)) continue;
        const alias = Object.hasOwn(STD_ALIASES, k0) ? STD_ALIASES[k0] : undefined;
        const k = alias && spec.order.includes(alias) ? alias : k0;
        if (k === 'ext' && spec.order.includes('ext')) {
          const ext = parseExt(`node(${kind})`, v, diag);
          if (ext) attrs.ext = ext;
          continue;
        }
        if (spec.order.includes(k)) attrs[k] = v;
        else diag(1, 'ctor-arg', `node(${kind}): unknown attribute ${k0}`);
      }
      return ob.makeNode(KIND[kind], ordered(spec.order, attrs), call.kids);
    },
  });

  const registry = new Registry();
  const ctorTable = registry.ns.ctor;
  registry.define('format', 'bib', () => formatEntryDefault, {});
  const fastImpls = Object.assign(Object.create(null), {
    strong: styledFast({ weight: 700 }),
    em: styledFast({ italic: true }),
  });
  for (const [name, spec] of Object.entries(SPECS)) {
    const hasOwnImpl = Object.hasOwn(impls, name);
    const fast = hasOwnImpl ? (Object.hasOwn(fastImpls, name) ? fastImpls[name] : null) : (spec.kind ? kindFast(spec) : null);
    const impl = hasOwnImpl ? impls[name] : (fast ? (call) => fast(call.attrs, call.kids) : null);
    if (!impl) throw new Error(`std: no implementation for ${name}`);
    registry.define('ctor', name, () => impl, { spec, sealed: spec.sealed, fast });
  }

  let depth = 0;
  const ctxOf = (name, call) => ({
    args: call.options ?? {}, label: call.options?.label, span: [here.s, here.e],
    std, plain, m: std.m, load: host.load,
  });
  const hookError = (code, message) => {
    diag(2, code, message);
    return ob.makeNode(KIND.error, { message, code }, []);
  };
  const invoke = (name, entry, call, code = 'ctor-error') => {
    if (!entry.user) return entry.fn(call);
    if (depth >= 64) return hookError('hook-recursion', `${name}: constructors nested deeper than 64`);
    depth++;
    const h0 = host.height();
    const fail = (e) => {
      if (host.height() > h0) host.popTo(h0);
      return hookError(code, String(e?.message ?? e));
    };
    let r;
    try {
      r = entry.fn(call, ctxOf(name, call));
    } catch (e) {
      depth--;
      return fail(e);
    }
    if (isThenable(r)) {
      return Promise.resolve(r)
        .then((v) => oneAsync(v), (e) => fail(e))
        .catch((e) => fail(e))
        .finally(() => { depth--; });
    }
    depth--;
    try {
      return one(r);
    } catch (e) {
      return fail(e);
    }
  };

  const tramps = new Map();
  const trampoline = (name) => {
    let t = tramps.get(name);
    if (t) return t;
    t = function (...args) {
      const entry = registry.get('ctor', name);
      if (!entry) throw new TypeError(`${name} is not a constructor`);
      const c = bind(name, entry.spec, args);
      const r = invoke(name, entry, c);
      if (!c.style) return r;
      if (isThenable(r)) return r.then((node) => (isNode(node) ? withOwnStyle(node, c.style, name) : node));
      return isNode(r) ? withOwnStyle(r, c.style, name) : r;
    };
    Object.defineProperty(t, 'name', { value: name });
    if (registry.get('ctor', name)?.spec.nullary) t[NULLARY] = true;
    tramps.set(name, t);
    return t;
  };

  const call = (name, kv, kids) => {
    if (name === 'text') return ob.makeText(String(kv.text));
    const entry = ctorTable.get(name);
    if (entry.spec.text) {
      const t = ob.makeText(String(kv.text));
      kids = kids.length ? [t, ...kids] : [t];
    }
    if (entry.fast) return entry.fast(kv, kids);
    return invoke(name, entry, { attrs: kv, kids, lines: undefined, body: undefined, options: undefined });
  };

  const region = async (name, args = {}, items = []) => {
    const entry = registry.get('ctor', name);
    const body = regionBody(items);
    const { style, ...hargs } = args;
    let node;
    if (entry?.spec.body) {
      const attrs = Object.create(null);
      if (entry.spec.options !== 'raw')
        for (const k of entry.spec.options) if (Object.hasOwn(hargs, k) && hargs[k] !== undefined) attrs[k] = hargs[k];
      node = await invoke(name, entry, { attrs, kids: [], lines: undefined, body, options: hargs }, 'region-error');
    } else {
      for (const k of Object.keys(hargs))
        if (isStyleKey(k)) diag(1, 'ctor-arg', `#!${name}: ${k} is a style: write style: {${k}: …}`);
      node = elementGroup(name, hargs, body.blocks());
    }
    if (isPlainObject(style)) node = withOwnStyle(node, style, `#!${name}`);
    return node;
  };

  const buildLineMap = (rawBody, baseOffset, lineOffsets) => {
    const parts = rawBody.split('\n');
    const map = [];
    let sliceOff = 0;
    let docOff = baseOffset;
    for (let i = 0; i < parts.length; i++) {
      const len = byteAt(parts[i], parts[i].length);
      const lineDoc = lineOffsets?.[i] ?? docOff;
      map.push({ sliceOffset: sliceOff, docOffset: lineDoc, len });
      sliceOff += len + 1;
      docOff = lineDoc + len + 1;
    }
    return map;
  };
  const mapSliceOffset = (off, lm) => {
    if (!lm?.length) return null;
    let lo = 0, hi = lm.length - 1;
    while (lo < hi) {
      const mid = (lo + hi + 1) >> 1;
      if (lm[mid].sliceOffset <= off) lo = mid;
      else hi = mid - 1;
    }
    const seg = lm[lo];
    if (off < seg.sliceOffset) return null;
    const rel = off - seg.sliceOffset;
    if (rel <= seg.len) return seg.docOffset + rel;
    return seg.docOffset + seg.len;
  };
  const remapSpansWithLineMap = (startOpId, lm, fallbackS, fallbackE) => {
    for (let id = startOpId; id < ob.nextId; id++) {
      const s0 = ob.spanStart(id);
      if (s0 < 0) continue;
      const e0 = ob.spanEnd(id);
      const ms = mapSliceOffset(s0, lm);
      const me = mapSliceOffset(e0, lm);
      if (ms !== null && me !== null && me >= ms) {
        ob.span({ opId: id }, ms, me);
        const tLen = ob.textByteLen(id);
        if (tLen !== undefined && (me - ms !== e0 - s0 || ob.rawmaps.has(id))) {
          const orig = ob.rawmaps.get(id);
          const origRaw = (c) => {
            if (!orig || !orig.length) return c;
            let r = c;
            for (let k = 0; k + 1 < orig.length && orig[k] <= c; k += 2) r = orig[k + 1] + (c - orig[k]);
            return r;
          };
          const outMap = [];
          let prev = -2;
          for (let c = 0; c < tLen; c++) {
            const mapped = mapSliceOffset(s0 + origRaw(c), lm);
            const floor = c === 0 ? 0 : Math.max(0, prev);
            const rel = c === 0 ? 0 : (mapped !== null ? Math.max(floor, mapped - ms) : floor);
            if (c === 0 || rel !== prev + 1) outMap.push(c, rel);
            prev = rel;
          }
          const endRaw = me - ms;
          if (tLen > 0 && outMap.length) {
            const lc = outMap[outMap.length - 2];
            const lr = outMap[outMap.length - 1];
            if (lr + (tLen - lc) !== endRaw) outMap.push(tLen, Math.max(lr, endRaw));
          }
          if (tLen > 0 && outMap.length && !(outMap.length === 2 && outMap[0] === 0 && outMap[1] === 0 && tLen === endRaw)) {
            ob.rawmap({ opId: id }, outMap);
          }
        }
      } else {
        ob.span({ opId: id }, fallbackS, fallbackE);
      }
    }
  };

  const fence = async (tag, args = {}, body = '', offset = 0, lines = null, end = offset, info = '') => {
    const entry = registry.get('fence', tag);
    if (!entry && typeof args.sidecar === 'string' && args.sidecar) {
      return sidecars(tag, args, body, offset, lines, end, args.sidecar);
    }
    // Spec 01 §5.2: in trust: 'safe' mode, only whitelisted (safe-registered) fence/macro handlers execute;
    // unregistered or non-safe handlers fall back cleanly to standard codeblock.
    if (!entry || (host.safe && !entry.safe)) return codeOf(tag, args, body, offset, end);
    const lineMap = buildLineMap(body, offset, lines);
    const callSiteS = here.s, callSiteE = here.e;
    const mkErr = (msg, localOffset = 0, code = 'fence-error') => {
      const local = Math.max(0, Math.floor(Number(localOffset) || 0));
      const mapped = mapSliceOffset(local, lineMap);
      const at = mapped ?? (offset + local);
      ob.diag(2, code, String(msg), at, at + 1);
      return ob.makeNode(KIND.error, { message: String(msg), code }, []);
    };
    if (depth >= 64) return mkErr(`${tag}: handlers nested deeper than 64`, 0, 'hook-recursion');
    const parse = async (slice, parseOpts = {}) => {
      const text = String(slice);
      const mode = parseOpts.mode === 'inline' ? 'inline' : 'blocks';
      const scope = host.safe ? Object.create(null) : parseOpts.scope;
      const sanitizeLineMap = (rawLm) => {
        if (!Array.isArray(rawLm) || !rawLm.length) return null;
        const clean = [];
        for (const seg of rawLm) {
          if (!seg || typeof seg !== 'object') return null;
          const so = Math.floor(Number(seg.sliceOffset));
          const doff = Math.floor(Number(seg.docOffset));
          const len = Math.floor(Number(seg.len));
          if (!Number.isSafeInteger(so) || so < 0 || !Number.isSafeInteger(doff) || doff < 0 ||
              !Number.isSafeInteger(len) || len < 0) return null;
          clean.push({ sliceOffset: so, docOffset: doff, len });
        }
        clean.sort((a, b) => a.sliceOffset - b.sliceOffset);
        return clean;
      };
      let activeLineMap = Array.isArray(parseOpts.lineMap) ? sanitizeLineMap(parseOpts.lineMap) : null;
      let explicitBase = typeof parseOpts.offset === 'number' && Number.isFinite(parseOpts.offset) && parseOpts.offset >= 0
        ? Math.floor(parseOpts.offset) : undefined;
      if (!activeLineMap && explicitBase === undefined) {
        if (text === body) {
          activeLineMap = lines ? lineMap : null;
          if (!activeLineMap) explicitBase = offset;
        } else {
          const idx = body.indexOf(text);
          if (idx >= 0) {
            const shiftByte = byteAt(body, idx);
            activeLineMap = lineMap
              .filter((seg) => seg.sliceOffset + seg.len >= shiftByte)
              .map((seg) => {
                const startInSeg = Math.max(0, shiftByte - seg.sliceOffset);
                return {
                  sliceOffset: Math.max(0, seg.sliceOffset - shiftByte),
                  docOffset: seg.docOffset + startInSeg,
                  len: Math.max(0, seg.len - startInSeg),
                };
              });
          }
        }
      }
      const startOp = ob.nextId;
      let parsed;
      if (activeLineMap) {
        const mapSpan = (ds, de) => {
          const ms = mapSliceOffset(ds, activeLineMap);
          const me = mapSliceOffset(de, activeLineMap);
          return ms !== null && me !== null && me >= ms ? [ms, me] : [callSiteS, callSiteE];
        };
        parsed = await host.fragments([text], { scope, bases: [0], mapSpan })[0];
        remapSpansWithLineMap(startOp, activeLineMap, callSiteS, callSiteE);
      } else if (explicitBase !== undefined) {
        parsed = await host.fragments([text], { scope, bases: [explicitBase] })[0];
      } else {
        // Synthetic string not matching rawBody: clamp spans to fence callSite.
        parsed = await host.fragments([text], { scope, fallback: [callSiteS, callSiteE] })[0];
      }
      const items = toContent(parsed);
      if (mode === 'inline') {
        return items.length === 1 && items[0].kind === KIND.para ? items[0].children : items;
      }
      if (items.length && !items.some(isBlock)) {
        const p = ob.makeNode(KIND.para, {}, items);
        ob.span(p, callSiteS, callSiteE);
        return [p];
      }
      return items;
    };
    const ctx = {
      args,
      label: args.label,
      info,
      offset,
      lineOffsets: lines,
      lineMap,
      parse,
      m: std.m,
      load: host.load,
      error: (msg, localOffset = 0) => mkErr(msg, localOffset, 'fence-error'),
      raw: (html, opts = {}) => (allowRawHtml ? base.raw(String(html), opts) : rawBlocked()),
      std,
      plain,
    };
    depth++;
    const h0 = host.height();
    try {
      return await oneAsync(await entry.fn(body, ctx));
    } catch (e) {
      if (host.height() > h0) host.popTo(h0);
      return mkErr(e?.message || e);
    } finally {
      depth--;
    }
  };

  const codeOf = (tag, args, body, offset, end) => {
    const cb = std.codeblock(tag, body, args);
    const t = cb.children?.[0];
    if (cb.kind === KIND.codeblock && t?.text !== undefined && !ob.hasSpan(t.opId)) ob.span(t, offset, end);
    return cb;
  };

  const sidecars = async (tag, args, body, offset, lines, end, marker) => {
    const ls = body.split('\n');
    const at = [];
    for (let k = 0, o = offset; k < ls.length; k++) {
      at.push(lines?.[k] ?? o);
      o = at[k] + byteAt(ls[k], ls[k].length) + 1;
    }
    const code = [], map = [], notes = [], bases = [], spans = [], which = [];
    let cooked = 0;
    for (let k = 0; k < ls.length; k++) {
      const line = ls[k];
      const cut = line.indexOf(marker);
      const c = cut < 0 ? line : line.slice(0, cut).replace(/[ \t]+$/, '');
      map.push(cooked, at[k] - offset);
      code.push(c);
      cooked += byteAt(c, c.length) + 1;
      if (cut < 0) continue;
      let from = cut + marker.length;
      while (from < line.length && (line[from] === ' ' || line[from] === '\t')) from++;
      if (from >= line.length) continue;
      notes.push(line.slice(from));
      bases.push(at[k] + byteAt(line, from));
      spans.push([at[k] + byteAt(line, from), at[k] + byteAt(line, line.length)]);
      which.push(k);
    }
    if (!notes.length) return codeOf(tag, args, body, offset, end);
    const vals = host.fragments(notes, { bases });
    const rows = ls.map(() => null);
    for (let i = 0; i < which.length; i++) rows[which[i]] = i;
    const seqs = [];
    for (let k = 0; k < ls.length; k++) {
      const i = rows[k];
      if (i === null) {
        seqs.push(ob.makeNode(KIND.seq, {}, []));
        continue;
      }
      const v = await vals[i];
      const n = isNode(v) && v.kind === KIND.seq && Object.keys(v.args).length === 0 && !ob.hasSpan(v.opId)
        ? v : ob.makeNode(KIND.seq, {}, toContent(v));
      ob.span(n, spans[i][0], spans[i][1]);
      seqs.push(n);
    }
    const margin = ob.makeNode(KIND.group, { slot: 'margin' }, seqs);
    const text = code.join('\n');
    const cb = std.codeblock(tag, text, args);
    const t = cb.children?.[0];
    if (cb.kind !== KIND.codeblock || t?.text === undefined) return cb;
    ob.span(t, offset, end);
    const total = byteAt(text, text.length);
    if (total > map.at(-2) && map.at(-1) + (total - map.at(-2)) !== end - offset) map.push(total, end - offset);
    ob.rawmap(t, map);
    return ob.makeNode(KIND.codeblock, cb.args, [t, margin]);
  };

  const std = Object.create(null);
  for (const name of Object.keys(SPECS)) std[name] = trampoline(name);
  const base = Object.create(null);
  for (const name of Object.keys(SPECS)) {
    const entry = registry.get('ctor', name);
    base[name] = (...args) => entry.fn(bind(name, entry.spec, args));
  }
  std.text = base.text = Object.defineProperty((s) => ob.makeText(String(s)), 'name', { value: 'text' });
  std.error = base.error = Object.defineProperty((code, message) => {
    if (isPlainObject(code)) {
      message = code.message;
      code = code.code;
    }
    return ob.makeNode(KIND.error, { message: String(message ?? ''), code: String(code ?? '') }, []);
  }, 'name', { value: 'error' });
  std.val = (x) => {
    if (x === undefined || x === null) diag(1, 'splice-undefined', `#… is ${x}: nothing rendered`);
    return one(x);
  };
  std.plain = plain;
  const wrapUseExports = (ex) => {
    const out = Object.create(null);
    if (ex && typeof ex === 'object') {
      for (const k of Object.keys(ex)) if (isSafeKey(k)) out[k] = ex[k];
    }
    Object.defineProperty(out, CONTENT, { value: () => [] });
    return Object.freeze(out);
  };
  std.use = Object.defineProperty(async (spec, opts) => {
    const at = { s: here.s, e: here.e };
    if (!host.use) {
      ob.diag(1, 'use-module', `#use(${JSON.stringify(String(spec))}): this host loads no modules`, at.s, at.e);
      return wrapUseExports(null);
    }
    try {
      return wrapUseExports(await host.use(spec, opts));
    } catch (e) {
      if (e?.code !== 'use-cycle') {
        const isSafeErr = e?.code === 'unsafe-script';
        ob.diag(isSafeErr ? 2 : 1, isSafeErr ? 'unsafe-script' : 'use-module',
                `#use(${JSON.stringify(String(spec))}): ${e?.message ?? e}`, at.s, at.e);
      }
      return wrapUseExports(null);
    }
  }, 'name', { value: 'use' });
  std.template = Object.defineProperty(async (spec, opts) => {
    const at = { s: here.s, e: here.e };
    if (!host.template) {
      ob.diag(1, 'template-host', `#template(${JSON.stringify(String(spec))}): templates are unavailable`, at.s, at.e);
      return [];
    }
    return (await host.template(spec, opts)) ?? [];
  }, 'name', { value: 'template' });

  std.m = (strings, ...vals) => {
    const raw = strings?.raw ?? strings;
    if (!Array.isArray(raw)) throw new TypeError('m is a template tag (m`…`); m.parse(src) parses a string');
    let text = raw[0];
    for (let i = 1; i < raw.length; i++) {
      // Spec 01 §3.2: `;` is literal text in v2; `#(__mK)` only needs a separator before `[` (which would attach as a content arg).
      const sep = raw[i].startsWith('[') ? '%----%' : '';
      text += `#(__m${i - 1})${sep}${raw[i]}`;
    }
    return host.fragments([text], { vals })[0];
  };
  std.m.parse = (src, o = {}) =>
    host.fragments([String(src)], { scope: o.scope, bases: o.offset !== undefined ? [o.offset] : undefined })[0];
  std.m.parseMany = (srcs, o = {}) =>
    host.fragments([...srcs].map(String), { scope: o.scope, bases: o.offsets });

  const mathNode = (kids, o = {}) => {
    const attrs = {};
    if (o.display) attrs.display = true;
    if (o.label !== undefined && o.label !== null) attrs.label = String(o.label);
    return ob.makeNode(KIND.math, attrs, kids);
  };
  const mathsrc = (src) => ob.makeNode(KIND.mathsrc, { src: String(src) }, []);
  const mathNum = (n) => {
    const t = String(n), e = t.indexOf('e');
    return mathNode([mathsrc(e < 0 ? t : `${t.slice(0, e)} times 10^(${t.slice(e + 1).replace(/^\+/, '')})`)]);
  };
  std.mathHole = (x) => {
    if (typeof x === 'number') {
      if (!Number.isFinite(x)) throw new RangeError(`a formula's number is not finite: ${x}`);
      return mathNum(x);
    }
    if (typeof x === 'bigint') return mathNum(x);
    if (typeof x === 'string') return ob.makeText(x);
    return x;
  };
  const holeKids = (x) => {
    const v = std.mathHole(x);
    if (v === undefined || v === null) return [];
    const xs = toContent(v);
    return xs.length <= 1 ? xs : [ob.makeNode(KIND.seq, {}, xs)];
  };
  const mathName = /^(?:std\.)?[A-Za-z]+(?:\.[A-Za-z]+)*$/;
  std.math = Object.assign((first, ...rest) => {
    if (first && Array.isArray(first.raw)) {
      const kids = [];
      first.raw.forEach((part, i) => {
        if (part) kids.push(mathsrc(part));
        if (i < rest.length) kids.push(...holeKids(rest[i]));
      });
      return mathNode(kids);
    }
    if (typeof first === 'string') return mathNode([mathsrc(first)], isPlainObject(rest[0]) ? rest[0] : {});
    throw new TypeError('math`…` or math(source, {display, label})');
  }, {
    sym: (x) => {
      const t = String(x);
      if (!mathName.test(t) && [...t].length !== 1) throw new TypeError(`math.sym: a symbol name or one character, not ${t}`);
      return mathNode([mathsrc(t)]);
    },
    equations: (rows) => {
      if (!Array.isArray(rows)) throw new TypeError('math.equations([rows]): an array of rows');
      return ob.makeNode(KIND.equations, {}, rows.map((r) => {
        if (typeof r === 'string') return mathNode([mathsrc(r)], { display: true });
        if (isPlainObject(r) && typeof r.src === 'string') return mathNode([mathsrc(r.src)], { display: true, label: r.label });
        return r;
      }));
    },
    call: (name, ...args) => {
      if (typeof name !== 'string' || !mathName.test(name)) throw new TypeError(`math.call: a function name, not ${name}`);
      const kids = [mathsrc(`${name}(`)];
      args.forEach((a, i) => {
        if (i) kids.push(mathsrc(', '));
        kids.push(...holeKids(a));
      });
      kids.push(mathsrc(')'));
      return mathNode(kids);
    },
  });

  std.style.where = (sel, patch, ...kids) =>
    ob.makeNode(KIND.styled, ruleAttrs(sel, patch, styleKeyDiag('style.where')), kidsOf(kids));

  // Declarative vector graphics (docs/v2/graphic-design.md):
  //   graphic({ w, h, scale?, alt?, label? }, (g) => { ... })
  std.graphic = base.graphic = Object.defineProperty((opts = {}, fn) => {
    if (typeof opts === 'function') { fn = opts; opts = {}; }
    if (!isPlainObject(opts)) throw new TypeError('graphic(opts, fn): opts must be an object');
    const w = Number.isFinite(opts.w) && opts.w >= 1 ? opts.w : 320;
    const h = Number.isFinite(opts.h) && opts.h >= 1 ? opts.h : 180;
    const kids = [];
    const copyStyle = (dst, o) => {
      if (!isPlainObject(o)) return dst;
      for (const k of ['id', 'stroke', 'fill', 'strokeWidth', 'dash', 'opacity', 'arrowStart', 'arrowEnd'])
        if (o[k] !== undefined) dst[k] = o[k];
      return dst;
    };
    const makeBuilder = (target) => {
      const g = {
        line(x1, y1, x2, y2, o) {
          target.push(copyStyle({ t: 'line', x1: +x1, y1: +y1, x2: +x2, y2: +y2 }, o));
          return g;
        },
        arrow(x1, y1, x2, y2, o) {
          return g.line(x1, y1, x2, y2, { arrowEnd: 'arrow', ...(isPlainObject(o) ? o : {}) });
        },
        rect(x, y, rw, rh, o) {
          const p = copyStyle({ t: 'rect', x: +x, y: +y, w: +rw, h: +rh }, o);
          if (isPlainObject(o)) {
            if (o.rx !== undefined) p.rx = +o.rx;
            if (o.ry !== undefined) p.ry = +o.ry;
          }
          target.push(p);
          return g;
        },
        circle(cx, cy, r, o) {
          target.push(copyStyle({ t: 'circle', cx: +cx, cy: +cy, r: +r }, o));
          return g;
        },
        ellipse(cx, cy, rx, ry, o) {
          target.push(copyStyle({ t: 'ellipse', cx: +cx, cy: +cy, rx: +rx, ry: +ry }, o));
          return g;
        },
        polyline(points, o) {
          const pts = Array.isArray(points) ? points.map((pt) => (Array.isArray(pt) ? [+pt[0], +pt[1]] : [+pt.x, +pt.y])) : [];
          target.push(copyStyle({ t: 'polyline', points: pts }, o));
          return g;
        },
        polygon(points, o) {
          const pts = Array.isArray(points) ? points.map((pt) => (Array.isArray(pt) ? [+pt[0], +pt[1]] : [+pt.x, +pt.y])) : [];
          target.push(copyStyle({ t: 'polygon', points: pts }, o));
          return g;
        },
        path(d, o) {
          target.push(copyStyle({ t: 'path', d: String(d ?? '') }, o));
          return g;
        },
        group(go, subFn) {
          if (typeof go === 'function') { subFn = go; go = {}; }
          const subKids = [];
          const p = copyStyle({ t: 'group', kids: subKids }, go);
          if (isPlainObject(go)) {
            for (const k of ['translate', 'rotate', 'scale', 'clip'])
              if (go[k] !== undefined) p[k] = go[k];
          }
          if (typeof subFn === 'function') subFn(makeBuilder(subKids));
          target.push(p);
          return g;
        },
        label(x, y, content, o) {
          const lo = isPlainObject(o) ? o : {};
          const sz = Number.isFinite(lo.size) ? Math.min(4, Math.max(0.25, +lo.size)) : 0.85;
          const idx = kids.length;
          kids.push(ob.makeNode(KIND.styled, { size: `${sz}em` }, toContent(content)));
          const p = { t: 'label', idx, x: +x, y: +y, size: sz };
          if (lo.id !== undefined) p.id = lo.id;
          if (lo.anchor !== undefined) p.anchor = String(lo.anchor);
          if (lo.offset !== undefined) {
            p.offset = Array.isArray(lo.offset) ? [+lo.offset[0], +lo.offset[1]] : [+lo.offset.dx || 0, +lo.offset.dy || 0];
          }
          if (lo.rotate !== undefined) p.rotate = +lo.rotate;
          if (lo.maxWidth !== undefined) p.maxWidth = +lo.maxWidth;
          if (lo.color !== undefined) p.color = String(lo.color);
          if (lo.bg !== undefined) p.bg = String(lo.bg);
          if (isPlainObject(lo.box)) p.box = lo.box;
          target.push(p);
          return g;
        },
        use(helper, ...args) {
          if (typeof helper === 'function') helper(g, ...args);
          return g;
        },
      };
      return g;
    };
    const prims = [];
    if (typeof fn === 'function') fn(makeBuilder(prims));
    else if (Array.isArray(opts.prims)) prims.push(...opts.prims);
    const attrs = { w, h, spec: JSON.stringify({ w, h, prims }) };
    if (opts.scale !== undefined) attrs.scale = +opts.scale;
    if (opts.alt !== undefined) attrs.alt = String(opts.alt);
    if (opts.label !== undefined && opts.label !== null) attrs.label = String(opts.label);
    return ob.makeNode(KIND.graphic, attrs, kids);
  }, 'name', { value: 'graphic' });

  const declareRow = (type, name, row, templates) => {
    ob.uses(10);
    ob.decl(DECLS[type].id, here.s, here.e, name, { row: JSON.stringify(row) }, templates);
  };
  const templater = (templates) => (v) => {
    const kids = kidsOf([v]);
    templates.push(kids.length === 1 ? kids[0] : ob.makeNode(KIND.seq, {}, kids));
    return { $t: templates.length - 1 };
  };

  const elementCtor = (name) => Object.defineProperty((...args) => {
    const o = isPlainObject(args[0]) ? args.shift() : {};
    const node = elementGroup(name, o, kidsBody(kidsOf(args)).blocks());
    return isPlainObject(o?.style) ? withOwnStyle(node, o.style, name) : node;
  }, 'name', { value: name });

  const missingNext = (name) => () => { throw new TypeError(`${name} has no previous definition to delegate to`); };
  const declName = (who, name) => {
    if (typeof name !== 'string' || !/^[A-Za-z]+(?:\.[A-Za-z]+)*$/.test(name))
      throw new TypeError(`$.math.${who}: a name is letters, or dotted words of letters`);
  };
  const mathApi = Object.freeze({
    symbol(name, spec = {}) {
      declName('symbol', name);
      if (!isPlainObject(spec) || typeof spec.char !== 'string') throw new TypeError('$.math.symbol(name, {char, class, claimCp})');
      const ext = { char: spec.char };
      if (spec.class !== undefined) ext.class = String(spec.class);
      if (spec.claimCp) ext['claim-cp'] = true;
      ob.decl(DECLS['math.symbol'].id, here.s, here.e, name, ext, []);
    },
    op(name, spec = {}) {
      declName('op', name);
      const ext = {};
      if (isPlainObject(spec) && spec.limits !== undefined) ext.limits = String(spec.limits);
      ob.decl(DECLS['math.op'].id, here.s, here.e, name, ext, []);
    },
    fn(name, params, body, spec = {}) {
      declName('fn', name);
      if (!Array.isArray(params) || params.some((p) => typeof p !== 'string'))
        throw new TypeError('$.math.fn(name, [params], body): params are names');
      if (typeof body === 'function') throw new TypeError('$.math.fn: a body is data — a source string —, not a function');
      if (typeof body !== 'string') throw new TypeError('$.math.fn(name, [params], body): body is a source string');
      const ext = { params: params.join(','), body };
      if (isPlainObject(spec) && spec.bare !== undefined) ext.bare = String(spec.bare);
      ob.decl(DECLS['math.fn'].id, here.s, here.e, name, ext, []);
    },
  });

  const api = {
    math: mathApi,
    ctor(name, factory) {
      if (typeof name !== 'string' || !isSafeKey(name) || typeof factory !== 'function')
        throw new TypeError('$.ctor(name, next => (call, ctx) => content)');
      const prev = registry.get('ctor', name);
      registry.define('ctor', name, (next) => factory(next ?? missingNext(name)),
                      { spec: prev?.spec ?? USER_SPEC, user: true });
      return (std[name] ??= trampoline(name));
    },
    region(name, fn) {
      if (typeof name !== 'string' || !isSafeKey(name) || typeof fn !== 'function')
        throw new TypeError('$.region(name, (body, ctx) => content)');
      const prev = registry.get('ctor', name);
      registry.define('ctor', name, (next) => (c, ctx) => fn(c.body, {
        ...ctx,
        next: (body = c.body, o = {}) => {
          const nc = { ...c, body, options: o.args ?? c.options };
          return next ? next(nc, { ...ctx, args: nc.options ?? {} })
            : elementGroup(name, nc.options, body.blocks());
        },
      }), { spec: prev?.spec?.body ? prev.spec : BODY_SPEC, user: true });
      return (std[name] ??= trampoline(name));
    },
    fence(tag, fn, opts = {}) {
      if (typeof tag !== 'string' || typeof fn !== 'function')
        throw new TypeError('$.fence(tag, (body, ctx) => content)');
      if (host.safe && !host.allowSafeMacroRegister?.()) {
        throw new Error('$.fence/$.macro cannot be registered by untrusted documents in trust: "safe" mode');
      }
      registry.define('fence', tag, (next) => (body, ctx) => fn(body, {
        ...ctx,
        next: (b = body) => (next ? next(b, ctx) : std.codeblock(tag, b, ctx.args)),
      }), { user: true, safe: Boolean(opts.safe || host.allowSafeMacroRegister?.()) });
    },
    macro(tag, fn, opts = {}) {
      return api.fence(tag, fn, opts);
    },
    format(name, fn) {
      registry.define('format', name, () => fn, { user: true });
    },
    doc(spec = {}) {
      if (!isPlainObject(spec)) throw new TypeError('$.doc({lang, dir})');
      const ext = {};
      for (const [k, v] of Object.entries(spec)) {
        if (!isSafeKey(k)) continue;
        if (k === 'lang') {
          if (typeof v !== 'string' || !validDomain('lang', v)) throw new TypeError(`$.doc: lang is a BCP-47 tag, not ${v}`);
          ext.lang = v;
        } else if (k === 'dir') {
          if (v !== 'ltr' && v !== 'rtl' && v !== 'auto') throw new TypeError(`$.doc: dir is ltr|rtl|auto, not ${v}`);
          ext.dir = v;
        } else {
          diag(1, 'ctor-arg', `$.doc: unknown field ${k}`);
        }
      }
      ob.decl(DECLS.doc.id, here.s, here.e, 'doc', ext, []);
    },
    locale(tag, spec = {}) {
      if (typeof tag !== 'string' || !validDomain('lang', tag)) throw new TypeError('$.locale(tag, {terms}): tag is a BCP-47 tag');
      if (!isPlainObject(spec)) throw new TypeError('$.locale(tag, {terms})');
      const ext = {};
      for (const [k, v] of Object.entries(spec)) {
        if (!isSafeKey(k)) continue;
        if (k !== 'terms') { diag(1, 'ctor-arg', `$.locale: unknown field ${k}`); continue; }
        if (!isPlainObject(v) || Object.values(v).some((x) => typeof x !== 'string'))
          throw new TypeError('$.locale: terms is an object of words');
        ext.terms = JSON.stringify(v);
      }
      ob.decl(DECLS.locale.id, here.s, here.e, tag, ext, []);
    },
    declare(type, name, data = {}, ...templates) {
      const d = typeof type === 'string' && isSafeKey(type) && Object.hasOwn(DECLS, type) ? DECLS[type] : null;
      if (!d) throw new TypeError(`$.declare: unknown declaration type ${type}`);
      if (typeof name !== 'string' || !name) throw new TypeError('$.declare: a name is required');
      const ext = parseExt('$.declare', data);
      if (!ext) throw new TypeError('$.declare: data is an object of names to values');
      for (const [n, x] of Object.entries(data)) {
        if (!isSafeKey(n) || !validDomain('extname', n)) throw new TypeError(`$.declare: data name ${n} is not [a-z][a-z0-9-]*`);
        if (!isScalar(x)) throw new TypeError(`$.declare: data ${n} is not a scalar`);
      }
      ob.decl(d.id, here.s, here.e, name, ext, kidsOf(templates));
    },
    element(name, spec = {}) {
      const templates = [];
      const { row, counters } = elementRow(name, spec, { tpl: templater(templates), diag });
      for (const [cn, c] of counters) declareRow('counter', cn, c, []);
      declareRow('element', name, row, templates);
      return elementCtor(name);
    },
    counter(name, spec = {}) {
      declareRow('counter', name, counterRow(name, spec, '$.counter', diag), []);
    },
    counterSystem(name, spec = {}) {
      if (typeof name !== 'string' || !validDomain('ident', name))
        throw new TypeError('$.counter.system(name, spec): a name [A-Za-z_][A-Za-z0-9_-]*');
      if (!isPlainObject(spec)) throw new TypeError('$.counter.system(name, spec): spec is an object');
      const symbols = spec.symbols;
      if (!Array.isArray(symbols) || !symbols.length || !symbols.every((x) => typeof x === 'string'))
        throw new TypeError('$.counter.system: symbols is a list of strings');
      const row = { symbols: [...symbols] };
      if (spec.mode !== undefined) {
        if (!['numeric', 'alphabetic', 'cyclic', 'fixed', 'additive'].includes(spec.mode))
          throw new TypeError('$.counter.system: mode is numeric, alphabetic, cyclic, fixed or additive');
        row.mode = spec.mode;
      }
      if (spec.mode === 'additive') {
        const w = spec.weights;
        if (!Array.isArray(w) || w.length !== symbols.length || !w.every((x) => Number.isInteger(x) && x > 0))
          throw new TypeError('$.counter.system: additive weights are positive integers, one per symbol');
        row.weights = [...w];
      }
      declareRow('counter-system', name, row, []);
    },
    collector(name, spec = {}) {
      const templates = [];
      const { row } = collectorRow(name, spec, { tpl: templater(templates), diag });
      declareRow('collector', name, row, templates);
      const ctor = Object.defineProperty((o = {}) => ob.makeNode(KIND.collect,
        { what: name, cited: isPlainObject(o) ? o.cited : undefined }, []), 'name', { value: name });
      ctor[NULLARY] = true;
      return ctor;
    },
    labelsImport(src) {
      if (!host.input) {
        diag(1, 'labels-import', `$.labels.import(${JSON.stringify(String(src))}): this host takes no inputs; nothing imported`);
        return Promise.resolve();
      }
      const at = { s: here.s, e: here.e };
      const p = host.input('labels', src).then(() => undefined, (e) => {
        ob.diag(1, 'labels-import', `$.labels.import(${JSON.stringify(String(src))}): ${e?.message ?? e}`, at.s, at.e);
      });
      host.wait?.(p);
      return p;
    },
    formatOf(name) {
      return registry.get('format', name)?.fn;
    },
    load(src, o = {}) {
      return host.load(src, o);
    },
    font(spec) {
      if (Array.isArray(spec)) {
        for (const item of spec) api.font(item);
        return;
      }
      if (!isPlainObject(spec) || typeof spec.family !== 'string' || !spec.family.trim()) {
        throw new TypeError('$.font({family, src, weight?, style?, role?, metricsUrl?})');
      }
      ob.font(spec, here.s, here.e);
    },
    token(name, value) {
      const k = String(name ?? '');
      const v = String(value ?? '').trim();
      if (!validCssTokenName(k)) {
        diag(1, 'token-invalid', `$.token: invalid token name '${k}' (must match --tsr-[a-z0-9-]+)`);
        return;
      }
      if (!validCssTokenValue(v)) {
        diag(1, 'token-invalid', `$.token: unsafe CSS token value for '${k}'`);
        return;
      }
      ob.token(host.tier?.() ?? 1, k, v, here.s, here.e);
    },
    settings(patch) {
      if (!isPlainObject(patch)) throw new TypeError('$.settings(patch): expected a plain object');
      ob.setting(host.tier?.() ?? 1, patch, here.s, here.e);
    },
    manifest() {
      return {
        ctors: registry.names('ctor').map((n) => {
          const e = registry.get('ctor', n);
          return describe(n, e.spec, e.user);
        }),
        fences: registry.names('fence'),
      };
    },
  };

  return { std, base, call, region, fence, toContent, one, kidsOf, plain, api };
}
