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

test('math: variant slot preservation, always limits, unaliased macros, aligned binary minus, and no NULs', async ({ page }) => {
  await openHarness(page);
  const src = [
    '#{',
    '  $.math.op("esssup", { limits: "always" })',
    '  $.math.fn("mix", ["x"], "bold(#x) + #x")',
    '}',
    '',
    'Compare $bold(underline(x))$ vs $bold(overline(x))$, $esssup_(x in X) f(x)$, $mix(x)$, and $quad() a$.',
    '',
    '$ bold(cases(x & "if" x >= 0; x y z & "otherwise")) $',
    '',
    '$ x &= a + b \\',
    '  z &- y &= c $',
  ].join('\n');

  const r = await page.evaluate(async (s) => await window.__tsr.typeset(s, { widthPx: 420, progressive: false }), src);
  expect(r.diags).toBe('');
  const report = await page.evaluate(() => window.__tsr.audit());
  expect(report.failures).toEqual([]);

  const check = await page.evaluate(() => {
    const maths = [...document.querySelectorAll('#out .tsr-math')];
    const html = document.getElementById('out').innerHTML;
    const ruleTop = (m) => {
      const rule = m?.querySelector('.tsr-mr');
      if (!rule || !m) return null;
      const h = parseFloat(m.style.height);
      const va = parseFloat(m.style.verticalAlign);
      return { rTop: parseFloat(rule.style.top), base: h + va, height: h };
    };
    const u = ruleTop(maths[0]);
    const o = ruleTop(maths[1]);
    // Always-limits inline op should place subscript below glyph (higher top px than main glyph)
    const opM = maths[2];
    const opGlyphs = opM ? [...opM.querySelectorAll('.tsr-mg')].map((g) => ({
      text: g.textContent,
      top: parseFloat(g.style.top),
      left: parseFloat(g.style.left),
    })) : [];
    const mixM = maths[3];
    const mixTexts = mixM ? [...mixM.querySelectorAll('.tsr-mg')].map((g) => g.textContent) : [];
    const casesRows = maths[5] ? [...maths[5].querySelectorAll('.tsr-mg')].filter((g) => g.textContent.trim() === '𝐱').map((g) => parseFloat(g.style.left)) : [];
    const lastM = maths[maths.length - 1];
    const alignRowGlyphs = lastM
      ? [...lastM.querySelectorAll('.tsr-mg')].map((g) => {
          const rect = g.getBoundingClientRect();
          return { text: g.textContent.trim(), left: parseFloat(g.style.left), w: rect.width };
        })
      : [];
    return {
      count: maths.length,
      hasNul: html.includes('\0'),
      u,
      o,
      opGlyphs,
      mixTexts,
      casesRows,
      alignRowGlyphs,
    };
  });

  expect(check.count).toBeGreaterThanOrEqual(7);
  expect(check.hasNul).toBe(false);
  // underline rule sits below baseline (rTop > base); overline rule sits above baseline near top of formula box
  expect(check.u).not.toBeNull();
  expect(check.o).not.toBeNull();
  expect(check.u.rTop).toBeGreaterThan(check.u.base);
  expect(check.o.rTop).toBeLessThan(check.o.base * 0.25);
  // always-limits esssup puts its subscript below the operator baseline
  const opMain = check.opGlyphs.find((g) => g.text === 'esssup');
  const opSub = check.opGlyphs.find((g) => g.text === '∈');
  expect(opMain).toBeDefined();
  expect(opSub).toBeDefined();
  expect(opSub.top).toBeGreaterThan(opMain.top);
  // cases has 3 bold 'x' glyphs: row0 col0, row0 col1 ('x >= 0'), and row1 col0 aligned at col0 left edge
  expect(check.casesRows.length).toBe(3);
  expect(check.casesRows[0]).toBeCloseTo(check.casesRows[2], 1);
  expect(check.casesRows[1]).toBeGreaterThan(check.casesRows[0]);
  // mix(x) has bold mathematical x (U+1D431 = 𝐱) and plain x distinct
  expect(check.mixTexts.length).toBeGreaterThanOrEqual(3);
  expect(check.mixTexts[0]).not.toBe(check.mixTexts[check.mixTexts.length - 1]);
  // aligned display row z &- y &= c places binary minus cleanly between z and y (non-unary binary gap)
  const gZ = check.alignRowGlyphs.find((g) => g.text === 'z');
  const gMinus = check.alignRowGlyphs.find((g) => g.text === '−');
  const gY = check.alignRowGlyphs.find((g) => g.text === 'y');
  expect(gZ).toBeDefined();
  expect(gMinus).toBeDefined();
  expect(gY).toBeDefined();
  expect(gMinus.left).toBeGreaterThan(gZ.left + gZ.w + 1);
  expect(gY.left).toBeGreaterThan(gMinus.left + gMinus.w + 1);
});
