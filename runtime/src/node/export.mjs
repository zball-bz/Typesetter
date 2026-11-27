// The static export (plan P3-36; design T7 S14, pages-design.md §3): a
// rendered bundle (renderTsm's) as a page — or, profile 'feed', a feed
// item. Pure: it returns the page, its parts and the resources to place
// beside it; the caller writes them.
import { readFile, realpath } from 'node:fs/promises';
import { extname, join, resolve } from 'node:path';
import { MATH_FONT } from '../shared/mathfont.gen.mjs';
import { settingOf } from '../shared/settings.gen.mjs';

const jsonIn = (v) => JSON.stringify(v).replace(/</g, '\\u003c');
const attr = (s) => String(s).replace(/&/g, '&amp;').replace(/</g, '&lt;').replace(/>/g, '&gt;')
  .replace(/"/g, '&quot;').replace(/'/g, '&#39;');
const MIME = { '.png': 'image/png', '.jpg': 'image/jpeg', '.jpeg': 'image/jpeg', '.gif': 'image/gif',
  '.webp': 'image/webp', '.svg': 'image/svg+xml', '.avif': 'image/avif' };

function cssSafeFont(f, fallback = '') {
  const s = String(f ?? '').trim();
  if (!s || /[\x00-\x1f\x7f<>{};\\@!]/.test(s) || s.includes('/*') || s.includes('*/')) return fallback;
  let inSingle = false, inDouble = false;
  for (const ch of s) {
    if (ch === "'" && !inDouble) inSingle = !inSingle;
    else if (ch === '"' && !inSingle) inDouble = !inDouble;
  }
  return (!inSingle && !inDouble) ? s.replace(/"/g, "'") : fallback;
}
const SAFE_FONT_WEIGHT_RE = /^(?:normal|bold|[1-9]\d{2}(?:\s+[1-9]\d{2})?)$/;
const SAFE_FONT_STYLE_RE = /^(?:normal|italic|oblique(?:\s+-?\d+(?:\.\d+)?deg)?)$/;
const safeFontWeight = (v) => {
  const s = v !== undefined && v !== null ? String(v).trim() : 'normal';
  return SAFE_FONT_WEIGHT_RE.test(s) ? s : 'normal';
};
const safeFontStyle = (v) => {
  const s = v !== undefined && v !== null ? String(v).trim() : 'normal';
  return SAFE_FONT_STYLE_RE.test(s) ? s : 'normal';
};

const cssSafeUrl = (u) => {
  const s = String(u ?? '').trim();
  if (!s || /[<>{};\\"'\x00-\x1f\x7f]/.test(s) || s.includes('/*') || s.includes('*/')) return '';
  if (/^(?:javascript|vbscript):/i.test(s) || /^data:\s*text\/html/i.test(s)) return '';
  return s;
};
function normalizeAssetRel(v) {
  const raw = String(v ?? 'assets').trim().replace(/\\/g, '/').replace(/\/+$/, '');
  if (!raw || /^[a-z][a-z0-9+.-]*:/i.test(raw) || raw.startsWith('/')) return 'assets';
  const parts = raw.split('/');
  let i = 0;
  while (i < parts.length && parts[i] === '..') i++;
  if (i === parts.length) return 'assets';
  for (; i < parts.length; i++) {
    const seg = parts[i];
    if (!seg || seg === '.' || seg === '..' || !/^[A-Za-z0-9._-]+$/.test(seg)) return 'assets';
  }
  return parts.join('/');
}

export const defaultTemplate = (p) => `<!doctype html>
<html lang="${attr(p.lang)}">
<head>
${p.head}
</head>
<body>
${p.article}${p.hydrate}
</body>
</html>
`;
export const feedTemplate = (p) => `<article lang="${attr(p.lang)}">
${p.root}</article>
`;

export async function exportStatic(bundle, {
  template, hydrate, source = '', inputs, title, fallbackTitle = '', embedResources = false,
  docDir = null, assets = 'assets',
} = {}) {
  const profile = bundle.profile ?? bundle.settings?.render?.profile ?? 'page';
  const feed = profile === 'feed';
  const settings = bundle.settings ?? {};
  const { host: _host, ...restSettings } = settings;
  const isSafe = bundle.trust === 'safe' || restSettings.exec?.trust === 'safe';
  // Fail-closed: safe bundles never hydrate into full JS execution client-side
  const doHydrate = (hydrate ?? !feed) && !feed && !isSafe;
  const pageSettings = isSafe
    ? {
      ...restSettings,
      exec: { ...(restSettings.exec ?? {}), trust: 'safe' },
      render: { ...(restSettings.render ?? {}), allowRawHtml: false },
    }
    : restSettings;
  const docinfo = bundle.docinfo ?? {};
  const lang = (docinfo.lang || (settingOf(settings, 'doc.lang') === 'auto' ? 'und' : settingOf(settings, 'doc.lang')))
    .replace(/[^A-Za-z0-9-]/g, '');
  const pageTitle = title ?? (docinfo.title || fallbackTitle);
  let semantic = bundle.html ?? '';

  const copy = [];
  let embedded = 0;
  const normDocDir = docDir ? resolve(docDir) : null;
  if (normDocDir) {
    const realDocDir = await realpath(normDocDir);
    const docPrefix = normDocDir.endsWith('/') ? normDocDir : normDocDir + '/';
    const realPrefix = realDocDir.endsWith('/') ? realDocDir : realDocDir + '/';
    for (const m of bundle.resources ?? bundle.manifest ?? []) {
      if (m.status === 'denied' || /^[a-z][a-z0-9+.-]*:/i.test(m.url) || m.role === 'font' || m.role === 'font-metrics') continue;
      const from = m.url.startsWith(docPrefix) ? m.url : resolve(normDocDir, m.url.startsWith('/') ? '.' + m.url : m.url);
      if (!from.startsWith(docPrefix)) continue;
      let real;
      try { real = await realpath(from); } catch { continue; }
      if (!real.startsWith(realPrefix)) continue;
      const mime = MIME[extname(from).toLowerCase()];
      if (embedResources && m.role === 'image' && mime) {
        const uri = `data:${mime};base64,${(await readFile(real)).toString('base64')}`;
        const escapedUrl = attr(m.url);
        const before = semantic;
        semantic = semantic.replace(/(<img\b[^>]*\bsrc=")([^"]*)(")/g,
          (whole, pre, val, post) => (val === escapedUrl ? pre + uri + post : whole));
        if (semantic !== before) {
          embedded++;
          continue;
        }
      }
      copy.push({ from: real, to: from.slice(docPrefix.length) });
    }
  }

  const safeAssets = normalizeAssetRel(assets);
  const math = /class="tsr-math[" ]/.test(semantic);
  const styles = bundle.styles ?? {};
  const bodyFont = settingOf(settings, 'fonts.body');
  const cjkFont = settingOf(settings, 'fonts.cjk');
  const monoFont = settingOf(settings, 'fonts.mono');
  const monoCjkFont = settingOf(settings, 'fonts.monoCjk');
  const bodyCssFont = cssSafeFont(bodyFont, 'serif');
  const cjkCssFont = cssSafeFont(cjkFont, 'serif');
  const monoCssFont = cssSafeFont(monoFont, 'monospace');
  const monoCjkCssFont = cssSafeFont(monoCjkFont, '');
  const mathUrl = cssSafeUrl(`${safeAssets}/${MATH_FONT.file}`);
  const declaredFaces = (bundle.fonts ?? [])
    .filter((f) => f && f.family && f.src && (f.role !== 'math' || math))
    .map((f) => {
      const fam = cssSafeFont(f.family, '');
      const u = cssSafeUrl(f.src);
      if (!fam || !u) return '';
      const weight = safeFontWeight(f.weight);
      const style = safeFontStyle(f.style);
      return `@font-face { font-family: ${JSON.stringify(fam)}; src: url(${JSON.stringify(u)}); font-weight: ${weight}; font-style: ${style}; font-display: block; }\n`;
    }).join('');
  const mathFace = (math && mathUrl
    ? `@font-face { font-family: ${JSON.stringify(MATH_FONT.family)}; src: url(${JSON.stringify(mathUrl)}); }\n`
    : '') + declaredFaces;
  const head = `<meta charset="utf-8">
<meta name="viewport" content="width=device-width, initial-scale=1">
<title>${attr(pageTitle)}</title>
<style>
@layer tsr-theme, tsr-contract, tsr-metrics, tsr-behaviors;
${mathFace}@layer tsr-contract {
${styles.contract ?? ''}
}
@layer tsr-theme {
${styles.theme ?? ''}
body { margin: 0 auto; max-width: 42em; padding: 2em 1em;
       font-family: ${bodyCssFont}; }
#tsr-root { --tsr-cjk-font: ${cjkCssFont}; --tsr-font-mono: ${monoCssFont};${monoCjkCssFont ? ` --tsr-font-mono-cjk: ${monoCjkCssFont};` : ''} }
.tsr-flow img { max-width: 100%; height: auto; }
.tsr-flow pre { overflow-x: auto; }
}
@layer tsr-theme {
/* the rules (plan P3-01: engine defaults, host rules, the document's $.set) */
${styles.rules ?? bundle.css ?? ''}
}
${styles.paint ?? ''}</style>`;
  const shellHref = `${safeAssets.startsWith('..') ? '' : './'}${safeAssets}/runtime/src/main/shell.mjs`;
  const hydrateBlock = doHydrate ? `
<script type="application/json" id="tsr-src">${jsonIn(source)}</script>
<script type="module">
import { createEngine } from ${JSON.stringify(shellHref)};
const el = document.getElementById('tsr-root');
const engine = createEngine();
const source = JSON.parse(document.getElementById('tsr-src').textContent);
engine.typeset(source, el, {
  settings: ${jsonIn(pageSettings)},${inputs ? `\n  inputs: ${jsonIn(inputs)},` : ''}
  progressive: false,  // the static semantic page IS the first paint
}).catch((e) => console.warn('tsr hydrate failed; static page stands', e));
</script>` : '';
  const parts = {
    lang, title: pageTitle, head, root: semantic, article: `<article id="tsr-root">\n${semantic}</article>`,
    hydrate: hydrateBlock, styles, settings, docinfo, profile,
  };
  const html = (template ?? (feed ? feedTemplate : defaultTemplate))(parts);
  return { html, parts, copy, embedded, math, hydrate: doHydrate };
}
