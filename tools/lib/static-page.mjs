// The static page (pages-design.md §3; plans P3-21, P3-27, P3-31): what
// tools/export-static.mjs writes for one document and tools/tsm-project.mjs
// for each document of a project.
import { readFile, writeFile, mkdir, cp, access, realpath } from 'node:fs/promises';
import { dirname, join, resolve } from 'node:path';
import { fileURLToPath } from 'node:url';
import { MATH_FONT } from '../../runtime/src/shared/mathfont.gen.mjs';

const root = join(dirname(fileURLToPath(import.meta.url)), '..', '..');

export async function writePage(bundle, { outDir, name = 'index.html', docDir, log = console.error, ...opts }) {
  const { exportStatic } = await import(join(root, 'runtime/src/node/export.mjs'));
  const page = await exportStatic(bundle, { docDir, ...opts });
  await mkdir(outDir, { recursive: true });
  await writeFile(join(outDir, name), page.html);
  for (const { from, to } of page.copy) {
    const dest = join(outDir, to);
    try {
      await mkdir(dirname(dest), { recursive: true });
      await cp(from, dest);
    } catch { log(`export: ${to} not copied`); }
  }
  return page;
}

export async function copyResources({ manifest, docDir, outDir, log = console.error }) {
  let copied = 0;
  const normDocDir = resolve(docDir);
  const realDocDir = await realpath(normDocDir);
  const docPrefix = normDocDir.endsWith('/') ? normDocDir : normDocDir + '/';
  const realPrefix = realDocDir.endsWith('/') ? realDocDir : realDocDir + '/';
  for (const m of manifest) {
    if (m.status === 'denied' || /^[a-z][a-z0-9+.-]*:/i.test(m.url) || m.role === 'font') continue;
    const from = m.url.startsWith(docPrefix) ? m.url : resolve(normDocDir, m.url.startsWith('/') ? '.' + m.url : m.url);
    if (!from.startsWith(docPrefix)) continue;
    const to = join(outDir, from.slice(docPrefix.length));
    try {
      if (!(await realpath(from)).startsWith(realPrefix)) {
        log(`export: ${m.role} ${m.url} not copied (outside the document's folder)`);
        continue;
      }
      await mkdir(dirname(to), { recursive: true });
      await cp(from, to);
      copied++;
    } catch { log(`export: ${m.role} ${m.url} not copied (missing)`); }
  }
  return copied;
}

export async function copyAssets({ outDir, math, hydrate, fonts = [], docDir = null, log = console.error }) {
  const assets = join(outDir, 'assets');
  if (math || hydrate) {
    await mkdir(dirname(join(assets, MATH_FONT.file)), { recursive: true });
    await cp(join(root, MATH_FONT.file), join(assets, MATH_FONT.file));
  }
  if (docDir && fonts.length) {
    const normDocDir = resolve(docDir);
    const realDocDir = await realpath(normDocDir);
    const docPrefix = normDocDir.endsWith('/') ? normDocDir : normDocDir + '/';
    const realPrefix = realDocDir.endsWith('/') ? realDocDir : realDocDir + '/';
    for (const f of fonts) {
      for (const rel of [f?.src, f?.metrics]) {
        if (!rel || /^[a-z][a-z0-9+.-]*:/i.test(rel) || rel.startsWith('/')) continue;
        const from = resolve(normDocDir, rel);
        if (!from.startsWith(docPrefix)) continue;
        try {
          const real = await realpath(from);
          if (!real.startsWith(realPrefix)) continue;
          const to = join(outDir, from.slice(docPrefix.length));
          await mkdir(dirname(to), { recursive: true });
          await cp(real, to);
        } catch { log(`export: font asset ${rel} not copied (missing)`); }
      }
    }
  }
  if (!hydrate) return;
  const { moduleGraph } = await import('../../runtime/src/node/module-graph.mjs');
  const graph = await moduleGraph(join(root, 'runtime/src/main/shell.mjs'));
  for (const w of graph.warnings) log(w);
  for (const f of graph.files) {
    if (!f.startsWith(root + '/')) continue;
    const to = join(assets, f.slice(root.length + 1));
    await mkdir(dirname(to), { recursive: true });
    await cp(f, to);
  }
  await mkdir(join(assets, 'engine/build-wasm'), { recursive: true });
  for (const f of ['typesetter.js', 'typesetter.wasm'])
    await cp(join(root, 'engine/build-wasm', f), join(assets, 'engine/build-wasm', f));
  for (const sub of ['runtime/assets/hl', 'runtime/assets/hyph']) {
    try {
      await access(join(root, sub));
      await cp(join(root, sub), join(assets, sub), { recursive: true });
    } catch { /* optional built assets absent */ }
  }
}

export async function readSettings(pathOrObject) {
  if (!pathOrObject) return {};
  if (typeof pathOrObject === 'object') return pathOrObject;
  return JSON.parse(await readFile(pathOrObject, 'utf8'));
}
export { writeFile, mkdir };
