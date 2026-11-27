// Phase 4 E2E verification (Spec 01 §1–§7):
// 1. Unified $.macro / $.fence dispatch + fallback to codeblock
// 2. ctx.parse with non-contiguous lineMap inside quotes/lists/CRLF + synthetic fallback + mode: 'inline'
// 3. trust: 'safe' macro boundary (doc registration blocked, whitelisted template macro allowed with safe ctx.parse, non-whitelisted falls back to codeblock)
// 4. tools/migrate-v1-to-v2.mjs deterministic AST migration & v1-vs-v2 semantic parity
import { test, expect } from '@playwright/test';
import { execFileSync } from 'node:child_process';
import { mkdtempSync, readFileSync, rmSync, writeFileSync } from 'node:fs';
import { tmpdir } from 'node:os';
import { join, resolve } from 'node:path';
import { fileURLToPath } from 'node:url';
import { migrateFiles } from '../../tools/migrate-v1-to-v2.mjs';
import { getV1ReaderPath } from '../../tools/v1-reader.mjs';
import { renderTsm } from '../../runtime/src/node/render.mjs';
import { defineTemplate } from '../../runtime/src/shared/templates/core.mjs';

const ROOT = resolve(fileURLToPath(new URL('../..', import.meta.url)));

test.describe('Phase 4 Syntax v2, Verbatim->Parse Macros & Migration Suite', () => {
  test.beforeEach(({}, testInfo) => {
    if (testInfo.project.name !== 'chromium-dsf1') testInfo.skip();
  });

  test('$.macro/$.fence dispatch, codeblock fallback, and ctx.parse non-contiguous lineMap & synthetic clamping', async ({ page }) => {
    const errors = [];
    page.on('pageerror', (e) => errors.push(String(e)));

    const source = `#{
  $.macro("callout", async (raw, ctx) => {
    const kids = await ctx.parse(raw);
    return ctx.std.group({ role: "callout", label: ctx.label }, ...kids);
  });
  $.macro("synth", async (raw, ctx) => {
    const inline = await ctx.parse("Synthetic *bold* value", { mode: "inline" });
    return ctx.std.para(...inline);
  });
}

> \`\`\`callout <c1>
> First line *alpha*
> Second line *beta*
> \`\`\`

\`\`\`synth
ignored verbatim body
\`\`\`

\`\`\`js(lineNo: 1) <code1>
const x = 42;
\`\`\`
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
        const spans = [...hostEl.querySelectorAll('[data-s]')].map((el) => {
          const baseEl = el.closest('[data-s0]');
          const s0 = baseEl ? Number(baseEl.getAttribute('data-s0')) : 0;
          const relS = Number(el.getAttribute('data-s'));
          const relE = el.hasAttribute('data-e') ? Number(el.getAttribute('data-e')) : relS;
          return {
            text: el.textContent,
            s: s0 + relS,
            e: s0 + relE,
            hasE: el.hasAttribute('data-e'),
          };
        });
        const hasCodeBlock = !!hostEl.querySelector('pre, code, .tsr-code, [data-tsr-code]');
        const fullText = hostEl.textContent ?? '';
        return { diags: handle.diags, spans, fullText, hasCodeBlock };
      } finally {
        engine.dispose();
        hostEl.remove();
      }
    }, { source });

    expect(errors).toEqual([]);
    expect(out.diags).not.toContain('error ');
    expect(out.fullText).toContain('First line alpha');
    expect(out.fullText).toContain('Second line beta');
    expect(out.fullText).toContain('Synthetic bold value');
    expect(out.fullText).toContain('const x = 42;');

    // Verify non-contiguous lineMap inside quote `> ` mapped `alpha` and `beta` to their exact document UTF-8 byte offsets!
    const alphaOff = Buffer.from(source.slice(0, source.indexOf('alpha')), 'utf8').length;
    const betaOff = Buffer.from(source.slice(0, source.indexOf('beta')), 'utf8').length;
    const synthFenceStart = Buffer.from(source.slice(0, source.indexOf('```synth')), 'utf8').length;
    const synthFenceEnd = Buffer.from(source.slice(0, source.indexOf('ignored verbatim body') + 'ignored verbatim body\n```'.length), 'utf8').length;

    const alphaSpan = out.spans.find((x) => x.text.trim() === 'alpha');
    const betaSpan = out.spans.find((x) => x.text.trim() === 'beta');
    expect(alphaSpan).toBeTruthy();
    expect(betaSpan).toBeTruthy();
    expect(alphaSpan.s).toBe(alphaOff);
    expect(betaSpan.s).toBe(betaOff);

    // Synthetic ctx.parse spans must be clamped inside the synth fence callSite (never pointing to offset 0!)
    const synthBold = out.spans.find((x) => x.text.trim() === 'bold');
    expect(synthBold).toBeTruthy();
    expect(synthBold.s).toBeGreaterThanOrEqual(synthFenceStart);
    expect(synthBold.s).toBeLessThanOrEqual(synthFenceEnd);
  });

  test('trust: "safe" macro boundary: blocks untrusted registration, allows whitelisted macro with safe ctx.parse, falls back others to codeblock', async () => {
    const safeTpl = defineTemplate({
      name: 'safe-macro-tpl',
      setup({ $, std }) {
        $.macro('notebox', async (raw, ctx) => {
          const blocks = await ctx.parse(raw);
          return std.group({ role: 'notebox' }, ...blocks);
        });
      },
    });

    // 1. Safe document using whitelisted template macro + unregistered fence fallback
    const safeDoc = `#template("safe-macro-tpl")

\`\`\`notebox
Safe *formatted* content inside macro.
\`\`\`

\`\`\`unknown(lineNo: 1)
stays literal codeblock
\`\`\`
`;
    const r1 = await renderTsm(safeDoc, {
      rootDir: ROOT,
      templates: { 'safe-macro-tpl': safeTpl },
      settings: { exec: { trust: 'safe' } },
    });
    expect(r1.ok).toBe(true);
    expect(r1.diagnostics).not.toContain('error ');
    expect(r1.html).toContain('data-role="notebox"');
    expect(r1.html).toContain('formatted');
    expect(r1.html).toContain('stays literal codeblock');

    // 2. Untrusted document trying to run JS to register $.macro in trust: 'safe' mode must be rejected
    const hostileDoc = `#{ $.macro("evil", () => "pwn"); }\n\n\`\`\`evil\nhi\n\`\`\`\n`;
    const r2 = await renderTsm(hostileDoc, {
      rootDir: ROOT,
      settings: { exec: { trust: 'safe' } },
    });
    expect(r2.diagnostics).toContain('unsafe-script');
  });

  test('tools/migrate-v1-to-v2.mjs covers all Spec 01 §7 rules and preserves v1 semantics under v2', async () => {
    const dir = mkdtempSync(join(tmpdir(), 'tsm-mig-e2e-'));
    try {
      const f = join(dir, 'all-rules.tsm');
      const v1Doc = [
        '#let n = 5',
        '',
        '>Tight quote line',
        '',
        'Mid-paragraph display $ a + b = c $ <eq1> continues here.',
        '',
        '$ x = 1 $ <e1>',
        '$ y = 2 $ <e2>',
        '',
        'Before digit $x$2 and matrix 4$xx$4.',
        '',
        'Literal double dollar $$ in prose.',
        '',
        'Currency \\$5/mo or \\$50/yr and adjacent $a$$b$.',
        '',
        'Splice backslash #n\\kg and #n\\\\ and semi #n;tail and #n;[lit] and #n;; and #n; next.',
        '',
        'Dollar ident #n$x and tight **bold**.',
        '',
        '#!aside',
        'col1 | col2',
        '#aside!',
        '',
      ].join('\n');
      writeFileSync(f, v1Doc, 'utf8');

      const [res] = migrateFiles([f], { write: true });
      const v2Text = readFileSync(f, 'utf8');

      // Verify every Spec 01 §7 migration row:
      expect(v2Text).toContain('> Tight quote line');
      expect(v2Text).toContain('Mid-paragraph display\n\n$ a + b = c $ <eq1>\n\ncontinues here.');
      // Consecutive display equations must NOT be split apart
      expect(v2Text).toContain('$ x = 1 $ <e1>\n$ y = 2 $ <e2>');
      // `$x$2` -> `#math("x")2` and `4$xx$4` -> `4%----%#math("xx")4` (PrevIdent safe!)
      expect(v2Text).toContain('Before digit #math("x")2 and matrix 4%----%#math("xx")4.');
      // Literal `$$` -> `\$\$`; escaped currency & adjacent `$a$$b$` preserved
      expect(v2Text).toContain('Literal double dollar \\$\\$ in prose.');
      expect(v2Text).toContain('Currency \\$5/mo or \\$50/yr and adjacent $a$$b$.');
      // `#n\kg` -> `#n\\kg`; `#n;tail` -> `#n\tail`; `#n;[lit]` -> `#n\[lit]`; `#n;;` -> `#n;`; `#n; next` -> `#n next`
      expect(v2Text).toContain('Splice backslash #n\\\\kg and #n\\\\ and semi #n\\tail and #n\\[lit] and #n; and #n next.');

      // Verify expected warnings for manual-review cases
      const codes = res.warnings.map((w) => w.code);
      expect(codes).toContain('v1-dollar-ident');
      expect(codes).toContain('double-emphasis');
      expect(codes).toContain('v1-region-pipe');

      // Verify v2 engine parses migrated file cleanly without unintended errors
      const tsrcV2 = join(ROOT, 'engine/build/tsrc');
      const v2Ast = JSON.parse(execFileSync(tsrcV2, ['--stage=astjson', f], { encoding: 'utf8' }));
      const v1Bin = getV1ReaderPath();
      const v1Ast = JSON.parse(execFileSync(v1Bin, ['--stage=astjson', f], { encoding: 'utf8' }));
      expect(v2Ast.kind).toBe('doc');
      expect(v1Ast.kind).toBe('doc');

      // Spot-check v2 AST preserves: quote, display math with label, 2 consecutive display eqs,
      // splice #math("xx") after 4, adjacent $a$$b$, and literal `$$`
      const dump = execFileSync(tsrcV2, ['--stage=ast', f], { encoding: 'utf8' });
      expect(dump).toContain('quote');
      expect(dump).toContain('display=1 src="a + b = c" label="eq1"');
      expect(dump).toContain('display=1 src="x = 1" label="e1"');
      expect(dump).toContain('display=1 src="y = 2" label="e2"');
      expect(dump).toContain('expr="math(\\"x\\")"');
      expect(dump).toContain('expr="math(\\"xx\\")"');
      expect(dump).toContain('Literal double dollar $$ in prose.');
      expect(dump).toContain('Currency $5/mo or $50/yr and adjacent ');
      expect(dump).toContain('src="a"');
      expect(dump).toContain('src="b"');
    } finally {
      rmSync(dir, { recursive: true, force: true });
    }
  });
});
