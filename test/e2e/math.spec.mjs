// Math rendering, layout invariants, copy fidelity, custom math fonts, and breaking
import { test, expect } from '@playwright/test';

async function openHarness(page) {
  await page.goto('/test/e2e/harness.html');
  await page.waitForFunction(() => window.__tsrReady);
}

test('math: calculus, matrices, variants, and tall delimiters pass DOM audit', async ({ page }) => {
  await openHarness(page);
  const src = [
    '= Mathematical Structures',
    '',
    'The Gaussian integral $int_0^oo e^(-x^2) d x = sqrt(pi)/2$ and binomial $binom(n, k)$:',
    '',
    '$ f(x) &= cases(x^2 & "if" x >= 0; -x & "otherwise") $ <eq-cases>',
    '$ overbrace(x_1 + cdots + x_n, n) &= lr((, frac(a, b) + root(3, c) | norm(v), )) $ <eq-stretch>',
    '',
    'Matrices $A = bmat(1, 0; 0, 1) in RR^(2 times 2)$ with $cal(F)$, $frak(g)$, $sans(T)$ satisfy @eq-cases and @eq-stretch.',
  ].join('\n');
  const r = await page.evaluate(async (s) => await window.__tsr.typeset(s, { widthPx: 420, progressive: false }), src);
  expect(r.diags).toBe('');
  const report = await page.evaluate(() => window.__tsr.audit());
  expect(report.lines).toBeGreaterThan(0);
  expect(report.failures).toEqual([]);

  const mathMeta = await page.evaluate(() => {
    const els = [...document.querySelectorAll('#out .tsr-math')];
    return els.map((e) => ({
      w: e.getBoundingClientRect().width,
      h: e.getBoundingClientRect().height,
      copy: e.getAttribute('data-copy'),
    }));
  });
  expect(mathMeta.length).toBeGreaterThanOrEqual(6);
  for (const m of mathMeta) {
    expect(m.w).toBeGreaterThan(0);
    expect(m.h).toBeGreaterThan(0);
    expect(m.copy).toMatch(/^\$/);
  }
});

test('math: narrow CJK inline breaking splits at relations/operators and copies cleanly once', async ({ page }) => {
  await openHarness(page);
  const src = '设关系 $a_1 + a_2 + a_3 + a_4 = b_1 + b_2 + b_3 + b_4$ 在窄栏中折行并保留上下文。';
  const r = await page.evaluate(async (s) => await window.__tsr.typeset(s, { widthPx: 200, progressive: false }), src);
  expect(r.diags).toBe('');
  const report = await page.evaluate(() => window.__tsr.audit());
  expect(report.failures).toEqual([]);

  const info = await page.evaluate(() => {
    const segs = [...document.querySelectorAll('#out .tsr-math[data-copy]')];
    const groups = new Set(segs.map((e) => e.getAttribute('data-copy-group')));
    return { segCount: segs.length, groupCount: groups.size, copied: window.__tsr.copyText() };
  });
  expect(info.segCount).toBeGreaterThan(1);
  expect(info.groupCount).toBe(1);
  expect(info.copied).toBe('设关系 $a_1 + a_2 + a_3 + a_4 = b_1 + b_2 + b_3 + b_4$ 在窄栏中折行并保留上下文。');
});

test('math: custom STIX Two Math .tsmf font chain loads and lays out in browser', async ({ page }) => {
  await openHarness(page);
  const src = 'With STIX primary, $ϱ = sum_(k=1)^n x_k / sqrt(1 + k^2)$ renders cleanly.';
  const opts = {
    widthPx: 360,
    progressive: false,
    settings: { doc: { lang: 'en' }, math: { fonts: ['stix-two-math'] } },
    fonts: [{ family: 'STIX Two Math', role: 'math', metrics: '/test/math/stix-two-math.tsmf' }],
  };
  const r = await page.evaluate(async ({ src, opts }) => await window.__tsr.typeset(src, opts), { src, opts });
  expect(r.diags).toBe('');
  const hasStix = await page.evaluate(() => {
    const glyphs = [...document.querySelectorAll('#out .tsr-math .tsr-mg')];
    return glyphs.some((g) => getComputedStyle(g).fontFamily.includes('STIX Two Math'));
  });
  expect(hasStix).toBe(true);
});

test('math: source mode (feed setting render.math: source) preserves raw math tokens', async ({ page }) => {
  await openHarness(page);
  const r = await page.evaluate(async () =>
    await window.__tsr.typeset('Inline $x^2 + 1$ here.', {
      widthPx: 300,
      settings: { render: { math: 'source' } },
    }));
  expect(r.diags).toBe('');
  const sem = await page.evaluate(() => window.__tsr.semanticHtml());
  expect(sem).toContain('class="tsr-mathsrc"');
  expect(sem).toContain('$x^2 + 1$');
});
