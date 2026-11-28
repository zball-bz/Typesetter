// Pure stateless constructor helpers, schema specs, and canonical row builders
// (decoupled from any mutable OpBuf/execution instance so they can be unit
// tested and shared cleanly).
import { KIND, SCHEMA, DECLS, ARGK, SLOTS } from './ops.gen.mjs';
import { CTOR_SPECS } from './ctors.gen.mjs';
import { isNode, EMPTY_ARGS } from './opbuf.mjs';
import { STYLE_KEYS, STYLE_SUGAR, STYLE_FLAGS, validDomain } from './props.gen.mjs';

export const NULLARY = Symbol.for('tsm.nullary');
export const CONTENT = Symbol.for('tsm.content');
export const BODY = Symbol('tsm.body');

export const isSafeKey = (k) => k !== '__proto__' && k !== 'prototype' && k !== 'constructor';

const STYLE_GROUPS = new Set(Object.keys(STYLE_KEYS).filter((k) => k.includes('.')).map((k) => k.split('.')[0]));
const STYLE_ATTR_BY_NAME = Object.freeze(Object.assign(Object.create(null),
  Object.fromEntries(Object.values(STYLE_KEYS).filter((a) => !a.startsWith('match')).map((a) => [a, a]))));
const STYLED_ORDER = Object.keys(SCHEMA.styled.attrs);

const ALIGN = Object.freeze(Object.assign(Object.create(null), {
  l: 'l', c: 'c', r: 'r', left: 'l', center: 'c', right: 'r', start: 'l', end: 'r',
}));
const TRACK_KW = Object.freeze(Object.assign(Object.create(null), {
  'min-content': 'min', 'max-content': 'max',
}));

export const styleAttrs = (p, unknown) => {
  const out = Object.create(null);
  const put = (attr, v, key) => {
    const dom = SCHEMA.styled.attrs[attr] ?? '';
    const flags = Object.hasOwn(STYLE_FLAGS, attr) ? STYLE_FLAGS[attr] : null;
    if (flags) {
      for (const nm of Array.isArray(v) ? v : [v]) {
        const s = String(nm);
        const f = Object.hasOwn(flags, s) ? flags[s] : 0;
        if (f) out[attr] = (out[attr] ?? 0) | f;
        else unknown?.(`${key}: ${nm}`);
      }
    } else if ((attr === 'size' || dom === 'len' || dom === 'gap') && typeof v === 'number') out[attr] = `${v}em`;
    else if (dom === 'names' && Array.isArray(v)) out[attr] = v.map(String).join(' ');
    else if (dom.startsWith('enum:') && typeof v === 'boolean') out[attr] = String(v);
    else out[attr] = v;
  };
  for (const [k, v] of Object.entries(p ?? {})) {
    if (!isSafeKey(k) || v === undefined || v === null) continue;
    if (STYLE_GROUPS.has(k) && typeof v === 'object' && !Array.isArray(v)) {
      for (const [k2, v2] of Object.entries(v)) {
        if (!isSafeKey(k2)) continue;
        const full = `${k}.${k2}`;
        const a = Object.hasOwn(STYLE_KEYS, full) ? STYLE_KEYS[full] : undefined;
        if (a && v2 !== undefined && v2 !== null) put(a, v2, full);
        else if (!a) unknown?.(full);
      }
    } else if (Object.hasOwn(STYLE_KEYS, k)) {
      put(STYLE_KEYS[k], v, k);
    } else if (Object.hasOwn(STYLE_ATTR_BY_NAME, k)) {
      put(STYLE_ATTR_BY_NAME[k], v, k);
    } else if (Object.hasOwn(STYLE_SUGAR, k)) {
      const [a, val] = STYLE_SUGAR[k];
      if (v) {
        const flags = Object.hasOwn(STYLE_FLAGS, a) ? STYLE_FLAGS[a] : null;
        put(a, flags ? Object.keys(flags).find((n) => flags[n] === val) : val, k);
      } else if (a === 'weight') {
        out.weight = 400;
      }
    } else {
      unknown?.(k);
    }
  }
  const ordered = Object.create(null);
  for (const a of STYLED_ORDER) if (Object.hasOwn(out, a)) ordered[a] = out[a];
  return ordered;
};

export const isStyleKey = (k) =>
  isSafeKey(k) && (Object.hasOwn(STYLE_KEYS, k) || Object.hasOwn(STYLE_ATTR_BY_NAME, k) ||
                   Object.hasOwn(STYLE_SUGAR, k) || STYLE_GROUPS.has(k));

const kindName = (k) => {
  const v = String(k);
  if (!isSafeKey(v) || !Object.hasOwn(KIND, v)) {
    throw new TypeError(`a selector's kind '${v}' is no node kind (para, heading, code, list, …; *strong* is styled {weight: 700})`);
  }
  return v;
};

export const matchAttrs = (sel) => {
  if (typeof sel === 'string') return Object.assign(Object.create(null), { matchKind: kindName(sel) });
  if (sel === null || typeof sel !== 'object' || Array.isArray(sel)) {
    throw new TypeError('a selector is a kind name or {kind, role, class, lang, depth, …attributes}');
  }
  const out = Object.create(null), where = [];
  const codeLang = sel.kind === 'codeblock';
  for (const [k, v] of Object.entries(sel)) {
    if (!isSafeKey(k) || v === undefined || v === null) continue;
    if (k === 'kind') out.matchKind = kindName(v);
    else if (k === 'role') out.matchRole = String(v);
    else if (k === 'class') out.matchClass = String(v);
    else if ((k === 'lang' && !codeLang) || k === 'textLang') out.matchLang = String(v);
    else if (k === 'depth') out.matchDepth = Number(v);
    else where.push(`${k}=${v}`);
  }
  if (where.length) out.matchWhere = where.join(';');
  if (!Object.keys(out).length) throw new TypeError('a selector selects something: {kind, role, class, …}');
  return out;
};

export const ruleAttrs = (sel, patch, unknown) => {
  const all = Object.assign(Object.create(null), matchAttrs(sel), styleAttrs(patch, unknown));
  const ordered = Object.create(null);
  for (const a of STYLED_ORDER) if (Object.hasOwn(all, a)) ordered[a] = all[a];
  return ordered;
};

const typeOf = (dom) => {
  if (!dom) return null;
  const t = dom.split(':')[0];
  return t === 'int' || t === 'num' || t === 'flags' ? 'number'
    : t === 'bool' ? 'boolean'
    : t === 'str' ? 'str'
    : 'string';
};

const prepare = (spec) => Object.freeze({
  ...spec,
  params: spec.params.map((p) => Object.freeze({ ...p, t: typeOf(p.dom) })),
  body: spec.params.some((p) => p.k === 'body'),
  text: spec.params.some((p) => p.k === 'text'),
  order: spec.kind ? Object.keys(SCHEMA[spec.kind].attrs) : [],
});

export const SPECS = Object.freeze(Object.assign(Object.create(null),
  Object.fromEntries(Object.entries(CTOR_SPECS).map(([n, s]) => [n, prepare(s)]))));
export const USER_SPEC = prepare({ kind: null, params: [], options: 'raw', nullary: false, sealed: false });
export const BODY_SPEC = prepare({ kind: null, params: [{ k: 'body' }], options: 'raw', nullary: false, sealed: false });

export function describe(name, s, user) {
  return {
    name, kind: s.kind, params: s.params.map((p) => p.name ?? p.k),
    options: s.options === 'raw' ? 'raw' : [...s.options], body: s.body,
    nullary: s.nullary, sealed: s.sealed, user,
  };
}

export function staticManifest() {
  return Object.entries(SPECS).map(([name, s]) => describe(name, s, false));
}

export const SCHEMA_LEVEL = Object.freeze(Object.assign(Object.create(null),
  Object.fromEntries(Object.values(SCHEMA).map((k) => [k.id, k.level]))));

export const isBody = (x) => x !== null && typeof x === 'object' && x[BODY] === true;
export const isPlainObject = (x) => {
  if (x === null || typeof x !== 'object' || Array.isArray(x) || isNode(x) || isBody(x)) return false;
  const proto = Object.getPrototypeOf(x);
  return proto === Object.prototype || proto === null;
};
export const isScalar = (v) => typeof v === 'string' || typeof v === 'number' || typeof v === 'boolean';

export const accepts = (p, a) => {
  switch (p.k) {
    case 'attr':
      if (a === null || a === undefined) return true;
      if (p.t === 'str') return typeof a === 'string' || typeof a === 'number';
      return typeof a === p.t;
    case 'projected': return typeof a === 'string' || typeof a === 'number' || isNode(a);
    case 'text': return typeof a === 'string' || typeof a === 'number';
    case 'lines': return typeof a === 'string' || Array.isArray(a);
    case 'body': return isBody(a);
  }
  return false;
};

const WIDE = /[\u1100-\u115F\u2E80-\u303E\u3041-\u33FF\u3400-\u4DBF\u4E00-\u9FFF\uA000-\uA4CF\uAC00-\uD7A3\uF900-\uFAFF\uFE30-\uFE4F\uFF00-\uFF60\uFFE0-\uFFE6]|[\u{20000}-\u{3FFFD}]/u;
export const softJoin = (s) => (s.includes('\n')
  ? s.replace(/(.?)\n(?=(.?))/gu, (_, a, b) => a + (WIDE.test(a) && WIDE.test(b) ? '' : ' '))
  : s);

export function formatEntryDefault(e, c) {
  const people = (e.author ?? e.editor ?? []).map((p) =>
    p.literal ?? [p.given, p.family].filter(Boolean).join(' '));
  const names = people.length <= 1 ? people.join('')
    : people.length === 2 ? people.join(' and ')
    : people.slice(0, -1).join(', ') + ', and ' + people.at(-1);
  const year = e.issued?.['date-parts']?.[0]?.[0] ?? e.issued?.raw ?? '';
  const parts = [];
  if (names) parts.push(c.text(names + '.'));
  if (e.title) parts.push(c.text(' '), c.em(c.text(e.title)), c.text('.'));
  if (e['container-title']) {
    let s = ' ' + e['container-title'];
    if (e.volume) s += ' ' + e.volume;
    if (e.issue) s += '(' + e.issue + ')';
    if (e.page) s += ', ' + e.page;
    parts.push(c.text(s + '.'));
  }
  const tail = [e.publisher, year].filter(Boolean).join(', ');
  if (tail) parts.push(c.text(' ' + tail + '.'));
  if (e.DOI) parts.push(c.text(' '), c.link('https://doi.org/' + e.DOI, c.text('doi:' + e.DOI)));
  else if (e.URL) parts.push(c.text(' '), c.link(e.URL, c.text(e.URL)));
  return parts;
}

export const ordered = (order, attrs) => {
  if (attrs === EMPTY_ARGS || order.length === 0) return EMPTY_ARGS;
  let out = null;
  for (let i = 0; i < order.length; i++) {
    const k = order[i];
    if (Object.hasOwn(attrs, k)) {
      const v = attrs[k];
      if (v !== undefined && v !== null) {
        if (out === null) out = Object.create(null);
        out[k] = v;
      }
    }
  }
  return out ?? EMPTY_ARGS;
};

export const byteAt = (s, i) => {
  let b = 0;
  for (let k = 0; k < i; k++) {
    const c = s.charCodeAt(k);
    if (c < 0x80) b += 1;
    else if (c < 0x800) b += 2;
    else if (c >= 0xd800 && c < 0xdc00) { b += 4; k++; }
    else b += 3;
  }
  return b;
};

export function parseExt(who, v, diag) {
  if (!isPlainObject(v)) {
    diag?.(1, 'ctor-arg', `${who}: ext takes an object of names to values`);
    return null;
  }
  const ext = Object.create(null);
  for (const [n, x] of Object.entries(v)) {
    if (!isSafeKey(n) || !validDomain('extname', n)) {
      diag?.(1, 'ctor-arg', `${who}: ext name ${n} is not [a-z][a-z0-9-]*`);
    } else if (!isScalar(x)) {
      if (x !== undefined && x !== null) diag?.(1, 'ctor-arg', `${who}: ext ${n} is not a scalar`);
    } else {
      ext[n] = x;
    }
  }
  return ext;
}

export const tableAttrs = (a, diag) => {
  if (!Array.isArray(a.cols)) return { ...a };
  const tracks = a.cols.map((c) => {
    const o = isPlainObject(c) ? c : { width: c };
    let w = o.width ?? 'auto';
    if (typeof w === 'number') w = `${w}fr`;
    const ws = String(w);
    w = Object.hasOwn(TRACK_KW, ws) ? TRACK_KW[ws] : ws;
    const alKey = o.align !== undefined ? String(o.align) : '';
    const al = o.align !== undefined && Object.hasOwn(ALIGN, alKey) ? ALIGN[alKey] : undefined;
    if (o.align !== undefined && !al) diag?.(1, 'ctor-arg', `table: a column's align is l, c or r (${o.align})`);
    return al ? `${w}:${al}` : w;
  });
  return { ...a, cols: tracks.length || 1, tracks: tracks.join(',') };
};

export const tableCells = (cols, lengths, diag) => {
  if (cols === undefined) return;
  lengths.forEach((n, i) => {
    if (n > cols) diag?.(1, 'table-cells', `table: row ${i + 1} has ${n} cells for ${cols} columns (the table widens)`);
  });
};

export function tableRows(items, { paraRows, toContent = (x) => (Array.isArray(x) ? x : [x]), isNode: checkNode = isNode, KIND: K = KIND } = {}) {
  const rows = [];
  for (const ch of items) {
    if (checkNode(ch) && ch.kind === K.para && paraRows) rows.push(...paraRows(ch));
    else if (rows.length) rows.at(-1).at(-1).push(...toContent(ch));
    else if (checkNode(ch) && ch.kind === K.error) rows.push([[ch]]);
  }
  return rows;
}

export function checkSpec(who, name, spec) {
  if (typeof name !== 'string' || !validDomain('ident', name)) {
    throw new TypeError(`${who}(name, spec): a name [A-Za-z_][A-Za-z0-9_-]*`);
  }
  if (!isPlainObject(spec)) throw new TypeError(`${who}(name, spec): spec is an object`);
}

export function supplementOf(v, who) {
  if (typeof v === 'string') return { text: v };
  if (isPlainObject(v) && Object.values(v).length && Object.values(v).every((x) => typeof x === 'string')) return { ...v };
  throw new TypeError(`${who}: a supplement is a string, {term}, {text} or {lang: text, …}`);
}

export function eventAttrs(counter, o, diag) {
  const who = 'counterUpdate';
  if (typeof counter !== 'string' || !validDomain('ident', counter)) {
    throw new TypeError(`${who}(name, {set, step, add, numbering, supplement}): a counter name`);
  }
  const a = { counter };
  for (const [k, v] of Object.entries(o)) {
    if (!isSafeKey(k) || v === undefined) continue;
    if (k === 'set') {
      const xs = Array.isArray(v) ? v : [v];
      if (!xs.length || !xs.every((x) => Number.isInteger(x) && Math.abs(x) < 1e9)) {
        throw new TypeError(`${who}: set takes an integer or a list of integers`);
      }
      a.set = xs.join('.');
    } else if (k === 'step') {
      const n = v === true ? 1 : v;
      if (!Number.isInteger(n) || n < 1 || n > 16) throw new TypeError(`${who}: step takes a level 1–16`);
      a.step = n;
    } else if (k === 'add') {
      if (!Number.isInteger(v)) throw new TypeError(`${who}: add takes an integer`);
      a.add = v;
    } else if (k === 'numbering') {
      if (typeof v !== 'string') throw new TypeError(`${who}: numbering takes a pattern`);
      a.numbering = v;
    } else if (k === 'supplement') {
      a.supplement = JSON.stringify(supplementOf(v, who));
    } else {
      diag?.(1, 'ctor-arg', `${who}: unknown option ${k}`);
    }
  }
  return a;
}

export function counterRow(name, spec, who = '$.counter', diag = null) {
  checkSpec(who, name, spec);
  const row = {};
  let within;
  for (const [k, v] of Object.entries(spec)) {
    if (!isSafeKey(k) || v === undefined) continue;
    switch (k) {
      case 'within':
        if (typeof v === 'string') within = { ...within, counter: v };
        else if (isPlainObject(v)) within = { ...within, ...v };
        else throw new TypeError(`${who}: within names a counter`);
        break;
      case 'depth': within = { ...within, depth: v }; break;
      case 'sep': within = { ...within, sep: String(v) }; break;
      case 'numbering':
        if (typeof v !== 'string') throw new TypeError(`${who}: numbering is a pattern ('1.1', 'A', '(i)', …)`);
        row.pattern = v;
        break;
      case 'start': row.start = Array.isArray(v) ? [...v] : [v]; break;
      case 'gap':
        if (v !== 'zero' && v !== 'one') throw new TypeError(`${who}: gap is 'zero' or 'one'`);
        row.gap = v;
        break;
      case 'levels': row.shape = 'by-level'; row.depth = v; break;
      case 'levelArg': row['level-arg'] = v; break;
      case 'keyed': row.keyed = !!v; break;
      case 'scope': row.scope = String(v); break;
      default: diag?.(1, 'ctor-arg', `${who}: unknown field ${k}`);
    }
  }
  if (within) {
    if (!within.counter) throw new TypeError(`${who}: depth and sep belong to within`);
    row.within = within;
  }
  return row;
}

const selectorOf = (x) => (typeof x === 'string' ? { node: x } : isPlainObject(x) ? { ...x } : (() => {
  throw new TypeError('$.element: a selector is a node kind or {node, role, inside, <attribute>: value}');
})());

const titleOf = (v) => {
  const t = Array.isArray(v) ? v[0] : v;
  if (t === 'text' || t === null) return t === null ? 'none' : 'text';
  if (isPlainObject(t) && typeof t.arg === 'string') {
    return Object.hasOwn(ARGK, t.arg) ? { arg: t.arg } : { ext: t.arg };
  }
  throw new TypeError("$.element: title is 'text' or {arg: name}");
};

export function elementRow(name, spec, { tpl = (v) => v, diag = null } = {}) {
  const who = '$.element';
  checkSpec(who, name, spec);
  const row = {};
  const counters = [];
  let pattern;
  for (const [k, v] of Object.entries(spec)) {
    if (!isSafeKey(k) || v === undefined) continue;
    switch (k) {
      case 'select': row.select = (Array.isArray(v) ? v : [v]).map(selectorOf); break;
      case 'like': case 'outline': case 'table': case 'box': case 'html': case 'labels': row[k] = v; break;
      case 'rowKey': row['row-key'] = v; break;
      case 'counter':
        if (typeof v === 'string') row.counter = v;
        else if (isPlainObject(v)) {
          const { name: cn = name, ...c } = v;
          counters.push([cn, counterRow(cn, c, who, diag)]);
          row.counter = cn;
        } else throw new TypeError(`${who}: counter is a name or {name, within, …}`);
        break;
      case 'numbering':
        if (v === false || v === null || v === 'never') row.numbering = 'never';
        else if (v === true || v === 'always') row.numbering = 'always';
        else if (v === 'labelled') row.numbering = 'labelled';
        else if (typeof v === 'string') pattern = v;
        else throw new TypeError(`${who}: numbering is 'always', 'labelled', false or a pattern`);
        break;
      case 'supplement': row.supplement = supplementOf(v, who); break;
      case 'title': row.title = titleOf(v); break;
      case 'sites':
        row.sites = (Array.isArray(v) ? v : [v]).map((x) => {
          if (!isPlainObject(x)) throw new TypeError(`${who}: a site is {where, at, template}`);
          const { where = 'prepend', at, template, arg } = x;
          const [w, a] = String(where).split(':');
          const site = { where: w };
          if (at ?? a) site.at = at ?? a;
          if (arg !== undefined) site.arg = arg;
          site.template = tpl(template ?? []);
          return site;
        });
        break;
      case 'ref': row.ref = tpl(v); break;
      case 'forms':
        if (!isPlainObject(v)) throw new TypeError(`${who}: forms is {name: template}`);
        row.forms = Object.fromEntries(Object.entries(v).filter(([f]) => isSafeKey(f)).map(([f, t]) => [f, tpl(t)]));
        break;
      case 'alias': {
        if (!isPlainObject(v)) throw new TypeError(`${who}: alias is {prefix, body, ref}`);
        const { ref, ...a } = v;
        row.alias = ref === undefined ? a : { ...a, ref: tpl(ref) };
        break;
      }
      case 'flow': {
        if (!isPlainObject(v)) throw new TypeError(`${who}: flow is {name, placement, marker, markerAlias}`);
        const { marker, markerAlias, ...f } = v;
        if (marker !== undefined) f.marker = tpl(marker);
        if (markerAlias !== undefined) {
          const { ref, ...a } = markerAlias;
          f['marker-alias'] = ref === undefined ? a : { ...a, ref: tpl(ref) };
        }
        row.flow = f;
        break;
      }
      default: diag?.(1, 'ctor-arg', `${who}: unknown field ${k}`);
    }
  }
  if (!row.counter && !spec.like && (pattern !== undefined || row.numbering === 'always' || row.numbering === 'labelled')) {
    counters.push([name, {}]);
    row.counter = name;
  }
  if (pattern !== undefined) {
    if (!row.counter) throw new TypeError(`${who}: a numbering pattern belongs to a counter: $.counter(name, {numbering})`);
    const own = counters.find(([cn]) => cn === row.counter);
    if (own) own[1].pattern = pattern;
    else counters.push([row.counter, { pattern }]);
  }
  if (row.counter && !row.numbering && !spec.like) row.numbering = 'always';
  return { row, counters };
}

export function collectorRow(name, spec, { tpl = (v) => v, diag = null } = {}) {
  const who = '$.collector';
  checkSpec(who, name, spec);
  const row = {};
  for (const [k, v] of Object.entries(spec)) {
    if (!isSafeKey(k) || v === undefined) continue;
    switch (k) {
      case 'query': row.query = { ...row.query, ...v }; break;
      case 'select': row.query = { ...row.query, classes: v }; break;
      case 'table': case 'flow': case 'scope': case 'depth': row.query = { ...row.query, [k]: v }; break;
      case 'context': case 'rows': case 'like': row[k] = v; break;
      case 'wrap': case 'entry': case 'empty': case 'cite': case 'head': row[k] = tpl(v); break;
      default: diag?.(1, 'ctor-arg', `${who}: unknown field ${k}`);
    }
  }
  return { row };
}
