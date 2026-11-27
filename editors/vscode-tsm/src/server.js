// Loopback static server for the preview iframe. VSCode webview origins
// cannot host the runtime's module worker (cross-origin worker scripts),
// so the preview lives in an iframe served from 127.0.0.1 where
// shell.mjs + worker.mjs + wasm run verbatim (editor-design.md §5).
const http = require('node:http');
const fs = require('node:fs/promises');
const path = require('node:path');

const MIME = {
  '.html': 'text/html; charset=utf-8',
  '.js': 'text/javascript',
  '.mjs': 'text/javascript',
  '.wasm': 'application/wasm',
  '.css': 'text/css',
  '.json': 'application/json',
  '.scm': 'text/plain; charset=utf-8',
  '.tsm': 'text/plain; charset=utf-8',
  '.woff2': 'font/woff2',
  '.otf': 'font/otf',
  '.png': 'image/png',
  '.jpg': 'image/jpeg',
  '.svg': 'image/svg+xml',
};

const insideDir = (dir, cand) => {
  const base = dir.endsWith(path.sep) ? dir : dir + path.sep;
  return cand === dir || cand.startsWith(base);
};

// docRoots: extra prefixes mapping URL paths to directories (the document's
// own folder, for relative image srcs in the previewed .tsm)
function startServer({ assetRoot, mediaDir, docRoots = new Map() }) {
  const resolvedAssetRoot = path.resolve(assetRoot);
  const server = http.createServer(async (req, res) => {
    try {
      const url = new URL(req.url, 'http://x');
      // a URL path, so posix: path.normalize on Windows turns '/preview.html'
      // into '\preview.html' and nothing below matches. path.join maps the
      // '/' separators onto the filesystem's; a decoded '\' would be one on
      // Windows that posix normalization never saw, so it is refused
      const raw = decodeURIComponent(url.pathname);
      if (raw.includes('\\') || raw.includes('\0')) throw new Error('bad path');
      const p = path.posix.normalize(raw);
      let file = null;
      let expectedRealDir = null;
      if (p === '/preview.html' || p === '/') {
        file = path.join(mediaDir, 'preview.html');
        expectedRealDir = await fs.realpath(mediaDir);
      } else {
        for (const [prefix, dir] of docRoots) {
          if (p.startsWith(prefix)) {
            const resolvedDir = path.resolve(dir);
            const cand = path.resolve(resolvedDir, p.slice(prefix.length));
            if (insideDir(resolvedDir, cand)) {
              file = cand;
              expectedRealDir = await fs.realpath(resolvedDir);
            }
            break;
          }
        }
        if (!file) {
          const cand = path.resolve(resolvedAssetRoot, p.replace(/^\/+/, ''));
          if (!insideDir(resolvedAssetRoot, cand)) throw new Error('escape');
          file = cand;
          expectedRealDir = await fs.realpath(resolvedAssetRoot);
        }
      }
      let data;
      try {
        const realFile = await fs.realpath(file);
        if (!insideDir(expectedRealDir, realFile)) throw new Error('symlink escape');
        data = await fs.readFile(realFile);
      } catch (e) {
        // document assets: relative srcs resolve against the document's
        // folder; site-root srcs (/images/x.png) against the SSG's static
        // dirs up the tree (Eleventy/Astro `public`, Hugo `static`) — the
        // fallback list is computed per document by preview.js
        const roots = docRoots.get('__fallback') ?? [];
        let found = null;
        for (const dir of roots) {
          const resolvedDir = path.resolve(dir);
          const cand = path.resolve(resolvedDir, p.replace(/^\/+/, ''));
          if (!insideDir(resolvedDir, cand)) continue;
          try {
            const realDir = await fs.realpath(resolvedDir);
            const realCand = await fs.realpath(cand);
            if (!insideDir(realDir, realCand)) continue;
            data = await fs.readFile(realCand);
            found = realCand;
            break;
          } catch { /* next root */ }
        }
        if (!found) throw e;
        file = found;
      }
      res.writeHead(200, {
        'content-type': MIME[path.extname(file)] || 'application/octet-stream',
        'cache-control': 'no-store',
      });
      res.end(data);
    } catch {
      res.writeHead(404);
      res.end('not found');
    }
  });
  return new Promise((resolve) => {
    server.listen(0, '127.0.0.1', () => {
      resolve({ port: server.address().port, close: () => server.close() });
    });
  });
}

module.exports = { startServer };
