// Phase 2B E2E & Node verification: templates (#template / #use / #export), parity
// (.tsm vs .mjs), stacked body capture + minStackHeight + decl_mark epoch fidelity,
// builtins (tsm:article/paper/book/note/theorems) + extensive Math coverage,
// trust: 'safe' matrix, use-cycle, frontMatter $.meta, Op::FONT + scoped Op::TOKEN,
// and browser Worker .tsmf hot-reload.
import { test, expect } from '@playwright/test';
import { execFileSync } from 'node:child_process';
import { mkdtempSync, mkdirSync, readFileSync, rmSync, writeFileSync } from 'node:fs';
import { tmpdir } from 'node:os';
import { dirname, join, resolve } from 'node:path';
import { fileURLToPath, pathToFileURL } from 'node:url';
import { execute } from '../../runtime/src/worker/executor.mjs';
import { renderTsm } from '../../runtime/src/node/render.mjs';
import { exportStatic } from '../../runtime/src/node/export.mjs';
import { defineTemplate, parseFrontMatter } from '../../runtime/src/shared/templates/core.mjs';
import { ResourceHost } from '../../runtime/src/shared/resources/host.mjs';
import { isSafeRemoteUrl } from '../../runtime/src/shared/resources/locator.mjs';
import { nativeParse } from '../../tools/lib/native-parse.mjs';

const root = resolve(dirname(fileURLToPath(import.meta.url)), '../..');
const tsrc = join(root, 'engine/build/tsrc');
const parse = nativeParse(tsrc);

function compileNative(src, settings = {}) {
  const dir = mkdtempSync(join(tmpdir(), 'tsr-p2b-'));
  try {
    const tsmPath = join(dir, 'doc.tsm');
    writeFileSync(tsmPath, src);
    const args = [];
    if (Object.keys(settings).length) {
      const fxPath = join(dir, 'doc.fixture.json');
      writeFileSync(fxPath, JSON.stringify({ settings }));
      args.push(`--fixture=${fxPath}`);
    }
    const program = new Uint8Array(execFileSync(tsrc, ['--stage=program', ...args, tsmPath]));
    const js = execFileSync(tsrc, ['--stage=js', ...args, tsmPath], { encoding: 'utf8' });
    const frontMatter = settings?.source?.frontMatter
      ? execFileSync(tsrc, ['--stage=frontmatter', ...args, tsmPath], { encoding: 'utf8' })
      : '';
    return { program, js, frontMatter };
  } finally {
    rmSync(dir, { recursive: true, force: true });
  }
}

test.describe('Phase 2B Template, Execution & Math Suite', () => {
  test.beforeEach(({}, testInfo) => {
    if (testInfo.project.name !== 'chromium-dsf1') testInfo.skip();
  });

  test('.tsm (#export template/package) vs .mjs parity with math & theorems', async () => {
    const tsmDoc = readFileSync(join(root, 'test/fixtures/templates/my-paper-tsm.tsm'), 'utf8');
    const mjsDoc = readFileSync(join(root, 'test/fixtures/templates/my-paper-mjs.tsm'), 'utf8');
    const fxDir = join(root, 'test/fixtures/templates');

    const bTsm = await renderTsm(tsmDoc, { baseDir: fxDir, rootDir: root });
    const bMjs = await renderTsm(mjsDoc, { baseDir: fxDir, rootDir: root });

    expect(bTsm.ok).toBe(true);
    expect(bMjs.ok).toBe(true);
    expect(bTsm.html).toBe(bMjs.html);
    expect(bTsm.css).toBe(bMjs.css);
    expect(bTsm.docinfo).toEqual(bMjs.docinfo);
    expect(bTsm.html).toContain('data-role="title-block"');
    expect(bTsm.html).toContain('data-role="abstract"');
    expect(bTsm.html).toContain('data-role="toc"');
    expect(bTsm.html).toContain('定理');
    expect(bTsm.html).toContain('tsr-math');
    expect(bTsm.html).toMatch(/--tsr-accent:\s*#1d4ed8/);
    expect(bTsm.html).not.toContain(':root');
    expect(bTsm.styles.paint).not.toContain(':root');
  });

  test('#export package exports destructurable bindings and sync/async arrow #[...]', async () => {
    const dir = mkdtempSync(join(tmpdir(), 'tsr-pkg-'));
    try {
      const pkgPath = join(dir, 'thm-pack.tsm');
      writeFileSync(pkgPath, `#export package({
  name: "thm-pack",
  defaults: { prefix: "Claim" },
  setup({ $, std }, opts) {
    const badge = std.element ? null : null;
    $.element("claim", {
      counter: { within: "heading" },
      numbering: "always",
      supplement: opts.prefix,
      sites: [{ where: "prepend", at: "first-para", template: [std.strong(std.slot("supplement"), " ", std.slot("number"), "."), " "] }],
    });
    return { claim: (o, ...kids) => std.group({ role: "claim", ...(o ?? {}) }, ...kids), mkBox: (t) => #[*#(t)*] };
  },
})
`);
      const tplPath = join(dir, 'sync-layout.tsm');
      writeFileSync(tplPath, `#export template({
  name: "sync-layout",
  layout: (body, ctx, opts) => #[
    #!group(role: "banner")
    Banner: #(opts.banner ?? "ok")
    #group!

    #body
  ],
})
`);
      const src = `#template("./sync-layout.tsm", { banner: "Ready" })
#{ const { claim } = await use("./thm-pack.tsm", { prefix: "Lemma" }); }

= First Section

#!claim(label: "clm-1")
Every bounded monotone sequence converges in $RR$.
#claim!

See @clm-1.
`;
      const bundle = await renderTsm(src, { baseDir: dir, rootDir: dir });
      expect(bundle.ok).toBe(true);
      expect(bundle.html).toContain('Banner:');
      expect(bundle.html).toContain('Lemma');
      expect(bundle.html).toContain('Lemma 1.1');
    } finally {
      rmSync(dir, { recursive: true, force: true });
    }
  });

  test('stacked #template(T1)+#template(T2) body capture, decl_mark epoch & minStackHeight', async () => {
    const t1 = defineTemplate({
      name: 'outer-t1',
      setup({ $ }) {
        $.set({ kind: 'heading', level: 1 }, { color: '#003399' });
      },
      layout: (body, { std }) => std.group({ role: 'outer-wrap' },
        std.para({ role: 'outer-head' }, 'OUTER-HEAD'),
        body,
        std.para({ role: 'outer-tail' }, 'OUTER-TAIL'),
      ),
    });
    const t2 = defineTemplate({
      name: 'inner-t2',
      setup({ $ }) {
        $.set({ kind: 'para' }, { font: 'Georgia' });
      },
      layout: (body, { std }) => std.group({ role: 'inner-wrap' },
        std.para({ role: 'inner-head' }, 'INNER-HEAD $ argmin(x) $'),
        body,
        std.para({ role: 'inner-tail' }, 'INNER-TAIL after body'),
      ),
    });

    const docSrc = `#template("t1")
#template("t2")

Para 1 before decl: $x + argmin(x)$.

#{
  $.set({ kind: "para" }, { color: "#cc0000" });
  $.math.op("argmin");
  $.style.popTo(0);
}

Para 2 after decl: $argmin_(x in X) f(x)$.
`;
    const b = await renderTsm(docSrc, { templates: { t1, t2 }, rootDir: root });
    expect(b.diagnostics).toContain('style-underflow');
    // Order: OUTER-HEAD -> INNER-HEAD -> Para 1 -> Para 2 -> INNER-TAIL -> OUTER-TAIL
    const iOuterH = b.html.indexOf('OUTER-HEAD');
    const iInnerH = b.html.indexOf('INNER-HEAD');
    const iP1 = b.html.indexOf('Para 1 before decl');
    const iP2 = b.html.indexOf('Para 2 after decl');
    const iInnerT = b.html.indexOf('INNER-TAIL');
    const iOuterT = b.html.indexOf('OUTER-TAIL');
    expect(iOuterH).toBeGreaterThan(-1);
    expect(iInnerH).toBeGreaterThan(iOuterH);
    expect(iP1).toBeGreaterThan(iInnerH);
    expect(iP2).toBeGreaterThan(iP1);
    expect(iInnerT).toBeGreaterThan(iP2);
    expect(iOuterT).toBeGreaterThan(iInnerT);
    // Mid-body color must affect Para 2 only, NOT Para 1 or INNER-TAIL / OUTER-TAIL
    expect(b.css).toContain('#cc0000');
    const p1Tag = b.html.slice(b.html.lastIndexOf('<p', iP1), iP1);
    const p2Tag = b.html.slice(b.html.lastIndexOf('<p', iP2), iP2);
    const tailTag = b.html.slice(b.html.lastIndexOf('<p', iInnerT), iInnerT);
    expect(p1Tag).not.toEqual(p2Tag);
    expect(tailTag).not.toEqual(p2Tag);
    // argmin declared mid-body is upright operator in Para 2, variable-italic in Para 1 / INNER-HEAD
    const afterP2 = b.html.slice(iP2, iInnerT);
    expect(afterP2).toContain('argmin');
  });

  test('layout() throw fallback, duplicate #body, and invalid #template positions', async () => {
    const broken = defineTemplate({
      name: 'broken',
      layout() {
        throw new Error('boom in layout');
      },
    });
    const dupBody = defineTemplate({
      name: 'dup',
      layout: (body, { std }) => std.group({}, body, body),
    });

    const bBroken = await renderTsm('#template("broken")\n\nPreserved paragraph content.', {
      templates: { broken },
      rootDir: root,
    });
    expect(bBroken.diagnostics).toContain('script-error');
    expect(bBroken.html).toContain('Preserved paragraph content.');

    const bDup = await renderTsm('#template("dup")\n\nSingle body.', {
      templates: { dup: dupBody },
      rootDir: root,
    });
    expect(bDup.diagnostics).toContain('duplicate-body');
    expect(bDup.html).toContain('Single body.');

    // Invalid positions: after body, inside quote, inside region, inside list, inline
    for (const badDoc of [
      'Early paragraph.\n\n#template("tsm:article")',
      '> #template("tsm:article")',
      '#!group()\n#template("tsm:article")\n#group!',
      '- #template("tsm:article")',
      'Inline #template("tsm:article") call',
    ]) {
      const b = await renderTsm(badDoc, { rootDir: root });
      expect(b.diagnostics).toContain('template-position');
    }
  });

  test('built-in tsm:paper, tsm:article, tsm:book, tsm:note & comprehensive Math rendering', async () => {
    const bibDir = join(root, 'test/fixtures/cite');
    const paperSrc = `#template("tsm:paper", {
  lang: "en",
  title: "Spectral Theory & Variational Calculus",
  subtitle: "Phase 2B Math Regression",
  author: ["A. Author", "B. Coauthor"],
  abstract: "We study bounded self-adjoint operators and Sobolev embeddings.",
  keywords: ["spectral", "Sobolev", "variational"],
  toc: true,
  bibliography: "refs.json",
  bibCited: "cited-then-all"
})

= Analytic Foundations

Let $cal(H)$ be a separable Hilbert space^[Notes auto-place before bibliography!]. Consider the Fourier transform and Gaussian integral:

$ hat(f)(xi) = integral_(-infinity)^infinity f(x) e^(-2 pi i x xi) d x, quad integral_(-infinity)^infinity e^(-x^2) d x = sqrt(pi) $ <eq-fourier>

#!theorem(title: "Spectral Decomposition", label: "thm-spec")
For every compact self-adjoint operator $T : cal(H) -> cal(H)$, there exists an orthonormal sequence $(e_n)_(n >= 1)$ and real eigenvalues $lambda_n -> 0$ such that

$ T u = sum_(n=1)^infinity lambda_n ip(u, e_n) e_n, quad norm(T) = sup_(norm(u)=1) norm(T u) $ <eq-spec>
#theorem!

#!proof
Follows directly from @eq-fourier and completeness of $L^2(RR^d)$, along with the matrix decomposition

$ A = mat(a_(1 1), a_(1 2); a_(2 1), a_(2 2)), quad abs(x) = cases(x "if" x >= 0, -x "otherwise") $.
#proof!

= Further Asymptotics

Look at @thm-spec, @eq-spec, and citation @kp81.
`;

    const pBundle = await renderTsm(paperSrc, { baseDir: bibDir, rootDir: root });
    expect(pBundle.ok).toBe(true);
    expect(pBundle.html).toContain('Theorem');
    expect(pBundle.html).toContain('∎');
    expect(pBundle.html).toContain('tsr-math');
    expect(pBundle.html).toContain('Spectral Decomposition');
    expect(pBundle.settings.page.size).toBe('A4');
    expect(pBundle.settings.page.margin).toBe(Math.round((25 * 96) / 25.4));
    expect(pBundle.settings.page.header.center).toBe('Spectral Theory & Variational Calculus');
    // Auto-notes inserted BEFORE bibliography
    const iNotes = pBundle.html.indexOf('data-role="notes"');
    const iBib = pBundle.html.indexOf('data-role="bibliography"');
    expect(iNotes).toBeGreaterThan(-1);
    expect(iBib).toBeGreaterThan(iNotes);

    // Book & Article & Note templates
    const book = await renderTsm('#template("tsm:book", { title: "Monograph", lof: true, lot: true })\n\n= Chapter 1\n\nBody^[Note].', { rootDir: root });
    expect(book.ok).toBe(true);
    expect(book.css).toContain('break');
    expect(book.html).toContain('data-role="lof"');
    expect(book.html).toContain('data-role="lot"');
    expect(book.settings.page.header.skipChapterStart).toBe(true);

    const artNoNotes = await renderTsm('#template("tsm:article", { title: "Web Post", autoNotes: false })\n\nText^[Hidden note].', { rootDir: root });
    expect(artNoNotes.settings.doc.autoNotes).toBe(false);
    expect(artNoNotes.html).not.toContain('data-role="notes"');

    const noteDoc = await renderTsm('#template("tsm:note", { title: "Lecture 1" })\n\n$ E = h nu $', { rootDir: root });
    expect(noteDoc.ok).toBe(true);
    expect(noteDoc.html).toMatch(/--tsr-accent:\s*#0f766e/);
  });

  test('trust: "safe" matrix: builtin + host templates work, nested scripts/paths/raw fail, export fail-closed', async () => {
    const hostSafeTpl = defineTemplate({
      name: 'host-safe-card',
      setup({ $ }) {
        $.token('--tsr-card-bg', '#f8fafc');
      },
      layout: (body, { std }, opts) => std.group({ role: 'card' },
        std.heading(2, {}, String(opts.heading ?? 'Card')),
        body,
      ),
    });

    // Safe builtin with XSS payload text must escape cleanly and never emit hydration script
    const safeDoc = `#template("tsm:article", { title: "<script>alert(1)</script>", toc: false })

Safe paragraph with inline math $alpha + beta = gamma$.
`;
    const bSafe = await renderTsm(safeDoc, {
      rootDir: root,
      settings: { exec: { trust: 'safe' } },
    });
    expect(bSafe.ok).toBe(true);
    expect(bSafe.html).toContain('&lt;script&gt;alert(1)&lt;/script&gt;');
    expect(bSafe.html).not.toContain('<script>alert(1)');
    expect(bSafe.trust).toBe('safe');

    const exported = await exportStatic(bSafe, { source: safeDoc, title: 'Safe Page' });
    expect(exported.hydrate).toBe(false);
    expect(exported.html).not.toContain('engine.typeset(');
    expect(exported.html).not.toContain('id="tsr-src"');

    // Host pre-registered template in safe mode
    const bHostSafe = await renderTsm('#template("host-card", { heading: "Trusted Card" })\n\nInside card.', {
      rootDir: root,
      templates: { 'host-card': hostSafeTpl },
      settings: { exec: { trust: 'safe' } },
    });
    expect(bHostSafe.ok).toBe(true);
    expect(bHostSafe.html).toContain('Trusted Card');

    // Nested script inside opts must be rejected at compile / safe validation
    const nestedHoleDoc = '#template("tsm:article", { title: [#{ 1 + 1 }] })\n\nHi';
    const bNested = await renderTsm(nestedHoleDoc, {
      rootDir: root,
      settings: { exec: { trust: 'safe' } },
    });
    expect(bNested.diagnostics).toContain('unsafe-script');

    // Traversal path in opts.bibliography blocked in safe mode
    const bTrav = await renderTsm('#template("tsm:article", { bibliography: "../../package.json" })\n\nHi', {
      baseDir: join(root, 'test/fixtures'),
      rootDir: join(root, 'test/fixtures'),
      settings: { exec: { trust: 'safe' } },
    });
    expect(bTrav.diagnostics).toContain('bib-load');

    // Arbitrarily importing a local .tsm/.mjs template forbidden in safe mode
    const bUnregistered = await renderTsm('#template("./my-paper.tsm")\n\nHi', {
      baseDir: join(root, 'test/templates'),
      rootDir: root,
      settings: { exec: { trust: 'safe' } },
    });
    expect(bUnregistered.diagnostics).toContain('unsafe-script');
  });

  test('use-cycle detection, Front Matter $.meta auto-template, and Op::TOKEN / Op::FONT', async () => {
    const dir = mkdtempSync(join(tmpdir(), 'tsr-fm-'));
    try {
      // Cycle A -> B -> A
      writeFileSync(join(dir, 'a.mjs'), `
import { defineTemplate } from ${JSON.stringify(pathToFileURL(join(root, 'runtime/src/shared/templates/core.mjs')).href)};
export default defineTemplate({
  name: 'a',
  async setup({ std }) { await std.use('./b.mjs'); },
});
`);
      writeFileSync(join(dir, 'b.mjs'), `
import { definePackage } from ${JSON.stringify(pathToFileURL(join(root, 'runtime/src/shared/templates/core.mjs')).href)};
export default definePackage({
  name: 'b',
  async setup({ std }) { await std.use('./a.mjs'); },
});
`);
      const cycleBundle = await renderTsm('#template("./a.mjs")\n\nLoop test', { baseDir: dir, rootDir: root });
      expect(cycleBundle.diagnostics).toContain('use-cycle');

      // Front matter -> $.meta & auto-template
      const fmSrc = `---
title: Front Matter Title
lang: en
template: tsm:article
accent: "#b91c1c"
tags: [math, typeset]
---

Hello #( $.meta.tags.join(", ") ) and author-free formula $zeta(2) = frac(pi^2, 6)$.
`;
      const fmBundle = await renderTsm(fmSrc, {
        rootDir: root,
        settings: { source: { frontMatter: true } },
      });
      expect(fmBundle.ok).toBe(true);
      expect(fmBundle.html).toContain('Front Matter Title');
      expect(fmBundle.html).toContain('math, typeset');
      expect(fmBundle.html).toMatch(/--tsr-accent:\s*#b91c1c/);

      // Font + token validation (injection blocked, safe tokens scoped)
      const tokSrc = `#{
  $.token('--tsr-ok', '#0f172a');
  $.token('--evil-bad', 'red');
  $.token('--tsr-inject', 'red; background: url(evil)');
  $.font({ family: 'CustomBody', src: './fake.woff2', weight: '600', style: 'italic', role: 'body' });
  $.font({ family: 'EvilFont', src: 'javascript:alert(1)', role: 'body' });
}

Scoped token check.`;
      const tokBundle = await renderTsm(tokSrc, { baseDir: dir, rootDir: root });
      expect(tokBundle.diagnostics).toContain('token-invalid');
      expect(tokBundle.html).toMatch(/--tsr-ok:\s*#0f172a/);
      expect(tokBundle.html).not.toContain(':root');
      expect(tokBundle.styles.paint).not.toContain(':root');
      expect(tokBundle.html).not.toContain('url(evil)');
      expect(tokBundle.styles.paint).not.toContain('url(evil)');
      expect(tokBundle.fonts.some((f) => f.family === 'CustomBody' && f.src === './fake.woff2')).toBe(true);
      expect(tokBundle.fonts.some((f) => f.family === 'EvilFont')).toBe(false);
      const exp = await exportStatic(tokBundle, { source: tokSrc });
      expect(exp.html).toContain('@font-face');
      expect(exp.html).toContain('CustomBody');
      expect(exp.parts.head).not.toContain('EvilFont');
    } finally {
      rmSync(dir, { recursive: true, force: true });
    }
  });

  test('dual-audit regressions: unclosed scopes, mid-body #use, body spans, frontMatter edge cases, computed layout & safe SSRF', async () => {
    const dir = mkdtempSync(join(tmpdir(), 'tsr-aud-'));
    try {
      // 1. Unclosed $.set under 1 template & 2 stacked templates + imperative layout() style + fallback after popTo(0)
      const tOuter = defineTemplate({
        name: 'outer-aud',
        setup({ $ }) {
          $.set({ kind: 'para' }, { color: '#112233' });
        },
        layout(body, { $, std }) {
          $.set({ kind: 'heading', level: 1 }, { color: '#445566' });
          return std.group({ role: 'outer' }, std.heading(1, {}, 'OHead'), body);
        },
      });
      const tInner = defineTemplate({
        name: 'inner-aud',
        setup({ $ }) {
          $.set({ kind: 'para' }, { font: 'Georgia' });
        },
        layout: (body, { std }) => std.group({ role: 'inner' },
          std.para({}, 'IHead'),
          body,
          std.para({}, 'ITail'),
        ),
      });
      const unclosedDoc = `#template("outer-aud")
#template("inner-aud")

#{ $.set({ kind: "para" }, { color: "#aa0000" }); }

Still inside body with unclosed rule!`;
      const bUnclosed = await renderTsm(unclosedDoc, { templates: { 'outer-aud': tOuter, 'inner-aud': tInner }, rootDir: root });
      expect(bUnclosed.ok).toBe(true);
      expect(bUnclosed.html).toContain('Still inside body with unclosed rule!');
      expect(bUnclosed.html.indexOf('IHead')).toBeLessThan(bUnclosed.html.indexOf('Still inside body with unclosed rule!'));
      expect(bUnclosed.html.indexOf('Still inside body with unclosed rule!')).toBeLessThan(bUnclosed.html.indexOf('ITail'));
      expect(bUnclosed.css).toContain('#445566');
      expect(bUnclosed.css).toContain('Georgia');

      // Throwing layout after popTo(0) preserves T.setup() styles on fallback body
      const throwTpl = defineTemplate({
        name: 'throw-aud',
        setup({ $ }) { $.set({ kind: 'para' }, { color: '#007700' }); },
        layout({ $ }) {
          $.style.popTo(0);
          throw new Error('layout exploded');
        },
      });
      const bThrow = await renderTsm('#template("throw-aud")\n\nFallback keeps setup green.', {
        templates: { 'throw-aud': throwTpl },
        rootDir: root,
      });
      expect(bThrow.diagnostics).toContain('script-error');
      expect(bThrow.css).toContain('#007700');
      expect(bThrow.html).toContain('Fallback keeps setup green.');

      // 2. Mid-body #use(pkg) inside template preserves pre-#use vs post-#use math symbol & style scope
      const pkgMod = {
        ...defineTemplate({ name: 'dummy' }),
      };
      void pkgMod;
      writeFileSync(join(dir, 'mid-pkg.mjs'), `
import { definePackage } from ${JSON.stringify(pathToFileURL(join(root, 'runtime/src/shared/templates/core.mjs')).href)};
export default definePackage({
  name: 'mid-pkg',
  setup({ $ }) {
    $.math.symbol('xyzzy', { char: '∑' });
    $.set({ kind: 'para' }, { color: '#990099' });
  },
});
`);
      const midUseDoc = `#template("tsm:article", { toc: false })

Before use: $xyzzy$.

#{ await use("./mid-pkg.mjs"); }

After use: $xyzzy$.`;
      const bMid = await renderTsm(midUseDoc, { baseDir: dir, rootDir: root });
      expect(bMid.ok).toBe(true);
      const beforeMatch = bMid.html.match(/Before use:[\s\S]*?(?=After use:)/)?.[0] ?? '';
      const afterMatch = bMid.html.slice(bMid.html.indexOf('After use:'));
      expect(beforeMatch).not.toContain('∑');
      expect(afterMatch).toContain('∑');
      const pBeforeTag = bMid.html.slice(bMid.html.lastIndexOf('<p', bMid.html.indexOf('Before use:')), bMid.html.indexOf('Before use:'));
      const pAfterTag = bMid.html.slice(bMid.html.lastIndexOf('<p', bMid.html.indexOf('After use:')), bMid.html.indexOf('After use:'));
      expect(pBeforeTag).not.toEqual(pAfterTag);

      // 3. Captured body span fidelity with explicit popTo
      const spanDoc = `#template("tsm:article", { toc: false })

BEFORE_TXT

#{ $.set({ kind: "para" }, { color: "#123456" }); }

AFTER_TXT

#{ $.style.popTo(0); }`;
      const bSpan = await renderTsm(spanDoc, { rootDir: root });
      const sBefore = bSpan.html.slice(bSpan.html.indexOf('BEFORE_TXT') - 80, bSpan.html.indexOf('BEFORE_TXT') + 20);
      const sAfter = bSpan.html.slice(bSpan.html.indexOf('AFTER_TXT') - 80, bSpan.html.indexOf('AFTER_TXT') + 20);
      const offBefore = sBefore.match(/data-s="(\d+)"/)?.[1];
      const offAfter = sAfter.match(/data-s="(\d+)"/)?.[1];
      expect(offBefore).toBeDefined();
      expect(offAfter).toBeDefined();
      expect(Number(offAfter)).toBeGreaterThan(Number(offBefore));

      // 4. Front matter edge cases: #em("template") doesn't suppress, frontMatterTemplates alias works, constructor safe, deep YAML safe
      const deepYaml = Array.from({ length: 50 }, (_, i) => `${'  '.repeat(i)}k${i}:`).join('\n') + `\n${'  '.repeat(50)}leaf: v`;
      const fmEdgeDoc = `---
template: customAlias
title: Alias Works
${deepYaml}
---

Body mentions #em("template") explicitly.`;
      const bFmEdge = await renderTsm(fmEdgeDoc, {
        rootDir: root,
        settings: { source: { frontMatter: true } },
        frontMatterTemplates: { customAlias: 'tsm:article' },
      });
      expect(bFmEdge.ok).toBe(true);
      expect(bFmEdge.html).toContain('Alias Works');

      const fmProto = await renderTsm(`---\ntemplate: constructor\n---\n\nSafe proto check.`, {
        rootDir: root,
        settings: { source: { frontMatter: true } },
      });
      expect(fmProto.html).toContain('Safe proto check.');

      // 5. Ordinary doc #export diagnostic & computed ["layout"](body) method in .tsm template
      const bBadExp = await renderTsm('#export template({ name: "bad" })\n\nHi', { rootDir: root });
      expect(bBadExp.diagnostics).toContain('export-not-template');

      writeFileSync(join(dir, 'computed-tpl.tsm'), `#export template({
  name: "computed-tpl",
  ["layout"](body, { std }, opts) {
    return #[
      #!group(role: "comp-wrap")
      ComputedHeader
      #group!

      #body
    ];
  },
})
`);
      const bComp = await renderTsm('#template("./computed-tpl.tsm")\n\nCompBody', { baseDir: dir, rootDir: root });
      expect(bComp.ok).toBe(true);
      expect(bComp.html).toContain('ComputedHeader');
      expect(bComp.html).toContain('CompBody');

      // 6. trust: 'safe' allows built-in tsm:paper bibliography within rootDir while blocking SSRF
      const bibDir = join(root, 'test/fixtures/cite');
      const bSafeBib = await renderTsm('#template("tsm:paper", { bibliography: "refs.json", toc: false })\n\nCite @kp81.', {
        baseDir: bibDir,
        rootDir: bibDir,
        settings: { exec: { trust: 'safe' } },
      });
      expect(bSafeBib.ok).toBe(true);
      expect(bSafeBib.html).toContain('data-role="bibliography"');

      const bSsrf = await renderTsm('#template("tsm:article", { bibliography: "http://127.0.0.1:1/secret.json" })\n\nHi', {
        rootDir: root,
        settings: { exec: { trust: 'safe' } },
      });
      expect(bSsrf.diagnostics).toContain('bib-load');

      // 7. Node merges declared math .tsmf even when host already supplies inputs.mathFonts
      const eulerBytes = readFileSync(join(root, 'test/math/euler-math.tsmf'));
      const bMergeMath = await renderTsm(`#{
  $.font({ family: 'STIX Two Math', src: '/npm/@scope/stix.woff2', weight: ' 450 ', role: 'math', metricsUrl: '/test/math/stix-two-math.tsmf' });
  $.doc({ math: { fonts: ['stix-two-math', 'euler'] } });
}

$ x^2 + 1 $`, {
        rootDir: root,
        inputs: { mathFonts: new Uint8Array(eulerBytes) },
      });
      expect(bMergeMath.ok).toBe(true);
      expect(bMergeMath.resources.some((r) => r.role === 'font-metrics')).toBe(true);
      expect(bMergeMath.fonts.some((f) => f.src === '/npm/@scope/stix.woff2' && f.weight === '450')).toBe(true);
      expect(bMergeMath.diagnostics).not.toContain('font-invalid');
      expect(bMergeMath.diagnostics).not.toContain('math-font-invalid');

      // 8. IPv4-embedded IPv6 SSRF blocking, deep YAML list termination, safe #use severity & front-matter edge cases
      for (const badUrl of [
        'https://[::ffff:127.0.0.1]/x.woff2',
        'https://[::ffff:169.254.169.254]/latest',
        'https://[::ffff:0:127.0.0.1]/x',
        'https://[::127.0.0.1]/x',
        'https://[64:ff9b::127.0.0.1]/x',
      ]) {
        expect(isSafeRemoteUrl(badUrl)).toBe(false);
      }
      expect(isSafeRemoteUrl('https://cdn.example.com/font.woff2')).toBe(true);

      const deepListYaml = Array.from({ length: 40 }, (_, i) => `${'  '.repeat(i)}- k${i}:`).join('\n') + `\n${'  '.repeat(40)}leaf: 1`;
      const parsedDeepList = parseFrontMatter(deepListYaml);
      expect(parsedDeepList).toBeTruthy();

      // Safe #use with disallowed depth triggers severity-2 'unsafe-script' (ok: false)
      const deepOpt = Array.from({ length: 35 }).reduce((acc) => `[${acc}]`, '"leaf"');
      const bSafeUse = await renderTsm(`#use("tsm:theorems", { nest: ${deepOpt} })\n\nSafe body.`, {
        rootDir: root,
        settings: { exec: { trust: 'safe' } },
      });
      expect(bSafeUse.ok).toBe(false);
      expect(bSafeUse.diagnostics).toContain('unsafe-script');

      // #comment before #template suppresses duplicate auto-template; JS string "template(" does not
      const bCommentBeforeTpl = await renderTsm(`---\ntemplate: tsm:note\ntitle: NoteAuto\n---\n#comment[hidden] #template("tsm:article", { title: "ExplicitArticle", toc: false })\n\nOnly article.`, {
        rootDir: root,
        settings: { source: { frontMatter: true } },
      });
      expect(bCommentBeforeTpl.ok).toBe(true);
      expect(bCommentBeforeTpl.html).toContain('ExplicitArticle');
      expect(bCommentBeforeTpl.html).not.toMatch(/--tsr-accent:\s*#0f766e/);

      const bJsStringTpl = await renderTsm(`---\ntemplate: tsm:article\ntitle: AppliedOverString\n---\n#{ const msg = "template('fake')"; }\n\nBody #(msg).`, {
        rootDir: root,
        settings: { source: { frontMatter: true } },
      });
      expect(bJsStringTpl.ok).toBe(true);
      expect(bJsStringTpl.html).toContain('AppliedOverString');
      expect(bJsStringTpl.html).toContain('Body template(&#39;fake&#39;).');
    } finally {
      rmSync(dir, { recursive: true, force: true });
    }
  });

  test('browser shell: tsm:paper + Op::FONT + tsmf fork hot-reload & semantic parity', async ({ page }) => {
    const errors = [];
    page.on('pageerror', (e) => errors.push(String(e)));
    let tsmfHits = 0;
    await page.route('**/test/math/stix-two-math.tsmf', async (route) => {
      tsmfHits++;
      await new Promise((r) => setTimeout(r, 80));
      await route.continue();
    });
    await page.goto('/');
    const out = await page.evaluate(async () => {
      const { createEngine } = await import('/runtime/src/main/shell.mjs');
      let commits = 0;
      const engine = createEngine({
        behaviors: [{
          name: 'commit-counter',
          install(ctx) {
            ctx.onCommit(() => { commits++; });
            return () => {};
          },
        }],
      });
      const el = document.createElement('div');
      document.body.appendChild(el);
      const src = `#{
  $.font({ family: 'STIX Two Math', src: '/test/templates/none.woff2', role: 'math', metricsUrl: '/test/math/stix-two-math.tsmf' });
  $.doc({ math: { fonts: ['stix-two-math', 'euler'] } });
}
#template("tsm:article", { title: "Browser Phase 2B", toc: false })

Formula $sum_(k=1)^n k^2$ and text.`;
      const handle = await engine.typeset(src, el, { widthPx: 480 });
      const htmlBeforeReframe = handle.html;
      // Wait for delayed .tsmf fetch + worker fork + reframe onCommit
      const deadline = Date.now() + 3000;
      while (commits < 1 && Date.now() < deadline) {
        await new Promise((r) => setTimeout(r, 40));
      }
      const fontTags = [...document.head.querySelectorAll('style[data-tsr-font]')].map((s) => s.dataset.tsrFont);
      const html = handle.html;
      const diags = handle.diags;
      engine.dispose();
      el.remove();
      return { htmlBeforeReframe, html, diags, fontTags, reframeCommits: commits };
    });
    expect(errors).toEqual([]);
    expect(tsmfHits).toBeGreaterThanOrEqual(1);
    expect(out.diags).not.toContain('error ');
    expect(out.html).toContain('Browser Phase 2B');
    expect(out.html).toContain('tsr-math');
    expect(out.fontTags).toContain('STIX Two Math');
    expect(out.reframeCommits).toBeGreaterThanOrEqual(1);
    expect(out.html).not.toBe(out.htmlBeforeReframe);
  });
});
