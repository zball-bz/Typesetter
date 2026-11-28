// Native declarative vector graphics E2E (docs/v2/graphic-design.md).
import { test, expect } from '@playwright/test';
import { dirname, resolve } from 'node:path';
import { fileURLToPath } from 'node:url';
import { renderTsm } from '../../runtime/src/node/render.mjs';

const root = resolve(dirname(fileURLToPath(import.meta.url)), '../..');

const DIAGRAM_DOC = `= Vector & Plot Diagrams <ch-diag>

#!figure(label: "fig-lanes")
#(graphic({ w: 560, h: 110, alt: "AVX-512 8-lane shift" }, (g) => {
  for (let i = 0; i < 8; i++) {
    g.rect(16 + i * 66, 20, 60, 34, { rx: 4, fill: i === 0 ? "hatch-c1" : "surface", stroke: i === 0 ? "c1" : "ink" });
    g.label(46 + i * 66, 37, #[$a_#(i)$], { anchor: "center" });
  }
  g.arrow(46, 62, 112, 86, { stroke: "accent", dash: [4, 3] });
  g.label(112, 92, #[移位后参考 @ch-diag], { anchor: "n", size: 0.78, bg: "paper" });
}))
8 通道向量寄存器移位示意图。
#figure!

#!figure(label: "fig-roof")
#(graphic({ w: 480, h: 200, alt: "Roofline chart" }, (g) => {
  g.group({ translate: [56, 16] }, (sub) => {
    sub.rect(0, 0, 390, 144, { fill: "surface", stroke: "grid" });
    sub.polyline([[0, 130], [160, 24], [380, 24]], { stroke: "c1", strokeWidth: 2 });
    sub.label(-34, 72, #[吞吐 (GB/s)], { rotate: -90, size: 0.75, anchor: "center" });
    sub.label(160, 24, #[$omega_N^k$ 拐点], { anchor: "s", offset: [0, -8], size: 0.8, box: { pad: 4, rx: 3, fill: "paper", stroke: "c1" } });
  });
}))
Roofline 性能示意图，见 @fig-lanes。
#figure!
`;

test.describe('Declarative Graphics (KIND.graphic)', () => {
  test.beforeEach(({}, testInfo) => {
    if (testInfo.project.name !== 'chromium-dsf1') testInfo.skip();
  });

  test('Node SSR + cross-ref + hatch/arrow defs + feed fallback', async () => {
    const b = await renderTsm(DIAGRAM_DOC, { rootDir: root });
    expect(b.ok).toBe(true);
    expect(b.html).toContain('class="tsr-graphic-s"');
    expect(b.html).toContain('<pattern id="tsr-gs0-h0"');
    expect(b.html).toContain('<marker id="tsr-gs0-m0"');
    expect(b.html).toContain('rotate(-90.000deg)');
    expect(b.html).toContain('tsr-math');
    expect(b.html).toContain('图 1');
    expect(b.html).not.toContain('<script');

    // Feed profile degrades cleanly to alt text
    const feed = await renderTsm(DIAGRAM_DOC, { rootDir: root, profile: 'feed' });
    expect(feed.ok).toBe(true);
    expect(feed.html).toContain('[AVX-512 8-lane shift]');
    expect(feed.html).toContain('[Roofline chart]');
    expect(feed.html).not.toContain('<svg');
  });

  test('Browser typeset: dual-layer SVG + MathBox overlay, group translate/rotate, auto-box alignment, narrow scaling & unique defs', async ({ page }) => {
    const errors = [];
    page.on('pageerror', (e) => errors.push(String(e)));
    await page.goto('/');
    const out = await page.evaluate(async (src) => {
      const { createEngine } = await import('/runtime/src/main/shell.mjs');
      const engine = createEngine();
      const el = document.createElement('div');
      el.style.width = '640px';
      document.body.appendChild(el);
      const h = await engine.typeset(src, el, { widthPx: 640 });
      const roof = el.querySelectorAll('.tsr-graphic')[1];
      const roofRect = roof?.getBoundingClientRect();
      const roofLabels = roof ? [...roof.querySelectorAll('.tsr-glabel')] : [];
      const boxSvgRect = roof?.querySelectorAll('rect')[1]?.getBoundingClientRect();
      const boxLabelRect = roofLabels[1]?.getBoundingClientRect();
      const wide = {
        graphics: el.querySelectorAll('.tsr-graphic').length,
        svgs: el.querySelectorAll('.tsr-gsvg').length,
        labels: el.querySelectorAll('.tsr-glabel').length,
        mathInLabels: el.querySelectorAll('.tsr-glabel .tsr-math').length,
        defsIds: [...el.querySelectorAll('.tsr-gsvg defs [id]')].map((n) => n.id),
        w0: el.querySelector('.tsr-graphic')?.getBoundingClientRect().width ?? 0,
        rotatedLabel: [...el.querySelectorAll('.tsr-glabel')].some((n) => n.style.transform.includes('matrix(')),
        svgRectsInRoof: roof?.querySelectorAll('rect').length ?? 0,
        // Group translate [56, 16] moves label at (160, 24) to ~216px from roof left.
        roofBoxCenterX: boxSvgRect && roofRect ? (boxSvgRect.left + boxSvgRect.right) / 2 - roofRect.left : 0,
        boxContainsLabel: Boolean(
          boxSvgRect && boxLabelRect &&
          boxSvgRect.left <= boxLabelRect.left + 1 &&
          boxSvgRect.right >= boxLabelRect.right - 1 &&
          boxSvgRect.top <= boxLabelRect.top + 1 &&
          boxSvgRect.bottom >= boxLabelRect.bottom - 1
        ),
      };
      // Relayout narrow (320px): uniform scaling shrinks graphic to <= 320px with transform: scale(...)
      await h.relayout(320);
      const narrow = {
        w0: el.querySelector('.tsr-graphic')?.getBoundingClientRect().width ?? 0,
        ovTransform: el.querySelector('.tsr-glabels')?.style.transform ?? '',
      };
      const diags = h.diags;
      engine.dispose();
      el.remove();
      return { wide, narrow, diags };
    }, DIAGRAM_DOC);

    expect(errors).toEqual([]);
    expect(out.diags).not.toContain('error ');
    expect(out.wide.graphics).toBe(2);
    expect(out.wide.svgs).toBe(2);
    expect(out.wide.labels).toBe(11); // 8 lanes + 1 shift label + 2 roof labels
    expect(out.wide.mathInLabels).toBeGreaterThanOrEqual(9);
    // All SVG <defs> IDs are globally unique across multiple graphics on the same page
    expect(new Set(out.wide.defsIds).size).toBe(out.wide.defsIds.length);
    expect(out.wide.defsIds.length).toBeGreaterThanOrEqual(2);
    expect(out.wide.w0).toBeCloseTo(560, 0);
    expect(out.wide.rotatedLabel).toBe(true);
    // Roofline SVG has outer surface rect + auto-sized SVG box rect for the node label!
    expect(out.wide.svgRectsInRoof).toBe(2);
    expect(out.wide.roofBoxCenterX).toBeGreaterThan(200);
    expect(out.wide.roofBoxCenterX).toBeLessThan(235);
    expect(out.wide.boxContainsLabel).toBe(true);
    // Narrow viewport clamps to 320px and applies uniform scale()
    expect(out.narrow.w0).toBeLessThanOrEqual(320.5);
    expect(out.narrow.ovTransform).toMatch(/^scale\(/);
  });
});
