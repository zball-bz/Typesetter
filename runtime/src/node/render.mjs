// Node-side .tsm → semantic HTML (pages-design.md §3): the build-time half
// of the engine, shared by tools/export-static.mjs and site generators
// (eleventy-plugin-style integrations). One wasm module per process; doc
// handles are transient. No browser, no canvas, no typeset pass — the
// output is the resolver-complete semantic page with static token spans.
import { execute } from '../worker/executor.mjs';
import { ResourceHost } from '../shared/resources/host.mjs';
import { tokenProvider } from '../shared/resources/providers/tokens.mjs';
import { checkAbi, compiledOf, fragmentsOf } from '../shared/abi.mjs';
import { decodeRequest, encodeAnswer } from '../shared/rescodec.mjs';
import { RES_KINDS } from '../shared/resources.gen.mjs';
import { settingsFromOptions } from '../shared/settings.gen.mjs';
import { moduleGraph } from './module-graph.mjs';

let modPromise = null;
let session = 0;
const isWasmTrap = (e) => e instanceof WebAssembly.RuntimeError || e?.name === 'RuntimeError';
const resetWasm = () => { modPromise = null; session = 0; };
const tryFreeDoc = (M, doc) => {
  try { M._tsr_doc_free(doc); } catch { /* ignore unwind failure on trap */ }
};
function getMod() {
  modPromise ??= import('../../../engine/build-wasm/typesetter.js')
    .then((m) => m.default())
    .then((M) => { checkAbi(M); return M; })
    .catch((e) => { resetWasm(); throw e; });
  return modPromise;
}

function withMalloc(M, bytes, fn) {
  const n = bytes.length || 1;
  const p = M._malloc(n);
  if (!p) throw new Error(`wasm allocation failed (${n} bytes)`);
  try {
    if (bytes.length) M.HEAPU8.set(bytes, p);
    return fn(p, bytes.length);
  } finally {
    M._free(p);
  }
}

// (plan P3-35) the engine's front end, for tools: a document's AST JSON
// (tsr_parse_json; spans are UTF-8 byte offsets) and its syntax tokens;
// opts.settings: the settings document (its source.* rows: front matter)
async function frontEnd(fn, source, settings) {
  const M = await getMod();
  const p = M.stringToNewUTF8(String(source));
  const s = M.stringToNewUTF8(settings ? JSON.stringify(settings) : '');
  try {
    return JSON.parse(M.UTF8ToString(M[fn](p, s)));
  } catch (e) {
    if (isWasmTrap(e)) resetWasm();
    throw e;
  } finally {
    try { M._free(p); } catch {}
    try { M._free(s); } catch {}
  }
}
export const parseTsm = (source, { settings } = {}) => frontEnd('_tsr_parse_json', source, settings);
export const syntaxTokens = (source, { settings } = {}) => frontEnd('_tsr_syntax_tokens', source, settings);

// → { html, diagnostics, ok, manifest, settings, css, docinfo } (plan P3-21;
// design T9 A2; `diags` is diagnostics' older name). ok=false on ingest
// failure or error-severity diagnostics. css: the page's stylesheet from the
// rules (plan P3-01). manifest: everything the document references — its
// images (the engine's references product), its execution loads (the
// resource host's log: #bibliography, $.load) and the fonts the host
// declared (opts.fonts) — [{ url, ref, role, source, status, requester }]
// (ref: the reference as the document wrote it; url: where it resolved).
// settings: the effective settings document. docinfo: { lang, title }.
// labels (plan P3-31): its labels product — the manifest a project's other
// documents read (opts.inputs: {labels: '[manifest, …]'} is the reverse).
// contents (post-P5): its contents — [{class, level, number, anchor, id, title,
// html}], each outline entry in document order, its number as the document
// formats it, its title as inline HTML the way a contents entry copies it.
// opts.settings: the settings document (docs/settings-table.md; opts.lang is
// sugar for doc.lang). opts.baseDir / opts.rootDir: where document resources
// resolve — relative paths against baseDir, /site-root paths against rootDir
// (defaults: process.cwd()). opts.host: a ResourceHost of the caller's
// (its providers and cache), else one per process; opts.providers:
// [{ kind, provider }] registered for this render.
let defaultHost = null;
// (plan P3-36; design T7 S14) the bundle: besides the fields above, result —
// the semantic RenderResult ({head: {lang, title, idPrefix, profile}, html,
// anchors: [{id, label, cls}]}), resources (the manifest), styles ({contract,
// theme, rules}: the page's CSS, the engine's) and profile. opts.profile:
// 'page' (default) or 'feed' — formulas as their source (render.math:
// source, unless the settings say otherwise). exportStatic (./export.mjs)
// turns a bundle into a page.
let pageCss = null;
const pageStyles = () => (pageCss ??= import('../main/shell.mjs').then((m) => ({ contract: m.TSR_CSS, theme: m.THEME_CSS })));

export async function renderTsm(source, opts = {}) {
  const rawProfile = opts.profile ?? opts.settings?.render?.profile ?? 'page';
  const profile = rawProfile === 'feed' ? 'feed' : 'page';
  const rIn = opts.settings?.render ?? {};
  opts = {
    ...opts,
    settings: {
      ...(opts.settings ?? {}),
      render: {
        ...rIn,
        profile,
        ...(profile === 'feed' && rIn.math === undefined ? { math: 'source' } : {}),
      },
    },
  };
  const M = await getMod();
  const doc = M._tsr_doc_new();
  // one Session per process (plan P1-21): code tokens answered once are reused
  M._tsr2_doc_attach(doc, (session ||= M._tsr2_session_new(0)));  // (null: the default budget)
  try {
    // one settings document (plan P1-03); opts.lang stays as sugar for doc.lang
    const settings = settingsFromOptions(opts);
    const trust = settings?.exec?.trust === 'safe' ? 'safe' : 'trusted';
    const allowRawHtml = trust === 'safe' ? false : settings?.render?.allowRawHtml === true;
    const cfg = M.stringToNewUTF8(JSON.stringify(settings));
    M._tsr2_set_config(doc, cfg);
    M._free(cfg);
    const srcPtr = M.stringToNewUTF8(String(source));
    M._tsr_compile(doc, srcPtr);
    M._free(srcPtr);
    const { resolve } = await import('node:path');
    const rootDir = resolve(opts.rootDir ?? process.cwd());
    let host = opts.host ?? (defaultHost ??= new ResourceHost().register('codeTokens', tokenProvider));
    if (opts.providers?.length) {
      const own = new ResourceHost({ cache: host.cache }).register('codeTokens', tokenProvider);
      for (const { kind, provider } of opts.providers) own.register(kind, provider);
      host = own;
    }
    const jobOf = () => host.job({ bases: { doc: resolve(opts.baseDir ?? rootDir) }, root: rootDir, trust });
    const job = jobOf();
    const imported = {};
    const declaredFonts = [];
    const compileTemplate = (tplSource) => {
      const tdoc = M._tsr_doc_new();
      M._tsr2_doc_attach(tdoc, session);
      const tCfg = M.stringToNewUTF8(JSON.stringify({ exec: { trust: 'trusted' } }));
      if (tCfg) {
        try { M._tsr2_set_config(tdoc, tCfg); } finally { M._free(tCfg); }
      }
      const p = M.stringToNewUTF8(String(tplSource));
      try {
        M._tsr_compile(tdoc, p);
        return compiledOf(M, tdoc, { eager: true });
      } finally {
        M._free(p);
        tryFreeDoc(M, tdoc);
      }
    };
    const ops = await execute(compiledOf(M, doc), {
      host: job,
      parse: fragmentsOf(M),
      inputs: imported,
      trust,
      allowRawHtml,
      templates: opts.templates,
      allowFrontMatterTemplate: opts.allowFrontMatterTemplate,
      compileTemplate,
      fontsOut: declaredFonts,
      check: opts.policy?.checkExecution ? jobOf : null,
    });
    const inputs = { ...(opts.inputs ?? {}) };
    if (imported.labels?.length) {
      const inner = (inputs.labels ?? '').trim().replace(/^\[|\]$/g, '').trim();
      inputs.labels = `[${[inner, ...imported.labels].filter(Boolean).join(',')}]`;
    }
    const allFonts = [...(opts.fonts ?? []), ...declaredFonts];
    if (!inputs.mathFonts) {
      const { readFileSync } = await import('node:fs');
      const blobs = [];
      for (const f of allFonts) {
        const metricsRef = f?.metricsUrl || f?.metrics;
        if (f?.role !== 'math' || !metricsRef) continue;
        try {
          blobs.push(await job.load(String(metricsRef), { as: 'bytes', role: 'font-metrics', source: 'template' }));
        } catch {
          if (opts.fonts?.includes(f)) {
            try { blobs.push(readFileSync(resolve(rootDir, String(metricsRef)))); } catch {}
          }
        }
      }
      if (blobs.length) inputs.mathFonts = new Uint8Array(Buffer.concat(blobs));
    }
    for (const [name, value] of Object.entries(inputs)) {
      if (typeof value !== 'string' && !(value instanceof Uint8Array)) continue;
      const n = M.stringToNewUTF8(name);
      if (!n) throw new Error('wasm allocation failed for input name');
      try {
        const bytes = typeof value === 'string' ? new TextEncoder().encode(value) : value;
        withMalloc(M, bytes, (p, len) => M._tsr2_set_input(doc, n, p, len));
      } finally {
        M._free(n);
      }
    }
    const ingested = withMalloc(M, ops, (opsPtr, len) => M._tsr_ingest(doc, opsPtr, len) === 0);
    if (!ingested) {
      const diagnostics = M.UTF8ToString(M._tsr_diags(doc));
      return { html: '', css: '', diagnostics, diags: diagnostics, ok: false, manifest: job.manifest(), settings: {}, docinfo: {}, trust };
    }
    const product = (name) => {
      const p = M.stringToNewUTF8(name);
      const out = M.UTF8ToString(M._tsr2_product(doc, p));
      M._free(p);
      return out;
    };
    const productGet = (name, getOpts) => {
      const n = M.stringToNewUTF8(name);
      const op = getOpts ? M.stringToNewUTF8(JSON.stringify(getOpts)) : 0;
      if (!n || (getOpts && !op)) {
        if (n) M._free(n);
        if (op) M._free(op);
        throw new Error('wasm allocation failed for product name');
      }
      try {
        const p = M._tsr2_get(doc, n, op);
        const len = new DataView(M.HEAPU8.buffer).getUint32(p, true);
        return new TextDecoder().decode(M.HEAPU8.subarray(p + 4, p + 4 + len));
      } finally {
        M._free(n);
        if (op) M._free(op);
      }
    };
    if (opts.labelsOnly) {
      const diagnostics = M.UTF8ToString(M._tsr_diags(doc));
      const resolved = JSON.parse(product('settings'));
      const docinfo = JSON.parse(product('docinfo'));
      const labels = product('labels');
      return { html: '', css: '', diagnostics, diags: diagnostics, ok: !/^error /m.test(diagnostics),
               manifest: job.manifest(), settings: resolved, docinfo, labels, contents: [], profile, trust };
    }
    const p = M._tsr2_requests(doc, 1 << RES_KINDS.codeTokens.id);
    const len = new DataView(M.HEAPU8.buffer).getUint32(p, true);
    const req = decodeRequest(M.HEAPU8.slice(p + 4, p + 4 + len));
    const rows = req.kinds.codeTokens ?? [];
    if (rows.length) {
      const ans = await job.answer({ batch: req.batch, mks: req.mks, kinds: { codeTokens: rows } });
      const bytes = encodeAnswer(ans);
      withMalloc(M, bytes, (ap, alen) => {
        const rc = M._tsr2_provide(doc, ap, alen);
        if (rc !== 0) throw new Error(`tsr2_provide rejected answer (${rc})`);
      });
    }
    const html = M.UTF8ToString(M._tsr_render_semantic(doc));
    const css = M.UTF8ToString(M._tsr2_render_css(doc));
    const paintCss = productGet('paintcss', { view: 'semantic' });
    // the manifest: the images the engine knows of, the loads, the fonts
    const manifest = [];
    for (const line of product('references').split('\n').filter(Boolean)) {
      const r = JSON.parse(line);
      manifest.push({ url: r.src, ref: r.src, role: r.role, source: 'doc', status: r.allowed ? 'referenced' : 'denied', requester: 'image' });
    }
    const loads = job.manifest();
    manifest.push(...loads);
    // a #use module's own imports (requester 'import'): the JavaScript
    // engine loads them, not the host, so the module graph names them — a
    // page that publishes the module publishes them beside it
    const listed = new Set(manifest.map((m) => m.url));
    for (const m of loads) {
      if (m.role !== 'module' || m.status !== 'ok' || /^[a-z][a-z0-9+.-]*:/i.test(m.url)) continue;
      for (const file of (await moduleGraph(m.url)).files) {
        if (listed.has(file)) continue;
        listed.add(file);
        manifest.push({ url: file, role: 'module', source: m.source, status: 'ok', requester: 'import' });
      }
    }
    for (const f of opts.fonts ?? []) {
      if (f?.src) manifest.push({ url: String(f.src), role: 'font', source: 'host', status: 'declared', requester: 'host' });
      if (f?.metrics) manifest.push({ url: String(f.metrics), role: 'font-metrics', source: 'host', status: 'declared', requester: 'host' });
    }
    for (const f of declaredFonts) {
      if (f?.src) manifest.push({ url: String(f.src), role: 'font', source: 'template', status: 'declared', requester: 'template' });
      const metricsRef = f?.metricsUrl || f?.metrics;
      if (metricsRef) manifest.push({ url: String(metricsRef), role: 'font-metrics', source: 'template', status: 'declared', requester: 'template' });
    }
    const diagnostics = M.UTF8ToString(M._tsr_diags(doc));
    const resolved = JSON.parse(product('settings'));
    const docinfo = JSON.parse(product('docinfo'));
    const labels = product('labels');  // (plan P3-31) its labels product (a project's manifest)
    // (plan P3-36) the anchors the page carries: its labels, as ids
    const idPrefix = resolved.render?.idPrefix ?? 'tsr-';
    let anchors = [];
    try {
      anchors = (JSON.parse(labels).labels ?? []).map((l) => ({ id: idPrefix + l.anchor, label: l.label, cls: l.class }));
    } catch { /* no labels product */ }
    // (post-P5) its contents: each outline entry (a heading) in document
    // order, its number as the document formats it, its title as text and
    // as inline HTML, its id on the page — a host's navigation
    let contents = [];
    try {
      contents = (JSON.parse(product('contents')).entries ?? []).map((t) => ({ ...t, id: idPrefix + t.anchor }));
    } catch { /* no contents product */ }
    const { contract, theme } = await pageStyles();
    return { html, css, diagnostics, diags: diagnostics, ok: !/^error /m.test(diagnostics), manifest,
             settings: resolved, docinfo, labels, contents, profile, trust,
             result: { head: { lang: docinfo.lang ?? '', title: docinfo.title ?? '', idPrefix, profile }, html, anchors },
             resources: manifest, styles: { contract, theme, rules: css, paint: paintCss },
             // (plan P5-01; Spec 02) declared webfonts + math faces
             fonts: allFonts.filter((f) => f?.family && f.src)
               .map((f) => ({
                 family: String(f.family),
                 src: String(f.src),
                 ...(f.weight ? { weight: String(f.weight) } : {}),
                 ...(f.style ? { style: String(f.style) } : {}),
                 role: String(f.role || 'body'),
               })) };
  } catch (e) {
    if (isWasmTrap(e)) resetWasm();
    throw e;
  } finally {
    tryFreeDoc(M, doc);
  }
}
