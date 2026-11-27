#!/usr/bin/env node
// Minimal static server for the e2e harness (no deps, offline).
import { createServer } from 'node:http';
import { readFile, realpath } from 'node:fs/promises';
import { extname, join, normalize } from 'node:path';
import { dirname } from 'node:path';
import { fileURLToPath } from 'node:url';

const root = join(dirname(fileURLToPath(import.meta.url)), '..');
const realRoot = await realpath(root);
const realRootSep = realRoot.endsWith('/') ? realRoot : realRoot + '/';
const port = Number(process.argv[2] || 8123);
const MIME = {
  '.html': 'text/html; charset=utf-8',
  '.js': 'text/javascript',
  '.mjs': 'text/javascript',
  '.wasm': 'application/wasm',
  '.css': 'text/css',
  '.json': 'application/json',
  '.tsm': 'text/plain; charset=utf-8',
  '.otf': 'font/otf',
  '.woff2': 'font/woff2',
};

const rootSep = root.endsWith('/') ? root : root + '/';
createServer(async (req, res) => {
  try {
    const raw = decodeURIComponent(new URL(req.url, 'http://x').pathname);
    if (raw.includes('\0') || raw.includes('\\')) throw new Error('bad path');
    const reqPath = normalize(raw);
    const file = join(root, reqPath);
    if (file !== root && !file.startsWith(rootSep)) throw new Error('path escape');
    const realFile = await realpath(file);
    if (realFile !== realRoot && !realFile.startsWith(realRootSep)) throw new Error('symlink escape');
    const data = await readFile(realFile);
    res.writeHead(200, { 'content-type': MIME[extname(file)] || 'application/octet-stream' });
    res.end(data);
  } catch {
    res.writeHead(404);
    res.end('not found');
  }
}).listen(port, () => console.log(`serving ${root} on :${port}`));
