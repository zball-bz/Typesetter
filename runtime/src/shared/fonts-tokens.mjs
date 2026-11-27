// Shared validation & sanitization for Op::FONT and Op::TOKEN, aligned with
// engine/src/ops/ops.cc and engine/schema/url_policy.def.
import { validDomain } from './props.gen.mjs';
import { urlAllowed } from './url_policy.gen.mjs';

const hasBlockedTokenChars = (s) => {
  for (let i = 0; i < s.length; i++) {
    const c = s.charCodeAt(i);
    if (c < 0x20 || c === 0x7f || c === 0x3b /* ; */ || c === 0x7b /* { */ || c === 0x7d /* } */ ||
        c === 0x40 /* @ */ || c === 0x5c /* \ */ || c === 0x22 /* " */ || c === 0x27 /* ' */ ||
        c === 0x3c /* < */ || c === 0x3e /* > */ || c === 0x21 /* ! */) {
      return true;
    }
  }
  return false;
};

const hasBlockedUrlChars = (s) => {
  for (let i = 0; i < s.length; i++) {
    const c = s.charCodeAt(i);
    if (c < 0x20 || c === 0x7f || c === 0x3c /* < */ || c === 0x3e /* > */ ||
        c === 0x7b /* { */ || c === 0x7d /* } */ || c === 0x3b /* ; */ ||
        c === 0x5c /* \ */ || c === 0x22 /* " */ || c === 0x27 /* ' */) {
      return true;
    }
  }
  return false;
};

export function validCssTokenName(name) {
  const s = String(name ?? '');
  if (s.length < 7 || s.length > 64) return false;
  if (!s.startsWith('--tsr-') || s.startsWith('--tsr-lh-') ||
      s.startsWith('--tsr-font-') || s.startsWith('--tsr-cjk-font')) {
    return false;
  }
  return /^--tsr-[a-z0-9-]+$/.test(s);
}

export function validCssTokenValue(val) {
  const s = String(val ?? '').trim();
  if (!s || s.length > 256 || s.includes('/*') || s.includes('*/') || hasBlockedTokenChars(s)) {
    return false;
  }
  let paren = 0, bracket = 0, low = '';
  for (let i = 0; i < s.length; i++) {
    const ch = s[i];
    if (ch === '(') paren++;
    else if (ch === ')') { if (--paren < 0) return false; }
    else if (ch === '[') bracket++;
    else if (ch === ']') { if (--bracket < 0) return false; }
    if (ch !== ' ' && ch !== '\t') low += ch.toLowerCase();
  }
  if (paren !== 0 || bracket !== 0) return false;
  return !(low.includes('url(') || low.includes('expression(') || low.includes('javascript:'));
}

export function validFontFamily(fam) {
  const s = String(fam ?? '').trim();
  if (!s || s.length > 256 || s.includes('/*') || s.includes('*/')) return false;
  for (let i = 0; i < s.length; i++) {
    const c = s.charCodeAt(i);
    if (c < 0x20 || c === 0x7f || c === 0x3c /* < */ || c === 0x3e /* > */ ||
        c === 0x7b /* { */ || c === 0x7d /* } */ || c === 0x3b /* ; */ ||
        c === 0x5c /* \ */ || c === 0x21 /* ! */ || c === 0x40 /* @ */) {
      return false;
    }
  }
  let inSingle = false, inDouble = false;
  for (const ch of s) {
    if (ch === "'" && !inDouble) inSingle = !inSingle;
    else if (ch === '"' && !inSingle) inDouble = !inDouble;
  }
  if (inSingle || inDouble) return false;
  return validDomain('font', s);
}

export function validCssFontList(fam, fallback = '') {
  const s = String(fam ?? '').trim();
  if (!validFontFamily(s)) return fallback;
  return !s.includes("'") ? s.replace(/"/g, "'") : s;
}

const weightNumOk = (s) => {
  if (!/^(?:\d+(?:\.\d+)?|\.\d+)$/.test(s)) return false;
  const v = Number(s);
  return Number.isFinite(v) && v >= 1 && v <= 1000;
};

export function validFontWeight(w) {
  const s = String(w ?? '').trim();
  if (!s) return true;
  if (s.length > 64) return false;
  if (s === 'normal' || s === 'bold') return true;
  const parts = s.split(/ +/);
  if (parts.length === 1) return weightNumOk(parts[0]);
  if (parts.length === 2) return weightNumOk(parts[0]) && weightNumOk(parts[1]);
  return false;
}

export function safeFontWeight(v) {
  const s = v !== undefined && v !== null ? String(v).trim() : '';
  return s && validFontWeight(s) ? s : 'normal';
}

export function validFontStyle(st) {
  const s = String(st ?? '').trim();
  return !s || s === 'normal' || s === 'italic' || s === 'oblique';
}

export function safeFontStyle(v) {
  const s = v !== undefined && v !== null ? String(v).trim() : '';
  return s && validFontStyle(s) ? s : 'normal';
}

export function validFontRole(r) {
  const s = String(r ?? '').trim();
  return !s || s === 'body' || s === 'cjk' || s === 'mono' || s === 'mono-cjk' || s === 'math' || s === 'display';
}

export function validFontUrl(u) {
  const s = String(u ?? '').trim();
  if (!s || s.length > 2048 || s.includes('/*') || s.includes('*/') || hasBlockedUrlChars(s)) {
    return false;
  }
  return urlAllowed(s, 'load');
}

export function sanitizeFontDecl(decl) {
  if (!decl || typeof decl !== 'object') return null;
  const family = String(decl.family ?? '').trim();
  const src = decl.src != null ? String(decl.src).trim() : '';
  const weight = decl.weight != null ? String(decl.weight).trim() : '';
  const style = decl.style != null ? String(decl.style).trim() : '';
  const role = decl.role != null ? String(decl.role).trim() : '';
  const metricsUrl = String(decl.metricsUrl ?? decl.metrics ?? '').trim();
  if (!validFontFamily(family)) return null;
  if (src && !validFontUrl(src)) return null;
  if (metricsUrl && !validFontUrl(metricsUrl)) return null;
  if (!validFontWeight(weight) || !validFontStyle(style) || !validFontRole(role)) return null;
  return {
    family,
    src,
    ...(weight ? { weight } : {}),
    ...(style ? { style } : {}),
    ...(role ? { role } : {}),
    ...(metricsUrl ? { metricsUrl, metrics: metricsUrl } : {}),
  };
}
