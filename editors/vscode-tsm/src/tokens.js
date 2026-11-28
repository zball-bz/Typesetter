// Cold-start semantic tokens (plan P1-09): until the engine has loaded in the
// extension host (src/engine.js, the authority), the tree-sitter grammar
// (grammar/tree-sitter-tsm via runtime/assets/hl) colors the first paint.
// A capture's class and the priority contract are the runtime's hl-core
// (plan P3-22: one copy, shared with the worker, twinned natively); the
// class → token type table is generated from engine/schema/languages.json.
// Indices here are UTF-16 code units (tree-sitter node indices), which is
// exactly what VSCode wants.
const path = require('node:path');
const fs = require('node:fs');
const { pathToFileURL } = require('node:url');
const { TYPE_OF, LEGEND } = require('./hl.gen.js');

const PLAIN_TYPE = 'tsmPlain';
const SEMANTIC_LEGEND = Object.freeze([...LEGEND, PLAIN_TYPE]);

let loading = null;
function load(assetRoot) {
  return (loading ??= (async () => {
    const hl = path.join(assetRoot, 'runtime', 'assets', 'hl');
    const mod = await import(pathToFileURL(path.join(hl, 'web-tree-sitter.js')).href);
    await mod.Parser.init({
      locateFile: () => path.join(hl, 'web-tree-sitter.wasm'),
    });
    const lang = await mod.Language.load(path.join(hl, 'tree-sitter-tsm.wasm'));
    const query = new mod.Query(lang, fs.readFileSync(path.join(hl, 'tsm.scm'), 'utf8'));
    const core = await import(pathToFileURL(path.join(assetRoot, 'runtime', 'src', 'shared', 'hl-core.mjs')).href);
    return { mod, lang, query, core };
  })());
}

// → [{ s, e, tag }] non-overlapping, ascending, UTF-16 indices (retains `embedded` ranges)
async function tsmTokens(assetRoot, text) {
  const { mod, lang, query, core } = await load(assetRoot);
  const parser = new mod.Parser();
  parser.setLanguage(lang);
  const tree = parser.parse(text);
  const caps = [];
  for (const m of query.matches(tree.rootNode)) {
    for (const c of m.captures) {
      const tag = core.tagOf(c.name);
      const tagName = tag >= 0 ? core.TOKEN_TAGS[tag] : null;
      if (!tagName) continue;
      caps.push({ s: c.node.startIndex, e: c.node.endIndex, pat: m.patternIndex, tag: tagName });
    }
  }
  const out = core.resolveCaptures(caps).map(({ s, e, tag }) => ({ s, e, tag }));
  tree.delete();
  parser.delete();
  return out;
}

// Convert sorted non-overlapping raw tokens [{ s, e, tag }] into VS Code semantic spans [{ s, e, type }].
// Emits `tsmPlain` (mapped to `source.tsm` in package.json) on non-whitespace prose gaps outside `embedded`
// code blocks so stale single-line first-paint TextMate scopes (e.g. `$foo$` after a multiline math closer
// in `Here $a +\nb$foo$x$ end.`) are cleanly overridden back to plain prose while preserving embedded languages.
function semanticSpans(text, rawToks) {
  const out = [];
  const pushPlainGap = (from, to) => {
    let p = from;
    while (p < to) {
      let nl = text.indexOf('\n', p);
      if (nl < 0 || nl > to) nl = to;
      let a = p;
      let b = nl;
      while (a < b && (text[a] === ' ' || text[a] === '\t' || text[a] === '\r')) a++;
      while (b > a && (text[b - 1] === ' ' || text[b - 1] === '\t' || text[b - 1] === '\r')) b--;
      if (b > a) out.push({ s: a, e: b, type: PLAIN_TYPE });
      p = nl + 1;
    }
  };
  let cur = 0;
  for (const t of rawToks) {
    if (t.s > cur) pushPlainGap(cur, t.s);
    const type = t.tag === 'embedded' ? null : (TYPE_OF[t.tag] ?? null);
    if (type && t.e > t.s) out.push({ s: t.s, e: t.e, type });
    if (t.e > cur) cur = t.e;
  }
  if (cur < text.length) pushPlainGap(cur, text.length);
  return out;
}

module.exports = { tsmTokens, semanticSpans, LEGEND, SEMANTIC_LEGEND, TYPE_OF, PLAIN_TYPE };
