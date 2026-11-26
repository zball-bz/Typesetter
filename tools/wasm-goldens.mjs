#!/usr/bin/env node
// WASM parity (plan P0-12): every fixture is broken by the WASM build (libc++,
// Emscripten) with the normative mock measurer and compared with the native
// goldens (libstdc++). Same inputs, same conventions as engine/test/tests.cc;
// a difference means the result depends on the toolchain (container
// iteration order, FP contraction, …).
//   node tools/wasm-goldens.mjs --check     fail on any breakpoint difference
import { readFileSync, readdirSync, statSync, existsSync } from 'node:fs';
import { dirname, join, relative } from 'node:path';
import { fileURLToPath, pathToFileURL } from 'node:url';
import { decodeRequest, encodeAnswer } from '../runtime/src/shared/rescodec.mjs';
import { RES_KINDS } from '../runtime/src/shared/resources.gen.mjs';
import { hyphProvider } from '../runtime/src/shared/resources/providers/hyph.mjs';

const root = join(dirname(fileURLToPath(import.meta.url)), '..');
const modPath = join(root, 'engine/build-wasm/typesetter_debug.js');
if (!existsSync(modPath)) {
  console.error('wasm-goldens: engine/build-wasm/typesetter_debug.js missing (build G4 first)');
  process.exit(1);
}
const { default: create } = await import(pathToFileURL(modPath).href);
const M = await create();

const fixtures = join(root, 'test/fixtures');
function* walk(dir) {
  for (const e of readdirSync(dir).sort()) {
    const p = join(dir, e);
    if (statSync(p).isDirectory()) yield* walk(p);
    else if (p.endsWith('.tsm')) yield p;
  }
}
const str = (s) => M.stringToNewUTF8(s);
const profile = (name) => JSON.parse(readFileSync(join(root, 'test/profiles', name + '.json'), 'utf8'));

// (plan P4-06) the golden provider's dictionaries (test/hyph), as the native runner's
const hyph = hyphProvider({ base: pathToFileURL(join(root, 'test/hyph/')), read: (url) => readFileSync(url, 'utf8') });
async function answerHyph(doc) {
  const p = M._tsr2_requests(doc, 1 << RES_KINDS.hyphPatterns.id);
  const len = new DataView(M.HEAPU8.buffer).getUint32(p, true);
  const req = decodeRequest(M.HEAPU8.slice(p + 4, p + 4 + len));
  const rows = req.kinds.hyphPatterns ?? [];
  if (!rows.length) return;
  const bytes = encodeAnswer({ batch: req.batch, kinds: { hyphPatterns: await hyph.resolve(rows) } });
  const ap = M._malloc(bytes.length);
  M.HEAPU8.set(bytes, ap);
  M._tsr2_provide(doc, ap, bytes.length);
  M._free(ap);
}

let checked = 0;
const diffs = [];
for (const tsm of walk(fixtures)) {
  const rel = relative(fixtures, tsm).replace(/\.tsm$/, '');
  const goldenPath = join(root, 'test/golden', rel + '.breaks.txt');
  const opsPath = tsm.replace(/\.tsm$/, '.ops');
  if (!existsSync(goldenPath) || !existsSync(opsPath)) continue;
  const doc = M._tsr_doc_new();
  try {
    // the native runner's configuration (tests.cc): the golden profile plus
    // the fixture's own X.fixture.json settings
    const fxPath = tsm.replace(/\.tsm$/, '.fixture.json');
    const fx = existsSync(fxPath) ? JSON.parse(readFileSync(fxPath, 'utf8')) : {};
    for (const settings of [profile(fx.profile ?? 'golden'), fx.settings ?? {}]) {
      const p = str(JSON.stringify(settings));
      M._tsr2_set_config(doc, p);
      M._free(p);
    }
    const sp = str(readFileSync(tsm, 'utf8'));
    M._tsr_compile(doc, sp);
    M._free(sp);
    // (plan P3-31) its declared inputs: the labels manifests beside it
    if (fx.inputs?.labels) {
      const labels = `[${fx.inputs.labels.map((f) => readFileSync(join(dirname(tsm), f), 'utf8')).join(',')}]`;
      const n = str('labels'), bytes = new TextEncoder().encode(labels), p = M._malloc(bytes.length || 1);
      M.HEAPU8.set(bytes, p);
      M._tsr2_set_input(doc, n, p, bytes.length);
      M._free(p);
      M._free(n);
    }
    // (plan P5-01) its math fonts: the .tsmf files beside it, back to back
    if (fx.inputs?.mathFonts) {
      const bytes = Buffer.concat(fx.inputs.mathFonts.map((f) => readFileSync(join(dirname(tsm), f))));
      const n = str('mathFonts'), p = M._malloc(bytes.length || 1);
      M.HEAPU8.set(bytes, p);
      M._tsr2_set_input(doc, n, p, bytes.length);
      M._free(p);
      M._free(n);
    }
    const ops = readFileSync(opsPath);
    const op = M._malloc(ops.length);
    M.HEAPU8.set(ops, op);
    const ok = M._tsr_ingest(doc, op, ops.length) === 0;
    M._free(op);
    if (!ok) { diffs.push(`${rel}: ingest failed`); continue; }
    let done = false;
    for (let round = 0; round < 64 && !done; round++) {
      if (M._tsr_typeset(doc) === 0) { done = true; break; }
      await answerHyph(doc);
      const req = JSON.parse(M.UTF8ToString(M._tsr_measure_requests(doc)));
      // images: the native stub's 512×384; tokens: plain (they never reach
      // a text unit's breaks)
      for (const im of req.images ?? []) M._tsr_provide_image(doc, im.id, 512, 384);
      for (const t of req.tokens ?? []) M._tsr_provide_tokens(doc, t.id, 0, 0);
      M._tsr_debug_mock_measure(doc);
    }
    if (!done) { diffs.push(`${rel}: did not converge`); continue; }
    const sp2 = str('breaks');
    const got = M.UTF8ToString(M._tsr_debug_dump(doc, sp2));
    M._free(sp2);
    const want = readFileSync(goldenPath, 'utf8');
    checked++;
    if (got !== want) diffs.push(`${rel}: breaks differ\n  wasm:   ${got.trim().split('\n').join('\n          ')}\n  native: ${want.trim().split('\n').join('\n          ')}`);
  } finally {
    M._tsr_doc_free(doc);
  }
}
for (const d of diffs) console.log('DIFF ' + d);
console.log(`wasm-goldens: ${checked} fixtures, ${diffs.length} differences`);
if (diffs.length && process.argv.includes('--check')) process.exit(1);

// Phase 1A C ABI & tsr2_get contract check against release runtime typesetter.js
{
  const relPath = join(root, 'engine/build-wasm/typesetter.js');
  if (!existsSync(relPath)) {
    console.error('wasm-goldens: engine/build-wasm/typesetter.js missing');
    process.exit(1);
  }
  const { default: createRelease } = await import(pathToFileURL(relPath).href);
  const R = await createRelease();
  const readBin = (ptr) => {
    const len = new DataView(R.HEAPU8.buffer).getUint32(ptr, true);
    return R.HEAPU8.slice(ptr + 4, ptr + 4 + len);
  };
  const readStr = (ptr) => new TextDecoder().decode(readBin(ptr));
  const emptyDoc = readBin(R._tsr2_get(0, 0, 0));
  if (emptyDoc.length !== 0) throw new Error('tsr2_get(0, 0, 0) returned non-empty bytes');
  if (R._tsr_ingest(0, 0, -1) !== 1) throw new Error('tsr_ingest(0, 0, -1) did not return 1');

  const doc = R._tsr_doc_new();
  try {
    const sampleTsm = join(root, 'test/fixtures/style/theorem.tsm');
    const sampleOps = readFileSync(sampleTsm.replace(/\.tsm$/, '.ops'));
    const cfgP = R.stringToNewUTF8(JSON.stringify({ host: { width: 320 } }));
    R._tsr2_set_config(doc, cfgP);
    R._free(cfgP);
    const srcP = R.stringToNewUTF8(readFileSync(sampleTsm, 'utf8'));
    R._tsr_compile(doc, srcP);
    R._free(srcP);
    const opP = R._malloc(sampleOps.length);
    R.HEAPU8.set(sampleOps, opP);
    if (R._tsr_ingest(doc, opP, sampleOps.length) !== 0) throw new Error('abi check ingest failed');
    R._free(opP);
    for (let round = 0; round < 32 && R._tsr_typeset(doc) !== 0; round++) {
      const rp = R._tsr2_requests(doc, 0);
      const rBytes = readBin(rp);
      const req = decodeRequest(rBytes);
      const kinds = {};
      if (req.kinds.textWidth?.length) kinds.textWidth = req.kinds.textWidth.map((r) => ({ resId: r.resId, px: 18 }));
      if (req.kinds.fontVmet?.length) kinds.fontVmet = req.kinds.fontVmet.map((r) => ({ resId: r.resId, asc: 14, desc: 4 }));
      if (req.kinds.fontInk?.length) kinds.fontInk = req.kinds.fontInk.map((r) => ({ resId: r.resId, asc: 11, desc: 3 }));
      const ans = encodeAnswer({ batch: req.batch, kinds });
      const ap = R._malloc(ans.length);
      R.HEAPU8.set(ans, ap);
      R._tsr2_provide(doc, ap, ans.length);
      R._free(ap);
    }
    if (R._tsr_typeset(doc) !== 0) throw new Error('abi check did not converge');
    for (const prod of ['html', 'dl', 'paged']) {
      const pn = R.stringToNewUTF8(prod);
      const txt = readStr(R._tsr2_get(doc, pn, 0));
      R._free(pn);
      if (!txt.length) throw new Error(`tsr2_get(doc, ${JSON.stringify(prod)}, 0) returned empty`);
    }
    const pnHtml = R.stringToNewUTF8('html');
    const badOpts = R.stringToNewUTF8('{');
    const badOut = readBin(R._tsr2_get(doc, pnHtml, badOpts));
    R._free(badOpts);
    if (badOut.length !== 0) throw new Error('tsr2_get accepted malformed optsJson');
    const pnPaged = R.stringToNewUTF8('paged');
    const p200o = R.stringToNewUTF8(JSON.stringify({ pageHeightPx: 200 }));
    const p480o = R.stringToNewUTF8(JSON.stringify({ pageHeightPx: 480 }));
    const paged200 = readStr(R._tsr2_get(doc, pnPaged, p200o));
    const paged480 = readStr(R._tsr2_get(doc, pnPaged, p480o));
    R._free(p200o);
    R._free(p480o);
    if (!paged200.length || paged200 === paged480) throw new Error('tsr2_get("paged", pageHeightPx) did not vary height');
    for (const badH of [1, 33554432]) {
      const bo = R.stringToNewUTF8(JSON.stringify({ pageHeightPx: badH }));
      const bBytes = readBin(R._tsr2_get(doc, pnPaged, bo));
      R._free(bo);
      if (bBytes.length !== 0) throw new Error(`tsr2_get("paged") accepted out-of-range pageHeightPx=${badH}`);
    }
    R._free(pnPaged);
    if (R.UTF8ToString(R._tsr_render_pages(doc, 33554432)) !== '') {
      throw new Error('tsr_render_pages accepted out-of-range pageHeightPx');
    }
    const updP = R.stringToNewUTF8(JSON.stringify({ render: { idPrefix: 'x-' } }));
    R._tsr2_set_config(doc, updP);
    R._free(updP);
    const htmlAfter = readStr(R._tsr2_get(doc, pnHtml, 0));
    R._free(pnHtml);
    if (!htmlAfter.includes('x-')) throw new Error('tsr2_get("html") did not reflect render.idPrefix update');
  } finally {
    R._tsr_doc_free(doc);
  }
}
