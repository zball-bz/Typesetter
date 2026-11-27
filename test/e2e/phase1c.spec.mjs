// Phase 1C E2E suite: Three-layer CSS @layer cascade, RenderResult v2 DOM
// commit, per-session stylesheet ownership, 2x2 {trusted,safe}x{page,feed}
// export/hydration matrix, math copy-group stability, and behavior contracts.
import { test, expect } from '@playwright/test';
import { createServer } from 'node:http';
import { copyFileSync, existsSync, mkdtempSync, mkdirSync, readFileSync, rmSync, writeFileSync } from 'node:fs';
import { tmpdir } from 'node:os';
import { extname, join, resolve } from 'node:path';
import { fileURLToPath } from 'node:url';
import { renderTsm } from '../../runtime/src/node/render.mjs';
import { exportStatic } from '../../runtime/src/node/export.mjs';
import { renderProject } from '../../runtime/src/node/project.mjs';
import { copyAssets, copyResources } from '../../tools/lib/static-page.mjs';

const root = resolve(join(fileURLToPath(import.meta.url), '..', '..', '..'));
const MIME = {
  '.html': 'text/html; charset=utf-8',
  '.js': 'application/javascript; charset=utf-8',
  '.mjs': 'application/javascript; charset=utf-8',
  '.wasm': 'application/wasm',
  '.json': 'application/json; charset=utf-8',
  '.png': 'image/png',
  '.woff2': 'font/woff2',
  '.tsmf': 'application/octet-stream',
};

function startDirServer(dir) {
  return new Promise((resPromise) => {
    const sepDir = dir.endsWith('/') ? dir : dir + '/';
    const srv = createServer((req, res) => {
      const clean = (req.url || '/').split('?')[0];
      const rel = clean === '/' ? 'index.html' : clean.replace(/^\/+/, '');
      const full = resolve(dir, rel);
      if ((full !== dir && !full.startsWith(sepDir)) || !existsSync(full)) {
        res.statusCode = 404;
        res.end('not found');
        return;
      }
      res.setHeader('Content-Type', MIME[extname(full)] || 'application/octet-stream');
      res.end(readFileSync(full));
    });
    srv.listen(0, '127.0.0.1', () => resPromise({ srv, port: srv.address().port }));
  });
}

test('Phase 1C: @layer cascade, dual sessions, dropped frames, print, duplicate & math edits', async ({ page }) => {
  await page.goto('/test/e2e/harness.html');
  await page.waitForFunction(() => window.__tsrReady);

  const out = await page.evaluate(async () => {
    const { createEngine } = await import('/runtime/src/main/shell.mjs');
    const { commit, createSession, decodeResult, applyStyles } = await import('/runtime/src/main/commit.mjs');

    // 1. Verify @layer cascade order (tsr-theme < tsr-contract < tsr-metrics < tsr-behaviors)
    const eng = createEngine();
    const c1 = document.createElement('div');
    const c2 = document.createElement('div');
    c1.style.width = '400px';
    c2.style.width = '400px';
    document.body.append(c1, c2);

    const h1 = await eng.typeset(
      '#style({ color: "#b91c1c", size: "22px", lang: "ja" })[Layered text]',
      c1,
      { widthPx: 400, progressive: true },
    );
    const h2 = await eng.typeset(
      '#style({ color: "#0284c7", size: "18px" })[Second box]',
      c2,
      { widthPx: 400, progressive: false },
    );
    const s1Span = c1.querySelector('span[lang="ja"]');
    const s2Span = c2.querySelector('.tsr-r:not(:empty)');
    const c1Classes = [...(s1Span?.classList ?? [])];
    const c1InlineStyle = s1Span?.getAttribute('style') ?? '';

    // Add a rule in @layer tsr-theme with higher selector specificity than :where(.tsr-p-*).
    // Expect: color overrides :where(.tsr-p-*) WITHOUT !important, while font-size loses to .tsr-s-* in @layer tsr-metrics.
    const overrideStyle = document.createElement('style');
    overrideStyle.textContent = '@layer tsr-theme { .tsr-doc span.tsr-r[lang="ja"] { color: rgb(37, 99, 235); font-size: 11px; } }';
    document.head.appendChild(overrideStyle);
    const csAfterLayer = getComputedStyle(s1Span);
    const layeredColor = csAfterLayer.color;
    const layeredFontSize = csAfterLayer.fontSize;
    const c2Color = getComputedStyle(s2Span).color;

    // Disposing c1 cleans its adopted stylesheet without harming c2
    h1.dispose();
    const c2ColorAfterDispose1 = getComputedStyle(s2Span).color;
    overrideStyle.remove();

    // 2. Dropped/stale older-generation frame must NOT overwrite newer committed styles/DOM
    const testSess = createSession(document.createElement('div'));
    document.body.appendChild(testSess.container);
    const enc = new TextEncoder();
    const mkFrame = (gen, txt, clr) => {
      const cls = 'tsr-p-0123456789abcdef';
      const head = enc.encode(JSON.stringify({
        generation: gen, heightPx: 24, idPrefix: 'tsr-',
        root: '<div class="tsr-doc" style="font-size:16px">',
        container: { lh: {} },
        styles: { [cls]: `color:${clr}` },
        anchors: [], gaps: [''], heights: ['24px'], roles: [''],
      }));
      const inner = `<div class="tsr-line" style="top:0px;left:0px;width:100px"><span class="tsr-r ${cls}">${txt}</span></div>\n`;
      const frame = new Uint8Array(8 + head.length + 4 + 56);
      const dv = new DataView(frame.buffer);
      frame[0] = 0x54; frame[1] = 0x53; frame[2] = 0x52; frame[3] = 0x52;
      dv.setUint32(4, head.length, true);
      frame.set(head, 8);
      const t = 8 + head.length;
      const b = t + 4;
      dv.setUint32(t, 1, true);
      dv.setUint32(b + 12, 514, true); // exact (2) | sent (512)
      dv.setFloat64(b + 16, 24, true);
      dv.setFloat64(b + 24, -1, true);
      frame[b + 32] = gen;
      dv.setUint32(b + 48, 0, true);
      dv.setUint32(b + 52, inner.length, true);
      return decodeResult(frame, inner, 0);
    };
    const rNew = commit(testSess, mkFrame(10, 'new', 'rgb(16, 185, 129)'));
    const rDrop = commit(testSess, mkFrame(5, 'stale', 'rgb(239, 68, 68)'));
    const dropKeptColor = getComputedStyle(testSess.container.querySelector('.tsr-p-0123456789abcdef')).color;
    const dropKeptText = testSess.container.textContent.trim();
    testSess.container.remove();

    // 3. Edit edge cases: duplicate identical blocks, literal ';margin-bottom:' text,
    //    overflow-x:auto container, and unchanged math DOM identity + copy-group stability
    const edBox = document.createElement('div');
    edBox.style.width = '240px';
    document.body.appendChild(edBox);
    const makeDoc = (mid) => [
      '= Top',
      '',
      `Middle ${mid}`,
      '',
      'Literal ;margin-bottom:999px; trap in body.',
      '',
      '#!table(cols: ["auto", "auto", "auto"])\n`pneumonoultramicroscopic` | `silicovolcanoconiosis_long` | `antidisestablishmentarian`\na | b | c\n#table!',
      '',
      'Duplicate paragraph unchanged.',
      '',
      'Duplicate paragraph unchanged.',
      '',
      '$\nE = m c^2\n$',
    ].join('\n');
    const ed = await eng.typeset(makeDoc('v1'), edBox, { widthPx: 240, progressive: false });
    const parasBefore = [...edBox.querySelectorAll('.tsr-para')];
    const mathParaBefore = parasBefore[parasBefore.length - 1];
    mathParaBefore.__keepMath = true;
    const copyGroupBefore = mathParaBefore.querySelector('.tsr-math')?.getAttribute('data-copy-group');
    const tableScrollParaBefore = parasBefore.find((p) => p.style.overflowX === 'auto');
    if (tableScrollParaBefore) tableScrollParaBefore.__keepScroll = true;

    const up = await ed.update(makeDoc('v2 much longer middle block shifting downstream offsets!!!'));
    const parasAfter = [...edBox.querySelectorAll('.tsr-para')];
    const mathParaAfter = parasAfter[parasAfter.length - 1];
    const literalOk = parasAfter.some((p) => p.textContent.includes(';margin-bottom:999px;'));
    const dupsOk = parasAfter.filter((p) => p.textContent.includes('Duplicate paragraph unchanged.')).length === 2;
    const htmlMatches = up.html.includes('Literal ;margin-bottom:999px;') && up.html.includes('Duplicate paragraph unchanged.');
    const copyGroupAfter = mathParaAfter.querySelector('.tsr-math')?.getAttribute('data-copy-group');
    const tableScrollParaAfter = parasAfter.find((p) => p.style.overflowX === 'auto');
    const tableParaHasScrollBefore = !!tableScrollParaBefore;
    const tableParaHasScrollAfter = !!tableScrollParaAfter && !!tableScrollParaAfter.__keepScroll;

    // 4. Print behavior: receives paintCss + container --tsr-lh-* and cleans up
    const origPrint = window.print;
    let sawPrintRoot = false, sawPrintCss = false;
    window.print = () => {
      const pr = document.querySelector('[data-tsr-print="root"][data-tsr-print-id]');
      const ps = document.querySelector('[data-tsr-print="style"]');
      sawPrintRoot = !!pr && !!pr.querySelector('.tsr-sheet');
      sawPrintCss = !!ps && ps.textContent.includes('@layer');
      setTimeout(() => window.dispatchEvent(new Event('afterprint')), 10);
    };
    await h2.print();
    window.print = origPrint;
    const printCleaned = !document.querySelector('[data-tsr-print]');

    eng.dispose();
    c1.remove();
    c2.remove();
    edBox.remove();
    return {
      c1HasLayerClasses: c1Classes.some((c) => c.startsWith('tsr-p-')) && c1Classes.some((c) => c.startsWith('tsr-s-')),
      c1InlineNoColor: !c1InlineStyle.includes('color:') && !c1InlineStyle.includes('font-size:'),
      layeredColor,
      layeredFontSize,
      c2Color,
      c2ColorAfterDispose1,
      rNewRebuilt: rNew.rebuilt,
      rDropIgnored: rDrop.ignored,
      dropKeptColor,
      dropKeptText,
      mathPreservedDom: !!mathParaAfter.__keepMath,
      copyGroupStable: !!copyGroupBefore && copyGroupBefore === copyGroupAfter,
      literalOk,
      dupsOk,
      htmlMatches,
      tableParaHasScrollBefore,
      tableParaHasScrollAfter,
      sawPrintRoot,
      sawPrintCss,
      printCleaned,
    };
  });

  expect(out.c1HasLayerClasses).toBe(true);
  expect(out.c1InlineNoColor).toBe(true);
  expect(out.layeredColor).toBe('rgb(37, 99, 235)');
  expect(out.layeredFontSize).toBe('22px');
  expect(out.c2Color).toBe('rgb(2, 132, 199)');
  expect(out.c2ColorAfterDispose1).toBe('rgb(2, 132, 199)');
  expect(out.rNewRebuilt).toBe(true);
  expect(out.rDropIgnored).toBe(true);
  expect(out.dropKeptColor).toBe('rgb(16, 185, 129)');
  expect(out.dropKeptText).toBe('new');
  expect(out.mathPreservedDom).toBe(true);
  expect(out.copyGroupStable).toBe(true);
  expect(out.literalOk).toBe(true);
  expect(out.dupsOk).toBe(true);
  expect(out.htmlMatches).toBe(true);
  expect(out.tableParaHasScrollBefore).toBe(true);
  expect(out.tableParaHasScrollAfter).toBe(true);
  expect(out.sawPrintRoot).toBe(true);
  expect(out.sawPrintCss).toBe(true);
  expect(out.printCleaned).toBe(true);
});

test('Phase 1C: 2x2 {trusted, safe} x {page, feed} export & safe-trust hydration matrix', async ({ page }) => {
  const work = mkdtempSync(join(tmpdir(), 'tsr-p1c-matrix-'));
  let srv = null;
  try {
    const docDir = join(work, 'doc');
    mkdirSync(docDir, { recursive: true });
    copyFileSync(join(root, 'test/export/pic.png'), join(docDir, 'pic.png'));

    const maliciousFontSettings = { fonts: { body: 'Georgia /*evil*/; } *{color:lime}', mono: 'monospace' } };
    const trustedSrc = [
      '= R&D Title',
      '',
      'Text with `</script><script>window.__xss=1</script>` and `<img src="pic.png">` inside code.',
      '',
      '#style({ color: "#b91c1c" })[Red] and $a^2 + b^2$',
      '',
      '#image("pic.png", {w: 10, h: 10})',
    ].join('\n');
    const safeSrc = [
      '= Safe Title',
      '',
      '#{ globalThis.__tsrSafeScript = true; } #let y = 1',
      '',
      'Safe #style({ color: "#b91c1c" })[styled] and $x^2$.',
    ].join('\n');

    // (1) trusted x page
    const bTP = await renderTsm(trustedSrc, { baseDir: docDir, rootDir: docDir, profile: 'page', settings: maliciousFontSettings });
    const eTP = await exportStatic(bTP, { docDir, source: trustedSrc, embedResources: true });
    const outTP = join(work, 'tp');
    mkdirSync(outTP, { recursive: true });
    writeFileSync(join(outTP, 'index.html'), eTP.html);
    await copyAssets({ outDir: outTP, math: eTP.math, hydrate: eTP.hydrate, docDir });
    expect(eTP.hydrate).toBe(true);
    expect(eTP.html).toContain('<title>R&amp;D Title</title>');
    expect(eTP.html).not.toContain('/*evil*/');
    expect(eTP.html).toContain('<code>&lt;img src=&quot;pic.png&quot;&gt;</code>'); // not corrupted into data: URI
    expect(eTP.html).not.toContain('<code>&lt;img src=&quot;data:');

    // (2) safe x page
    const bSP = await renderTsm(safeSrc, { baseDir: docDir, rootDir: docDir, profile: 'page', settings: { exec: { trust: 'safe' } } });
    const eSP = await exportStatic(bSP, { docDir, source: safeSrc, hydrate: true }); // fails closed!
    const outSP = join(work, 'sp');
    mkdirSync(outSP, { recursive: true });
    writeFileSync(join(outSP, 'index.html'), eSP.html);
    await copyAssets({ outDir: outSP, math: eSP.math, hydrate: eSP.hydrate, docDir });
    expect(eSP.hydrate).toBe(false);
    expect(eSP.html).not.toContain('type="module"');
    expect(eSP.html).toContain('@layer tsr-theme');
    expect(bSP.diagnostics).toContain('safe');

    // (3) trusted x feed
    const bTF = await renderTsm(trustedSrc, { baseDir: docDir, rootDir: docDir, profile: 'feed' });
    const eTF = await exportStatic(bTF, { docDir, source: trustedSrc });
    expect(eTF.hydrate).toBe(false);
    expect(eTF.html.startsWith('<article lang=')).toBe(true);
    expect(eTF.html).toContain('color:#b91c1c');
    expect(eTF.html).toContain('class="tsr-mathsrc"');
    expect(bTF.styles.paint).toBe('');

    // (4) safe x feed
    const bSF = await renderTsm(safeSrc, { baseDir: docDir, rootDir: docDir, profile: 'feed', settings: { exec: { trust: 'safe' } } });
    const eSF = await exportStatic(bSF, { docDir, source: safeSrc, hydrate: true });
    expect(eSF.hydrate).toBe(false);
    expect(eSF.html).not.toContain('<script');
    expect(eSF.html).toContain('color:#b91c1c');

    // Verify (1) trusted x page and (2) safe x page in Chromium
    const sTP = await startDirServer(outTP);
    srv = sTP.srv;
    await page.goto(`http://127.0.0.1:${sTP.port}/index.html`);
    await page.waitForFunction(() => document.querySelectorAll('#tsr-root .tsr-line').length > 0, { timeout: 15000 });
    const tpState = await page.evaluate(() => ({
      title: document.title,
      xss: window.__xss,
      text: document.getElementById('tsr-root')?.textContent ?? '',
    }));
    expect(tpState.title).toBe('R&D Title');
    expect(tpState.xss).toBeUndefined();
    expect(tpState.text).toContain('</script><script>window.__xss=1</script>');
    srv.close();
    srv = null;

    const sSP = await startDirServer(outSP);
    srv = sSP.srv;
    await page.goto(`http://127.0.0.1:${sSP.port}/index.html`);
    const spState = await page.evaluate(() => ({
      ran: window.__tsrSafeScript,
      lines: document.querySelectorAll('#tsr-root .tsr-line').length,
      text: document.getElementById('tsr-root')?.textContent ?? '',
    }));
    expect(spState.ran).toBeUndefined();
    expect(spState.lines).toBe(0);
    expect(spState.text).toContain('Safe styled');
  } finally {
    srv?.close();
    rmSync(work, { recursive: true, force: true });
  }
});

test('Phase 1C: copy boundary/link-math/pre, incremental textLayer, refPreview aria & Escape', async ({ page }) => {
  await page.goto('/test/e2e/harness.html');
  await page.waitForFunction(() => window.__tsrReady);

  const res = await page.evaluate(async () => {
    const { createEngine } = await import('/runtime/src/main/shell.mjs');
    const { contentTextFromRange } = await import('/runtime/src/main/copy.mjs');

    const eng = createEngine();
    const box = document.createElement('div');
    box.style.width = '400px';
    document.body.appendChild(box);
    const makeSrc = (mid) => `First line^[Footnote body text] and #link("#top")[$a + b$] <top>\n\n${mid}\n\nFinal line.`;
    const h = await eng.typeset(makeSrc('Middle one'), box, {
      widthPx: 400, progressive: false, settings: { a11y: { textLayer: true } },
    });

    // 1. textLayer aria-hidden + incremental edit keeps untouched prefix/suffix <p> nodes
    const rootEl = box.querySelector('.tsr-doc');
    const ariaHiddenActive = rootEl.getAttribute('aria-hidden') === 'true';
    const srBefore = [...box.querySelectorAll('.tsr-sr > p')];
    srBefore[0].__keepSr = 'first';
    srBefore[srBefore.length - 1].__keepSr = 'last';
    await h.update(makeSrc('Middle two updated'));
    const srAfter = [...box.querySelectorAll('.tsr-sr > p')];
    const srPrefixKept = srAfter[0]?.__keepSr === 'first';
    const srSuffixKept = srAfter[srAfter.length - 1]?.__keepSr === 'last';

    // 2. copy.mjs: <a>-wrapped inline math copies $a + b$; range ending at offset 0 of line 2 excludes line 2
    const lines = [...box.querySelectorAll('.tsr-line')];
    const r0 = document.createRange();
    r0.setStart(lines[0], 0);
    r0.setEnd(lines[1], 0);  // ends right at start of lines[1] -> lines[1] must NOT leak!
    const copiedFirstOnly = contentTextFromRange(r0, box);

    // 3. Semantic <pre> copy preserves newline/indentation
    const semHost = document.createElement('div');
    semHost.innerHTML = '<div class="tsr-flow"><pre>line1\n  line2<span data-syn="omitted">X</span></pre></div>';
    document.body.appendChild(semHost);
    const preRange = document.createRange();
    preRange.selectNodeContents(semHost.querySelector('pre'));
    const preCopied = contentTextFromRange(preRange, semHost);
    semHost.remove();

    // 4. refPreview aria-describedby + Escape close
    const fnLink = box.querySelector('a[href^="#tsr-fn"]');
    fnLink.focus();
    await new Promise((r) => setTimeout(r, 80));
    const pop = box.querySelector('.tsr-refpop');
    const describedByOk = !!pop && fnLink.getAttribute('aria-describedby') === pop.id;
    document.dispatchEvent(new KeyboardEvent('keydown', { key: 'Escape', bubbles: true }));
    const popClosedOnEsc = !box.querySelector('.tsr-refpop') && !fnLink.hasAttribute('aria-describedby');

    // 5. dispose() removes aria-hidden from root and tears down .tsr-sr
    h.dispose();
    const ariaCleanedAfterDispose = !rootEl.hasAttribute('aria-hidden') && !box.querySelector('.tsr-sr');
    eng.dispose();
    box.remove();

    return {
      ariaHiddenActive,
      srPrefixKept,
      srSuffixKept,
      copiedFirstOnly,
      preCopied,
      describedByOk,
      popClosedOnEsc,
      ariaCleanedAfterDispose,
    };
  });

  expect(res.ariaHiddenActive).toBe(true);
  expect(res.srPrefixKept).toBe(true);
  expect(res.srSuffixKept).toBe(true);
  expect(res.copiedFirstOnly).toContain('$a + b$');
  expect(res.copiedFirstOnly).not.toContain('Middle two updated');
  expect(res.preCopied).toBe('line1\n  line2');
  expect(res.describedByOk).toBe(true);
  expect(res.popClosedOnEsc).toBe(true);
  expect(res.ariaCleanedAfterDispose).toBe(true);
});

test('Phase 1C audit: cascade border/link paint, all-held empty/unchanged frames, Shadow DOM & print concurrency', async ({ page }) => {
  await page.goto('/test/e2e/harness.html');
  await page.waitForFunction(() => window.__tsrReady);

  const feedBundle = await renderTsm(
    '#{\n' +
    '  $.set({role: "theorem"}, {box: {border: "2px", borderColor: "#b91c1c", background: "#fee2e2", padding: "4px"}})\n' +
    '}\n#!theorem\nFramed text\n#theorem!\n\n#style({ color: "#b91c1c" })[#link("https://example.com")[Red link]]',
    { profile: 'feed' },
  );
  const feedExported = await exportStatic(feedBundle, { source: '' });

  const out = await page.evaluate(async ({ feedHtml }) => {
    const { createEngine } = await import('/runtime/src/main/shell.mjs');
    const eng = createEngine();

    // 1. Cascade: explicit border-color & explicit link color win in page & feed profiles
    const pBox = document.createElement('div');
    pBox.style.width = '360px';
    document.body.appendChild(pBox);
    const paintSrc =
      '#{\n' +
      '  $.set({role: "theorem"}, {box: {border: "2px", borderColor: "#b91c1c", background: "#fee2e2", padding: "4px"}})\n' +
      '}\n#!theorem\nFramed text\n#theorem!\n\n#style({ color: "#b91c1c" })[#link("https://example.com")[Red link]]';
    const hp = await eng.typeset(paintSrc, pBox, { widthPx: 360, progressive: false });
    const frameEl = pBox.querySelector('.tsr-frame');
    const linkEl = pBox.querySelector('a[href="https://example.com"]');
    const pageBorderColor = frameEl ? getComputedStyle(frameEl).borderTopColor : '';
    const pageBorderWidth = frameEl ? getComputedStyle(frameEl).borderTopWidth : '';
    const pageLinkColor = linkEl ? getComputedStyle(linkEl).color : '';

    // 2. Empty document & 100%-held zero-HTML-byte update frames do not throw or corrupt worker doc
    const hEmpty = await eng.typeset('', pBox, { widthPx: 360, progressive: false });
    const emptyBlockCount = pBox.querySelectorAll('.tsr-para').length;
    const emptyUpdate = await hEmpty.update('Alpha\n\nBeta');
    const sameUpdate = await hEmpty.update('Alpha\n\nBeta');
    const afterHeldUpdate = await hEmpty.update('Alpha edited\n\nBeta');

    // 3. Shadow DOM root-scoped stylesheet injection + retained view styles after dispose() + sweep on detach
    const shHost = document.createElement('div');
    document.body.appendChild(shHost);
    const shadow = shHost.attachShadow({ mode: 'open' });
    const shBox = document.createElement('div');
    shBox.style.width = '300px';
    shadow.appendChild(shBox);
    const hs = await eng.typeset('#style({ color: "#b91c1c", size: "22px" })[Shadow text]', shBox, { widthPx: 300, progressive: false });
    const shSpan = shBox.querySelector('.tsr-r:not(:empty)');
    const shHasContract = !!shadow.querySelector('style[data-tsr]');
    const shHasTheme = !!shadow.querySelector('style[data-tsr-theme]');
    const shColorBeforeDispose = getComputedStyle(shSpan).color;
    const shSizeBeforeDispose = getComputedStyle(shSpan).fontSize;
    hs.dispose();
    const shColorAfterDispose = getComputedStyle(shSpan).color;
    const shSizeAfterDispose = getComputedStyle(shSpan).fontSize;
    shHost.remove();
    // Next commit on connected hEmpty sweeps disconnected retained styles cleanly
    await hEmpty.update('Alpha edited 2\n\nBeta');
    const shSheetsAfterSweep = shadow.adoptedStyleSheets?.length ?? 0;

    // 4. Print cancellation via dispose() and concurrent prints settle without hanging
    const origPrint = window.print;
    window.print = () => {};  // never auto-fires afterprint
    const prBox1 = document.createElement('div');
    const prBox2 = document.createElement('div');
    prBox1.style.width = '300px';
    prBox2.style.width = '300px';
    document.body.append(prBox1, prBox2);
    const hP1 = await eng.typeset('Print doc one.', prBox1, { widthPx: 300, progressive: false });
    const hP2 = await eng.typeset('Print doc two.', prBox2, { widthPx: 300, progressive: false });

    const p1Done = Promise.race([
      hP1.print().then(() => 'settled'),
      new Promise((r) => setTimeout(() => r('timeout'), 1500)),
    ]);
    await new Promise((r) => setTimeout(r, 80));
    hP1.dispose();
    const disposeSettledPrint = await p1Done;

    let secondPrintSawRoot = false;
    window.print = () => {
      secondPrintSawRoot = document.querySelectorAll('[data-tsr-print="root"]').length === 1;
    };
    const pa = Promise.race([hP2.print().then(() => 'a-settled'), new Promise((r) => setTimeout(() => r('a-timeout'), 1500))]);
    const hP3 = await eng.typeset('Print doc three.', prBox1, { widthPx: 300, progressive: false });
    const pb = hP3.print();
    const firstSettledOnConcurrent = await pa;
    await new Promise((r) => setTimeout(r, 40));
    window.dispatchEvent(new Event('afterprint'));
    await pb;
    window.print = origPrint;

    eng.dispose();
    pBox.remove();
    prBox1.remove();
    prBox2.remove();
    return {
      feedHasRed: feedHtml.includes('#b91c1c'),
      pageBorderColor,
      pageBorderWidth,
      pageLinkColor,
      emptyBlockCount,
      sameKept: sameUpdate.kept,
      emptyUpdateOk: emptyUpdate.html.includes('Alpha') && afterHeldUpdate.html.includes('Alpha edited'),
      shHasContract,
      shHasTheme,
      shColorBeforeDispose,
      shSizeBeforeDispose,
      shColorAfterDispose,
      shSizeAfterDispose,
      shSheetsAfterSweep,
      disposeSettledPrint,
      secondPrintSawRoot,
      firstSettledOnConcurrent,
    };
  }, { feedHtml: feedExported.html });

  expect(out.feedHasRed).toBe(true);
  expect(out.pageBorderColor).toBe('rgb(185, 28, 28)');
  expect(out.pageBorderWidth).toBe('2px');
  expect(out.pageLinkColor).toBe('rgb(185, 28, 28)');
  expect(out.emptyBlockCount).toBe(0);
  expect(out.sameKept).toBe(2);
  expect(out.emptyUpdateOk).toBe(true);
  expect(out.shHasContract).toBe(true);
  expect(out.shHasTheme).toBe(true);
  expect(out.shColorBeforeDispose).toBe('rgb(185, 28, 28)');
  expect(out.shSizeBeforeDispose).toBe('22px');
  expect(out.shColorAfterDispose).toBe('rgb(185, 28, 28)');
  expect(out.shSizeAfterDispose).toBe('22px');
  expect(out.shSheetsAfterSweep).toBe(0);
  expect(out.disposeSettledPrint).toBe('settled');
  expect(out.secondPrintSawRoot).toBe(true);
  expect(out.firstSettledOnConcurrent).toBe('a-settled');
});

test('Phase 1C audit: effective profile, cssSafeFont, bidirectional nested renderProject links & copy boundary', async ({ page }) => {
  // 1. renderTsm effective profile precedence + cssSafeFont fallback
  const bFeedWin = await renderTsm('#style({ color: "#b91c1c" })[Feed text] $a+b$', {
    profile: 'feed',
    settings: { render: { profile: 'page' } },
  });
  expect(bFeedWin.profile).toBe('feed');
  expect(bFeedWin.settings.render.profile).toBe('feed');
  expect(bFeedWin.styles.paint).toBe('');
  const eFeedWin = await exportStatic(bFeedWin, { source: '' });
  expect(eFeedWin.html.startsWith('<article lang=')).toBe(true);

  const bFeedFromSettings = await renderTsm('#style({ color: "#b91c1c" })[From settings]', {
    settings: { render: { profile: 'feed' } },
  });
  expect(bFeedFromSettings.profile).toBe('feed');
  expect(bFeedFromSettings.styles.paint).toBe('');

  const bBadFont = await renderTsm('Font safety.', {
    settings: { fonts: { body: 'Georgia /*evil*/; } *{color:red}' } },
  });
  const eBadFont = await exportStatic(bBadFont, { source: 'Font safety.', hydrate: false });
  expect(eBadFont.html).toContain('font-family:');
  expect(eBadFont.html).not.toContain('/*evil*/');
  const eDirectBadFont = await exportStatic(
    { html: '<p>x</p>', settings: { fonts: { body: 'Georgia /*evil*/; } *{color:red}' } } },
    { source: 'x', hydrate: false },
  );
  expect(eDirectBadFont.html).toContain('font-family: serif;');
  expect(eDirectBadFont.html).not.toContain('/*evil*/');

  // 2. renderProject bidirectional cross-doc links between root and nested route
  const proj = await renderProject({
    files: [
      { doc: 'one', source: '= Chapter One <o>\n\n#link({target: "t"})[go two]\n', baseDir: root, rootDir: root },
      { doc: 'two', source: '= Chapter Two <t>\n\n#link({target: "o"})[back one]\n', baseDir: root, rootDir: root },
    ],
    urls: { one: 'one.html', two: 'sub/two/' },
  });
  expect(proj.docs[0].html).toContain('href="sub/two/#tsr-t"');
  expect(proj.docs[1].html).toContain('href="../../one.html#tsr-o"');

  // 3. Copy boundary ending at (line2.firstChild.firstChild, 0) excludes line 2
  await page.goto('/test/e2e/harness.html');
  await page.waitForFunction(() => window.__tsrReady);
  const copied = await page.evaluate(async () => {
    const { createEngine } = await import('/runtime/src/main/shell.mjs');
    const { contentTextFromRange } = await import('/runtime/src/main/copy.mjs');
    const eng = createEngine();
    const box = document.createElement('div');
    box.style.width = '300px';
    document.body.appendChild(box);
    await eng.typeset('Line one.\n\nLine two.', box, { widthPx: 300, progressive: false });
    const lines = [...box.querySelectorAll('.tsr-line')];
    const tn = lines[1].querySelector('.tsr-r').firstChild;
    const r = document.createRange();
    r.setStart(lines[0], 0);
    r.setEnd(tn, 0);
    const txt = contentTextFromRange(r, box);
    eng.dispose();
    box.remove();
    return txt;
  });
  expect(copied).toBe('Line one.');
});
