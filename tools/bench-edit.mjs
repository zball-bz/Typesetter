#!/usr/bin/env node
// Calibrated editing-latency & cold-start benchmark (v2 Spec 05 §4.3):
//   node tools/bench-edit.mjs [--edits 24] [--sections 18]
//                             [--mode typeset|update|relayout] [--runs 1] [--json]
//                             [--variant plain|splice|region|let|syntax]
//                             [--corpus path/to/file.tsm] [--no-raf] [--progressive] [--memory]
//
// Measures both JS resolve latency and real `+rAF` frame presentation latency,
// splits cold-start Semantic Commit vs Full Presentation when --progressive is set,
// and reports P50 / P90 / P99 pooled quantiles alongside backwards-compatible
// min-of-medians fields for tools/bench.sh.
import { spawn } from 'node:child_process';
import { readFileSync } from 'node:fs';
import { cpus } from 'node:os';
import { dirname, join, resolve } from 'node:path';
import { fileURLToPath } from 'node:url';
import { chromium } from '@playwright/test';

const root = join(dirname(fileURLToPath(import.meta.url)), '..');
const args = process.argv.slice(2);
const opt = (name, dflt) => {
  const i = args.indexOf('--' + name);
  return i >= 0 ? args[i + 1] : dflt;
};
const EDITS = Number(opt('edits', 24));
const SECTIONS = Number(opt('sections', 18));
const MODE = opt('mode', 'typeset');
const RUNS = Number(opt('runs', 1));
const JSON_OUT = args.includes('--json');
const VARIANT = opt('variant', 'plain');
const CORPUS = opt('corpus', null);
const USE_RAF = !args.includes('--no-raf');
const PROGRESSIVE = args.includes('--progressive') || !!CORPUS;
const CHECK_MEM = args.includes('--memory');
if (!['plain', 'splice', 'region', 'let', 'syntax'].includes(VARIANT)) {
  throw new Error(`unknown variant ${VARIANT}`);
}
const PORT = 8177;

function makeDoc() {
  if (CORPUS) {
    return readFileSync(resolve(root, CORPUS), 'utf8');
  }
  const zh = '排版引擎的目标是让网页上的长文获得与纸面书籍相当的阅读质量。' +
    '行的松紧应当均匀，标点应当悬挂与压缩得体，中西文之间应当有恰当的间隙。' +
    '这些细节单独看都微不足道，合在一起却决定了一页文字是否耐读。';
  const en = 'The typesetting engine pursues paragraph-level quality: line ' +
    'tension should be even across the paragraph, hyphenation should be a ' +
    'last resort rather than a habit, and the reader should never notice ' +
    'the machinery that makes justification exact.';
  const code = [
    '```js',
    'function fib(n) {',
    '  if (n < 2) return n;      // base case',
    '  let a = 0, b = 1;',
    '  for (let i = 2; i <= n; i++) [a, b] = [b, a + b];',
    '  return b;',
    '}',
    '```',
  ].join('\n');
  const math = '设 $f(x) = sum_(k=0)^n a_k x^k$，则其导数为 ' +
    '$f\'(x) = sum_(k=1)^n k a_k x^(k-1)$，逐项求导即可。';
  const parts = ['= 编辑延迟基准文档', ''];
  const splices = VARIANT === 'splice' || VARIANT === 'syntax';
  if (splices) parts.push('#let f = (a, c) => seq(text(a), c)', '');
  for (let i = 0; i < SECTIONS; i++) {
    parts.push(`== 小节 ${i + 1}`, '');
    parts.push(zh + `（第 ${i + 1} 节）`, '');
    parts.push(en, '');
    if (i % 3 === 0) parts.push(code, '');
    if (i % 4 === 1) parts.push(math, '');
    if (splices) {
      parts.push(`#let n${i} = ${i + 1}`, '');
      parts.push(`第 #n${i} 节的数值是 #(n${i} * 2)，另有 #em[强调的 *嵌套* 文字] 与 #f("前缀")[内容 _参数_ 第 ${i} 号]。`, '');
    }
    if (VARIANT === 'region') {
      parts.push('#!aside(lang: "zh")', `区域内的第 ${i + 1} 段，带参数的区域。`, '#aside!', '');
      if (i % 3 === 0) parts.push('#!table(cols: 2)', 'a | b', `c ${i} | d`, '#table!', '');
    }
    if (VARIANT === 'let') {
      parts.push(`#let a${i} = ${i}`, `#let b${i} = a${i} + 1`, `#let s${i} = "第" + b${i} + "项"`, '');
      parts.push(`变量 #a${i}、#b${i} 与 #s${i} 在此使用。`, '');
    }
  }
  return parts.join('\n');
}

function findCorpusAnchor(doc) {
  const lines = doc.split('\n');
  for (let i = 0; i < lines.length; i++) {
    const l = lines[i].trim();
    if (l.length >= 40 && /^[A-Za-z\u4e00-\u9fff]/.test(l) && !l.includes('#') && !l.includes('$')) {
      return lines[i];
    }
  }
  return null;
}

function editDoc(doc, i, corpusAnchor) {
  if (CORPUS) {
    if (corpusAnchor) return doc.replace(corpusAnchor, `${corpusAnchor} (edit ${i})`);
    return doc + `\n\nEdit marker ${i}.\n`;
  }
  const k = i % SECTIONS;
  if (VARIANT === 'syntax') {
    return doc.replace(`#(n${k} * 2)`, i % 2 ? `#(n${k} * )` : `#(n${k} * ${i + 3})`);
  }
  return doc.replace(`（第 ${1 + k} 节）`, `（第 ${1 + k} 节，改${i}）`);
}

const quant = (v, q) => {
  if (!v.length) return 0;
  const s = [...v].sort((a, b) => a - b);
  return s[Math.min(s.length - 1, Math.floor(q * (s.length - 1)))];
};
const median = (v) => quant(v, 0.5);

const server = spawn(process.execPath, [join(root, 'tools/serve.mjs'), String(PORT)], { stdio: 'ignore' });
try {
  await new Promise((r) => setTimeout(r, 400));
  const browser = await chromium.launch({
    args: CHECK_MEM ? ['--js-flags=--expose-gc'] : [],
  });
  const context = await browser.newContext({ viewport: { width: 960, height: 800 } });
  const page = await context.newPage();
  const cdp = CHECK_MEM ? await context.newCDPSession(page) : null;
  let workerSessionId = null;
  let workerCmdId = 1;
  const workerPending = new Map();
  if (cdp) {
    await cdp.send('HeapProfiler.enable');
    await cdp.send('Performance.enable');
    await cdp.send('Target.setAutoAttach', { autoAttach: true, waitForDebuggerOnStart: false, flatten: false });
    cdp.on('Target.attachedToTarget', ({ sessionId, targetInfo }) => {
      if (targetInfo?.type === 'worker') workerSessionId = sessionId;
    });
    cdp.on('Target.detachedFromTarget', ({ sessionId }) => {
      if (workerSessionId === sessionId) workerSessionId = null;
    });
    cdp.on('Target.receivedMessageFromTarget', ({ message }) => {
      try {
        const msg = JSON.parse(message);
        const entry = workerPending.get(msg.id);
        if (entry) {
          workerPending.delete(msg.id);
          if (msg.error) entry.reject(new Error(msg.error.message || 'worker cdp error'));
          else entry.resolve(msg.result);
        }
      } catch { /* ignore malformed target message */ }
    });
  }
  const sendWorker = (method, params = {}) => {
    if (!cdp || !workerSessionId) return Promise.resolve(null);
    const id = workerCmdId++;
    return new Promise((resolvePromise, rejectPromise) => {
      const timer = setTimeout(() => {
        if (workerPending.delete(id)) rejectPromise(new Error(`worker cdp timeout: ${method}`));
      }, 3000);
      workerPending.set(id, {
        resolve: (v) => { clearTimeout(timer); resolvePromise(v); },
        reject: (e) => { clearTimeout(timer); rejectPromise(e); },
      });
      cdp.send('Target.sendMessageToTarget', {
        sessionId: workerSessionId,
        message: JSON.stringify({ id, method, params }),
      }).catch((e) => {
        clearTimeout(timer);
        if (workerPending.delete(id)) rejectPromise(e);
      });
    });
  };
  const readHeapBytes = async () => {
    if (!cdp) return null;
    await cdp.send('HeapProfiler.collectGarbage');
    const u = await cdp.send('Runtime.getHeapUsage');
    return u.usedSize;
  };
  const readWorkerHeapBytes = async () => {
    if (!cdp || !workerSessionId) return null;
    try {
      await sendWorker('HeapProfiler.enable');
      await sendWorker('HeapProfiler.collectGarbage');
      const u = await sendWorker('Runtime.getHeapUsage');
      return typeof u?.usedSize === 'number' ? u.usedSize : null;
    } catch {
      return null;
    }
  };

  await page.goto(`http://localhost:${PORT}/test/e2e/harness.html`);
  const doc = makeDoc();
  const corpusAnchor = CORPUS ? findCorpusAnchor(doc) : null;
  if (!JSON_OUT) {
    console.log(`doc: ${doc.length} chars${CORPUS ? ` (${CORPUS})` : ''}, mode: ${MODE}, variant: ${VARIANT}, edits: ${EDITS}, runs: ${RUNS}, raf: ${USE_RAF}, progressive: ${PROGRESSIVE}`);
  }

  const runs = [];
  for (let run = 0; run < RUNS; run++) {
    await page.reload();
    await page.waitForFunction(() => window.__tsrReady === true);
    const editsDocs = Array.from({ length: EDITS }, (_, i) => editDoc(doc, i, corpusAnchor));
    // Measure engine/shell directly on #out without harness.html innerHTML serialization overhead.
    const res = await page.evaluate(async ({ doc, edits, mode, editsDocs, useRaf, progressive }) => {
      const { createEngine } = await import('/runtime/src/main/shell.mjs');
      const nextFrame = () => new Promise((r) => requestAnimationFrame(() => setTimeout(r, 0)));
      const out = document.getElementById('out');
      out.style.width = '680px';
      const engine = createEngine();
      try {
        let semanticMs = null;
        const t0 = performance.now();
        let handle = await engine.typeset(doc, out, {
          widthPx: 680,
          progressive,
          onSemantic: () => { if (semanticMs === null) semanticMs = performance.now() - t0; },
        });
        const coldJs = performance.now() - t0;
        if (useRaf) await nextFrame();
        const cold = performance.now() - t0;

        const times = [];
        const jsTimes = [];
        const timings = [];
        for (let i = 0; i < edits; i++) {
          const t = performance.now();
          let r;
          if (mode === 'relayout') {
            const w = i % 2 ? 680 : 520;
            out.style.width = `${w}px`;
            r = await handle.relayout(w);
          } else {
            const edited = editsDocs[i];
            if (mode === 'update') {
              r = await handle.update(edited);
            } else {
              handle = await engine.typeset(edited, out, { widthPx: 680, progressive: false });
              r = handle;
            }
          }
          const tJs = performance.now() - t;
          if (useRaf) await nextFrame();
          const tFull = performance.now() - t;
          jsTimes.push(tJs);
          times.push(tFull);
          if (r && r.timings) timings.push(r.timings);
        }
        return { cold, coldJs, coldSemantic: semanticMs, times, jsTimes, timings, diags: handle.diags };
      } finally {
        engine.dispose();
      }
    }, { doc, edits: EDITS, mode: MODE, editsDocs, useRaf: USE_RAF, progressive: PROGRESSIVE });

    if (CHECK_MEM && run === 0) {
      const warmupAt = Math.min(30, EDITS);
      workerSessionId = null;
      await page.reload();
      await page.waitForFunction(() => window.__tsrReady === true);
      await page.evaluate(async ({ doc }) => {
        const { createEngine } = await import('/runtime/src/main/shell.mjs');
        const out = document.getElementById('out');
        out.style.width = '680px';
        window.__benchEng = createEngine();
        window.__benchHandle = await window.__benchEng.typeset(doc, out, { widthPx: 680, progressive: false });
      }, { doc });
      for (let i = 0; i < warmupAt; i++) {
        await page.evaluate(async (s) => { await window.__benchHandle.update(s); }, editDoc(doc, i, corpusAnchor));
      }
      const warmupHeapBytes = await readHeapBytes();
      const workerWarmupHeapBytes = await readWorkerHeapBytes();
      const tailEdits = Math.max(40, EDITS);
      for (let i = warmupAt; i < warmupAt + tailEdits; i++) {
        await page.evaluate(async (s) => { await window.__benchHandle.update(s); }, editDoc(doc, i, corpusAnchor));
      }
      const endHeapBytes = await readHeapBytes();
      const workerEndHeapBytes = await readWorkerHeapBytes();
      await page.evaluate(() => { window.__benchEng?.dispose(); });
      const workerAttached = workerWarmupHeapBytes !== null && workerEndHeapBytes !== null;
      res.memory = {
        warmupEdits: warmupAt,
        tailEdits,
        warmupHeapBytes,
        endHeapBytes,
        growthBytes: endHeapBytes - warmupHeapBytes,
        workerAttached,
        ...(workerAttached ? {
          workerWarmupHeapBytes,
          workerEndHeapBytes,
          workerGrowthBytes: workerEndHeapBytes - workerWarmupHeapBytes,
        } : {}),
      };
    }
    runs.push(res);
  }

  const perRun = runs.map((res) => {
    const phases = {};
    if (res.timings.length) {
      for (const k of Object.keys(res.timings[0])) phases[k] = median(res.timings.map((t) => t[k]));
    }
    return {
      cold: res.cold,
      coldJs: res.coldJs,
      coldSemantic: res.coldSemantic,
      median: median(res.times),
      p90: quant(res.times, 0.9),
      p99: quant(res.times, 0.99),
      max: Math.max(...res.times),
      phases,
    };
  });
  const best = perRun.reduce((a, b) => (b.median < a.median ? b : a));
  const pooled = runs.flatMap((r) => r.times);
  const pooledJs = runs.flatMap((r) => r.jsTimes);
  const summary = {
    env: {
      node: process.version,
      chromium: browser.version(),
      cpu: cpus()[0]?.model ?? 'unknown',
      viewportWidth: 680,
      raf: USE_RAF,
      progressive: PROGRESSIVE,
    },
    corpus: CORPUS,
    chars: doc.length,
    mode: MODE,
    variant: VARIANT,
    edits: EDITS,
    runs: RUNS,
    // Keep legacy keys compatible with tools/bench.sh
    median: best.median,
    p90: best.p90,
    max: Math.max(...pooled),
    cold: Math.min(...perRun.map((r) => r.cold)),
    medians: perRun.map((r) => r.median),
    phases: best.phases,
    // Calibrated v2 pooled metrics
    coldSemanticMs: runs[0].coldSemantic,
    coldFullMs: median(runs.map((r) => r.cold)),
    pooled: {
      p50: quant(pooled, 0.5),
      p90: quant(pooled, 0.9),
      p99: quant(pooled, 0.99),
      max: Math.max(...pooled),
      jsP50: quant(pooledJs, 0.5),
      jsP90: quant(pooledJs, 0.9),
    },
    ...(runs[0].memory ? { memory: runs[0].memory } : {}),
  };
  if (JSON_OUT) {
    console.log(JSON.stringify(summary));
  } else {
    console.log(`cold first typeset: ${summary.coldFullMs.toFixed(1)} ms` +
                (summary.coldSemanticMs !== null ? ` (semantic ${summary.coldSemanticMs.toFixed(1)} ms)` : ''));
    console.log(`edit latency: pooled p50 ${summary.pooled.p50.toFixed(2)} ms, p90 ${summary.pooled.p90.toFixed(2)} ms, ` +
                `p99 ${summary.pooled.p99.toFixed(2)} ms, max ${summary.max.toFixed(2)} ms ` +
                `(best-run median ${summary.median.toFixed(2)} ms)`);
    if (summary.memory) {
      console.log(`heap after ${summary.memory.warmupEdits} warmup edits: ${summary.memory.warmupHeapBytes} -> ` +
                  `after +${summary.memory.tailEdits}: ${summary.memory.endHeapBytes} (delta ${summary.memory.growthBytes} bytes)`);
    }
    const keys = Object.keys(summary.phases).filter((k) => typeof summary.phases[k] === 'number');
    if (keys.length) {
      console.log('worker phase medians: ' +
        keys.map((k) => `${k} ${summary.phases[k].toFixed(2)}ms`).join(', '));
    }
  }
  if (runs[0].diags.trim() && !JSON_OUT) console.log('diags:', runs[0].diags.trim());
  await browser.close();
} finally {
  server.kill();
}
