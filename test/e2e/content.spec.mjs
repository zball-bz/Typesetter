// Comprehensive structured document content & incremental edit preservation in browser
import { test, expect } from '@playwright/test';

async function openHarness(page) {
  await page.goto('/test/e2e/harness.html');
  await page.waitForFunction(() => window.__tsrReady);
}

test('content: headings, lists, terms, quotes, tables, figures, notes, toc, and cross-refs', async ({ page }) => {
  await openHarness(page);
  const src = [
    '= Document Title <top>',
    '',
    '#toc()',
    '',
    '== Core Elements <sec-core>',
    '',
    'An introductory paragraph with *strong*, _emphasis_, `code`, and footnote^[Footnote body with $a^2 + b^2 = c^2$.] referencing @tbl1 and @fig1.',
    '',
    '- Unordered bullet one',
    '  + Nested ordered A',
    '  + Nested ordered B',
    '- Unordered bullet two',
    '',
    '/ Term One: Description of first term.',
    '/ Term Two: Description of second term.',
    '',
    '> Blockquote naming *important* claim and @sec-core.',
    '',
    '#!table(cols: 3, align: "lcr", label: "tbl1")',
    'Item | Count | Cost',
    'Widget | 3 | 12.50',
    '中文项目 | 四 | 99.00',
    '#table!',
    '',
    '#!figure(label: "fig1")',
    'Figure caption paragraph describing @tbl1.',
    '#figure!',
    '',
    '== Closing Notes',
    '',
    'Refer back to @top and footnote @fn-1.',
    '',
    '#notes()',
  ].join('\n');

  const r = await page.evaluate(async (s) => await window.__tsr.typeset(s, { widthPx: 420 }), src);
  expect(r.diags).toBe('');
  const report = await page.evaluate(() => window.__tsr.audit());
  expect(report.lines).toBeGreaterThan(10);
  expect(report.failures).toEqual([]);

  const summary = await page.evaluate(() => {
    const out = document.getElementById('out');
    const sem = document.createElement('div');
    sem.innerHTML = window.__tsr.semanticHtml();
    return {
      hasTypesetToc: !!out.querySelector('[data-role="toc"]'),
      hasToc: !!sem.querySelector('nav[data-role="toc"]'),
      hasTable: !!sem.querySelector('table#tsr-tbl1'),
      hasFigure: !!sem.querySelector('figure#tsr-fig1 > figcaption'),
      hasQuote: !!sem.querySelector('blockquote'),
      hasDl: !!sem.querySelector('dl > dt') && !!sem.querySelector('dl > dd'),
      hasNotes: !!sem.querySelector('section[data-role="notes"] li#tsr-fn-1'),
      hasNoteRef: !!out.querySelector('a[href="#tsr-fn-1"]'),
      linkCount: out.querySelectorAll('a[href^="#tsr-"]').length,
      copy: window.__tsr.copyText(),
    };
  });
  expect(summary.hasTypesetToc).toBe(true);
  expect(summary.hasToc).toBe(true);
  expect(summary.hasTable).toBe(true);
  expect(summary.hasFigure).toBe(true);
  expect(summary.hasQuote).toBe(true);
  expect(summary.hasDl).toBe(true);
  expect(summary.hasNotes).toBe(true);
  expect(summary.hasNoteRef).toBe(true);
  expect(summary.linkCount).toBeGreaterThanOrEqual(4);
  expect(summary.copy).toContain('Widget\t3\t12.50');
  expect(summary.copy).toContain('中文项目\t四\t99.00');
  expect(summary.copy).toContain('Document Title');
});

test('content: incremental update preserves unaffected rich content blocks', async ({ page }) => {
  await openHarness(page);
  const mk = (mid) => [
    '= Rich Document',
    '',
    '- Item Alpha',
    '- Item Beta',
    '',
    `Middle paragraph: ${mid}`,
    '',
    '#!table(cols: 2)',
    'K | V',
    'x | 1',
    '#table!',
    '',
    '> Closing quote remains identical.',
  ].join('\n');

  await page.evaluate(async (s) => await window.__tsr.typeset(s, { widthPx: 380, progressive: false }), mk('initial text.'));
  await page.evaluate(() => {
    document.querySelectorAll('#out .tsr-para').forEach((el, i) => { el.__keep = i; });
  });
  const u = await page.evaluate(async (s) => await window.__tsr.update(s), mk('updated text that wraps onto a slightly different width.'));
  expect(u.diags).toBe('');
  expect(u.patched).toBe(true);
  expect(u.kept).toBeGreaterThanOrEqual(2);
  const keptTop = await page.evaluate(() => {
    const first = document.querySelector('#out .tsr-doc > .tsr-para:first-child');
    return first?.__keep !== undefined;
  });
  expect(keptTop).toBe(true);
});

test('content: dir attributes, list + numbered wrapping code, emoji clusters, and regional punctuation', async ({ page }) => {
  await openHarness(page);
  const src = [
    '#{ $.doc({ dir: "rtl", lang: "ja" }) }',
    '',
    '= 見出し：概要（テスト）',
    '',
    '#style({ text: { dir: "auto" } })[שלום 世界：（）こんにちは。]',
    '',
    '#!quote(style: { dir: "ltr" })',
    'English quote with café and e\u0301.',
    '#quote!',
    '',
    '- ```js(lineNo: 1, wrap: true)\n  const sameRow = true;\n  ```\n',
    '',
    '- List item with numbered wrapping code:',
    '  ```js(lineNo: 1, wrap: true)',
    '  const family = "👨\u200D👩\u200D👧 🇯🇵 e\u0301";',
    '  const value = 42;',
    '  ```',
  ].join('\n');

  const r = await page.evaluate(async (s) => await window.__tsr.typeset(s, { widthPx: 320 }), src);
  expect(r.diags).toBe('');
  const report = await page.evaluate(() => window.__tsr.audit());
  expect(report.lines).toBeGreaterThan(3);
  expect(report.failures).toEqual([]);

  const info = await page.evaluate(() => {
    const out = document.getElementById('out');
    const sem = document.createElement('div');
    sem.innerHTML = window.__tsr.semanticHtml();
    const doc = out.querySelector('.tsr-doc');
    const autoSpan = out.querySelector('[dir="auto"]');
    const semAuto = sem.querySelector('[dir="auto"]');
    const semQuote = sem.querySelector('blockquote[dir="ltr"]');
    const html = out.innerHTML;
    const markers = [...out.querySelectorAll('.tsr-marker')].map((m) => m.textContent.trim());
    const firstCodeLine = [...out.querySelectorAll('.tsr-line')].find((l) => l.textContent.includes('sameRow'));
    const codeLineMarkers = firstCodeLine
      ? [...firstCodeLine.querySelectorAll('.tsr-marker')].map((m) => m.textContent.trim())
      : [];
    return {
      docDir: doc?.getAttribute('dir'),
      docLang: doc?.getAttribute('lang'),
      hasAutoSpan: !!autoSpan,
      hasSemAuto: !!semAuto,
      hasSemQuote: !!semQuote,
      hasBullet: markers.some((m) => m.includes('•')),
      hasLineNo1: codeLineMarkers.includes('1') && codeLineMarkers.some((m) => m.includes('•')),
      hasEmoji: html.includes('👩') && html.includes('🇯🇵'),
    };
  });
  expect(info.docDir).toBe('rtl');
  expect(info.docLang).toBe('ja');
  expect(info.hasAutoSpan).toBe(true);
  expect(info.hasSemAuto).toBe(true);
  expect(info.hasSemQuote).toBe(true);
  expect(info.hasBullet).toBe(true);
  expect(info.hasLineNo1).toBe(true);
  expect(info.hasEmoji).toBe(true);
});
