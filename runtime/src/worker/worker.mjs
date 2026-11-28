// Engine host — module worker (architecture §4.1; v2 Phase 1B).
import createTypesetter from '../../../engine/build-wasm/typesetter.js';
import { execute } from './executor.mjs';
import { CanvasMeasurer } from './canvas_measure.mjs';
import { checkAbi, compiledOf, compileTemplateWithWasm, fragmentsOf } from '../shared/abi.mjs';
import { validFontFamily, validFontUrl } from '../shared/fonts-tokens.mjs';
import { ResourceHost } from '../shared/resources/host.mjs';
import { canvasProviders } from '../shared/resources/providers/canvas.mjs';
import { threadedTokenProvider as tokenProvider, attachHighlighter, detachHighlighter } from './hl-thread.mjs';
import { hyphProvider } from '../shared/resources/providers/hyph.mjs';
import { imageProvider } from '../shared/resources/providers/images.mjs';
import { htmlBoxProvider } from '../shared/resources/providers/html-boxes.mjs';
import { decodeRequest, encodeAnswer } from '../shared/rescodec.mjs';
import { POLICY } from '../shared/settings.gen.mjs';

const policy = { ...POLICY };
const UTF8_DEC = new TextDecoder();
const UTF8_ENC = new TextEncoder();

let modPromise = null;
let handed = null;
let handOver = null;
let onWasmErr = null;
let session = 0;
let instanceEpoch = 0;
let maxGenSeen = 0;
let genOffset = 0;
let hlRequested = false;

const wasmUrl = new URL('../../../engine/build-wasm/typesetter.wasm', import.meta.url);
const instantiateWasm = (imports, done) => {
  handed.then((module) => module
    ? WebAssembly.instantiate(module, imports).then((inst) => done(inst, module))
    : WebAssembly.instantiateStreaming(fetch(wasmUrl), imports)
      .then((r) => done(r.instance, r.module))
      .catch(() => fetch(wasmUrl).then((r) => {
        if (!r.ok) throw new Error(`wasm fetch HTTP ${r.status}`);
        return r.arrayBuffer();
      }).then((buf) => WebAssembly.instantiate(buf, imports))
        .then((r) => done(r.instance, r.module))))
    .catch((err) => onWasmErr?.(err));
  return {};
};

const getMod = () => {
  if (modPromise) return modPromise;
  modPromise = new Promise((resolve, reject) => {
    onWasmErr = reject;
    createTypesetter(handed ? { instantiateWasm } : {})
      .then((M) => { checkAbi(M); resolve(M); }, reject);
  }).catch((e) => {
    modPromise = null;
    handed = null;
    handOver = null;
    throw e;
  });
  return modPromise;
};

const host = new ResourceHost({ policy });
{
  const canvas = canvasProviders(new CanvasMeasurer());
  host.register('textWidth', canvas.textWidth).register('fontVmet', canvas.fontVmet)
    .register('fontInk', canvas.fontInk)
    .register('codeTokens', tokenProvider)
    .register('hyphPatterns', hyphProvider())
    .register('boxInfo', imageProvider({ get timeoutMs() { return policy.imageTimeoutMs; } }))
    .register('boxInfo', htmlBoxProvider({ get timeoutMs() { return policy.imageTimeoutMs; } }));
}
const jobOf = (baseUrl, trust = 'trusted') => host.job({ bases: { doc: baseUrl ?? self.location.href }, trust });

function sessionOf(M) {
  if (!session) {
    const p = M.stringToNewUTF8(JSON.stringify({ budgetBytes: policy.sessionBudgetBytes }));
    if (!p) throw new Error('wasm allocation failed for session config');
    session = M._tsr2_session_new(p);
    M._free(p);
  }
  return session;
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

function loadedFaces() {
  const out = [];
  for (const [key, st] of fontState) {
    if (!st.loaded) continue;
    const [family, weight, style, src] = key.split('|');
    let h = 2166136261;
    for (let i = 0; i < src.length; i++) h = Math.imul(h ^ src.charCodeAt(i), 16777619) >>> 0;
    out.push(`${family}|${weight}|${style}|${h.toString(16)}`);
  }
  return out.join('\n');
}

const fontState = new Map();
function loadFont(key, f, srcUrl) {
  const st = { loading: null };
  fontState.set(key, st);
  st.loading = (async () => {
    try {
      const ff = new FontFace(f.family, `url(${JSON.stringify(srcUrl)})`, {
        weight: f.weight ?? 'normal', style: f.style ?? 'normal',
      });
      await ff.load();
      self.fonts.add(ff);
      fontState.set(key, { loaded: true });
    } catch (e) {
      fontState.set(key, { failedAt: performance.now() });
      console.warn(`tsr: font failed to load: ${f.family}`, e);
    }
  })();
  return st.loading;
}

async function loadFonts(fonts, baseUrl) {
  const wait = [];
  const base = baseUrl ?? self.location.href;
  for (const f of fonts ?? []) {
    if (!f?.family || !f?.src) continue;
    const srcUrl = new URL(String(f.src), base).href;
    const key = `${f.family}|${f.weight ?? 'normal'}|${f.style ?? 'normal'}|${srcUrl}`;
    const st = fontState.get(key);
    if (st?.loaded) continue;
    if (st?.loading) wait.push(st.loading);
    else if (!st || performance.now() - st.failedAt > policy.fontRetryMs) wait.push(loadFont(key, f, srcUrl));
  }
  if (!wait.length) return;
  await Promise.race([Promise.allSettled(wait),
                      new Promise((r) => setTimeout(r, policy.fontDeadlineMs))]);
}

const mathMetrics = new Map();
const mathMetricsBytes = new Map();
const resolveMetricUrls = (fonts, baseUrl, job = null) => {
  const base = baseUrl ?? self.location.href;
  const out = [];
  for (const f of fonts ?? []) {
    if (f?.role !== 'math' || !(f?.metrics || f?.metricsUrl)) continue;
    const raw = String(f.metricsUrl ?? f.metrics);
    if (job) {
      const w = job.locator.resolve(raw, { source: 'doc', requester: 'font', use: 'load' });
      if (!w.denied && (w.url || w.file)) out.push(w.url ?? w.file);
    } else {
      out.push(new URL(raw, base).href);
    }
  }
  return out;
};

function resolveDeclaredFonts(fonts, job, baseUrl) {
  const base = baseUrl ?? self.location.href;
  const out = [];
  for (const f of fonts ?? []) {
    if (!f?.family || !validFontFamily(f.family)) continue;
    const rawSrc = f.src ? String(f.src).trim() : '';
    const hasMetrics = f.role === 'math' && !!(f.metricsUrl || f.metrics);
    if (!rawSrc && !hasMetrics) continue;
    let src = '';
    if (rawSrc) {
      if (!validFontUrl(rawSrc)) continue;
      const sw = job.locator.resolve(rawSrc, { source: 'doc', requester: 'font', use: 'load' });
      if (sw.denied) continue;
      src = sw.url ?? sw.file ?? new URL(rawSrc, base).href;
    }
    let metricsUrl = '';
    if (f.metricsUrl || f.metrics) {
      const mw = job.locator.resolve(String(f.metricsUrl ?? f.metrics), { source: 'doc', requester: 'font', use: 'load' });
      if (!mw.denied) metricsUrl = mw.url ?? mw.file ?? '';
    }
    if (!src && !metricsUrl) continue;
    out.push({
      ...f,
      src,
      ...(metricsUrl ? { metricsUrl, metrics: metricsUrl } : { metricsUrl: undefined, metrics: undefined }),
    });
  }
  return out;
}

function cachedMathFontsOf(fonts, baseUrl, job = null) {
  const urls = resolveMetricUrls(fonts, baseUrl, job);
  const blobs = [];
  const missing = [];
  for (const u of urls) {
    const b = mathMetricsBytes.get(u);
    if (b) blobs.push(b);
    else missing.push(u);
  }
  return { cached: blobs.length ? concatBytes(blobs) : null, missing };
}

function concatBytes(blobs) {
  const out = new Uint8Array(blobs.reduce((n, b) => n + b.length, 0));
  let at = 0;
  for (const b of blobs) {
    out.set(b, at);
    at += b.length;
  }
  return out;
}

async function mathFontsOf(fonts, baseUrl, job = null) {
  const urls = resolveMetricUrls(fonts, baseUrl, job);
  if (!urls.length) return null;
  for (const u of urls) {
    if (!mathMetrics.has(u)) {
      const loader = job
        ? job.load(u, { as: 'bytes', role: 'font-metrics', requester: 'font' }).then((bytes) => {
            if (bytes?.length) mathMetricsBytes.set(u, bytes);
            return bytes?.length ? bytes : null;
          })
        : fetch(u).then((r) => (r.ok ? r.arrayBuffer() : null)).then((b) => {
            const bytes = b ? new Uint8Array(b) : null;
            if (bytes) mathMetricsBytes.set(u, bytes);
            return bytes;
          });
      mathMetrics.set(u, loader.catch(() => null));
    }
  }
  const blobs = (await Promise.all(urls.map((u) => mathMetrics.get(u)))).filter(Boolean);
  return blobs.length ? concatBytes(blobs) : null;
}

const capCalls = new Map(); // rid → { resolve, reject, timer }
let nextRid = 1;
function askCapability(name, args, timeoutMs) {
  return new Promise((resolve, reject) => {
    const rid = nextRid++;
    const timer = setTimeout(() => {
      if (capCalls.delete(rid)) reject(new Error(`capability ${name}: timed out`));
    }, timeoutMs);
    capCalls.set(rid, { resolve, reject, timer });
    postMessage({ type: 'cap?', rid, name, args });
  });
}

function takeRequests(M, doc, kinds = 0) {
  const p = M._tsr2_requests(doc, kinds);
  const len = new DataView(M.HEAPU8.buffer).getUint32(p, true);
  return decodeRequest(M.HEAPU8.slice(p + 4, p + 4 + len));
}

function provideAnswer(M, doc, ans) {
  const bytes = encodeAnswer(ans);
  withMalloc(M, bytes, (p, len) => {
    const rc = M._tsr2_provide(doc, p, len);
    if (rc !== 0) throw new Error(`tsr2_provide rejected answer (${rc})`);
  });
}

async function measureLoop(M, doc, { tm = {}, baseUrl, job = jobOf(baseUrl), stale = () => false, scope } = {}) {
  const mark = (k, t0) => { tm[k] = (tm[k] ?? 0) + performance.now() - t0; };
  for (let round = 0; round < policy.maxRounds; round++) {
    if (stale()) return false;
    tm.rounds = round + 1;
    let t0 = performance.now();
    const done = M._tsr_typeset(doc) === 0;
    mark('engineMs', t0);
    if (done) return true;
    t0 = performance.now();
    const req = takeRequests(M, doc);
    mark('requestMs', t0);
    if (!Object.values(req.kinds).some((rows) => rows.length))
      throw new Error('typeset stalled: the engine asked for nothing');
    t0 = performance.now();
    const ans = await job.answer(req, { stale, tm, capability: askCapability, scope });
    if (!ans || stale()) return false;
    mark('providersMs', t0);
    t0 = performance.now();
    provideAnswer(M, doc, ans);
    mark('requestMs', t0);
  }
  throw new Error('typeset did not converge');
}

function buildResult(M, doc, tm, held) {
  const t0 = performance.now();
  const keys = held instanceof Uint8Array ? held : new Uint8Array(0);
  const p = keys.length
    ? withMalloc(M, keys, (kp) => M._tsr2_render_result(doc, kp, keys.length / 16))
    : M._tsr2_render_result(doc, 0, 0);
  if (!p) throw new Error('render_result failed: null pointer');
  const heap = M.HEAPU8;
  if (p + 4 > heap.byteLength) throw new Error('render_result header out of bounds');
  const dv = new DataView(heap.buffer);
  const len = dv.getUint32(p, true);
  const base = p + 4;
  if (len < 12 || base + len > heap.byteLength) throw new Error('render_result frame out of bounds');
  const hl = dv.getUint32(base + 4, true);
  if (12 + hl > len) throw new Error('render_result head out of bounds');
  const n = dv.getUint32(base + 8 + hl, true);
  const tableEnd = 12 + hl + 56 * n;
  if (tableEnd > len) throw new Error('render_result table out of bounds');
  let headGen = null;
  const headSlice = heap.subarray(base + 8, base + 8 + hl);
  const headPrefix = UTF8_DEC.decode(headSlice.subarray(0, Math.min(hl, 64)));
  const gm = /"generation"\s*:\s*(\d+)/.exec(headPrefix);
  if (gm) {
    headGen = Number(gm[1]);
  } else {
    try {
      const head = JSON.parse(UTF8_DEC.decode(headSlice));
      if (typeof head.generation === 'number') headGen = head.generation;
    } catch { /* head parse is best-effort for gen tracking */ }
  }
  const frame = heap.slice(base, base + tableEnd).buffer;
  const html = M.UTF8ToString(base + tableEnd, len - tableEnd);
  if (tm) tm.renderMs = performance.now() - t0;
  const diags = M.UTF8ToString(M._tsr_diags(doc));
  const diagnostics = diagnosticsOf(M, doc);
  const heightPx = M._tsr_doc_height_px(doc);
  const lang = docLangOf(M, doc);
  return { frame, html, diags, diagnostics, heightPx, timings: tm, lang, headGen };
}

function postBuiltResult(ids, built) {
  if (built.headGen !== null) maxGenSeen = Math.max(maxGenSeen, genOffset + built.headGen);
  const { frame, html, diags, diagnostics, heightPx, timings, lang } = built;
  ids.forEach((id, k) => {
    const f = k === ids.length - 1 ? frame : frame.slice(0);
    postMessage({
      type: 'result', id, frame: f, html, diags, diagnostics, heightPx, timings, lang,
      generationOffset: genOffset, instanceEpoch,
    }, [f]);
  });
}

function postResult(M, doc, ids, tm, held) {
  postBuiltResult(ids, buildResult(M, doc, tm, held));
}

function setInputs(M, doc, inputs) {
  for (const [name, value] of Object.entries(inputs ?? {})) {
    if (typeof value !== 'string' && !(value instanceof Uint8Array)) continue;
    const n = M.stringToNewUTF8(name);
    if (!n) throw new Error('wasm allocation failed for input name');
    try {
      const bytes = typeof value === 'string' ? UTF8_ENC.encode(value) : value;
      withMalloc(M, bytes, (p, len) => M._tsr2_set_input(doc, n, p, len));
    } finally {
      M._free(n);
    }
  }
}

function mergeInputs(given, imported) {
  const out = { ...(given ?? {}) };
  if (imported?.labels?.length) {
    const inner = (out.labels ?? '').trim().replace(/^\[|\]$/g, '').trim();
    out.labels = `[${[inner, ...imported.labels].filter(Boolean).join(',')}]`;
  }
  return out;
}

function productOf(M, doc, name, opts) {
  const n = M.stringToNewUTF8(name);
  const op = opts ? M.stringToNewUTF8(JSON.stringify(opts)) : 0;
  if (!n || (opts && !op)) {
    if (n) M._free(n);
    if (op) M._free(op);
    throw new Error('wasm allocation failed for product name');
  }
  try {
    const p = M._tsr2_get(doc, n, op);
    const len = new DataView(M.HEAPU8.buffer).getUint32(p, true);
    return UTF8_DEC.decode(M.HEAPU8.subarray(p + 4, p + 4 + len));
  } finally {
    M._free(n);
    if (op) M._free(op);
  }
}

const diagnosticsOf = (M, doc) => JSON.parse(productOf(M, doc, 'diagnostics') || '[]');

function docLangOf(M, doc) {
  const p = M.stringToNewUTF8('docinfo');
  if (!p) return '';
  const out = M.UTF8ToString(M._tsr2_product(doc, p));
  M._free(p);
  try { return JSON.parse(out).lang ?? ''; } catch { return ''; }
}

const postError = (ids, message) => {
  for (const id of ids) postMessage({ type: 'error', id, message });
};

const isWasmTrap = (e) => e instanceof WebAssembly.RuntimeError || e?.name === 'RuntimeError';
const tryFreeDoc = (M, doc) => {
  if (doc === undefined) return;
  try { M._tsr_doc_free(doc); } catch { /* ignore unwind failure on trap */ }
};

function resetWasmRuntime() {
  modPromise = null;
  handed = null;
  handOver = null;
  session = 0;
  instanceEpoch++;
  genOffset = maxGenSeen;
  hlRequested = false;
  for (const sess of sessions.values()) sess.doc = undefined;
  for (const [rid, c] of capCalls.entries()) {
    clearTimeout(c.timer);
    c.reject(new Error('wasm runtime reset'));
    capCalls.delete(rid);
  }
}

const sessions = new Map(); // docKey → { key, queue, running, pumping, disposed, gen, doc }
const MERGES = new Set(['update', 'relayout']);

function enqueue(key, job) {
  let s = sessions.get(key);
  if (!s) {
    if (job.kind === 'dispose') return;
    sessions.set(key, (s = { key, queue: [], running: null, pumping: false, disposed: false, gen: 0, docVersion: 0, doc: undefined }));
  }
  if (s.disposed) {
    if (job.ids?.length) postError(job.ids, `${job.kind}: doc disposed`);
    return;
  }
  if (job.kind === 'dispose') {
    s.disposed = true;
    s.gen++;
    for (const q of s.queue.splice(0)) postError(q.ids, `${q.kind}: doc disposed`);
  } else if (s.running && MERGES.has(job.kind) && s.running.kind === job.kind) {
    s.gen++;
  }
  const last = s.queue[s.queue.length - 1];
  if (last && MERGES.has(job.kind) && last.kind === job.kind) {
    job.ids = [...last.ids, ...job.ids];
    s.queue[s.queue.length - 1] = job;
  } else {
    s.queue.push(job);
  }
  if (!s.pumping) pump(key, s);
}

async function pump(key, s) {
  if (s.pumping) return;
  s.pumping = true;
  try {
    await providersReady;
    while (s.queue.length) {
      const job = s.queue.shift();
      s.running = job;
      const gen = s.gen;
      const stale = () => s.gen !== gen;
      let done = true;
      try {
        done = await RUN[job.kind](s, job, stale);
      } catch (e) {
        if (isWasmTrap(e)) resetWasmRuntime();
        postError(job.ids, String(e?.stack || e));
      }
      s.running = null;
      if (done === false) {
        const next = s.queue.find((j) => j.kind === job.kind);
        if (next) next.ids = [...job.ids, ...next.ids];
        else postError(job.ids, `${job.kind}: superseded`);
      }
    }
    if (s.disposed) sessions.delete(key);
  } finally {
    s.pumping = false;
  }
}

const turn = new MessageChannel();
const turnWaiters = [];
turn.port1.onmessage = () => turnWaiters.shift()?.();
const yieldTurn = () => new Promise((resolve) => {
  turnWaiters.push(resolve);
  turn.port2.postMessage(0);
});

async function runTypeset(s, { ids, msg }, stale) {
  const { source, settings, progressive, fontFaces, baseUrl, inputs } = msg;
  const tm = {};
  const mark = (k, t0) => { tm[k] = performance.now() - t0; };
  const tCold0 = performance.now();
  const needsMath = !inputs?.mathFonts && (fontFaces ?? []).some((f) => f?.role === 'math' && (f?.metrics || f?.metricsUrl));
  const fontsP = loadFonts(fontFaces, baseUrl);
  const mathP = needsMath ? mathFontsOf(fontFaces, baseUrl) : Promise.resolve(null);
  const M = await getMod();
  mark('moduleMs', tCold0);
  if (stale() || s.disposed) return false;
  let doc = M._tsr_doc_new();
  M._tsr2_doc_attach(doc, sessionOf(M));
  try {
    let facesSnap = loadedFaces();
    const applyCfg = () => {
      const hostCfg = { ...(settings?.host ?? {}), loadedFaces: facesSnap };
      const cfg = M.stringToNewUTF8(JSON.stringify({ ...(settings ?? {}), host: hostCfg }));
      if (!cfg) throw new Error('wasm allocation failed for config');
      try { M._tsr2_set_config(doc, cfg); } finally { M._free(cfg); }
    };
    applyCfg();
    let t0 = performance.now();
    const srcPtr = M.stringToNewUTF8(source);
    if (!srcPtr) throw new Error('wasm allocation failed for source');
    try { M._tsr_compile(doc, srcPtr); } finally { M._free(srcPtr); }
    mark('compileMs', t0);

    const codelangs = JSON.parse(productOf(M, doc, 'codelangs') || '[]');
    if (codelangs.length) {
      if (!hlRequested) {
        hlRequested = true;
        postMessage({ type: 'need-hl' });
      }
      for (const tag of codelangs) tokenProvider.prefetch(tag);
    }

    const effectiveCfg = JSON.parse(productOf(M, doc, 'settings') || '{}');
    const trust = effectiveCfg?.exec?.trust === 'safe' ? 'safe' : (settings?.exec?.trust === 'safe' ? 'safe' : 'trusted');
    s.trust = trust;
    s.baseUrl = baseUrl;
    const allowRawHtml = trust === 'safe' ? false : (effectiveCfg?.render?.allowRawHtml ?? settings?.render?.allowRawHtml ?? false);
    const compileTemplate = (tplSource) => compileTemplateWithWasm(M, sessionOf(M), tplSource);

    t0 = performance.now();
    const job = jobOf(baseUrl, trust);
    const imported = {};
    const declaredFonts = [];
    const ops = await execute(compiledOf(M, doc), {
      host: job,
      parse: fragmentsOf(M),
      inputs: imported,
      trust,
      allowRawHtml,
      templates: msg.templates,
      allowFrontMatterTemplate: msg.allowFrontMatterTemplate,
      frontMatterTemplates: msg.frontMatterTemplates,
      compileTemplate,
      fontsOut: declaredFonts,
      check: policy.checkExecution ? () => jobOf(baseUrl, trust) : null,
    });
    mark('executeMs', t0);
    const resolvedDeclFonts = declaredFonts.length ? resolveDeclaredFonts(declaredFonts, job, baseUrl) : [];
    const webDeclFonts = resolvedDeclFonts.filter((f) => f.src);
    let declFontsP = null;
    if (webDeclFonts.length) {
      declFontsP = loadFonts(webDeclFonts, baseUrl);
      postMessage({ type: 'fonts', fonts: webDeclFonts });
    }
    const { cached: cachedDeclMath, missing: missingDeclMath } = cachedMathFontsOf(resolvedDeclFonts, baseUrl, job);
    const preloadedMath = await mathP;
    await yieldTurn();
    if (stale() || s.disposed) { tryFreeDoc(M, doc); return false; }
    const declared = mergeInputs(inputs, imported);
    const initBlobs = [declared.mathFonts, preloadedMath, cachedDeclMath].filter((b) => b?.length);
    if (initBlobs.length) {
      declared.mathFonts = initBlobs.length === 1 ? initBlobs[0] : concatBytes(initBlobs);
    }
    setInputs(M, doc, declared);
    t0 = performance.now();
    const ok = withMalloc(M, ops, (opsPtr, len) => M._tsr_ingest(doc, opsPtr, len) === 0);
    mark('ingestMs', t0);
    if (!ok) throw new Error('ops ingest failed: ' + M.UTF8ToString(M._tsr_diags(doc)));

    if (progressive !== false) {
      const html = M.UTF8ToString(M._tsr_render_semantic(doc));
      const stylesCss = productOf(M, doc, 'paintcss', { view: 'semantic' });
      const lang = docLangOf(M, doc);
      for (const id of ids) postMessage({ type: 'semantic', id, html, stylesCss, lang });
    }

    const tFonts0 = performance.now();
    await fontsP;
    if (declFontsP) await declFontsP;
    tm.fontsMs = performance.now() - tFonts0;
    if (stale() || s.disposed) { tryFreeDoc(M, doc); return false; }
    const afterFaces = loadedFaces();
    if (afterFaces !== facesSnap) {
      facesSnap = afterFaces;
      applyCfg();
    }

    if (!(await measureLoop(M, doc, { tm, job, stale, scope: s.key }))) {
      tryFreeDoc(M, doc);
      return false;
    }
    const built = buildResult(M, doc, tm, msg.held);
    const oldDoc = s.doc;
    s.doc = doc;
    s.docId = msg.docId ?? ids[0];
    doc = undefined;
    const myVersion = ++s.docVersion;
    tryFreeDoc(M, oldDoc);
    postBuiltResult(ids, built);

    if (missingDeclMath.length && !s.disposed) {
      const mathDeclFonts = resolvedDeclFonts.filter((f) => f?.role === 'math' && (f?.metricsUrl || f?.metrics));
      mathFontsOf(mathDeclFonts, baseUrl, job).then((fetched) => {
        if (s.disposed || s.docVersion !== myVersion || !fetched?.length) return;
        const all = [inputs?.mathFonts, preloadedMath, fetched].filter((b) => b?.length);
        const merged = all.length === 1 ? all[0] : concatBytes(all);
        enqueue(s.key, {
          kind: 'hotMathFonts',
          ids: [],
          msg: { version: myVersion, mathFonts: merged, baseUrl, held: msg.held, trust },
        });
      }).catch(() => {});
    }
    return true;
  } catch (e) {
    if (doc !== undefined) tryFreeDoc(M, doc);
    throw e;
  }
}

function forkDocInput(M, doc, patch, name, bytes) {
  const p = M.stringToNewUTF8(JSON.stringify(patch ?? {}));
  const n = M.stringToNewUTF8(String(name));
  if (!p || !n) {
    if (p) M._free(p);
    if (n) M._free(n);
    return undefined;
  }
  try {
    return withMalloc(M, bytes, (bp, blen) => M._tsr2_doc_fork_input(doc, p, n, bp, blen)) || undefined;
  } finally {
    M._free(p);
    M._free(n);
  }
}

async function runHotMathFonts(s, { msg }, stale) {
  const M = await getMod();
  if (s.disposed || s.doc === undefined || s.docVersion !== msg.version) return true;
  let doc = forkDocInput(M, s.doc, {}, 'mathFonts', msg.mathFonts);
  if (doc === undefined) return true;
  try {
    const job = jobOf(msg.baseUrl, msg.trust ?? s.trust ?? 'trusted');
    if (!(await measureLoop(M, doc, { baseUrl: msg.baseUrl, job, stale, scope: s.key }))) return false;
    const built = buildResult(M, doc, undefined, msg.held);
    const oldDoc = s.doc;
    s.doc = doc;
    doc = undefined;
    tryFreeDoc(M, oldDoc);
    if (built.headGen !== null) maxGenSeen = Math.max(maxGenSeen, genOffset + built.headGen);
    const { frame, html, diags, diagnostics, heightPx, timings, lang } = built;
    postMessage({
      type: 'reframe', docId: s.docId, frame, html, diags, diagnostics, heightPx, timings, lang,
      generationOffset: genOffset, instanceEpoch,
    }, [frame]);
    return true;
  } finally {
    if (doc !== undefined) tryFreeDoc(M, doc);
  }
}

function forkDoc(M, doc, patch) {
  const p = M.stringToNewUTF8(JSON.stringify(patch));
  const f = M._tsr2_doc_fork(doc, p);
  M._free(p);
  return f || undefined;
}

async function runPaginate(s, { ids, msg }) {
  const { pageWidthPx, pageHeightPx, marginPx, baseUrl, idPrefix } = msg;
  const M = await getMod();
  if (s.doc === undefined) return postError(ids, 'paginate: doc disposed');
  const hasW = Number.isFinite(pageWidthPx) && pageWidthPx > 0;
  const hasH = Number.isFinite(pageHeightPx) && pageHeightPx > 0;
  const hasM = Number.isFinite(marginPx) && marginPx >= 0;
  const pagePatch = {};
  if (hasW) {
    pagePatch.width = pageWidthPx;
    pagePatch.size = '';
  }
  if (hasH) pagePatch.height = pageHeightPx;
  if (hasM) {
    pagePatch.margin = marginPx;
    pagePatch.margins = '';
  }
  const patch = {
    ...(Object.keys(pagePatch).length ? { page: pagePatch } : {}),
    ...(idPrefix ? { render: { idPrefix } } : {}),
  };
  const doc = forkDoc(M, s.doc, patch);
  if (doc === undefined) return postError(ids, 'paginate: cannot fork the document');
  try {
    const forkGeom = JSON.parse(productOf(M, doc, 'pagegeom', hasH ? { pageHeightPx } : undefined) || 'null');
    const measureW = hasW ? pageWidthPx : (forkGeom?.printableW > 0 ? forkGeom.printableW : 666);
    M._tsr_set_width(doc, measureW);
    M._tsr2_set_paged(doc, 1);
    const bu = baseUrl ?? s.baseUrl;
    await measureLoop(M, doc, { baseUrl: bu, job: jobOf(bu, s.trust ?? 'trusted'), scope: s.key });
    const opts = hasH ? { pageHeightPx } : undefined;
    const html = productOf(M, doc, 'paged', opts);
    const paintCss = productOf(M, doc, 'paintcss', { view: 'paged', ...(hasH ? { pageHeightPx } : {}) });
    const pageGeom = JSON.parse(productOf(M, doc, 'pagegeom', opts) || 'null');
    let container = null;
    try { container = JSON.parse(productOf(M, doc, 'container') || 'null'); } catch {}
    const diags = M.UTF8ToString(M._tsr_diags(doc));
    const diagnostics = diagnosticsOf(M, doc);
    for (const id of ids) {
      postMessage({ type: 'result', id, html, paintCss, pageGeom, container, diags, diagnostics, heightPx: 0 });
    }
  } finally {
    tryFreeDoc(M, doc);
  }
}

async function runRelayout(s, { ids, msg }, stale) {
  const M = await getMod();
  if (s.doc === undefined) return postError(ids, 'relayout: doc disposed');
  const bu = msg.baseUrl ?? s.baseUrl;
  const jb = jobOf(bu, s.trust ?? 'trusted');
  const patch = { host: { width: msg.widthPx } };
  const p = M.stringToNewUTF8(JSON.stringify(patch));
  const rc = M._tsr2_set_config(s.doc, p);
  M._free(p);
  if (rc === 0) {
    const tm = {};
    if (!(await measureLoop(M, s.doc, { tm, baseUrl: bu, job: jb, stale, scope: s.key }))) return false;
    postResult(M, s.doc, ids, tm, msg.held);
    return;
  }
  let doc = forkDoc(M, s.doc, patch);
  if (doc === undefined) return postError(ids, 'relayout: cannot fork the document');
  try {
    const ok = await measureLoop(M, doc, { baseUrl: bu, job: jb, stale, scope: s.key });
    if (!ok) return false;
    const built = buildResult(M, doc, undefined, msg.held);
    const oldDoc = s.doc;
    s.doc = doc;
    doc = undefined;
    tryFreeDoc(M, oldDoc);
    postBuiltResult(ids, built);
  } finally {
    if (doc !== undefined) tryFreeDoc(M, doc);
  }
}

async function runFragment(s, { ids, msg }) {
  const M = await getMod();
  if (s.doc === undefined) return postError(ids, 'fragment: doc disposed');
  const p = M.stringToNewUTF8(String(msg.label ?? ''));
  const r = JSON.parse(M.UTF8ToString(M._tsr2_render_fragment(s.doc, p)));
  M._free(p);
  for (const id of ids) postMessage({ type: 'result', id, html: r.html, generation: (r.generation ?? 0) + genOffset });
}

async function runRender(s, { ids, msg }) {
  const M = await getMod();
  if (s.doc === undefined) return postError(ids, 'render: doc disposed');
  postResult(M, s.doc, ids, undefined, msg.held);
}

async function runDispose(s) {
  s.disposed = true;
  for (const j of s.queue.splice(0)) postError(j.ids, `${j.kind}: doc disposed`);
  if (s.doc === undefined) return;
  const M = await getMod();
  tryFreeDoc(M, s.doc);
  s.doc = undefined;
}

const RUN = { update: runTypeset, paginate: runPaginate, relayout: runRelayout,
              hotMathFonts: runHotMathFonts, render: runRender, fragment: runFragment, dispose: runDispose };

let providersReady = Promise.resolve();
onmessage = (ev) => {
  const m = ev.data;
  if (m?.type === 'wasm-pending') {
    handed = new Promise((resolve) => { handOver = resolve; });
    return;
  }
  if (m?.type === 'wasm') {
    handOver?.(m.module ?? null);
    return;
  }
  if (m?.type === 'hl-port') {
    attachHighlighter(m.port);
    return;
  }
  if (m?.type === 'hl-failed') {
    detachHighlighter();
    return;
  }
  if (m?.type === 'policy') {
    for (const [k, v] of Object.entries(m.policy ?? {})) if (k in policy) policy[k] = v;
    return;
  }
  if (m?.type === 'providers') {
    providersReady = providersReady.then(() => Promise.all(m.providers.map(async ({ kind, module }) => {
      try {
        const mod = await import(/* a host's provider module */ module);
        host.register(kind, mod.default ?? mod);
      } catch (e) {
        console.warn(`tsr: provider ${kind} (${module}) failed to load`, e);
      }
    })));
    return;
  }
  if (m?.type === 'cap') {
    const c = capCalls.get(m.rid);
    if (c) {
      capCalls.delete(m.rid);
      clearTimeout(c.timer);
      if (m.error !== undefined) c.reject(new Error(m.error));
      else c.resolve(m.value);
    }
    return;
  }
  if (m?.type === 'typeset') enqueue(m.id, { kind: 'update', ids: [m.id], msg: m });
  else if (m?.type === 'update') enqueue(m.docId, { kind: 'update', ids: [m.id], msg: m });
  else if (m?.type === 'paginate') enqueue(m.docId, { kind: 'paginate', ids: [m.id], msg: m });
  else if (m?.type === 'relayout') enqueue(m.docId, { kind: 'relayout', ids: [m.id], msg: m });
  else if (m?.type === 'render') enqueue(m.docId, { kind: 'render', ids: [m.id], msg: m });
  else if (m?.type === 'fragment') enqueue(m.docId, { kind: 'fragment', ids: [m.id], msg: m });
  else if (m?.type === 'dispose') enqueue(m.docId, { kind: 'dispose', ids: [], msg: m });
};
