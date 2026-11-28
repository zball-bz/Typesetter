#!/usr/bin/env node
// The project driver (plan P3-31): a book of two chapters built with
// tools/tsm-project.mjs — references across the files resolve, numbered as
// the importer numbers them with the producer's start, linking to the other
// page; the second chapter's counters continue the first's; the manifests
// are written. Gate G6 runs it beside check-export.
import { execFileSync } from 'node:child_process';
import { mkdtempSync, readFileSync, writeFileSync, rmSync } from 'node:fs';
import { tmpdir } from 'node:os';
import { dirname, join } from 'node:path';
import { fileURLToPath } from 'node:url';

const root = join(dirname(fileURLToPath(import.meta.url)), '..');
const dir = mkdtempSync(join(tmpdir(), 'tsm-project-'));
const fail = (m) => { console.error(`check-project: ${m}`); process.exitCode = 1; };
try {
  writeFileSync(join(dir, 'one.tsm'), '= First <ch-one>\n\n$ a = b $ <eq-a>\n\nSee @sec-two and @eq-b.\n');
  writeFileSync(join(dir, 'two.tsm'), '= Second <ch-two>\n\n== Part <sec-two>\n\n$ c = d $ <eq-b>\n\nBack to @eq-a and @ch-one.\n');
  writeFileSync(join(dir, 'tsm.project.json'), JSON.stringify({
    files: ['one.tsm', 'two.tsm'], out: 'site', settings: { doc: { lang: 'en' } }, urls: { two: 'second/' },
  }));
  execFileSync(process.execPath, [join(root, 'tools/tsm-project.mjs'), 'build', join(dir, 'tsm.project.json'), '--no-hydrate'],
               { stdio: ['ignore', 'ignore', 'inherit'] });
  const one = readFileSync(join(dir, 'site', 'one.html'), 'utf8');
  const two = readFileSync(join(dir, 'site', 'second', 'index.html'), 'utf8');
  if (!one.includes('href="second/#tsr-sec-two"')) fail('one.html: no link to the other page\'s section');
  if (!/§\s*2\.1/.test(one.replace(/<[^>]+>/g, ''))) fail('one.html: the section is not numbered 2.1 (its start)');
  if (!one.replace(/<[^>]+>/g, '').includes('Eq. (2)')) fail('one.html: the other chapter\'s equation is not (2)');
  if (!two.includes('href="../one.html#tsr-eq-a"')) fail('two.html: no link back');
  if (!two.replace(/<[^>]+>/g, '').includes('(2)')) fail('two.html: its own equation does not continue the count');
  const m = JSON.parse(readFileSync(join(dir, 'site', 'two.labels.json'), 'utf8'));
  if (m.doc !== 'two' || !m.labels.some((l) => l.label === 'sec-two')) fail('two.labels.json: not its manifest');
  // a document outside the build imports a manifest itself ($.labels.import)
  const { renderTsm } = await import('../runtime/src/node/render.mjs');
  const r = await renderTsm('#{ $.labels.import("site/two.labels.json") }\n\nSee @sec-two.\n',
                            { settings: { doc: { lang: 'en' }, project: { urls: { two: 'second/' } } }, baseDir: dir, rootDir: dir });
  if (!r.html.includes('href="second/#tsr-sec-two"')) fail(`$.labels.import: no link to the imported label (${r.diagnostics.trim()})`);
  const bad = await renderTsm('#{ $.labels.import("missing.labels.json") }\n\nSee @sec-two.\n', { baseDir: dir, rootDir: dir });
  if (!bad.diagnostics.includes('labels-import')) fail('$.labels.import: a missing manifest says nothing');

  // a project's document that imports another book's manifest links to
  // where that book is published (urls: a key outside the project)
  const { renderProject } = await import('../runtime/src/node/project.mjs');
  writeFileSync(join(dir, 'other.labels.json'), JSON.stringify({ v: 1, doc: 'other', totals: {}, labels: [
    { label: 'far', class: 'heading', level: 1, number: [['heading', [8]]], title: 'Far', anchor: 'far' }] }));
  const ext = await renderProject({
    files: [{ doc: 'near', source: '#{ $.labels.import("other.labels.json") }\n\n= Near\n\nSee @far.\n', baseDir: dir }],
    settings: { doc: { lang: 'en' } }, urls: { near: '/near', other: 'https://example.org/other/' },
  });
  if (!ext.docs[0].html.includes('href="https://example.org/other/#tsr-far"') || ext.urls.near !== '/near')
    fail(`renderProject: a link to an imported book's label goes where urls says (${ext.docs[0].html.match(/<a [^>]*>/)?.[0]})`);

  // anonymous footnotes in two chapters must stay page-local (no cross-doc fn-1/fnref-1 collision),
  // while explicitly labelled footnotes remain cross-referenceable across chapters
  const fnProj = await renderProject({
    files: [
      { doc: 'c1', source: '= One <ch-fn1>\n\nFirst^[Anon in c1.] and named#note({label: "note-c1"})[Named in c1.].\n', baseDir: dir },
      { doc: 'c2', source: '= Two <ch-fn2>\n\nSecond^[Anon in c2.] citing @note-c1.\n', baseDir: dir },
    ],
    settings: { doc: { lang: 'en' } },
  });
  for (const d of fnProj.docs) {
    if (!d.ok) fail(`fnProj: ${d.doc} failed: ${d.diagnostics}`);
    if (/ref-shadowed|label-duplicate/.test(d.diagnostics))
      fail(`fnProj: ${d.doc} had unexpected cross-doc footnote diagnostics: ${d.diagnostics.trim()}`);
    if (!d.html.includes('href="#tsr-fn-1"') || !d.html.includes('id="tsr-fnref-1"'))
      fail(`fnProj: ${d.doc} lost its local fn-1/fnref-1 anchor`);
  }
  const m1 = JSON.parse(fnProj.manifests.c1);
  const m2 = JSON.parse(fnProj.manifests.c2);
  if (m1.labels.some((l) => /^fn(ref)?-/.test(l.label)) || m2.labels.some((l) => /^fn(ref)?-/.test(l.label)))
    fail('fnProj: generated fn-/fnref- labels leaked into project manifests');
  if (!fnProj.docs[1].html.includes('href="c1.html#tsr-note-c1"'))
    fail(`fnProj: c2 could not cross-reference named footnote @note-c1 (${fnProj.docs[1].diagnostics.trim()})`);

  // (post-P5) the contents a host's navigation reads (bundle.contents): every
  // outline entry with its number as the project continues it, an
  // unnumbered class's without one, the title's HTML as a contents entry
  // copies it — a note's marker left out, a reference as its text, a
  // formula at the document's size
  const front = '#{ $.element("front", {like: "heading", select: [{node: "heading", role: "front"}], numbering: "never", sites: []}) }\n';
  const t = await renderTsm(`${front}#heading(1, "pre", {role: "front"})[Preface]\n\n= Second <ch-two>\n\n== With $x^2$ and *em*^[A note.] after @ch-two <sec>\n\n=== Deeper\n\nBody $x^2$.\n`,
                            { settings: { doc: { lang: 'en' }, project: { doc: 'two', starts: { two: { heading: 1 } } } } });
  const toc = t.contents ?? [];
  const row = (id) => toc.find((e) => e.id === id) ?? {};
  if (toc.map((e) => e.number).join(' ') !== ' 2 2.1 2.1.1') fail(`toc: numbers ${JSON.stringify(toc.map((e) => e.number))}`);
  if (row('tsr-pre').class !== 'front' || row('tsr-pre').html !== 'Preface') fail('toc: the unnumbered entry');
  if (toc.map((e) => e.level).join() !== '1,1,2,3' || row('tsr-h-2.1.1').html !== 'Deeper') fail('toc: levels, a generated anchor');
  const sec = row('tsr-sec').html ?? '';
  const size = (html) => /class="tsr-mg" style="[^"]*font-size:([0-9.]+)px/.exec(html)?.[1];
  const body = size(t.html.slice(t.html.indexOf('Body')));
  if (!sec.includes('class="tsr-math"') || !body || size(sec) !== body || !sec.includes('<strong>em</strong>'))
    fail(`toc: the title's formula (at the document's size) and emphasis: ${sec}`);
  if (/<a\b|A note/.test(sec) || !sec.endsWith('after §2')) fail(`toc: a marker left out, a reference as its text: ${sec}`);
  if (!process.exitCode) console.log('project: ok');
} finally {
  rmSync(dir, { recursive: true, force: true });
}
