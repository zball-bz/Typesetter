// Static export + browser hydration E2E verification
import { test, expect } from '@playwright/test';
import { createServer } from 'node:http';
import { copyFileSync, existsSync, mkdtempSync, mkdirSync, readFileSync, rmSync, writeFileSync } from 'node:fs';
import { tmpdir } from 'node:os';
import { extname, join, resolve } from 'node:path';
import { fileURLToPath } from 'node:url';
import { execFileSync } from 'node:child_process';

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

function startStaticServer(dir) {
  return new Promise((resolvePromise) => {
    const srv = createServer((req, res) => {
      const clean = (req.url || '/').split('?')[0];
      const rel = clean === '/' ? 'index.html' : clean.replace(/^\/+/, '');
      const full = resolve(dir, rel);
      if (!full.startsWith(resolve(dir) + '/') || !existsSync(full)) {
        res.statusCode = 404;
        res.end('not found');
        return;
      }
      res.setHeader('Content-Type', MIME[extname(full)] || 'application/octet-stream');
      res.end(readFileSync(full));
    });
    srv.listen(0, '127.0.0.1', () => resolvePromise({ srv, port: srv.address().port }));
  });
}

test('exportStatic: browser hydrates rich static export cleanly into typeset lines', async ({ page }) => {
  const work = mkdtempSync(join(tmpdir(), 'tsr-e2e-export-'));
  let srv = null;
  try {
    const docDir = join(work, 'doc');
    const outDir = join(work, 'site');
    mkdirSync(docDir, { recursive: true });
    copyFileSync(join(root, 'test/export/pic.png'), join(docDir, 'pic.png'));
    copyFileSync(join(root, 'test/export/refs.json'), join(docDir, 'refs.json'));
    writeFileSync(join(docDir, 'site.json'), JSON.stringify({ doc: { lang: 'en' } }));
    const postPath = join(docDir, 'post.tsm');
    writeFileSync(postPath, [
      '= Static Hydration Check <top>',
      '',
      '中文段落与行内公式 $int_0^1 x^2 d x = 1/3$、文献引用 @kp81 与脚注^[Hydrated footnote.]，以及英文混排示例。',
      '',
      '#image("pic.png", {w: 10, h: 10})',
      '',
      '#bibliography("refs.json")',
    ].join('\n'));

    execFileSync(process.execPath, [
      join(root, 'tools/export-static.mjs'),
      postPath,
      '-o', outDir,
      '--settings', join(docDir, 'site.json'),
    ], { stdio: ['ignore', 'pipe', 'pipe'] });

    const started = await startStaticServer(outDir);
    srv = started.srv;

    const errors = [];
    page.on('pageerror', (e) => errors.push(String(e)));
    page.on('console', (m) => { if (m.type() === 'error') errors.push(m.text()); });

    await page.goto(`http://127.0.0.1:${started.port}/index.html`);
    // Wait until client hydration upgrades static flow into positioned .tsr-line elements
    await page.waitForFunction(() => document.querySelectorAll('#tsr-root .tsr-line').length > 0, { timeout: 15000 });

    const state = await page.evaluate(() => {
      const rootEl = document.getElementById('tsr-root');
      const mathEl = rootEl.querySelector('.tsr-math');
      const mathRect = mathEl ? mathEl.getBoundingClientRect() : null;
      return {
        lines: rootEl.querySelectorAll('.tsr-line').length,
        hasMath: !!mathEl,
        mathBoxOk: !!mathRect && mathRect.width > 0 && mathRect.height > 0,
        hasImg: !!rootEl.querySelector('img'),
        text: rootEl.textContent,
      };
    });
    expect(errors).toEqual([]);
    expect(state.lines).toBeGreaterThan(2);
    expect(state.hasMath).toBe(true);
    expect(state.mathBoxOk).toBe(true);
    expect(state.hasImg).toBe(true);
    expect(state.text).toContain('Static Hydration Check');
    expect(state.text).toContain('中文段落');
    expect(state.text).toContain('Knuth');
  } finally {
    srv?.close();
    rmSync(work, { recursive: true, force: true });
  }
});

test('exportStatic: --no-hydrate and --profile feed produce standalone static HTML', async ({ page }) => {
  const work = mkdtempSync(join(tmpdir(), 'tsr-e2e-static-'));
  let srv = null;
  try {
    const outStatic = join(work, 'nohydrate');
    execFileSync(process.execPath, [
      join(root, 'tools/export-static.mjs'),
      join(root, 'test/export/post.tsm'),
      '-o', outStatic,
      '--no-hydrate',
    ], { stdio: ['ignore', 'pipe', 'pipe'] });
    const staticHtml = readFileSync(join(outStatic, 'index.html'), 'utf8');
    expect(staticHtml).not.toContain('type="module"');

    const outFeed = join(work, 'feed');
    execFileSync(process.execPath, [
      join(root, 'tools/export-static.mjs'),
      join(root, 'test/export/post.tsm'),
      '-o', outFeed,
      '--profile', 'feed',
    ], { stdio: ['ignore', 'pipe', 'pipe'] });
    const feedHtml = readFileSync(join(outFeed, 'index.html'), 'utf8');
    expect(feedHtml).not.toContain('type="module"');
    expect(feedHtml).toContain('class="tsr-mathsrc"');
    expect(feedHtml).toContain('$');

    const started = await startStaticServer(outStatic);
    srv = started.srv;
    await page.goto(`http://127.0.0.1:${started.port}/index.html`);
    const lines = await page.evaluate(() => document.querySelectorAll('#tsr-root .tsr-line').length);
    expect(lines).toBe(0);
    expect(await page.locator('#tsr-root').textContent()).toContain('An exported post');
  } finally {
    srv?.close();
    rmSync(work, { recursive: true, force: true });
  }
});
