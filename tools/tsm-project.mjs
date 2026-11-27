#!/usr/bin/env node
// A project of .tsm files (plan P3-31): documents rendered together into `urls`-mapped
// output paths beside their relative assets, with per-document labels manifests.
import { readFile } from 'node:fs/promises';
import { basename, dirname, join, posix, resolve } from 'node:path';

const args = process.argv.slice(2);
if (args[0] !== 'build') {
  console.error('usage: tsm-project.mjs build [tsm.project.json] [-o out/] [--no-hydrate]');
  process.exit(2);
}
let configPath = 'tsm.project.json', outOpt = null, hydrate = true;
for (let i = 1; i < args.length; i++) {
  if (args[i] === '-o') outOpt = args[++i];
  else if (args[i] === '--no-hydrate') hydrate = false;
  else configPath = args[i];
}
const config = JSON.parse(await readFile(configPath, 'utf8'));
const base = dirname(resolve(configPath));
if (!Array.isArray(config.files) || !config.files.length) {
  console.error(`${configPath}: "files" lists the documents in book order`);
  process.exit(2);
}
const { renderProject, CONTINUED_COUNTERS } = await import('../runtime/src/node/project.mjs');
const { writePage, copyAssets, readSettings, writeFile, mkdir } = await import('./lib/static-page.mjs');

function pageRelFor(doc, url) {
  const u = typeof url === 'string' ? url.trim() : '';
  if (!u || /^[a-z][a-z0-9+.-]*:/i.test(u) || u.startsWith('/')) return `${doc}.html`;
  const clean = posix.normalize(u.replace(/\\/g, '/'));
  if (!clean || clean === '.' || clean.startsWith('..') || clean.split('/').includes('..')) return `${doc}.html`;
  if (u.endsWith('/')) return posix.join(clean, 'index.html');
  return clean.endsWith('.html') ? clean : posix.join(clean, 'index.html');
}

const settings = await readSettings(typeof config.settings === 'string' ? join(base, config.settings) : config.settings);
const files = [];
for (const f of config.files) {
  const path = resolve(base, f);
  files.push({ doc: basename(f).replace(/\.tsm$/, ''), path, source: await readFile(path, 'utf8'), baseDir: dirname(path) });
}
let project;
try {
  project = await renderProject({
    files, settings, urls: config.urls ?? {}, continue: config.continue ?? CONTINUED_COUNTERS, offset: config.offset ?? {},
  });
} catch (e) {
  console.error(String(e?.message ?? e));
  process.exit(1);
}
for (const d of project.diagnostics) console.error(d);

const outDir = resolve(base, outOpt ?? config.out ?? 'out');
await mkdir(outDir, { recursive: true });
let math = false, failed = false;
const allFonts = [];
for (let i = 0; i < files.length; i++) {
  const f = files[i], r = project.docs[i];
  if (r.diagnostics.trim()) console.error(`${f.doc}:\n${r.diagnostics.trim()}`);
  if (!r.ok) failed = true;
  if (r.fonts?.length) allFonts.push(...r.fonts);
  const pageRel = pageRelFor(f.doc, config.urls?.[f.doc]);
  const pageSub = posix.dirname(pageRel);
  const docOutDir = pageSub === '.' ? outDir : join(outDir, pageSub);
  const relAssets = pageSub === '.' ? 'assets' : posix.relative(pageSub, 'assets');
  const others = Object.entries(project.manifests).filter(([k]) => k !== f.doc).map(([, m]) => m);
  const page = await writePage(r, {
    outDir: docOutDir, name: posix.basename(pageRel), docDir: f.baseDir, source: f.source, hydrate,
    fallbackTitle: f.doc, assets: relAssets, inputs: { labels: `[${others.join(',')}]` },
  });
  math = math || page.math;
  await writeFile(join(outDir, `${f.doc}.labels.json`), project.manifests[f.doc]);
}
await copyAssets({ outDir, math, hydrate, fonts: allFonts, docDir: base });
console.log(`built ${files.length} document(s) -> ${outDir}`);
process.exit(failed ? 1 : 0);
