// Public API (main thread). Thin by design: worker does everything except
// DOM injection and clipboard (architecture §4.2). Progressive upgrade
// (v2 §9): semantic flow HTML paints first; the typeset result swaps in
// keyed by data-pid, reporting old/new rects — scroll anchoring is the
// caller's responsibility (the engine provides the information).
//
// The core (plan P3-06; design T7 "Shell core + Behavior registry"): one
// session per container — one worker and one WASM instance serve many
// documents —, the transport, the measure/render contract, the commit path
// and the copy contract (core: replaceable, never absent). Every other DOM
// feature is a Behavior ({ name, css?, install(ctx) → uninstall }) that
// reads only declared data (the RenderResult's anchors, the DOM contract,
// settings) and calls only typed operations; hosts drop, replace or add
// behaviours on equal footing with the built-ins (refPreview, print,
// devAudit). Main-thread work the worker needs is a named capability.
import { applyCssText, commit, createSession, decodeResult, disposeRetainedFor, disposeStyles, elementsAt, heldKeys, offsetAt, retainStyles, sessionHtml, StaleKeys } from './commit.mjs';
import { MATH_FONT } from '../shared/mathfont.gen.mjs';
import { CONTRACT_CSS } from '../shared/contract.gen.mjs';
import { THEME_CSS } from '../shared/theme.gen.mjs';
import { contentBlocksFromRange, contentTextFromRange, installCopy } from './copy.mjs';
import { settingsFromOptions, settingOf } from '../shared/settings.gen.mjs';
import { validFontFamily, validFontUrl, safeFontWeight, safeFontStyle } from '../shared/fonts-tokens.mjs';
import { refPreview } from './behaviors/ref-preview.mjs';
import { print } from './behaviors/print.mjs';
import { textLayer } from './behaviors/text-layer.mjs';
import { devAudit } from './behaviors/audit.mjs';

export { refPreview, print, devAudit };
// the behaviours a session gets unless the host says otherwise (devAudit is
// opt-in)
export const defaultBehaviors = () => [refPreview(), print(), textLayer()];

// Default CJK stack — mirrors the engine default (config.h cjkFont). CJK-class
// runs must resolve in ONE font: U+2014/…/fullwidth puncts exist in Latin
// faces and would otherwise split a line across two vertical metrics.
export const TSR_CJK_FONT =
  '"Noto Serif CJK SC", "Source Han Serif SC", "Songti SC", SimSun, serif';

// The serializer's CSS (document-model §9.1; plan P3-18, design T4 M8): the
// render contract — the metric-bearing classes, generated from the schema
// (CONTRACT_CSS) — and this layout module (T7: positioning; the nowrap rule
// IS the DPR robustness contract, v2 §7 rule 1 — never remove it). Paint is
// the theme's (THEME_CSS, runtime/src/main/theme.css), injected after it
// unless a host brings its own. Only what the engine's DOM needs to render
// as measured: a behaviour brings its own CSS (plan P3-06).
const LAYOUT_CSS = `
/* the engine places every line, glyph and box itself: an inherited
   text-indent (a host's, a paragraph's on the semantic page) would move
   their ink — the typeset root, formulas and raw boxes reset it */
.tsr-doc, .tsr-math, .tsr-raw, .tsr-iraw { text-indent: 0; }
.tsr-doc { position: relative; text-rendering: geometricPrecision;
           /* the engine owns CJK punctuation compression (App C); Chromium's
              built-in trimming (text-spacing-trim: normal) would compress
              adjacent fullwidth punctuation a second time — and canvas
              measureText does not see it. Disable. */
           text-spacing-trim: space-all; }
.tsr-line { position: absolute; white-space: nowrap; contain: layout style; }
/* no 'paint' containment: list markers render in the gutter (right:100%),
   outside the line box — paint containment would clip them */
.tsr-doc { font-family: var(--tsr-font-body); }
/* zero-width in-flow baseline anchor hanging in the left gutter: aligns the
   marker's real alphabetic baseline to the line's (CJK, tall inline math,
   code rows) while negative block margins keep its contribution to the line
   box height at zero so smaller runs (e.g. inline code) never shift */
.tsr-line > .tsr-marker { position: relative; right: calc(0.55em + var(--tsr-mgap, 0px));
                          display: inline-flex; justify-content: flex-end; width: 0;
                          overflow: visible; vertical-align: baseline; margin-block: -2em;
                          word-spacing: normal; user-select: none; -webkit-user-select: none; }
.tsr-line > .tsr-marker:dir(rtl) { position: absolute; right: 100%; display: inline; width: auto;
                                   margin-block: 0; padding-right: 0.55em;
                                   margin-right: var(--tsr-mgap, 0px); }
.tsr-doc [data-syn="cont"] { user-select: none; -webkit-user-select: none; }
.tsr-rule { position: absolute; height: 0; border-top: 1px solid currentColor; opacity: 0.35; }
/* (plan P3-14) a framed block's border and background, under its lines */
.tsr-frame { position: absolute; box-sizing: border-box; border-width: 0; border-style: solid;
             pointer-events: none; user-select: none; -webkit-user-select: none; }
.tsr-img { position: absolute; }
.tsr-imgph { position: absolute; border: 1px dashed currentColor; opacity: 0.5;
             display: flex; align-items: center; justify-content: center;
             font-size: 0.85em; box-sizing: border-box; }
/* declarative vector graphics (docs/v2/graphic-design.md) */
.tsr-graphic { position: absolute; overflow: hidden; text-indent: 0; }
.tsr-gsvg { display: block; width: 100%; height: 100%; }
.tsr-glabels { position: absolute; top: 0; left: 0; transform-origin: 0 0; pointer-events: none; }
.tsr-glabel { position: absolute; transform-origin: 0 0; pointer-events: auto; }
/* (plan P3-28) raw content, block or inline, is laid out in one context —
   the document's font, wrapping, normal line-height (a line's 0 must not
   reach it) — the one measureHtml measures it in */
.tsr-raw { position: absolute; overflow: hidden; white-space: normal; line-height: normal; }
/* inline objects (plan P1-13): boxes on the baseline, of the engine's size */
.tsr-iimg { vertical-align: baseline; }
.tsr-iimgph { display: inline-block; border: 1px dashed currentColor; opacity: 0.5; box-sizing: border-box; }
.tsr-iraw { display: inline-block; overflow: hidden; vertical-align: baseline; white-space: normal; line-height: normal; }
.tsr-sp { display: inline-block; }
/* math (math-design.md §8): one inline box per formula, absolutely
   positioned glyph runs in the bundled font; rules are painted boxes */
.tsr-math { position: relative; display: inline-block; }
.tsr-math .tsr-mg { position: absolute; white-space: pre;
                    font-family: ${JSON.stringify(MATH_FONT.family)}; font-kerning: none; }
.tsr-math .tsr-mr { position: absolute; background: currentColor; }
/* names / operators / "text" in formulas: upright, in the body font (the
   engine measured them there) — Euler stays for variables and symbols */
.tsr-math .tsr-mg.tsr-mt { font-family: inherit; font-style: normal; }
`;
export const TSR_CSS = CONTRACT_CSS + LAYOUT_CSS;
export { THEME_CSS };

// The bundled math font (plan P1-23; the manifest mathfont.gen.mjs, written
// by tools/mathc.py with the metrics artifact): a declared webfont of role
// 'math', installed like every other declared face. Metrics are
// precompiled, so layout never waits on the file — only paint does
// (font-display: block). No fallback family: a missing glyph is the
// engine's math-coverage diagnostic, never another font's ink.
export const TSR_MATH_FONT_URL = new URL(`../../../${MATH_FONT.file}`, import.meta.url).href;
const MATH_FONT_FACE = { family: MATH_FONT.family, src: TSR_MATH_FONT_URL, role: MATH_FONT.role };

// Declared webfonts (pages-design.md §1): one @font-face per entry on the
// paint side; the worker loads the same files into its own FontFaceSet so
// measurement never sees a fallback the paint doesn't.
const injectedFonts = new Set();
function ensureFontFaces(fonts) {
  for (const f of fonts ?? []) {
    const src = f?.src ? String(f.src).trim() : '';
    if (!f?.family || !src || !validFontFamily(f.family) || !validFontUrl(src)) continue;
    const weight = safeFontWeight(f?.weight);
    const fontStyle = safeFontStyle(f?.style);
    const key = `${f.family}|${weight}|${fontStyle}|${src}`;
    if (injectedFonts.has(key)) continue;
    injectedFonts.add(key);
    const style = document.createElement('style');
    style.dataset.tsrFont = f.family;
    style.textContent =
      `@font-face { font-family: ${JSON.stringify(f.family)};` +
      ` src: url(${JSON.stringify(src)});` +
      ` font-weight: ${weight}; font-style: ${fontStyle};` +
      ` font-display: block; }`;
    document.head.appendChild(style);
  }
}

// Bound wait so the first typeset paint uses the same faces the engine
// measured with (glyph ink only — geometry is engine-owned either way).
function settleFonts(fonts) {
  const loads = (fonts ?? []).filter((f) => f?.family && validFontFamily(f.family)).map((f) =>
    document.fonts.load(`${safeFontStyle(f?.style)} ${safeFontWeight(f?.weight)} 16px ${JSON.stringify(f.family)}`)
      .catch(() => {}));
  if (!loads.length) return Promise.resolve();
  return Promise.race([Promise.allSettled(loads),
                       new Promise((r) => setTimeout(r, 4000))]);
}

const LAYER_ORDER = '@layer tsr-theme, tsr-contract, tsr-metrics, tsr-behaviors;\n';
function styleHostOf(container) {
  const rn = container?.getRootNode?.();
  if (typeof ShadowRoot === 'function' && rn instanceof ShadowRoot) return rn;
  return document.head;
}
const cssInjectedHosts = new WeakSet();
function ensureCss(container) {
  const host = styleHostOf(container);
  if (host && !cssInjectedHosts.has(host)) {
    cssInjectedHosts.add(host);
    const style = document.createElement('style');
    style.dataset.tsr = '1';
    style.textContent = `${LAYER_ORDER}@layer tsr-contract {\n${TSR_CSS}\n}`;
    host.appendChild(style);
    // (plan P3-18) the default theme, after the contract: a host replaces it
    // by removing this element (data-tsr-theme) or overriding its rules
    const theme = document.createElement('style');
    theme.dataset.tsrTheme = '1';
    theme.textContent = `@layer tsr-theme {\n${THEME_CSS}\n}`;
    host.appendChild(theme);
  }
  ensureFontFaces([MATH_FONT_FACE]);
}


// a behaviour's CSS, injected once per style root (ShadowRoot or document.head)
const behaviorCssByHost = new WeakMap();
function ensureBehaviorCss(b, container) {
  if (!b.css) return;
  const host = styleHostOf(container);
  if (!host) return;
  let set = behaviorCssByHost.get(host);
  if (!set) behaviorCssByHost.set(host, (set = new Set()));
  if (set.has(b.name)) return;
  set.add(b.name);
  const style = document.createElement('style');
  style.dataset.tsrBehavior = b.name;
  style.textContent = `${LAYER_ORDER}@layer tsr-behaviors {\n${b.css}\n}`;
  host.appendChild(style);
}

// Main-thread capabilities (plan P3-06; design T9 capability): the worker
// asks one by name (cap? → cap). imageDims: an image the worker could not
// read (cross-origin, no CORS) still yields its size through an <img>
// (figure-design.md §2); 0×0 = failure. measureHtml (plan P3-28): a raw
// box's height and baseline at a width — the shell's own, it needs the
// document's view (createEngine adds it).
export const defaultCapabilities = () => ({ imageDims: imageDimsByElement });
function imageDimsByElement({ src }) {
  return new Promise((resolve) => {
    const img = new Image();
    img.onload = () => resolve({ w: img.naturalWidth, h: img.naturalHeight });
    img.onerror = () => resolve({ w: 0, h: 0 });
    img.src = src;
  });
}

// measureHtml (plan P3-28; design T9 M11): a raw(measure: 'host') box's
// markup laid out at its width where it will be painted — a hidden probe
// in the document's typeset root (its fonts, the page's CSS), as an
// inline-block of that width beside a zero-size mark on its baseline: its
// height, and its baseline from its top (an inline-block's: its last line's,
// or its bottom). Raw content is laid out in one context, block or inline
// (LAYOUT_CSS .tsr-raw/.tsr-iraw): wrapping, normal line-height. Without a
// view (a print fork's first round), the container, else the body.
function measureHtmlBatchIn(where) {
  return ({ items = [], scope }) => {
    const byScope = new Map();
    const out = new Array(items.length);
    items.forEach((item, i) => {
      const sc = item.scope ?? scope;
      let list = byScope.get(sc);
      if (!list) byScope.set(sc, (list = []));
      list.push({ item, i });
    });
    for (const [sc, list] of byScope) {
      const host = where(sc) ?? document.body;
      const probe = document.createElement('div');
      probe.dataset.tsrShell = 'probe';
      probe.setAttribute('aria-hidden', 'true');
      probe.style.cssText = 'position:absolute;left:0;top:0;visibility:hidden;pointer-events:none;' +
                            'white-space:nowrap;width:max-content;contain:layout style';
      const nodes = list.map(({ item, i }) => {
        const box = document.createElement('span');
        box.className = 'tsr-iraw';
        box.style.cssText = `width:${Number(item.widthPx) || 0}px;height:auto;overflow:visible`;
        box.innerHTML = String(item.html ?? '');
        const mark = document.createElement('span');
        mark.style.cssText = 'display:inline-block;width:0;height:0;vertical-align:baseline';
        probe.append(box, mark);
        return { i, box, mark };
      });
      host.appendChild(probe);
      try {
        for (const { i, box, mark } of nodes) {
          const b = box.getBoundingClientRect();
          const m = mark.getBoundingClientRect();
          out[i] = { h: b.height, baseline: Math.min(b.height, Math.max(0, m.top - b.top)) };
        }
      } finally {
        probe.remove();
      }
    }
    return out;
  };
}

function measureHtmlIn(where) {
  const batch = measureHtmlBatchIn(where);
  return (item) => batch({ items: [item], scope: item.scope })[0];
}

function measureTextDom({ kind, items = [] }) {
  const probe = document.createElement('div');
  probe.dataset.tsrShell = 'probe';
  probe.setAttribute('aria-hidden', 'true');
  probe.style.cssText = 'position:absolute;left:0;top:0;visibility:hidden;pointer-events:none;white-space:pre;contain:layout style';
  const nodes = items.map((item) => {
    const st = item.style ?? {};
    const row = document.createElement('span');
    row.style.cssText = 'display:inline-block;white-space:pre;line-height:normal;';
    row.style.fontFamily = st.family || 'serif';
    row.style.fontSize = `${Number(st.sizePx) || 16}px`;
    row.style.fontWeight = String(st.weight ?? 400);
    row.style.fontStyle = st.italic ? 'italic' : 'normal';
    if (st.features) row.style.fontFeatureSettings = st.features;
    if (st.lang) row.setAttribute('lang', st.lang);
    if (kind === 'width') {
      row.textContent = String(item.text ?? '');
      probe.appendChild(row);
      return { row };
    }
    const text = document.createTextNode(kind === 'ink' ? 'Hp' : 'Mg');
    const mark = document.createElement('span');
    mark.style.cssText = 'display:inline-block;width:0;height:0;vertical-align:baseline';
    row.append(text, mark);
    probe.appendChild(row);
    return { row, mark };
  });
  document.body.appendChild(probe);
  try {
    return nodes.map(({ row, mark }) => {
      const b = row.getBoundingClientRect();
      if (kind === 'width') return { px: b.width };
      const m = mark.getBoundingClientRect();
      return { ascent: Math.max(0, m.top - b.top), descent: Math.max(0, b.bottom - m.top) };
    });
  } finally {
    probe.remove();
  }
}

// (plan P3-30, D-T06) the container's language: the document's, as the
// engine decided it (its own, the host's or detected), from its docinfo
function docLang(el, lang) {
  if (lang && lang !== 'und') el.setAttribute('lang', lang);
}

// The measure/render contract: an element shows the engine's DOM with
// exactly the family, size and language the engine measured with (the live
// container, a print root) — not styling sugar.
function applyContract(el, settings) {
  el.style.fontFamily = settingOf(settings, 'fonts.body');
  el.style.fontSize = `${settingOf(settings, 'doc.baseSize')}px`;
  el.style.setProperty('--tsr-cjk-font', settingOf(settings, 'fonts.cjk'));
  // language tag drives OpenType 'locl' punctuation forms (multi-locale CJK
  // fonts pick 简中/繁中/日 glyph variants by it); auto (plan P3-30): the
  // document's, which its results carry (docLang below)
  const lang = settingOf(settings, 'doc.lang');
  if (lang && lang !== 'auto') el.setAttribute('lang', lang);
}

// createEngine({ policy, behaviors = defaultBehaviors(), copy = installCopy,
// capabilities, providers }) — copy(container) → uninstall is the core copy
// contract (a host may replace it, never remove it); capabilities add to
// (or replace) defaultCapabilities() by name; providers (plan P3-21; design
// T9 A2): [{ kind, module }] — resource providers the worker imports
// (module's default export, { resolve(rows, ctx) }) and registers for that
// kind of need, beside or in place of the built-in ones.
export function createEngine(opts = {}) {
  const workerUrl = new URL('../worker/worker.mjs', import.meta.url);
  const worker = new Worker(workerUrl, { type: 'module' });
  // (plan P5-02) the engine's wasm compiles here while the worker loads its
  // module graph, and is handed over compiled (a failure hands over nothing:
  // the worker loads it itself)
  worker.postMessage({ type: 'wasm-pending' });
  WebAssembly.compileStreaming(fetch(new URL('../../../engine/build-wasm/typesetter.wasm', import.meta.url)))
    .then((module) => worker.postMessage({ type: 'wasm', module }), () => worker.postMessage({ type: 'wasm', module: null }));
  let hlWorker = null;
  let hlStarted = false;
  let engineDisposed = false;
  const startHighlighter = () => {
    if (hlStarted || engineDisposed) return;
    hlStarted = true;
    const hl = new MessageChannel();
    try {
      hlWorker = new Worker(new URL('../worker/hl-worker.mjs', import.meta.url), { type: 'module' });
      hlWorker.onerror = () => worker.postMessage({ type: 'hl-failed' });
      hlWorker.postMessage({ type: 'port', port: hl.port1 }, [hl.port1]);
      worker.postMessage({ type: 'hl-port', port: hl.port2 }, [hl.port2]);
    } catch {
      hlWorker = null;
      worker.postMessage({ type: 'hl-failed' });
    }
  };
  // host policy (schema "policy": round cap, font deadline, caches, …)
  if (opts.policy) worker.postMessage({ type: 'policy', policy: opts.policy });
  if (opts.providers?.length)
    worker.postMessage({ type: 'providers', providers: opts.providers.map((p) => ({
      kind: p.kind, module: new URL(p.module, document.baseURI).href })) });
  const behaviors = opts.behaviors ?? defaultBehaviors();
  const copy = opts.copy ?? installCopy;
  // (plan P3-28) measureHtml measures in the document's own view: a doc id → its typeset root
  const viewOf = (docId) => {
    for (const s of sessions.values()) if (s.docId === docId) return s.view.root ?? s.container;
    return null;
  };
  const capabilities = {
    ...defaultCapabilities(),
    measureHtml: measureHtmlIn(viewOf),
    measureHtmlBatch: measureHtmlBatchIn(viewOf),
    measureTextDom,
    ...(opts.capabilities ?? {}),
  };
  let nextId = 1;
  const pending = new Map(); // id → {resolve, reject, onSemantic}
  const sessions = new Map(); // container → session
  const answerCapability = ({ rid, name, args }) => {
    const reply = (m) => worker.postMessage({ type: 'cap', rid, ...m });
    const fn = capabilities[name];
    if (typeof fn !== 'function') { reply({ error: `no capability '${name}'` }); return; }
    Promise.resolve().then(() => fn(args))
      .then((value) => reply({ value }), (e) => reply({ error: String(e?.message ?? e) }));
  };
  worker.onmessage = (ev) => {
    const { id, type } = ev.data;
    if (type === 'fonts') { ensureFontFaces(ev.data.fonts); return; }
    if (type === 'reframe') {
      for (const s of sessions.values()) {
        if (!s.disposed && s.docId === ev.data.docId) {
          docLang(s.container, ev.data.lang);
          commitTo(s, ev.data).catch(() => {});
          break;
        }
      }
      return;
    }
    if (type === 'need-hl') { startHighlighter(); return; }
    if (type === 'cap?') { answerCapability(ev.data); return; }
    const p = pending.get(id);
    if (!p) return;
    if (type === 'semantic') {
      p.onSemantic?.(ev.data.html, ev.data);
      return; // the result for this id is still coming
    }
    pending.delete(id);
    if (type === 'error') p.reject(new Error(ev.data.message));
    else p.resolve(ev.data);
  };
  const request = (msg, onSemantic, transfer = []) =>
    new Promise((resolve, reject) => {
      pending.set(msg.id, { resolve, reject, onSemantic });
      worker.postMessage(msg, transfer);
    });

  // The commit path (plan P3-05; ./commit.mjs): a result names every block
  // by key and carries only the bodies this session lacks; commit() keeps
  // the blocks it holds and replaces the differing middle. Upgrade records
  // (old/new paragraph rects by pid) are read for a typeset and a relayout.
  const rectsOf = (root) => {
    const m = new Map();
    for (const el of root.querySelectorAll('[data-pid]')) m.set(el.dataset.pid, el.getBoundingClientRect());
    return m;
  };
  const upgradeRecords = (view, oldRects) => view.blocks.map((b) => {
    const o = oldRects.get(String(b.pid));
    const n = b.el.getBoundingClientRect();
    return { pid: b.pid, old: o ? { top: o.top, height: o.height } : null, new: { top: n.top, height: n.height } };
  });
  // a result committed into a session (a stale one — it names a key the
  // session dropped — is asked for again holding nothing); the session's
  // behaviours hear of every commit that changed the view
  const commitTo = async (s, res) => {
    let c;
    try {
      c = commit(s.view, decodeResult(res.frame, res.html, res.generationOffset ?? 0));
    } catch (e) {
      if (!(e instanceof StaleKeys)) throw e;
      const again = await request({ type: 'render', id: nextId++, docId: s.docId, held: new Uint8Array(0) });
      if (s.disposed) throw superseded('commit');
      c = commit(s.view, decodeResult(again.frame, again.html, again.generationOffset ?? 0));
    }
    if (!c.ignored) for (const cb of [...s.onCommit]) cb(c.ranges, c);
    return c;
  };

  // the anchors of the committed view (RenderResult head: [label, pid,
  // class, preview]), by label — built when first asked after a commit
  const anchorsOf = (s) => {
    const head = s.view.head;
    if (s.anchorsHead !== head) {
      s.anchorsHead = head;
      s.idPrefix = head?.idPrefix ?? settingOf(s.settings, 'render.idPrefix');
      s.anchors = new Map((head?.anchors ?? []).map(([label, pid, cls, preview]) =>
        [label, { id: s.idPrefix + label, label, pid, cls, preview: preview ?? '' }]));
    }
    return s.anchors;
  };
  // the anchor a link in the view leads to (its href is "#" + id), or null
  const refAt = (s, el) => {
    const a = el?.closest?.('a[href]');
    if (!a) return null;
    const anchors = anchorsOf(s);
    const href = a.getAttribute('href') ?? '';
    const at = '#' + s.idPrefix;
    return href.startsWith(at) ? anchors.get(href.slice(at.length)) ?? null : null;
  };
  // typed operations (design T7 BehaviorCtx.ops)
  // fragment: a preview of what a label names — { html, generation } when
  // it belongs to the committed view, else null (never rejects)
  const fragmentOf = async (s, label) => {
    if (s.disposed) return null;
    try {
      const r = await request({ type: 'fragment', id: nextId++, docId: s.docId, label });
      return r.html && r.generation === s.view.generation ? { html: r.html, generation: r.generation } : null;
    } catch {
      return null;
    }
  };
  // paginate: sheets at a page measure from a fork (the live document stays
  // as it is); idPrefix: the sheets' own. Omit pageWidthPx / pageHeightPx to
  // resolve the unified Page Box Geometry (page.size / page.margins) engine-side.
  const paginateOf = async (s, { pageWidthPx, pageHeightPx, marginPx, idPrefix } = {}) => {
    const r = await request({ type: 'paginate', id: nextId++, docId: s.docId, pageWidthPx, pageHeightPx,
                              marginPx, idPrefix, baseUrl: s.baseUrl });
    return {
      html: r.html,
      paintCss: r.paintCss ?? '',
      pageGeom: r.pageGeom ?? null,
      container: r.container ?? null,
      diags: r.diags,
      diagnostics: r.diagnostics ?? [],
    };
  };

  // a session's overlay: inside the container, outside the commit root (a
  // whole-view swap keeps it: data-tsr-shell), positioned at its origin
  const overlayOf = (s) => {
    if (!s.overlay) {
      const o = document.createElement('div');
      o.dataset.tsrShell = 'overlay';
      o.style.cssText = 'position:absolute;left:0;top:0;width:0;height:0;overflow:visible;z-index:20';
      if (getComputedStyle(s.container).position === 'static') s.container.style.position = 'relative';
      s.container.appendChild(o);
      s.overlay = o;
    }
    return s.overlay;
  };

  // Behaviours are installed per session, after its first commit. A
  // behaviour that throws — installing, or in a handler it registered
  // through ctx — is disabled (uninstalled) and the rest go on.
  const installBehaviors = (s) => {
    for (const b of behaviors) {
      ensureBehaviorCss(b, s.container);
      const offs = [];
      let uninstall = null, disabled = false;
      const teardown = () => {
        for (const off of offs.splice(0)) off();
        try { uninstall?.(); } catch (e) { console.warn(`tsr: behavior ${b.name}: uninstall failed`, e); }
        uninstall = null;
      };
      const disable = (e) => {
        if (disabled) return;
        disabled = true;
        console.warn(`tsr: behavior ${b.name} failed and is disabled`, e);
        teardown();
      };
      const guard = (fn) => (...a) => {
        if (disabled) return undefined;
        try {
          const r = fn(...a);
          if (r && typeof r.catch === 'function') r.catch(disable);
          return r;
        } catch (e) {
          disable(e);
          return undefined;
        }
      };
      const ctx = {
        container: s.container,
        root: () => s.view.root,
        get overlay() { return overlayOf(s); },
        settings: s.settings,
        setting: (path) => settingOf(s.settings, path),
        applyContract: (el) => applyContract(el, s.settings),
        onCommit(cb) {
          const g = guard(cb);
          s.onCommit.add(g);
          const off = () => s.onCommit.delete(g);
          offs.push(off);
          return off;
        },
        listen(target, type, fn, o) {
          const g = guard(fn);
          target.addEventListener(type, g, o);
          const off = () => target.removeEventListener(type, g, o);
          offs.push(off);
          return off;
        },
        anchors: {
          byLabel: (label) => anchorsOf(s).get(label) ?? null,
          byId: (id) => {
            const anchors = anchorsOf(s);
            return id?.startsWith(s.idPrefix) ? anchors.get(id.slice(s.idPrefix.length)) ?? null : null;
          },
        },
        refAt: (el) => refAt(s, el),
        ops: {
          fragment: (label) => fragmentOf(s, label),
          paginate: (spec) => paginateOf(s, spec),
          offsetAt: (node) => offsetAt(s.view, node),
          elementsAt: (byte) => elementsAt(s.view, byte),
          contentText: (range) => contentTextFromRange(range, s.view.root ?? s.container),  // (plan P3-07)
          contentBlocks: (range) => contentBlocksFromRange(range, s.view.root ?? s.container) ?? [],  // (plan P3-27)
        },
        // a method the handle forwards (handle.print → print's)
        expose(name, fn) {
          s.exposed[name] = fn;
          offs.push(() => { if (s.exposed[name] === fn) delete s.exposed[name]; });
        },
      };
      try {
        uninstall = b.install(ctx) ?? null;
      } catch (e) {
        disable(e);
        continue;
      }
      s.uninstalls.push(teardown);
    }
  };

  const disposeSession = (s, { replacing = false } = {}) => {
    if (s.disposed) return;
    s.disposed = true;
    for (const un of s.uninstalls.splice(0).reverse()) un();
    s.uninstallCopy?.();
    s.overlay?.remove();
    if (!replacing && s.container?.isConnected && s.view.root?.isConnected) retainStyles(s.view);
    else disposeStyles(s.view);
    s.onCommit.clear();
    if (sessions.get(s.container) === s) sessions.delete(s.container);
    worker.postMessage({ type: 'dispose', docId: s.docId });
  };
  const superseded = (what) => new Error(`${what}: superseded (the session was disposed)`);

  return {
    async typeset(source, container, opts = {}) {
      const { progressive = true, fonts, onSemantic, onUpgrade } = opts;
      ensureCss(container);
      ensureFontFaces(fonts);
      disposeRetainedFor(container);
      // one document per container: a new typeset replaces its session
      const prev = sessions.get(container);
      if (prev) disposeSession(prev, { replacing: true });
      const id = nextId++;
      // one settings document (plan P1-03; docs/settings-table.md): the
      // legacy named options (widthPx, fontFamily, lang, …) are sugar for
      // their rows, and opts.settings wins over them
      const base = settingsFromOptions(opts);
      const s = {
        docId: id, container, settings: base, view: createSession(container), disposed: false,
        onCommit: new Set(), uninstalls: [], exposed: {}, overlay: null, uninstallCopy: null,
        anchorsHead: undefined, anchors: new Map(), idPrefix: settingOf(base, 'render.idPrefix'),
        // what the document's relative paths (images, #use modules, inputs)
        // resolve against: the page, unless the host names the document's own
        baseUrl: opts.baseUrl ? String(new URL(opts.baseUrl, document.baseURI)) : document.baseURI,
        frontMatterTemplates: opts.frontMatterTemplates,
      };
      sessions.set(container, s);
      // the session measure: relayout() moves it so later update()s follow
      let width = opts.widthPx ?? base.host?.width ?? container.getBoundingClientRect().width;
      const settingsAt = (w) => ({ ...base, host: { ...(base.host ?? {}), width: w } });
      applyContract(container, base);
      // the copy contract from the first paint on (the semantic page marks
      // its generated text too: D-R06)
      s.uninstallCopy = copy(container) ?? null;
      let semanticHtml = null;
      const res = await request(
        { type: 'typeset', id, source, settings: settingsAt(width), progressive,
          fontFaces: fonts, baseUrl: s.baseUrl, inputs: opts.inputs,
          allowFrontMatterTemplate: opts.allowFrontMatterTemplate,
          frontMatterTemplates: s.frontMatterTemplates },
        (html, info) => {
          if (s.disposed) return;
          semanticHtml = html;
          if (progressive) {
            docLang(container, info?.lang);
            applyCssText(s.view, info?.stylesCss ?? '');
            container.innerHTML = html; // first paint: browser flows it
            onSemantic?.(html);
          }
        },
      );
      docLang(container, res.lang);
      await settleFonts(fonts);  // paint with the faces the engine measured
      if (s.disposed) throw superseded('typeset');
      const trackUpgrades = progressive !== false || !!onUpgrade;
      const before = trackUpgrades ? rectsOf(container) : null;
      await commitTo(s, res);
      const upgrades = trackUpgrades ? upgradeRecords(s.view, before) : [];
      onUpgrade?.(upgrades);
      installBehaviors(s);
      const view = s.view;
      const handle = {
        // the document as one HTML string (the legacy shape), built on demand
        get html() { return sessionHtml(view); },
        diags: res.diags,
        diagnostics: res.diagnostics ?? [],  // (plan P3-37) the same rows as data
        heightPx: res.heightPx,
        timings: res.timings,
        semanticHtml,
        upgrades,
        // (plan P3-05) a DOM position's source byte, and the elements that
        // show a source byte (the VS Code preview's jump and reveal)
        offsetAt: (node) => offsetAt(view, node),
        elementsAt: (byte) => elementsAt(view, byte),
        // (plan P3-07) what copy takes of a range of the view (null: no line)
        contentText: (range) => contentTextFromRange(range, view.root ?? container),
        // the commit session (the blocks held, their keys and elements):
        // read-only, for hosts' diagnostics and tests
        session: view,
        // Editing session (editor-design.md §2): re-typeset new source under
        // the SAME doc handle. The worker's persistent caches make this the
        // low-latency path; a failing edit keeps the last good doc alive.
        // DOM damage is patched per-paragraph; full swap is the fallback.
        async update(newSource) {
          if (s.disposed) throw superseded('update');
          const rid = nextId++;
          const held = heldKeys(view);
          const r = await request({ type: 'update', id: rid, docId: id,
            source: newSource, settings: settingsAt(width), progressive: false,
            fontFaces: fonts, baseUrl: s.baseUrl, held, inputs: opts.inputs,
            allowFrontMatterTemplate: opts.allowFrontMatterTemplate,
            frontMatterTemplates: s.frontMatterTemplates }, undefined, [held.buffer]);
          if (s.disposed) throw superseded('update');
          docLang(container, r.lang);  // (an edit may change it: $.doc, or detection)
          // rects only for a listener (an edit's commit reads no layout)
          const before = onUpgrade ? rectsOf(container) : null;
          const c = await commitTo(s, r);
          let ups = [];
          if (onUpgrade) {
            const changed = new Set(c.ranges.flatMap((g) => g.newPids));
            ups = upgradeRecords(view, before).filter((u) => c.rebuilt || changed.has(u.pid));
            onUpgrade(ups);
          }
          Object.assign(handle, { diags: r.diags, diagnostics: r.diagnostics ?? [], heightPx: r.heightPx, timings: r.timings });
          return { get html() { return sessionHtml(view); }, diags: r.diags, diagnostics: r.diagnostics ?? [], heightPx: r.heightPx,
                   timings: r.timings, upgrades: ups, patched: !c.rebuilt, ranges: c.ranges, kept: c.kept };
        },
        // width-only re-typeset: metrics persist in the worker-held doc
        async relayout(newWidthPx) {
          if (s.disposed) throw superseded('relayout');
          const rid = nextId++;
          // the session measure moves now: an update() issued before this
          // resolves is queued behind it in the worker and must follow it
          width = newWidthPx;
          const held = heldKeys(view);
          const r = await request({ type: 'relayout', id: rid, docId: id, widthPx: newWidthPx,
                                    baseUrl: s.baseUrl, held }, undefined, [held.buffer]);
          if (s.disposed) throw superseded('relayout');
          // (rects only for a listener, as on the edit path: plan P3-05)
          const before = onUpgrade ? rectsOf(container) : null;
          const c = await commitTo(s, r);
          const ups = onUpgrade ? upgradeRecords(view, before) : [];
          onUpgrade?.(ups);
          Object.assign(handle, { diags: r.diags, diagnostics: r.diagnostics ?? [], heightPx: r.heightPx, timings: r.timings });
          return { get html() { return sessionHtml(view); }, diags: r.diags, diagnostics: r.diagnostics ?? [], heightPx: r.heightPx,
                   upgrades: ups, timings: r.timings, ranges: c.ranges, kept: c.kept };
        },
        // P1 (pages-design.md §2): sheets at the page measure, from a fork
        // (the live document stays as it is)
        paginate: (spec) => paginateOf(s, spec),
        // print-to-PDF: the print behaviour's (behaviors/print.mjs)
        print(printOpts) {
          if (!s.exposed.print) return Promise.reject(new Error('print: no print behavior installed'));
          return s.exposed.print(printOpts);
        },
        // this document only: its behaviours, copy and overlay go, the worker
        // frees it; the container keeps the last view
        dispose: () => disposeSession(s),
      };
      return handle;
    },
    // the handle-less view of a container's session (null: none)
    sessionOf(container) {
      return sessions.get(container)?.view ?? null;
    },
    dispose() {
      engineDisposed = true;
      for (const s of [...sessions.values()]) disposeSession(s);
      for (const p of pending.values()) p.reject(new Error('engine disposed'));
      pending.clear();
      worker.terminate();
      hlWorker?.terminate();
      hlWorker = null;
    },
  };
}
