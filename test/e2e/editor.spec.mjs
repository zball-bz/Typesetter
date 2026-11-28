// The VS Code extension's engine bridge (plan P1-09): tokens and outline come
// from the engine wasm in the extension host, converted to UTF-16 indices.
// Pure Node (no page): editors/vscode-tsm/src/{engine,features}.js have no
// vscode dependency.
import { test, expect } from '@playwright/test';
import { createRequire } from 'node:module';
import { dirname, join } from 'node:path';
import { fileURLToPath } from 'node:url';

const root = join(dirname(fileURLToPath(import.meta.url)), '..', '..');
const require = createRequire(import.meta.url);
const engine = require(join(root, 'editors/vscode-tsm/src/engine.js'));
const features = require(join(root, 'editors/vscode-tsm/src/features.js'));
const { tsmTokens, semanticSpans, PLAIN_TYPE } = require(join(root, 'editors/vscode-tsm/src/tokens.js'));

const SRC = [
  '= 标题 <intro>',
  '',
  '正文有 *加粗*、`代码` 与 $a^2$；引用 @intro 😀 和 #strong[强调]。',
  '',
  '#!figure(label: "f1")',
  '图注',
  '#figure!',
  '',
  '== 第二节',
  '',
  '```js',
  'const x = 1;',
  '```',
].join('\n');

test('editor: engine tokens and outline in UTF-16', async ({}, testInfo) => {
  test.skip(testInfo.project.name !== 'chromium-dsf1', 'node-only: one project is enough');
  await engine.load(root);
  expect(engine.ready()).toBe(true);
  const toks = engine.tokens(SRC);
  const text = (t) => SRC.slice(t.s, t.e);
  const find = (tag, s) => toks.find((t) => t.tag === tag && text(t) === s);
  expect(find('keyword', '=')).toBeTruthy();
  expect(find('label', '<intro>')).toBeTruthy();
  expect(find('string', '`代码`')).toBeTruthy();
  expect(find('type', '$a^2$')).toBeTruthy();
  expect(find('constant', '@intro')).toBeTruthy();  // after CJK and before an astral emoji
  expect(find('function', '#strong')).toBeTruthy();
  expect(find('function', '#figure!')).toBeTruthy();
  expect(find('embedded', 'const x = 1;')).toBeTruthy();
  for (let i = 1; i < toks.length; i++) expect(toks[i].s).toBeGreaterThanOrEqual(toks[i - 1].e);

  const o = engine.outline(SRC);
  expect(o.headings.map((h) => [h.level, h.title, h.label])).toEqual([[1, '标题', 'intro'], [2, '第二节', null]]);
  expect(SRC.slice(o.headings[1].span[0], o.headings[1].span[1])).toBe('== 第二节');
  expect(o.regions.map((r) => [r.name, r.label])).toEqual([['figure', 'f1']]);
  expect(o.labels.map((l) => [l.id, l.rule])).toEqual([['intro', 'heading'], ['f1', 'region']]);
  expect(o.fences.map((f) => f.lang)).toEqual(['js']);

  const lineOf = (i) => SRC.slice(0, i).split('\n').length - 1;
  const last = SRC.split('\n').length - 1;
  const tree = features.headingTree(o, lineOf, last);
  expect(tree.map((h) => [h.title, h.line, h.endLine])).toEqual([['标题', 0, last]]);
  expect(tree[0].children.map((h) => [h.title, h.line, h.endLine])).toEqual([['第二节', 8, last]]);
  expect(features.foldingRanges(o, lineOf, last)).toEqual([
    { start: 0, end: last }, { start: 4, end: 6 }, { start: 8, end: last }, { start: 10, end: 12 }]);
  expect(features.regionNames(o)).toEqual(['figure']);  // no manifest: the document's own region
  expect(features.regionNames(o, engine.manifest())).toEqual(['figure', 'table']);
  expect(features.regionNames(o, engine.manifest(), '#{ $.region("callout", f) }')).toEqual(['figure', 'table', 'callout']);
  expect(features.labelNames(o)).toEqual(['intro', 'f1']);

  // (plan P3-35; D-L09) an SSG's front matter: the host option the editor
  // passes makes it one comment, not a rule and a paragraph
  const FM = '---\ntitle: "Post"\n---\n= After';
  const fo = engine.outline(FM);
  expect(FM.slice(fo.frontMatter.span[0], fo.frontMatter.span[1])).toBe('---\ntitle: "Post"\n---');
  expect(fo.headings.map((h) => h.title)).toEqual(['After']);
  expect(engine.tokens(FM)[0]).toEqual({ s: 0, e: fo.frontMatter.span[1], tag: 'comment' });

  // Semantic token provider overrides false TextMate math scope (`$foo$` in `Here $a +\nb$foo$x$ end.`)
  // back to `tsmPlain` (`meta.embedded` -> stock theme default foreground) in both warm engine and
  // cold-start Tree-sitter paths, while leaving embedded fenced code blocks untouched for JS TextMate.
  const ML = 'Here $a +\nb$foo$x$ end.\n\n```js\nconst x = 1;\n```\n';
  const pkg = require(join(root, 'editors/vscode-tsm/package.json'));
  const plainScopes = pkg.contributes?.semanticTokenScopes?.find((s) => s.language === 'tsm')?.scopes?.[PLAIN_TYPE] ?? [];
  expect(plainScopes).toContain('meta.embedded');

  // Resolve `tsmPlain` and `string.other.math.tsm` against VS Code's stock Dark Modern theme rules
  // (using the installed VS Code theme files when present, or Dark Modern's exact tokenColors fallback).
  const { existsSync, readFileSync } = await import('node:fs');
  const themeDir = '/usr/share/code/resources/app/extensions/theme-defaults/themes';
  const loadThemeRules = (file) => {
    const j = JSON.parse(readFileSync(join(themeDir, file), 'utf8'));
    const base = j.include ? loadThemeRules(j.include) : [];
    return [...base, ...(j.tokenColors ?? [])];
  };
  const darkModernRules = existsSync(join(themeDir, 'dark_modern.json'))
    ? loadThemeRules('dark_modern.json')
    : [
        { scope: ['meta.embedded', 'source.groovy.embedded'], settings: { foreground: '#D4D4D4' } },
        { scope: ['string', 'meta.embedded.assembly'], settings: { foreground: '#ce9178' } },
      ];
  const resolveScopeFg = (scopes) => {
    for (const sc of scopes) {
      let best = null;
      for (const r of darkModernRules) {
        if (!r.settings?.foreground) continue;
        const list = Array.isArray(r.scope) ? r.scope : (typeof r.scope === 'string' ? [r.scope] : []);
        for (const pat of list) {
          if (sc === pat || sc.startsWith(pat + '.')) {
            if (!best || pat.length >= best.len) best = { len: pat.length, fg: r.settings.foreground };
          }
        }
      }
      if (best) return best.fg;
    }
    return null;
  };
  const plainFg = resolveScopeFg(plainScopes);
  const mathFg = resolveScopeFg(['string.other.math.tsm']);
  expect(plainFg).toBeTruthy();          // non-null: VS Code does NOT discard `tsmPlain` in Dark Modern!
  expect(mathFg).toBeTruthy();
  expect(plainFg.toLowerCase()).not.toBe(mathFg.toLowerCase());

  for (const raw of [engine.tokens(ML), await tsmTokens(root, ML)]) {
    const spans = semanticSpans(ML, raw);
    const has = (type, sub) => spans.some((sp) => sp.type === type && ML.slice(sp.s, sp.e) === sub);
    expect(has('type', '$a +\nb$')).toBe(true);
    expect(has(PLAIN_TYPE, 'foo')).toBe(true);
    expect(has('type', '$x$')).toBe(true);
    const embStart = ML.indexOf('const x = 1;');
    const embEnd = embStart + 'const x = 1;'.length;
    expect(spans.some((sp) => sp.s < embEnd && sp.e > embStart)).toBe(false);
  }
});
