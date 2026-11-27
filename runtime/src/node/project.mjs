// The project driver (plan P3-31; design T9 A7, T3 S7; D-S07): a book of
// .tsm files rendered together so cross-document references and continued
// numbering settle in <= 3 passes. Pass A uses labelsOnly fast path; both
// passes run with bounded concurrency.
import { posix } from 'node:path';
import { renderTsm } from './render.mjs';

export function pageRelFor(doc, url) {
  const u = typeof url === 'string' ? url.trim() : '';
  if (!u || /^[a-z][a-z0-9+.-]*:/i.test(u) || u.startsWith('/')) return `${doc}.html`;
  const clean = posix.normalize(u.replace(/\\/g, '/'));
  if (!clean || clean === '.' || clean.startsWith('..') || clean.split('/').includes('..')) return `${doc}.html`;
  if (u.endsWith('/')) return posix.join(clean, 'index.html');
  return clean.endsWith('.html') ? clean : posix.join(clean, 'index.html');
}

export function relativeRouteUrl(fromPageRel, toUrl) {
  const u = typeof toUrl === 'string' ? toUrl.trim() : '';
  if (!u || /^[a-z][a-z0-9+.-]*:/i.test(u) || u.startsWith('/')) return u;
  const raw = u.replace(/\\/g, '/');
  const trailingSlash = raw.endsWith('/');
  const clean = posix.normalize(trailingSlash ? raw.slice(0, -1) : raw);
  if (!clean || clean.startsWith('..') || clean.split('/').includes('..')) return u;
  const fromDir = posix.dirname(fromPageRel);
  let rel = posix.relative(fromDir, clean === '.' ? '.' : clean);
  if (trailingSlash) {
    if (!rel || rel === '.') return './';
    return rel.endsWith('/') ? rel : rel + '/';
  }
  return rel || posix.basename(clean);
}

export const CONTINUED_COUNTERS = Object.freeze(['heading', 'figure', 'table', 'equation']);

async function mapLimit(items, limit, fn) {
  const out = new Array(items.length);
  let next = 0;
  const worker = async () => {
    while (next < items.length) {
      const i = next++;
      out[i] = await fn(items[i], i);
    }
  };
  await Promise.all(Array.from({ length: Math.min(limit, Math.max(1, items.length)) }, worker));
  return out;
}

export async function renderProject({ files, settings = {}, urls = {}, continue: continued = CONTINUED_COUNTERS,
                                      offset = {}, maxPasses = 3, render = renderTsm, concurrency = 4 }) {
  const keys = files.map((f) => f.doc);
  if (new Set(keys).size !== keys.length) throw new Error('renderProject: two documents share a key');
  const withProject = (project) => ({ ...settings, project: { ...(settings.project ?? {}), ...project } });
  const run = (f, project, extra = {}) => render(f.source, {
    settings: withProject(project), baseDir: f.baseDir, rootDir: f.rootDir ?? f.baseDir, ...extra,
  });

  // Pass A: labels manifests only (no semantic HTML / CSS / codeTokens)
  let manifests = await mapLimit(files, concurrency, async (f) => {
    const r = await run(f, { doc: f.doc }, { labelsOnly: true });
    if (!r.ok || !r.labels)
      throw new Error(`renderProject: "${f.doc}" failed in Pass A: ${(r.diagnostics || 'missing labels').trim()}`);
    return r.labels;
  });

  // the starts: where each document's counters begin
  const starts = {};
  const acc = { ...offset };
  manifests.forEach((m, i) => {
    starts[keys[i]] = { ...acc };
    const totals = JSON.parse(m).totals ?? {};
    for (const c of continued) acc[c] = (acc[c] ?? 0) + (totals[c] ?? 0);
  });
  const allUrls = { ...urls, ...Object.fromEntries(keys.map((k) => [k, urls[k] ?? `${k}.html`])) };
  const pageRels = keys.map((k) => pageRelFor(k, allUrls[k]));

  // Pass B, again while a manifest changes (a title that cites another document)
  const diagnostics = [];
  let results = [];
  for (let pass = 2; pass <= maxPasses; pass++) {
    results = await mapLimit(files, concurrency, async (f, i) => {
      const others = manifests.filter((_, j) => j !== i);
      const fromPage = pageRels[i];
      const docUrls = Object.fromEntries(Object.keys(allUrls).map((k) => [k, relativeRouteUrl(fromPage, allUrls[k])]));
      return run(f, { doc: keys[i], starts, urls: docUrls }, { inputs: { labels: `[${others.join(',')}]` } });
    });
    const next = results.map((r, i) => r.labels || manifests[i]);
    const stable = next.every((m, i) => m === manifests[i]);
    manifests = next;
    if (stable) break;
    if (pass === maxPasses)
      diagnostics.push(`warning project-unstable: the manifests still changed after ${maxPasses} passes (titles that cite each other)`);
  }
  return {
    docs: results.map((r, i) => ({ ...r, doc: keys[i], url: allUrls[keys[i]] })),
    manifests: Object.fromEntries(keys.map((k, i) => [k, manifests[i]])),
    starts, urls: allUrls, diagnostics,
  };
}
