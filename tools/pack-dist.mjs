#!/usr/bin/env node
// Engine distribution tarball: deterministic build from allowlisted runtime & WASM artifacts.
import { MATH_FONT } from '../runtime/src/shared/mathfont.gen.mjs';
import { rm, mkdir, cp, writeFile, readFile, readdir, access } from 'node:fs/promises';
import { createHash } from 'node:crypto';
import { execFileSync } from 'node:child_process';
import { dirname, join } from 'node:path';
import { fileURLToPath } from 'node:url';

const root = join(dirname(fileURLToPath(import.meta.url)), '..');
const stage = join(root, 'dist/pkg');
await rm(join(root, 'dist'), { recursive: true, force: true });
await mkdir(stage, { recursive: true });

const parts = [
  ['engine/build-wasm/typesetter.js', 'engine/build-wasm/typesetter.js'],
  ['engine/build-wasm/typesetter.wasm', 'engine/build-wasm/typesetter.wasm'],
  ['runtime/src', 'runtime/src'],
  ['runtime/assets/hl', 'runtime/assets/hl'],
  ['runtime/assets/hyph', 'runtime/assets/hyph'],
  [MATH_FONT.file, MATH_FONT.file],
];
for (const [from] of parts) {
  try {
    await access(join(root, from));
  } catch {
    console.error(`pack-dist: missing required build artifact ${from}`);
    process.exit(1);
  }
}
for (const [from, to] of parts) {
  await mkdir(dirname(join(stage, to)), { recursive: true });
  await cp(join(root, from), join(stage, to), { recursive: true });
}

const byteCompare = (a, b) => (a < b ? -1 : a > b ? 1 : 0);
async function* walk(dir) {
  for (const e of (await readdir(dir, { withFileTypes: true })).sort((a, b) => byteCompare(a.name, b.name))) {
    const p = join(dir, e.name);
    if (e.isDirectory()) yield* walk(p);
    else yield p;
  }
}
const h = createHash('sha256');
for await (const f of walk(stage)) {
  h.update(f.slice(stage.length));
  h.update(await readFile(f));
}
const sha = h.digest('hex').slice(0, 12);
await writeFile(join(stage, 'package.json'), JSON.stringify({
  name: '@zball/typesetter',
  version: '0.0.0-' + sha,
  type: 'module',
  exports: {
    '.': './runtime/src/node/render.mjs',
    './shell': './runtime/src/main/shell.mjs',
  },
}, null, 2) + '\n');

const outTgz = join(root, 'dist/typesetter-dist.tgz');
try {
  execFileSync('tar', ['--sort=name', '--mtime=@0', '--owner=0', '--group=0', '--numeric-owner', '-czf', outTgz, '-C', stage, '.']);
} catch {
  execFileSync('tar', ['czf', outTgz, '-C', stage, '.']);
}
console.log('packed dist/typesetter-dist.tgz (' + sha + ')');
