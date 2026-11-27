// Phase 3B E2E verification: unified Page Box Geometry & @page :left/:right with
// Gecko >= 3px slack, running headers/footers (paged-only, skipFirst, skipChapterStart,
// single-line truncation), media: "paged" host-box convergence, and linked inline image/math.
import { test, expect } from '@playwright/test';

test.describe('Phase 3B Print, Paged Geometry & Inline Objects Suite', () => {
  test.beforeEach(({}, testInfo) => {
    if (testInfo.project.name !== 'chromium-dsf1') testInfo.skip();
  });

  test('tsm:book mirrored @page :left/:right, >=3px Gecko slack, and running headers/footers (paged only)', async ({ page }) => {
    const errors = [];
    page.on('pageerror', (e) => errors.push(String(e)));

    const filler = Array.from({ length: 14 }, (_, i) =>
      `Paragraph ${i + 1}: steady body prose measuring vertical progression across multiple A4 book sheets so continuation headers appear cleanly.`
    ).join('\n\n');

    const source = `#template("tsm:book", { toc: false, title: "Book Title", theorems: false })

= First Chapter

${filler}

== An Extraordinarily Long Section Heading Title Designed To Truncate Cleanly Inside Narrow Running Header Slot

${filler}
`;

    await page.goto('/test/e2e/harness.html');
    await page.waitForFunction(() => window.__tsrReady);

    const out = await page.evaluate(async ({ source }) => {
      const { createEngine } = await import('/runtime/src/main/shell.mjs');
      const hostEl = document.createElement('div');
      hostEl.style.width = '560px';
      document.body.appendChild(hostEl);
      const engine = createEngine();
      try {
        const handle = await engine.typeset(source, hostEl, { widthPx: 560 });
        const webHeaders = hostEl.querySelectorAll('.tsr-page-header').length;
        const webFooters = hostEl.querySelectorAll('.tsr-page-footer').length;

        const realPrint = window.print;
        let captured = null;
        window.print = () => {
          const styleEl = document.querySelector('style[data-tsr-print="style"]');
          const rootEl = document.querySelector('[data-tsr-print="root"]');
          const sheets = [...(rootEl?.querySelectorAll('.tsr-sheet') ?? [])].map((sh) => ({
            height: sh.style.height,
            hasHeader: !!sh.querySelector('.tsr-page-header'),
            headerText: sh.querySelector('.tsr-page-header')?.textContent ?? '',
            headerHeight: sh.querySelector('.tsr-page-header')?.style.height ?? '',
            hasFooter: !!sh.querySelector('.tsr-page-footer'),
            footerText: sh.querySelector('.tsr-page-footer')?.textContent ?? '',
            footerHeight: sh.querySelector('.tsr-page-footer')?.style.height ?? '',
          }));
          captured = { css: styleEl?.textContent ?? '', sheets };
          setTimeout(() => window.dispatchEvent(new Event('afterprint')), 0);
        };
        let res;
        try {
          res = await handle.print();
        } finally {
          window.print = realPrint;
        }
        return {
          diags: handle.diags,
          webHeaders,
          webFooters,
          pageGeom: res.pageGeom,
          captured,
          leftover: !!document.querySelector('[data-tsr-print]'),
        };
      } finally {
        engine.dispose();
        hostEl.remove();
      }
    }, { source });

    expect(errors).toEqual([]);
    expect(out.diags).not.toContain('error ');
    // Web flowing version must never render running headers/footers.
    expect(out.webHeaders).toBe(0);
    expect(out.webFooters).toBe(0);
    expect(out.leftover).toBe(false);

    // Unified Page Box Geometry for tsm:book (A4 + mirrored inner/outer margins + running bands).
    expect(out.pageGeom).toBeTruthy();
    expect(out.pageGeom.mirrored).toBe(true);
    expect(Math.abs(out.pageGeom.sheetW - 793.7)).toBeLessThan(0.1);
    expect(Math.abs(out.pageGeom.sheetH - 1122.52)).toBeLessThan(0.1);
    expect(out.pageGeom.bodyAvailH).toBeLessThan(out.pageGeom.printableH);
    expect(out.pageGeom.headerH).toBeGreaterThan(0);
    expect(out.pageGeom.footerH).toBeGreaterThan(0);

    // @page size and mirrored :first / :left / :right rules with >= 3px Gecko slack.
    const css = out.captured.css;
    expect(css).toContain('@page { size: 793.7px 1122.52px;');
    expect(css).toContain('@page :first { margin:');
    expect(css).toContain('@page :right { margin:');
    expect(css).toContain('@page :left { margin:');

    const parseMargins = (re) => {
      const m = css.match(re);
      expect(m).toBeTruthy();
      return [Number(m[1]), Number(m[2]), Number(m[3]), Number(m[4])];
    };
    const [rt, rr, rb, rl] = parseMargins(/@page :right \{ margin: ([\d.]+)px ([\d.]+)px ([\d.]+)px ([\d.]+)px; \}/);
    const [lt, lr, lb, ll] = parseMargins(/@page :left \{ margin: ([\d.]+)px ([\d.]+)px ([\d.]+)px ([\d.]+)px; \}/);
    expect(rl).not.toBe(rr);
    expect(ll).toBe(rr);
    expect(lr).toBe(rl);
    expect(out.pageGeom.sheetW - rl - rr).toBeGreaterThanOrEqual(out.pageGeom.printableW + 3);
    expect(out.pageGeom.sheetW - ll - lr).toBeGreaterThanOrEqual(out.pageGeom.printableW + 3);
    expect(out.pageGeom.sheetH - rt - rb).toBeGreaterThanOrEqual(out.pageGeom.printableH + 3);
    expect(out.pageGeom.sheetH - lt - lb).toBeGreaterThanOrEqual(out.pageGeom.printableH + 3);

    // Multi-page sheets: page 1 has skipFirst/skipChapterStart (no header), later sheet has header + footer.
    const sheets = out.captured.sheets;
    expect(sheets.length).toBeGreaterThanOrEqual(2);
    expect(sheets[0].hasHeader).toBe(false);
    expect(sheets.some((s) => s.hasHeader)).toBe(true);
    expect(sheets.every((s) => s.hasFooter)).toBe(true);
  });

  test('media: paged host-measured raw(measure: "host") converges in paginate()', async ({ page }) => {
    const errors = [];
    page.on('pageerror', (e) => errors.push(String(e)));

    const source = `Visible on both.

#!note(style: {media: "paged"})
#raw("<div style='padding-top:140px;line-height:0'>Paged Host Box</div>", { height: 20, measure: "host" })
#note!

Trailing paragraph.`;

    await page.goto('/test/e2e/harness.html');
    await page.waitForFunction(() => window.__tsrReady);

    const out = await page.evaluate(async ({ source }) => {
      const { createEngine } = await import('/runtime/src/main/shell.mjs');
      const hostEl = document.createElement('div');
      hostEl.style.width = '360px';
      document.body.appendChild(hostEl);
      const engine = createEngine();
      try {
        const handle = await engine.typeset(source, hostEl, {
          widthPx: 360,
          settings: { render: { allowRawHtml: true } },
        });
        const webHasPaged = handle.html.includes('Paged Host Box');
        const pg = await handle.paginate({ pageWidthPx: 360, pageHeightPx: 400 });
        return {
          diags: handle.diags,
          pgDiags: pg.diags,
          webHasPaged,
          pagedHtml: pg.html,
        };
      } finally {
        engine.dispose();
        hostEl.remove();
      }
    }, { source });

    expect(errors).toEqual([]);
    expect(out.diags).not.toContain('error ');
    expect(out.pgDiags).not.toContain('error ');
    expect(out.webHasPaged).toBe(false);
    expect(out.pagedHtml).toContain('Paged Host Box');
    expect(out.pagedHtml).toMatch(/<div class="tsr-raw"[^>]*style="[^"]*height:140px/);
  });

  test('linked inline #image and inline math render clickable <a> wrappers with clean audit', async ({ page }) => {
    const errors = [];
    page.on('pageerror', (e) => errors.push(String(e)));

    const source = `Inline link image #link("https://example.com/img")[#image("img/w40h20.png", {alt: "pic"})] and inline link math #link("https://example.com/eq")[$x^2$] in text.`;

    await page.goto('/test/e2e/harness.html');
    await page.waitForFunction(() => window.__tsrReady);

    const res = await page.evaluate(async ({ source }) => {
      return await window.__tsr.typeset(source, { widthPx: 420 });
    }, { source });

    expect(errors).toEqual([]);
    expect(res.diags).toBe('');

    const dom = await page.evaluate(() => {
      const aImg = document.querySelector('#out a.tsr-r[href="https://example.com/img"]');
      const img = aImg?.querySelector('img');
      const aMth = document.querySelector('#out a.tsr-r[href="https://example.com/eq"]');
      const mth = aMth?.querySelector('.tsr-math');
      return {
        hasImgLink: !!aImg && !!img,
        imgBox: img ? img.getBoundingClientRect().toJSON() : null,
        hasMathLink: !!aMth && !!mth,
        mathBox: mth ? mth.getBoundingClientRect().toJSON() : null,
        audit: window.__tsr.audit(),
      };
    });

    expect(dom.hasImgLink).toBe(true);
    expect(dom.imgBox.width).toBeGreaterThan(35);
    expect(dom.imgBox.height).toBeGreaterThan(15);
    expect(dom.hasMathLink).toBe(true);
    expect(dom.mathBox.width).toBeGreaterThan(5);
    expect(dom.mathBox.height).toBeGreaterThan(5);
    expect(dom.audit.failures).toEqual([]);
  });
});
