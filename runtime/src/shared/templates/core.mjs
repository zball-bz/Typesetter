// Shared template/package primitives (Spec 02): defineTemplate, definePackage,
// YAML-subset front matter parser, recursive pure-data validator for trust:'safe',
// settings normalization (page.size / CSS length conversion), and bounded LRU
// cache for compiled .tsm template programs.
import { KIND } from '../ops.gen.mjs';
import { PROGRAM_ABI } from '../lower.gen.mjs';
import { isNode } from '../opbuf.mjs';
import { BODY, isSafeKey, isPlainObject } from '../stdlib-pure.mjs';

export const TEMPLATE_BRAND = Symbol.for('tsm.templateDef');
export const PACKAGE_BRAND = Symbol.for('tsm.packageDef');
export const BODY_NODE = Symbol.for('tsm.templateBody');

const COMPILER_VERSION = 'v2-2b';
const MAX_PURE_DEPTH = 32;
const TEMPLATE_CACHE_LIMIT = 64;

export function defineTemplate(def) {
  if (!isPlainObject(def) || typeof def.name !== 'string' || !def.name.trim()) {
    throw new TypeError('defineTemplate: expected { name, setup?, layout?, ... }');
  }
  if (def.setup !== undefined && typeof def.setup !== 'function') {
    throw new TypeError('defineTemplate: setup must be a function');
  }
  if (def.layout !== undefined && typeof def.layout !== 'function') {
    throw new TypeError('defineTemplate: layout must be a function');
  }
  return Object.freeze({
    [TEMPLATE_BRAND]: true,
    kind: 'template',
    name: def.name,
    defaults: isPlainObject(def.defaults) ? Object.freeze({ ...def.defaults }) : Object.freeze({}),
    settings: def.settings,
    fonts: def.fonts,
    tokens: def.tokens,
    setup: def.setup,
    layout: def.layout,
  });
}

export function definePackage(def) {
  if (!isPlainObject(def) || typeof def.name !== 'string' || !def.name.trim()) {
    throw new TypeError('definePackage: expected { name, setup?, exports?, ... }');
  }
  if (def.setup !== undefined && typeof def.setup !== 'function') {
    throw new TypeError('definePackage: setup must be a function');
  }
  return Object.freeze({
    [PACKAGE_BRAND]: true,
    kind: 'package',
    name: def.name,
    defaults: isPlainObject(def.defaults) ? Object.freeze({ ...def.defaults }) : Object.freeze({}),
    settings: def.settings,
    fonts: def.fonts,
    tokens: def.tokens,
    setup: def.setup,
    exports: isPlainObject(def.exports) ? def.exports : Object.create(null),
  });
}

export const isTemplateDef = (x) =>
  x !== null && typeof x === 'object' && x[TEMPLATE_BRAND] === true;
export const isPackageDef = (x) =>
  x !== null && typeof x === 'object' && x[PACKAGE_BRAND] === true;

// Deep-freeze plain data without exposing Object.prototype
function freezeData(v) {
  if (Array.isArray(v)) {
    for (let i = 0; i < v.length; i++) v[i] = freezeData(v[i]);
    return Object.freeze(v);
  }
  if (v !== null && typeof v === 'object') {
    const out = Object.create(null);
    for (const [k, val] of Object.entries(v)) {
      if (isSafeKey(k)) out[k] = freezeData(val);
    }
    return Object.freeze(out);
  }
  return v;
}

function unescapeQuoted(s, quote) {
  if (quote === "'") return s.replace(/''/g, "'");
  return s.replace(/\\(["\\ntr])/g, (_, ch) =>
    ch === 'n' ? '\n' : ch === 't' ? '\t' : ch === 'r' ? '\r' : ch);
}

function splitInlineItems(inner) {
  const parts = [];
  let cur = '', quote = null, depth = 0;
  for (let i = 0; i < inner.length; i++) {
    const c = inner[i];
    if (quote) {
      cur += c;
      if (c === quote && (quote === "'" || inner[i - 1] !== '\\')) quote = null;
      continue;
    }
    if (c === '"' || c === "'") { quote = c; cur += c; continue; }
    if (c === '[' || c === '{') { depth++; cur += c; continue; }
    if (c === ']' || c === '}') { depth = Math.max(0, depth - 1); cur += c; continue; }
    if (c === ',' && depth === 0) {
      parts.push(cur.trim());
      cur = '';
      continue;
    }
    cur += c;
  }
  if (cur.trim() !== '') parts.push(cur.trim());
  return parts;
}

function stripYamlComment(raw) {
  let quote = null;
  for (let i = 0; i < raw.length; i++) {
    const c = raw[i];
    if (quote) {
      if (c === quote && (quote === "'" || raw[i - 1] !== '\\')) quote = null;
      continue;
    }
    if (c === '"' || c === "'") { quote = c; continue; }
    if (c === '#' && (i === 0 || raw[i - 1] === ' ' || raw[i - 1] === '\t')) {
      return raw.slice(0, i).trimEnd();
    }
  }
  return raw.trimEnd();
}

function parseScalar(raw) {
  const s = stripYamlComment(raw.trim());
  if (s === '' || s === 'null' || s === '~') return null;
  if (s === 'true') return true;
  if (s === 'false') return false;
  if ((s.startsWith('"') && s.endsWith('"') && s.length >= 2) ||
      (s.startsWith("'") && s.endsWith("'") && s.length >= 2)) {
    return unescapeQuoted(s.slice(1, -1), s[0]);
  }
  if (s.startsWith('[') && s.endsWith(']')) {
    const inner = s.slice(1, -1).trim();
    return inner ? splitInlineItems(inner).map((item) => parseScalar(item)) : [];
  }
  if (/^[+-]?(?:\d+\.?\d*|\.\d+)(?:[eE][+-]?\d+)?$/.test(s)) {
    const n = Number(s);
    if (Number.isFinite(n)) return n;
  }
  return s;
}

// Parse a YAML-subset front matter block into a frozen null-proto tree.
export function parseFrontMatter(text) {
  if (typeof text !== 'string' || !text.trim()) return Object.freeze(Object.create(null));
  const rawLines = text.replace(/\r\n?/g, '\n').split('\n');
  let lines = rawLines;
  if (lines.length >= 2 && lines[0].trim() === '---') {
    const end = lines.findIndex((l, idx) => idx > 0 && (l.trim() === '---' || l.trim() === '...'));
    lines = end > 0 ? lines.slice(1, end) : lines.slice(1);
  }
  const tokens = [];
  for (const line of lines) {
    const clean = stripYamlComment(line);
    if (!clean.trim()) continue;
    let indent = 0;
    while (indent < clean.length && clean[indent] === ' ') indent++;
    tokens.push({ indent, text: clean.slice(indent) });
  }
  let idx = 0;
  function parseBlock(minIndent, depth = 0) {
    if (idx >= tokens.length) return Object.create(null);
    if (depth >= MAX_PURE_DEPTH) {
      while (idx < tokens.length && tokens[idx].indent >= minIndent) idx++;
      return Object.create(null);
    }
    if (tokens[idx].text.startsWith('- ') || tokens[idx].text === '-') {
      const arr = [];
      const base = tokens[idx].indent;
      while (idx < tokens.length && tokens[idx].indent === base &&
             (tokens[idx].text.startsWith('- ') || tokens[idx].text === '-')) {
        const rest = tokens[idx].text.slice(1).trim();
        idx++;
        if (rest) {
          const ci = rest.indexOf(':');
          if (ci > 0 && (ci + 1 === rest.length || rest[ci + 1] === ' ')) {
            const obj = Object.create(null);
            const k = rest.slice(0, ci).trim();
            const vStr = rest.slice(ci + 1).trim();
            if (isSafeKey(k)) obj[k] = vStr ? parseScalar(vStr) : (idx < tokens.length && tokens[idx].indent > base ? parseBlock(base + 1, depth + 1) : null);
            while (idx < tokens.length && tokens[idx].indent > base && !tokens[idx].text.startsWith('- ')) {
              const prevIdx = idx;
              const sub = parseBlock(tokens[idx].indent, depth + 1);
              if (idx === prevIdx) break;
              if (sub && typeof sub === 'object' && !Array.isArray(sub)) Object.assign(obj, sub);
              else break;
            }
            arr.push(obj);
          } else {
            arr.push(parseScalar(rest));
          }
        } else if (idx < tokens.length && tokens[idx].indent > base) {
          arr.push(parseBlock(tokens[idx].indent, depth + 1));
        } else {
          arr.push(null);
        }
      }
      return arr;
    }
    const obj = Object.create(null);
    const base = tokens[idx].indent;
    if (base < minIndent) return obj;
    while (idx < tokens.length && tokens[idx].indent === base) {
      const line = tokens[idx].text;
      if (line.startsWith('- ') || line === '-') break;
      const ci = line.indexOf(':');
      if (ci <= 0) { idx++; continue; }
      const key = line.slice(0, ci).trim();
      const valStr = line.slice(ci + 1).trim();
      idx++;
      if (!isSafeKey(key)) continue;
      if (valStr !== '') obj[key] = parseScalar(valStr);
      else if (idx < tokens.length && tokens[idx].indent > base) obj[key] = parseBlock(tokens[idx].indent, depth + 1);
      else obj[key] = null;
    }
    return obj;
  }
  const parsed = parseBlock(0);
  return freezeData(isPlainObject(parsed) ? parsed : Object.create(null));
}

// Recursive pure-data validator for trust:'safe' template/package arguments.
export function assertPureDataOpts(val, path = 'opts', depth = 0) {
  const fail = (msg) => {
    const err = new TypeError(msg);
    err.code = 'unsafe-script';
    throw err;
  };
  if (depth > MAX_PURE_DEPTH) {
    fail(`${path}: option nesting exceeds maximum depth (${MAX_PURE_DEPTH})`);
  }
  if (val === undefined || val === null) return;
  const t = typeof val;
  if (t === 'string' || t === 'number' || t === 'boolean') return;
  if (t === 'bigint') return;
  if (t === 'function' || t === 'symbol') {
    fail(`${path}: scripts/functions are not allowed in trust: "safe" mode`);
  }
  if (BODY in val || BODY_NODE in val) {
    fail(`${path}: synthetic body wrapper is not pure option data`);
  }
  if (isNode(val)) {
    if (val.kind === KIND.raw) {
      fail(`${path}: raw HTML content nodes are forbidden in trust: "safe" mode`);
    }
    if (val.kind === KIND.error && val.args?.code === 'unsafe-script') {
      fail(`${path}: content node contains blocked script expression`);
    }
    const entries = Object.getOwnPropertyDescriptors(val.args ?? {});
    for (const [k, desc] of Object.entries(entries)) {
      if (!isSafeKey(k) || !('value' in desc)) {
        fail(`${path}.args.${k}: disallowed property in safe node`);
      }
      assertPureDataOpts(desc.value, `${path}.args.${k}`, depth + 1);
    }
    for (let i = 0; i < (val.children?.length ?? 0); i++) {
      assertPureDataOpts(val.children[i], `${path}.children[${i}]`, depth + 1);
    }
    return;
  }
  if (Array.isArray(val)) {
    for (let i = 0; i < val.length; i++) {
      assertPureDataOpts(val[i], `${path}[${i}]`, depth + 1);
    }
    return;
  }
  const proto = Object.getPrototypeOf(val);
  if (proto !== null && proto !== Object.prototype) {
    fail(`${path}: non-plain object is not allowed in trust: "safe" mode`);
  }
  for (const [k, desc] of Object.entries(Object.getOwnPropertyDescriptors(val))) {
    if (!isSafeKey(k) || !('value' in desc)) {
      fail(`${path}.${k}: accessor/prototype keys are forbidden in trust: "safe" mode`);
    }
    assertPureDataOpts(desc.value, `${path}.${k}`, depth + 1);
  }
}

const PAPER_PX = Object.assign(Object.create(null), {
  a4: { width: Math.round((210 * 96) / 25.4), height: Math.round((297 * 96) / 25.4), label: 'A4' },
  letter: { width: Math.round(8.5 * 96), height: 11 * 96, label: 'Letter' },
  b5: { width: Math.round((176 * 96) / 25.4), height: Math.round((250 * 96) / 25.4), label: 'B5' },
});

export function cssLengthToPx(v) {
  if (typeof v === 'number' && Number.isFinite(v)) return v;
  if (typeof v !== 'string') return null;
  const m = v.trim().match(/^([+-]?(?:\d+\.?\d*|\.\d+))\s*(px|pt|in|cm|mm)?$/i);
  if (!m) return null;
  const n = Number(m[1]);
  if (!Number.isFinite(n)) return null;
  switch ((m[2] || 'px').toLowerCase()) {
    case 'px': return n;
    case 'pt': return (n * 96) / 72;
    case 'in': return n * 96;
    case 'cm': return (n * 96) / 2.54;
    case 'mm': return (n * 96) / 25.4;
    default: return null;
  }
}

// Convert template-friendly settings ({ page: { size: "A4", margin: "25mm",
// header, footer }, ... }) into schema-valid SettingsDoc JSON object.
export function normalizeTemplateSettings(raw) {
  if (!isPlainObject(raw)) return {};
  const out = Object.create(null);
  for (const [sec, val] of Object.entries(raw)) {
    if (!isSafeKey(sec)) continue;
    if (sec === 'page' && isPlainObject(val)) {
      const p = Object.create(null);
      for (const [k, v] of Object.entries(val)) {
        if (!isSafeKey(k) || v === undefined) continue;
        if (k === 'size') {
          if (typeof v === 'string') {
            const preset = PAPER_PX[v.trim().toLowerCase()];
            if (preset) {
              p.size = preset.label;
              if (val.width === undefined) p.width = preset.width;
              if (val.height === undefined) p.height = preset.height;
            } else {
              p.size = v;
            }
          } else if (isPlainObject(v)) {
            const w = cssLengthToPx(v.width);
            const h = cssLengthToPx(v.height);
            p.size = `${v.width ?? ''}x${v.height ?? ''}`;
            if (w !== null && val.width === undefined) p.width = Math.round(w);
            if (h !== null && val.height === undefined) p.height = Math.round(h);
          }
        } else if (k === 'margin') {
          if (typeof v === 'number') {
            p.margin = v;
          } else if (typeof v === 'string') {
            const px = cssLengthToPx(v);
            if (px !== null) p.margin = Math.round(px);
          } else if (isPlainObject(v)) {
            const pick = v.left ?? v.outer ?? v.inner ?? v.right ?? v.top ?? v.bottom;
            const px = cssLengthToPx(pick);
            if (px !== null) p.margin = Math.round(px);
          }
        } else if (k === 'width' || k === 'height') {
          const px = cssLengthToPx(v);
          p[k] = px !== null ? Math.round(px) : v;
        } else {
          p[k] = v;
        }
      }
      out.page = p;
    } else {
      out[sec] = val;
    }
  }
  return out;
}

export function hashString64(s) {
  let h1 = 0x811c9dc5, h2 = 0x9e3779b9;
  for (let i = 0; i < s.length; i++) {
    const ch = s.charCodeAt(i);
    h1 = Math.imul(h1 ^ ch, 16777619) >>> 0;
    h2 = Math.imul(h2 ^ (ch + i), 2246822519) >>> 0;
  }
  return `${h1.toString(16).padStart(8, '0')}${h2.toString(16).padStart(8, '0')}`;
}

export function templateCacheKey(urlOrId, contentText, compileOpts = {}) {
  const contentHash = hashString64(contentText);
  const optsHash = hashString64(JSON.stringify(compileOpts));
  return `${urlOrId}|${contentHash}|${PROGRAM_ABI.toString(16)}|${COMPILER_VERSION}|${optsHash}`;
}

const templateCompileCache = new Map();

export function getCachedTemplateCompile(key) {
  const hit = templateCompileCache.get(key);
  if (!hit) return undefined;
  templateCompileCache.delete(key);
  templateCompileCache.set(key, hit);
  return hit;
}

export function setCachedTemplateCompile(key, value) {
  if (templateCompileCache.has(key)) templateCompileCache.delete(key);
  templateCompileCache.set(key, value);
  if (templateCompileCache.size > TEMPLATE_CACHE_LIMIT) {
    templateCompileCache.delete(templateCompileCache.keys().next().value);
  }
  return value;
}
