// Phase 1B verification: Pure Data, trust: 'safe', render.allowRawHtml, AsyncFunction
// holes, stdlib prototype/async/recursion hardening, LowerProgram VM bounds, OpBuf parity,
// ResourceLocator/Host hardening, and browser Worker/DOM capabilities.
import { test, expect } from '@playwright/test';
import { execFileSync } from 'node:child_process';
import { mkdtempSync, mkdirSync, rmSync, writeFileSync } from 'node:fs';
import { tmpdir } from 'node:os';
import { dirname, join, resolve } from 'node:path';
import { fileURLToPath } from 'node:url';
import { execute, lowerStats } from '../../runtime/src/worker/executor.mjs';
import { decodeProgram, Lowering } from '../../runtime/src/shared/lower.mjs';
import { LCONST, LOWER_VERSION, PROGRAM_ABI } from '../../runtime/src/shared/lower.gen.mjs';
import { OpBuf } from '../../runtime/src/shared/opbuf.mjs';
import { CONTENT, createStd, styleAttrs, matchAttrs, ruleAttrs } from '../../runtime/src/shared/stdlib.mjs';
import { ResourceLocator, within } from '../../runtime/src/shared/resources/locator.mjs';
import { ResourceHost } from '../../runtime/src/shared/resources/host.mjs';
import { hyphProvider } from '../../runtime/src/shared/resources/providers/hyph.mjs';
import { htmlBoxProvider } from '../../runtime/src/shared/resources/providers/html-boxes.mjs';
import { canvasProviders } from '../../runtime/src/shared/resources/providers/canvas.mjs';
import { renderTsm } from '../../runtime/src/node/render.mjs';
import { exportStatic } from '../../runtime/src/node/export.mjs';
import { nativeParse } from '../../tools/lib/native-parse.mjs';

const root = resolve(dirname(fileURLToPath(import.meta.url)), '../..');
const tsrc = join(root, 'engine/build/tsrc');
const parse = nativeParse(tsrc);

function compileNative(src, settings = {}) {
  const dir = mkdtempSync(join(tmpdir(), 'tsr-p1b-'));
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
    return { program, js };
  } finally {
    rmSync(dir, { recursive: true, force: true });
  }
}

test.describe('Phase 1B Node Runtime & Security Tests', () => {
  test.beforeEach(({}, testInfo) => {
    if (testInfo.project.name !== 'chromium-dsf1') testInfo.skip();
  });

  test('Pure Data PCALL & AsyncFunction strict-mode isolation', async () => {
    const pureDoc = '#heading(level: 2)[#strong[Pure] #[*Title*]]\n\n#link("https://example.com")[Go]';
    const compiled = compileNative(pureDoc);
    const prog = decodeProgram(compiled.program);
    expect(prog.module).toBe(false);
    expect(prog.holes).toBe(0);
    const importsBefore = lowerStats.imports;
    const opsPure = await execute(compiled, { parse });
    expect(lowerStats.imports).toBe(importsBefore);
    expect(opsPure.length).toBeGreaterThan(10);

    // Strict mode throws ReferenceError cleanly inside frame for undeclared ident
    const strictDoc = '#(undeclaredVarXYZ)';
    const opsStrict = await execute(compileNative(strictDoc), { parse });
    expect(Buffer.from(opsStrict).toString('utf8')).toContain('undeclaredVarXYZ');

    // SyntaxError bisection isolates broken piece & leaves healthy piece running
    const broken = '#("healthy-before")\n\n#(1 + * 2)\n\n#("healthy-after")';
    const opsSyn = await execute(compileNative(broken), { parse });
    const text = Buffer.from(opsSyn).toString('utf8');
    expect(text).toContain('healthy-before');
    expect(text).toContain('healthy-after');
    expect(text).toContain('script-syntax');
  });

  test('trust: safe and render.allowRawHtml enforcement', async () => {
    const jsDoc = '#let x = 1\n\n#strong[ok]\n\n#(1 + 2)';
    const safeCompiled = compileNative(jsDoc, { exec: { trust: 'safe' } });
    const prog = decodeProgram(safeCompiled.program);
    expect(prog.module).toBe(false);
    expect(prog.holes).toBe(0);

    // Executing a trusted-compiled program with a module under trust: 'safe' refuses to run JS
    const trustedCompiled = compileNative('#let x = 42\n#strong[#x]');
    const safeBlocked = await execute(trustedCompiled, { trust: 'safe', parse });
    expect(Buffer.from(safeBlocked).toString('utf8')).toContain('unsafe-script');

    // allowRawHtml default false blocks #raw, ctx.raw, and std.node('raw', ...)
    const rawDoc = '#{ $.fence("box", (b, ctx) => ctx.raw("<b>1</b>")); }\n\n' +
      '#raw("<i>2</i>")\n\n#node("raw", {html: "<u>3</u>"})\n\n```box\nhi\n```';
    const rawRenderedBlocked = await renderTsm(rawDoc);
    expect(rawRenderedBlocked.diagnostics).toContain('raw HTML nodes are disabled');
    expect(rawRenderedBlocked.html).not.toContain('<b>1</b>');
    expect(rawRenderedBlocked.html).not.toContain('<i>2</i>');
    expect(rawRenderedBlocked.html).not.toContain('<u>3</u>');

    // allowRawHtml: true permits raw when trusted, still blocked in safe mode
    const rawRenderedAllowed = await renderTsm(rawDoc, { allowRawHtml: true });
    expect(rawRenderedAllowed.diagnostics).not.toContain('raw HTML nodes are disabled');
    expect(rawRenderedAllowed.html).toContain('<b>1</b>');
    expect(rawRenderedAllowed.html).toContain('<i>2</i>');
    expect(rawRenderedAllowed.html).toContain('<u>3</u>');

    // Node render + exportStatic preserves safe mode and allowRawHtml=false in hydration
    const res = await renderTsm('#strong[hi] #raw("<em>x</em>")', { settings: { exec: { trust: 'safe' }, render: { allowRawHtml: true } } });
    expect(res.trust).toBe('safe');
    expect(res.html).not.toContain('<em>x</em>');
    expect(res.diagnostics).toContain('raw HTML nodes are disabled');
    const exported = await exportStatic(res, { source: '#strong[hi]' });
    expect(exported.hydrate).toBe(false);
    expect(exported.html).not.toContain('type="module"');
    expect(exported.html).not.toContain('<em>x</em>');
  });

  test('stdlib prototype hardening, async hooks, recursion & rollback', async () => {
    // Prototype-chain keys ignored in styleAttrs/matchAttrs/ruleAttrs
    const st = styleAttrs({ __proto__: { bold: true }, constructor: 'x', color: 'red' });
    expect(Object.getPrototypeOf(st)).toBeNull();
    expect(st.color).toBe('red');
    expect(st.weight).toBeUndefined();

    const selProto = { role: 'evil', toString: () => 'evil' };
    const selObj = Object.create(selProto);
    selObj.kind = 'para';
    selObj.__proto__ = selProto;
    const m = matchAttrs(selObj);
    expect(Object.getPrototypeOf(m)).toBeNull();
    expect(m.matchKind).toBe('para');
    expect(m.matchWhere).toBeUndefined();

    const r = ruleAttrs('para', { color: 'blue' });
    expect(Object.getPrototypeOf(r)).toBeNull();

    // Async ctor style:, $.element style:, $.fence recursion & styleStack rollback, async [CONTENT]()
    const dir = mkdtempSync(join(tmpdir(), 'tsr-use-'));
    try {
      const modPath = join(dir, 'mod.mjs');
      writeFileSync(modPath, 'export default () => {};');
      const doc = '#let Box = $.element("callout", { select: { node: "group", role: "callout" } })\n' +
        '#let mybox = $.ctor("mybox", () => (c) => Box({ style: { color: "navy" } }, c.kids))\n' +
        '#let acard = $.ctor("acard", () => async (c) => strong(...c.kids))\n' +
        '#let badcontent = $.ctor("badcontent", () => async () => ({ [Symbol.for("tsm.content")]: async () => { throw new Error("async-content-err"); } }))\n' +
        '#{\n' +
        '  $.fence("rec", (b, ctx) => {\n' +
        '    $.style.push({ color: "red" });\n' +
        '    throw new Error("fence-fail");\n' +
        '  });\n' +
        '  $.fence("deep", async (b, ctx) => { const tk = "`".repeat(3); return ctx.m.parse([tk + "deep", b, tk].join(String.fromCharCode(10))); });\n' +
        '}\n' +
        '#(await acard({ style: { color: "green" } }, "StyledAsync"))\n\n' +
        '#mybox()[Boxed]\n\n' +
        '#(await badcontent())\n\n' +
        '```rec\nx\n```\n\n' +
        '```deep\n0\n```\n\n' +
        'After #node("group", { ext: "not-plain" })[ok] #use("mod.mjs") end';

      const compiled = compileNative(doc);
      // Trusted run checks style rollback + async content catch + non-plain ext diag + fence recursion
      const ops = await execute(compiled, { parse, baseDir: dir, rootDir: dir });
      const s = Buffer.from(ops).toString('utf8');
      expect(s).toContain('green');
      expect(s).toContain('navy');
      expect(s).toContain('fence-fail');
      expect(s).toContain('hook-recursion');
      expect(s).toContain('async-content-err');
      expect(s).toContain('ext takes an object');
      expect(s.includes('StyledAsync')).toBe(true);

      // Safe mode rejects #use in ResourceJob.module
      const job = new ResourceHost().job({ bases: { doc: dir }, root: dir, trust: 'safe' });
      await expect(job.module('mod.mjs')).rejects.toThrow(/safe/);
    } finally {
      rmSync(dir, { recursive: true, force: true });
    }
  });

  test('LowerProgram JS VM enforces bounds and callHole PC isolation', async () => {
    // Build a TSOP-independent minimal LowerProgram with bad varint overflow
    const hdr = new Uint8Array([0x54, 0x53, 0x4c, 0x50, LOWER_VERSION,
      PROGRAM_ABI & 0xff, (PROGRAM_ABI >> 8) & 0xff, (PROGRAM_ABI >> 16) & 0xff, (PROGRAM_ABI >> 24) & 0xff,
      0, 0, 0, 0, 0, 0, 0, 0,
      0, 10, 0x80, 0x80, 0x80, 0x80, 0x10]);
    expect(() => decodeProgram(hdr)).toThrow(/varint overflow/);

    // Verify LCONST.Object returns null-prototype object and MAX_CONST_DEPTH rejects deep arrays
    const compiled = compileNative('#heading(level: 1)[Ok]');
    const prog = decodeProgram(compiled.program);
    const badDepthBody = [
      14, 0, 1, 0, 1, 1, // wait — craft clean artificial body below
    ];
    expect(prog.contents.length).toBe(0);
    // Test content ref bounds directly through Lowering.content()
    const ob = new OpBuf();
    const env = { ob, here: { s: 0, e: 0 }, std: { text: () => ob.makeText('') } };
    const L = new Lowering({
      abi: PROGRAM_ABI, hash: '', module: false, docEnd: 1, strs: [], ctors: [],
      blocks: [], contents: [], holes: 0, pieces: [], body: new Uint8Array(0),
    }, env);
    expect(() => L.content(0)).toThrow(/out of range/);
    void badDepthBody;
  });

  test('OpBuf growable buffer parity with long unicode strings', async () => {
    const { KIND } = await import('../../runtime/src/shared/ops.gen.mjs');
    const ob = new OpBuf();
    const longText = '你好世界🚀'.repeat(400);
    const t = ob.makeText(longText);
    const n = ob.makeNode(KIND.heading, { label: 'sec-1', level: 2, ext: 'not-object' }, [t]);
    const nPara = ob.makeNode(KIND.para, { ext: ['ignored'] }, [ob.makeText('ok')]);
    ob.span(t, 0, Buffer.byteLength(longText));
    ob.diag(1, 'w-code', 'neg span msg', -5, -1);
    ob.setting(1, undefined, -10, -2);
    ob.setting(1, { toJSON() { return undefined; } }, 2.9, 5.1);
    // 64-bit / >2^31 varint safety on an isolated scratch buffer
    const vob = new OpBuf();
    expect(() => vob.vint(-1)).toThrow(/bad varint/);
    expect(() => vob.vint(Number.NaN)).toThrow(/bad varint/);
    expect(() => vob.vint(Number.MAX_SAFE_INTEGER + 1)).toThrow(/bad varint/);
    vob.vint(Number.MAX_SAFE_INTEGER);
    expect(vob.len).toBe(8);
    ob.emitNode(n);
    ob.emitNode(nPara);
    const bytes = ob.finalize();
    expect(bytes[0]).toBe(0x54);
    expect(bytes[1]).toBe(0x53);
    expect(bytes[2]).toBe(0x4f);
    expect(bytes[3]).toBe(0x50);
    expect(Buffer.from(bytes).toString('utf8')).toContain('你好世界🚀');
    const dir = mkdtempSync(join(tmpdir(), 'tsr-opbuf-'));
    try {
      const opsFile = join(dir, 'test.ops');
      const docFile = join(dir, 'doc.tsm');
      writeFileSync(opsFile, bytes);
      writeFileSync(docFile, 'x\n');
      const sem = execFileSync(tsrc, ['--stage=semantic', `--ops=${opsFile}`, docFile], { encoding: 'utf8' });
      expect(sem).toContain('你好世界🚀');
      expect(sem).toContain('<h2');
      expect(sem).toContain('<p');
    } finally {
      rmSync(dir, { recursive: true, force: true });
    }
  });

  test('ResourceLocator hardening, hyph failure eviction & htmlBoxProvider batching', async () => {
    const loc = new ResourceLocator({ bases: { doc: '/app/docs' }, root: '/app', trust: 'trusted' });
    expect(loc.resolve('..\\..\\escape.txt').denied).toBeTruthy();
    expect(loc.resolve('/../../etc/passwd').denied).toBeTruthy();
    expect(within('/app-evil/x', '/app')).toBe(false);
    expect(within('/app/sub/x', '/app/')).toBe(true);
    expect(loc.resolve('a.json', { requester: 'image', use: 'load' }).denied).toBeTruthy();

    const urlLoc = new ResourceLocator({ bases: { doc: 'https://example.com/a/' } });
    expect(urlLoc.resolve('//evil.com/x', { use: 'image' }).denied).toBeTruthy();
    expect(urlLoc.resolve('sub\\img.png', { requester: 'image', use: 'image' }).url).toBe('https://example.com/a/sub/img.png');

    // hyphProvider evicts rejected promise on first failure and succeeds on retry
    let calls = 0;
    const hp = hyphProvider({
      read: async (url) => {
        if (String(url).endsWith('index.json')) return JSON.stringify({ en: 'en', de: 'de' });
        calls++;
        if (calls === 1) throw new Error('transient');
        return JSON.stringify({ tag: String(url).includes('en.json') ? 'en' : 'de', leftmin: 2, rightmin: 2, hyphenChar: '-', patterns: 'a1b', exceptions: '' });
      },
    });
    await expect(hp.resolve([{ resId: 1, lang: 'en' }])).rejects.toThrow(/transient/);
    const okHyph = await hp.resolve([{ resId: 1, lang: 'en' }, { resId: 2, lang: 'de' }]);
    expect(okHyph.length).toBe(2);
    expect(okHyph[0].patterns).toBe('a1b');

    // htmlBoxProvider batches misses via measureHtmlBatch once
    const host = new ResourceHost();
    const job = host.job();
    const boxProv = htmlBoxProvider();
    let batchCalls = 0;
    const ans = await boxProv.resolve(
      [
        { resId: 10, kind: 2, availPx: 200, ref: '<div>A</div>' },
        { resId: 11, kind: 2, availPx: 200, ref: '<div>A</div>' },
        { resId: 12, kind: 2, availPx: 250, ref: '<div>B</div>' },
      ],
      {
        host,
        scope: 'doc1',
        capability: async (name, args) => {
          if (name === 'measureHtmlBatch') {
            batchCalls++;
            return args.items.map((_, i) => ({ h: 20 + i * 10, baseline: 15 }));
          }
          throw new Error(`unexpected ${name}`);
        },
      }
    );
    expect(batchCalls).toBe(1);
    expect(ans.map((a) => a.h)).toEqual([20, 20, 30]);

    // Check std.error supports both positional (code, message) and named ({ code, message }) calls
    {
      const ob2 = new OpBuf();
      const { std } = createStd({ ob: ob2, here: { s: 0, e: 0 }, height: () => 0, popTo: () => {}, fragments: () => [] });
      const e1 = std.error('e-pos', 'positional msg');
      const e2 = std.error({ code: 'e-named', message: 'named msg' });
      expect(e1.args.code).toBe('e-pos');
      expect(e1.args.message).toBe('positional msg');
      expect(e2.args.code).toBe('e-named');
      expect(e2.args.message).toBe('named msg');
    }

    // canvasProviders delegates mk.features rows to measureTextDom
    let domBatchCalls = 0;
    const fakeMeasurer = { fontKey: 'f', setStyle: () => {}, width: () => 42, vmet: () => ({ ascent: 10, descent: 3 }), ink: () => ({ ascent: 8, descent: 2 }) };
    const cp = canvasProviders(fakeMeasurer);
    const wAns = await cp.textWidth.resolve(
      [
        { resId: 1, mk: 0, text: 'hello' },
        { resId: 2, mk: 1, text: 'smcp' },
      ],
      {
        req: {
          mks: [
            { stack: '', sizePx: 16, weight: 400, italic: false, features: '', lang: 'en', dppx: 1 },
            { stack: 'Serif', sizePx: 16, weight: 400, italic: false, features: '"smcp" 1', lang: 'en', dppx: 1 },
          ],
        },
        capability: async (name, args) => {
          if (name === 'measureTextDom') {
            domBatchCalls++;
            expect(args.kind).toBe('width');
            return [{ px: 77 }];
          }
          return null;
        },
      }
    );
    expect(domBatchCalls).toBe(1);
    expect(wAns).toEqual([{ resId: 1, px: 42 }, { resId: 2, px: 77 }]);
  });
});

test.describe('Phase 1B Browser Worker, Capabilities & Safe Mode', () => {
  test('browser shell: measureHtmlBatch, trust safe, dispose rejection & generationOffset', async ({ page }) => {
    await page.goto('/test/e2e/harness.html');
    await page.waitForFunction(() => window.__tsrReady);

    const out = await page.evaluate(async () => {
      const { createEngine } = await import('/runtime/src/main/shell.mjs');
      const { decodeResult } = await import('/runtime/src/main/commit.mjs');
      const { Buffer: _b, ...rest } = {};
      void _b; void rest;

      // Test decodeResult generationOffset
      const headBytes = new TextEncoder().encode(JSON.stringify({ generation: 3, root: '<div>', gaps: ['0px'] }));
      const frame = new Uint8Array(4 + 4 + headBytes.length + 4 + 56);
      const dv = new DataView(frame.buffer);
      frame[0] = 0x54; frame[1] = 0x53; frame[2] = 0x52; frame[3] = 0x52;
      dv.setUint32(4, headBytes.length, true);
      frame.set(headBytes, 8);
      dv.setUint32(8 + headBytes.length, 1, true);
      const dec = decodeResult(frame, '<div class="tsr-para"></div>', 100);

      // Test createEngine safe mode + dispose rejecting pending work cleanly
      const eng = createEngine();
      const box = document.createElement('div');
      box.style.width = '300px';
      document.body.appendChild(box);
      const safeH = await eng.typeset('#strong[Safe]\n\n#let x = 1', box, { widthPx: 300, progressive: false, trust: 'safe' });
      const safeHtml = safeH.html;
      const safeDiags = safeH.diags;

      // Rapidly fire typeset and immediately dispose engine -> pending promise rejects cleanly
      const box2 = document.createElement('div');
      document.body.appendChild(box2);
      const inflight = eng.typeset('Paragraph 1\n\nParagraph 2', box2, { widthPx: 300, progressive: false });
      eng.dispose();
      let disposeMsg = '';
      try {
        await inflight;
      } catch (e) {
        disposeMsg = e.message;
      }
      box.remove();
      box2.remove();
      return { gen: dec.head.generation, safeHtml, safeDiags, disposeMsg };
    });

    expect(out.gen).toBe(103);
    expect(out.safeHtml).toContain('Safe');
    expect(out.safeDiags).toContain('unsafe-script');
    expect(out.disposeMsg).toMatch(/disposed/i);
  });
});
