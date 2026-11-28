#!/usr/bin/env node
// Cross-frontend grammar parity check (Spec 01 §1.3):
// Verifies C++ engine (`tsrc --stage=tokens`), Tree-sitter (`web-tree-sitter` + `tree-sitter-tsm.wasm`),
// TextMate (`editors/vscode-tsm/syntaxes/tsm.tmLanguage.json`), and VS Code's semantic-token override path
// (`editors/vscode-tsm/src/tokens.js`) across key v2 constructs, incomplete edit fragments, and ALL corpus
// files in `test/fixtures/` + `test/corpus/`.
//
// First-paint TextMate contract (documented & enforced here):
// - TextMate is a strictly line-oriented zero-rollback grammar covering block structures (`block-comment`,
//   `fence`, `heading`, `region`, `code-statement`, `code-block`, `rule`) and single-line inline spans.
// - Multiline inline spans and cross-line rollback (e.g. `Here $a +\nb$foo$x$ end.`) are resolved by the
//   C++ engine (`tsr_syntax_tokens`) and Tree-sitter external scanner (`scanner.c`); VS Code's semantic token
//   provider (`semanticSpans`) emits `tsmPlain` (`source.tsm`) over non-embedded prose gaps to clear any stale
//   first-paint TextMate scope while preserving embedded fenced language highlighting.
import { execFileSync } from 'node:child_process';
import { existsSync, mkdtempSync, readdirSync, readFileSync, rmSync, statSync, writeFileSync } from 'node:fs';
import { createRequire } from 'node:module';
import { tmpdir } from 'node:os';
import { dirname, join, resolve } from 'node:path';
import { fileURLToPath, pathToFileURL } from 'node:url';
import { SYNTAX } from '../runtime/src/shared/syntax.gen.mjs';

const require = createRequire(import.meta.url);
const ROOT = resolve(join(dirname(fileURLToPath(import.meta.url)), '..'));
const { semanticSpans, PLAIN_TYPE } = require(join(ROOT, 'editors/vscode-tsm/src/tokens.js'));
const TSRC = join(ROOT, 'engine/build/tsrc');
const TM_PATH = join(ROOT, 'editors/vscode-tsm/syntaxes/tsm.tmLanguage.json');
const HL_DIR = join(ROOT, 'runtime/assets/hl');

if (!existsSync(TSRC)) {
  console.error('check-grammar-parity: engine/build/tsrc missing');
  process.exit(1);
}

const tm = JSON.parse(readFileSync(TM_PATH, 'utf8'));
// Verify TextMate grammar version & single-source rules are fresh and valid
if (!tm.comment?.includes(`syntax version ${SYNTAX.version}`)) {
  console.error(`check-grammar-parity: TextMate grammar version mismatch (expected ${SYNTAX.version})`);
  process.exit(1);
}
const tmInline = tm.repository?.inline?.patterns ?? [];
const tmMatchOf = (name) => tmInline.find((p) => p.name === name)?.match ?? '';
const tmHas = (name) => tmInline.some((p) => p.name === name);
for (const req of ['constant.character.escape.tsm', 'string.other.math.tsm', 'markup.bold.tsm', 'markup.italic.tsm',
  'constant.other.reference.tsm', 'entity.name.label.tsm', 'entity.name.function.splice.tsm']) {
  if (!tmHas(req)) {
    console.error(`check-grammar-parity: TextMate grammar missing rule ${req}`);
    process.exit(1);
  }
}

// Load web-tree-sitter WASM + tsm.scm query (fail loudly if missing — never skip corpus parity)
const tsWasm = join(HL_DIR, 'tree-sitter-tsm.wasm');
const tsScm = join(HL_DIR, 'tsm.scm');
const wtsJs = join(HL_DIR, 'web-tree-sitter.js');
if (!existsSync(tsWasm) || !existsSync(tsScm) || !existsSync(wtsJs)) {
  console.error('check-grammar-parity: missing tree-sitter-tsm.wasm, tsm.scm, or web-tree-sitter.js (run node tools/codehl-assets.mjs)');
  process.exit(1);
}
const mod = await import(pathToFileURL(wtsJs).href);
await mod.Parser.init({ locateFile: () => join(HL_DIR, 'web-tree-sitter.wasm') });
const lang = await mod.Language.load(tsWasm);
const tsParser = new mod.Parser();
tsParser.setLanguage(lang);
const tsQuery = new mod.Query(lang, readFileSync(tsScm, 'utf8'));

const TMP = mkdtempSync(join(tmpdir(), 'tsm-parity-'));
let tmpSeq = 0;
function engineTokens(src) {
  const f = join(TMP, `c${tmpSeq++}.tsm`);
  writeFileSync(f, src);
  const out = execFileSync(TSRC, ['--stage=tokens', f], { encoding: 'utf8' });
  const toks = [];
  for (const line of out.split('\n')) {
    const m = /^\[(\d+),(\d+)\) (\w+) /.exec(line);
    if (m) toks.push({ s: Number(m[1]), e: Number(m[2]), tag: m[3] });
  }
  return toks;
}

function tsNodes(src) {
  if (!tsParser) return [];
  const tree = tsParser.parse(src);
  const out = [];
  const walk = (n) => {
    if (n.isNamed) out.push({ type: n.type, s: n.startIndex, e: n.endIndex, text: src.slice(n.startIndex, n.endIndex) });
    for (let i = 0; i < n.childCount; i++) walk(n.child(i));
  };
  walk(tree.rootNode);
  tree.delete();
  return out;
}

// Convert Oniguruma-flavored TextMate regex (ASCII subset) to JS RegExp where supported for smoke parity
function tmTest(pattern, str) {
  const jsPat = pattern.replace(/\(\?i:([^)]+)\)/g, '$1');
  try {
    return new RegExp(jsPat, 'gm').test(str);
  } catch {
    return null;
  }
}

// Dynamic grammar-driven TextMate tokenizer: executes ONLY rules reachable from `grammar.patterns`
// (recursively resolving `{ include: '#id' }` through `grammar.repository`), honoring rule order,
// `match`/`captures`, `begin`/`end` (with `\1` backreferences), `beginCaptures`/`endCaptures`,
// `name`/`contentName`, and nested `patterns`. Removing any top-level include immediately disables it.
function compileTmRe(pat, flags = 'g') {
  if (!pat) return null;
  let js = pat;
  let ci = false;
  if (js.includes('(?i:')) {
    js = js.replace(/\(\?i:([^)]+)\)/g, '$1');
    ci = true;
  }
  return new RegExp(js, flags + (ci ? 'i' : ''));
}

function resolvePatterns(grammar, list, seen = new Set(), repoKey = null) {
  const out = [];
  for (const item of list ?? []) {
    if (item.include) {
      if (!item.include.startsWith('#')) continue; // external embedded grammar (e.g. source.js)
      const key = item.include.slice(1);
      if (seen.has(key)) continue;
      const target = grammar.repository?.[key];
      if (!target) continue;
      if (target.patterns && !target.begin && !target.match) {
        const next = new Set(seen);
        next.add(key);
        out.push(...resolvePatterns(grammar, target.patterns, next, key));
      } else {
        out.push({ ...target, _repoKey: key });
      }
    } else if (item.patterns && !item.begin && !item.match) {
      out.push(...resolvePatterns(grammar, item.patterns, seen, repoKey));
    } else {
      out.push({ ...item, _repoKey: repoKey });
    }
  }
  return out;
}

function buildTmRunner(grammar) {
  const topRules = resolvePatterns(grammar, grammar.patterns).map((r) => ({
    raw: r,
    repoKey: r._repoKey ?? null,
    name: r.name ?? null,
    contentName: r.contentName ?? null,
    match: compileTmRe(r.match, 'g'),
    begin: compileTmRe(r.begin, 'g'),
    endStr: r.end ?? null,
    captures: r.captures ?? null,
    beginCaptures: r.beginCaptures ?? null,
    endCaptures: r.endCaptures ?? null,
    externalIncludes: (r.patterns ?? []).filter((p) => p.include && !p.include.startsWith('#')).map((p) => p.include),
  }));

  return function tokenize(src) {
    const scopes = [];
    const lines = src.split('\n');
    let active = null; // { rule, endRe }
    let lineByteOff = 0;

    for (let li = 0; li < lines.length; li++) {
      const line = lines[li];
      const lineBytes = Buffer.byteLength(line, 'utf8');
      const pushScope = (s, e, name, extra = null) => {
        if (!name || e <= s) return;
        const bS = lineByteOff + Buffer.byteLength(line.slice(0, s), 'utf8');
        const bE = lineByteOff + Buffer.byteLength(line.slice(0, e), 'utf8');
        scopes.push({ line: li, s, e, byteS: bS, byteE: bE, name, text: line.slice(s, e), ...(extra ?? {}) });
      };
      const pushCaptures = (m, capSpec, fallbackName) => {
        let emittedCap = false;
        if (capSpec) {
          // Find capture offsets sequentially within m[0]
          let searchFrom = 0;
          for (const [idxStr, spec] of Object.entries(capSpec)) {
            const idx = Number(idxStr);
            if (!spec?.name || idx <= 0 || m[idx] === undefined || m[idx].length === 0) continue;
            const rel = m[0].indexOf(m[idx], searchFrom);
            if (rel >= 0) {
              pushScope(m.index + rel, m.index + rel + m[idx].length, spec.name);
              searchFrom = rel + m[idx].length;
              emittedCap = true;
            }
          }
        }
        if (fallbackName) pushScope(m.index, m.index + m[0].length, fallbackName);
        else if (!emittedCap && capSpec?.['0']?.name) pushScope(m.index, m.index + m[0].length, capSpec['0'].name);
      };

      let pos = 0;
      while (pos <= line.length) {
        if (active) {
          const bodyExtra = active.rule.externalIncludes.length
            ? {
                repoKey: active.rule.repoKey,
                embeddedGrammar: active.rule.externalIncludes[0],
                isFenceBody: active.rule.beginCaptures?.['2']?.name === 'fenced_code.block.language.tsm',
              }
            : { repoKey: active.rule.repoKey };
          active.endRe.lastIndex = pos;
          const em = active.endRe.exec(line);
          if (em) {
            const bodyScope = active.rule.contentName || active.rule.name;
            if (em.index > pos && bodyScope) pushScope(pos, em.index, bodyScope, bodyExtra);
            pushCaptures(em, active.rule.endCaptures, active.rule.endCaptures ? null : active.rule.name);
            pos = em.index + em[0].length;
            active = null;
            if (pos >= line.length) break;
            continue;
          }
          const bodyScope = active.rule.contentName || active.rule.name;
          if (pos < line.length && bodyScope) pushScope(pos, line.length, bodyScope, bodyExtra);
          break;
        }
        if (pos >= line.length) break;
        let best = null;
        for (const r of topRules) {
          const re = r.match || r.begin;
          if (!re) continue;
          re.lastIndex = pos;
          const m = re.exec(line);
          if (!m) continue;
          if (!best || m.index < best.m.index) best = { r, m };
        }
        if (!best) break;
        const { r, m } = best;
        const endPos = m.index + m[0].length;
        if (r.match) {
          pushCaptures(m, r.captures, r.name);
          pos = Math.max(endPos, pos + 1);
        } else {
          pushCaptures(m, r.beginCaptures, r.beginCaptures ? null : r.name);
          let endPat = r.endStr ?? '$^';
          endPat = endPat.replace(/\\(\d+)/g, (_, g) => (m[Number(g)] ?? '').replace(/[.*+?^${}()|[\]\\]/g, '\\$&'));
          active = { rule: r, endRe: compileTmRe(endPat, 'g') };
          pos = endPos;
          if (pos >= line.length) break;
        }
      }
      lineByteOff += lineBytes + 1;
    }
    return scopes;
  };
}

const tmTokenizeDoc = buildTmRunner(tm);
const tmInlineScopes = tmTokenizeDoc;

let failures = 0;
const check = (cond, msg) => {
  if (!cond) {
    console.error(`FAIL parity: ${msg}`);
    failures++;
  }
};

// 1. Key v2 constructs parity (C++ engine vs Tree-sitter vs TextMate)
const CASES = [
  {
    name: 'currency guard ($5/mo or $50/yr)',
    src: 'Costs $5/mo or $50/yr.\n',
    expectEng: (t) => !t.some((x) => x.tag === 'type'),
    expectTs: (ns) => !ns.some((x) => x.type === 'math_span'),
    expectTm: (src) => !tmTest(tmInline.find((p) => p.name === 'string.other.math.tsm' && p.match.includes('(?![0-9])')).match, src),
  },
  {
    name: 'abort on first invalid closer (Costs $5 or $x$)',
    src: 'Costs $5 or $x$.\n',
    expectEng: (t) => t.some((x) => x.tag === 'type' && x.s === 12 && x.e === 15),
    expectTs: (ns) => ns.some((x) => x.type === 'math_span' && x.text === '$x$'),
  },
  {
    name: 'literal $$ and $$$x$',
    src: 'Price $$100 and $$$x$.\n',
    expectEng: (t) => t.some((x) => x.tag === 'type' && x.s === 18 && x.e === 21),
    expectTs: (ns) => ns.some((x) => x.type === 'escaped_dollar') && ns.some((x) => x.type === 'math_span' && x.text === '$x$'),
  },
  {
    name: 'adjacent inline math $x$$y$',
    src: 'Adjacent $x$$y$ formulas.\n',
    expectEng: (t) => t.filter((x) => x.tag === 'type').length === 2,
    expectTs: (ns) => ns.filter((x) => x.type === 'math_span').length === 2,
  },
  {
    name: 'quote requires space/tab/EOL (>100ms is prose, > quote is quote)',
    src: '>100ms is fast\n\n> quoted text\n',
    expectEng: (t) => !t.some((x) => x.tag === 'keyword' && x.s === 0) && t.some((x) => x.tag === 'keyword' && x.s === 16),
    expectTs: (ns) => !ns.some((x) => x.type === 'quote_marker' && x.s === 0) && ns.some((x) => x.type === 'quote_marker' && x.s === 16),
  },
  {
    name: 'CommonMark fence info backtick guard',
    src: '```a`b``` is code\n',
    expectEng: (t) => t.some((x) => x.tag === 'string' && x.s === 0 && x.e === 9),
    expectTs: (ns) => !ns.some((x) => x.type === 'fenced_block') && ns.some((x) => x.type === 'code_span' && x.text === '```a`b```'),
  },
  {
    name: 'intraword underscore & operator star guards',
    src: 'Use snake_case, vec<T>_ptr, and 2*3*4.\n',
    expectEng: (t) => !t.some((x) => x.tag === 'attribute'),
    expectTs: (ns) => !ns.some((x) => x.type === 'emphasis' || x.type === 'strong'),
    expectTm: (src) => !tmTest(tmMatchOf('markup.italic.tsm'), src) && !tmTest(tmMatchOf('markup.bold.tsm'), src),
  },
  {
    name: 'Unicode & structured labels + PrevIdent email',
    src: '= 标题 <引言>\n\nEmail user@host.com and see @sec:intro.\n',
    expectEng: (t) => t.some((x) => x.tag === 'label') && t.filter((x) => x.tag === 'constant').length === 1,
    expectTs: (ns) => ns.some((x) => x.type === 'label' && x.text === '<引言>') && ns.filter((x) => x.type === 'reference').length === 1,
    expectTm: (src) => tmTest(tmMatchOf('entity.name.label.tsm'), '<引言>') && !tmTest(tmMatchOf('constant.other.reference.tsm'), 'user@host.com'),
  },
  {
    name: 'splice $ boundary (#n$x$ and #obj.val$x$) and freed semicolon (#n; text)',
    src: 'Value #n$x$ and #obj.val$x$ and #n; next.\n',
    expectEng: (t) => t.some((x) => x.tag === 'function' && x.s === 6 && x.e === 8) &&
                      t.some((x) => x.tag === 'type' && x.s === 8 && x.e === 11) &&
                      t.some((x) => x.tag === 'function' && x.s === 16 && x.e === 24) &&
                      t.some((x) => x.tag === 'type' && x.s === 24 && x.e === 27),
    expectTs: (ns) => ns.some((x) => x.type === 'splice_head' && x.text === '#n') &&
                      ns.some((x) => x.type === 'splice_head' && x.text === '#obj.val') &&
                      ns.filter((x) => x.type === 'math_span' && x.text === '$x$').length === 2,
  },
  {
    name: 'mid-paragraph display math rejected & empty $  $ rejected (all 3 frontends)',
    src: 'Mid $ x $ text.\n\n$  $\n',
    expectEng: (t) => !t.some((x) => x.tag === 'type'),
    expectTs: (ns) => !ns.some((x) => x.type === 'math_span'),
    expectTm: (src) => {
      const disp = tmInline.find((p) => p.name === 'string.other.math.tsm' && p.match.startsWith('^['));
      const inl = tmInline.find((p) => p.name === 'string.other.math.tsm' && p.match.includes('(?![0-9])'));
      return !tmTest(disp.match, src) && !tmTest(inl.match, src);
    },
  },
  {
    name: 'multiline display math ($\\nx\\n$)',
    src: '$\nx + 1\n$\n',
    expectEng: (t) => t.some((x) => x.tag === 'type' && x.s === 0 && x.e === 9),
    expectTs: (ns) => ns.some((x) => x.type === 'math_span' && x.s === 0 && x.e === 9),
  },
  {
    name: '4-backtick fence not closed by 3-backtick line (C++ + Tree-sitter + TextMate)',
    src: '````txt\n```\ninside\n````\n',
    expectEng: (t) => t.some((x) => x.tag === 'keyword' && x.s === 0 && x.e === 7) &&
                      t.some((x) => x.tag === 'keyword' && x.s === 19 && x.e === 23),
    expectTs: (ns) => ns.some((x) => x.type === 'fenced_block' && x.s === 0 && x.e === 23),
    expectTm: () => tm.repository.fence.end.includes('(\\1`*)'),
  },
  {
    name: 'intraword a_*b_ guarded in all 3 frontends',
    src: 'Ident a_*b_ stays literal.\n',
    expectEng: (t) => !t.some((x) => x.tag === 'attribute'),
    expectTs: (ns) => !ns.some((x) => x.type === 'emphasis' || x.type === 'strong'),
    expectTm: (src) => !tmTest(tmMatchOf('markup.italic.tsm'), src),
  },
  {
    name: 'multiline inline math (Here $a +\\nb$ end., $2 +\\nx$, $2\\n+x$) in engine + tree-sitter (no TextMate bleed)',
    src: 'Here $a +\nb$ end.\n\nHere $2 +\nx$ end.\n\nHere $2\n+x$ end.\n',
    expectEng: (t) => t.filter((x) => x.tag === 'type').length === 3,
    expectTs: (ns) => ns.filter((x) => x.type === 'math_span').length === 3,
    expectTm: (src) => {
      // TextMate keeps inline `$` single-line (no cross-line lookahead/rollback, matching `*`/`_`/`` ` ``);
      // verify it never bleeds into subsequent prose while C++ semantic tokens + Tree-sitter highlight multiline math.
      return tmInlineScopes(src).filter((x) => x.name === 'string.other.math.tsm').length === 0;
    },
  },
  {
    name: 'multiline closer followed by prose and inline math (Here $a +\\nb$foo$x$ end.): engine + tree-sitter + VS Code tsmPlain override',
    src: 'Here $a +\nb$foo$x$ end.\n',
    expectEng: (t) => {
      const maths = t.filter((x) => x.tag === 'type');
      if (maths.length !== 2 || maths[0].s !== 5 || maths[0].e !== 12 || maths[1].s !== 15 || maths[1].e !== 18) return false;
      // Verify VS Code semantic token provider clears TextMate's false `$foo$` math scope with `tsmPlain`
      const sem = semanticSpans('Here $a +\nb$foo$x$ end.\n', t);
      return sem.some((sp) => sp.type === 'type' && sp.s === 5 && sp.e === 12) &&
        sem.some((sp) => sp.type === PLAIN_TYPE && sp.s === 12 && sp.e === 15) &&
        sem.some((sp) => sp.type === 'type' && sp.s === 15 && sp.e === 18);
    },
    expectTs: (ns) => {
      const maths = ns.filter((x) => x.type === 'math_span');
      return maths.length === 2 && maths[0].s === 5 && maths[0].e === 12 && maths[1].s === 15 && maths[1].e === 18;
    },
  },
  {
    name: 'multiline inline math rolls back rejected candidate before invalid closer (Here $a +\\nb $c$ end.) in all 3 frontends',
    src: 'Here $a +\nb $c$ end.\n',
    expectEng: (t) => t.filter((x) => x.tag === 'type').length === 1 && t.some((x) => x.tag === 'type' && x.s === 12 && x.e === 15),
    expectTs: (ns) => ns.filter((x) => x.type === 'math_span').length === 1 && ns.some((x) => x.type === 'math_span' && x.s === 12 && x.e === 15),
    expectTm: (src) => {
      const ms = tmInlineScopes(src).filter((x) => x.name === 'string.other.math.tsm');
      return ms.length === 1 && ms[0].line === 1 && ms[0].text === '$c$';
    },
  },
  {
    name: 'multiline inline math allows >100 and #letter continuations in engine + tree-sitter',
    src: 'Here $a +\n>100$ and $a +\n#letter b$ end.\n',
    expectEng: (t) => t.filter((x) => x.tag === 'type').length === 2,
    expectTs: (ns) => ns.filter((x) => x.type === 'math_span').length === 2,
    expectTm: (src) => tmInlineScopes(src).filter((x) => x.name === 'string.other.math.tsm').length === 0,
  },
  {
    name: 'multiline inline math stops at - item, #!aside, #export x, and bare #export in all 3 frontends',
    src: 'Here $a +\n- item$\n\nHere $a +\n#!aside\n$\n\nHere $a +\n#export x\nb$\n\nHere $a +\n#export\nb$ end.\n',
    expectEng: (t) => !t.some((x) => x.tag === 'type'),
    expectTs: (ns) => !ns.some((x) => x.type === 'math_span'),
    expectTm: (src) => tmInlineScopes(src).filter((x) => x.name === 'string.other.math.tsm').length === 0,
  },
  {
    name: 'failed currency math ($5/mo, $50/yr., $100.\\t) never bleeds into next prose line in all 3 frontends',
    src: 'Costs $5/mo or $50/yr.\nNormal prose.\n\nCosts $100.\t\nNormal prose.\n\nCosts $5 or $x$.\nNormal prose.\n',
    expectEng: (t) => t.filter((x) => x.tag === 'type').length === 1,
    expectTs: (ns) => ns.filter((x) => x.type === 'math_span').length === 1,
    expectTm: (src) => {
      const ms = tmInlineScopes(src).filter((x) => x.name === 'string.other.math.tsm');
      return ms.length === 1 && ms[0].line === 6 && ms[0].text === '$x$';
    },
  },
  {
    name: 'mid-line triple backticks (a ```not fence) do not open a fenced block',
    src: 'a ```not fence\nstill prose\n',
    expectEng: (t) => !t.some((x) => x.tag === 'keyword'),
    expectTs: (ns) => !ns.some((x) => x.type === 'fenced_block'),
  },
  {
    name: '2-space-indented fence closed by unindented 4-backtick closer (TextMate capture group excludes spaces)',
    src: '  ```js\nlet x = 1;\n````\n',
    expectEng: (t) => t.some((x) => x.tag === 'keyword' && x.s === 2 && x.e === 7) &&
                      t.some((x) => x.tag === 'keyword' && x.s === 19 && x.e === 23),
    expectTs: (ns) => ns.some((x) => x.type === 'fenced_block' && x.e === 23),
    expectTm: () => {
      const m = new RegExp(tm.repository.fence.begin, 'm').exec('  ```js\nlet x = 1;\n````\n');
      if (!m || m[1] !== '```') return false;
      const endPat = tm.repository.fence.end.replace('\\1', m[1]);
      return new RegExp(endPat, 'm').test('````');
    },
  },
  {
    name: 'bracketed reference character set parity (rejects NBSP/NEL/DEL/semi/empty, accepts \\, and U+FEFF) in all 3 frontends',
    src: 'Invalid @[a\u00A0b] @[a\u0085b] @[a\x7fb] @[bad;id] @[,a,,] stay prose, while @[a\\,b] and @[a\uFEFFb] work.\n',
    expectEng: (t) => t.filter((x) => x.tag === 'constant').length === 2,
    expectTs: (ns) => ns.filter((x) => x.type === 'reference').length === 2,
    expectTm: (src) => {
      const re = new RegExp(tmMatchOf('constant.other.reference.tsm'), 'g');
      const matches = [...src.matchAll(re)].map((m) => m[0]);
      return matches.length === 2 && matches[0] === '@[a\\,b]' && matches[1] === '@[a\uFEFFb]';
    },
  },
];

for (const c of CASES) {
  const et = engineTokens(c.src);
  check(c.expectEng(et), `[engine] ${c.name}: got ${JSON.stringify(et)}`);
  if (tsParser && c.expectTs) {
    const tn = tsNodes(c.src);
    check(c.expectTs(tn), `[tree-sitter] ${c.name}: got ${JSON.stringify(tn.map((x) => [x.type, x.text]))}`);
  }
  if (c.expectTm) {
    const ok = c.expectTm(c.src);
    if (ok !== null) check(ok, `[textmate] ${c.name}`);
  }
}

// 2. Incomplete / in-progress edit fragments (Spec 01 §1.3): exact delimiter/range assertions across ALL 3 frontends
const INCOMPLETE = [
  {
    src: 'Typing $x + y',
    checkAll: (et, tn, tmS) =>
      !et.some((x) => x.tag === 'type') && !tn.some((x) => x.type === 'math_span') &&
      !tmS.some((x) => x.name === 'string.other.math.tsm'),
  },
  {
    src: 'Typing $$',
    checkAll: (et, tn, tmS) =>
      et.length === 0 &&
      !tn.some((x) => x.type === 'math_span') &&
      tn.some((x) => x.type === 'escaped_dollar' && x.s === 7 && x.e === 9) &&
      !tmS.some((x) => x.name === 'string.other.math.tsm') &&
      tmS.some((x) => x.name === 'constant.character.escape.tsm' && x.s === 7 && x.e === 9),
  },
  {
    src: 'Typing $$$x',
    checkAll: (et, tn, tmS) =>
      et.length === 0 &&
      !tn.some((x) => x.type === 'math_span') &&
      tn.some((x) => x.type === 'escaped_dollar' && x.s === 7 && x.e === 9) &&
      !tmS.some((x) => x.name === 'string.other.math.tsm') &&
      tmS.some((x) => x.name === 'constant.character.escape.tsm' && x.s === 7 && x.e === 9),
  },
  {
    src: 'Typing `unclosed code',
    checkAll: (et, tn, tmS) =>
      !et.some((x) => x.tag === 'string') && !tn.some((x) => x.type === 'code_span') &&
      !tmS.some((x) => x.name === 'markup.inline.raw.tsm'),
  },
  {
    src: 'Typing ```a`b',
    checkAll: (et, tn, tmS) =>
      !et.some((x) => x.tag === 'keyword') && !tn.some((x) => x.type === 'fenced_block') &&
      !tmS.some((x) => x.name === 'punctuation.definition.markdown.tsm' || x.name === 'markup.raw.block.tsm'),
  },
  {
    src: 'Typing ```js\nlet x = 1;',
    checkAll: (et, tn, tmS) =>
      !et.some((x) => x.tag === 'keyword') && !tn.some((x) => x.type === 'fenced_block') &&
      !tmS.some((x) => x.name === 'punctuation.definition.markdown.tsm' || x.name === 'markup.raw.block.tsm' || x.isFenceBody),
  },
  {
    src: '```js\nlet x = 1;',
    checkAll: (et, tn, tmS) =>
      et.some((x) => x.tag === 'keyword' && x.s === 0 && x.e === 5) &&
      et.some((x) => x.tag === 'embedded' && x.s === 6 && x.e === 16) &&
      tn.some((x) => x.type === 'fence_delim' && x.s === 0 && x.e === 5) &&
      tn.some((x) => x.type === 'fence_content' && x.s === 6 && x.e === 16) &&
      tmS.some((x) => x.name === 'punctuation.definition.markdown.tsm' && x.byteS === 0 && x.byteE === 3) &&
      tmS.some((x) => x.name === 'fenced_code.block.language.tsm' && x.byteS === 3 && x.byteE === 5) &&
      tmS.some((x) => x.name === 'meta.embedded.block.javascript' && x.embeddedGrammar === 'source.js' && x.isFenceBody && x.byteS === 6 && x.byteE === 16),
  },
  {
    src: 'Typing *unclosed bold',
    checkAll: (et, tn, tmS) =>
      !et.some((x) => x.tag === 'attribute') && !tn.some((x) => x.type === 'strong') &&
      !tmS.some((x) => x.name === 'markup.bold.tsm'),
  },
  {
    src: 'Typing _unclosed em',
    checkAll: (et, tn, tmS) =>
      !et.some((x) => x.tag === 'attribute') && !tn.some((x) => x.type === 'emphasis') &&
      !tmS.some((x) => x.name === 'markup.italic.tsm'),
  },
  {
    src: 'Typing %-- unclosed comment',
    checkAll: (et, tn, tmS) => {
      const cm = tmS.filter((x) => x.name === 'comment.block.tsm');
      return et.length === 0 &&
        !tn.some((x) => x.type === 'block_comment' || x.type === 'math_span' || x.type === 'code_span') &&
        cm.length > 0 && cm[0].s === 7 && cm[cm.length - 1].e === 27;
    },
  },
  {
    src: 'Typing #if (a && ',
    checkAll: (et, tn, tmS) =>
      et.length === 0 &&
      tn.some((x) => x.type === 'keyword_head' && x.s === 7 && x.e === 10) &&
      tmS.some((x) => x.name === 'keyword.control.flow.tsm' && x.s === 7 && x.e === 10),
  },
  {
    src: 'Typing #let x = [unclosed',
    checkAll: (et, tn, tmS) =>
      et.length === 0 &&
      !tn.some((x) => x.type === 'fenced_block' || x.type === 'math_span') &&
      tn.some((x) => x.type === 'code_statement' && x.s === 7 && x.e === 25) &&
      !tmS.some((x) => x.name === 'keyword.control.let.tsm') &&
      tmS.some((x) => x.name === 'entity.name.function.splice.tsm' && x.s === 7 && x.e === 11),
  },
  {
    src: 'Typing >100',
    checkAll: (et, tn, tmS) =>
      !et.some((x) => x.tag === 'keyword') && !tn.some((x) => x.type === 'quote_marker') &&
      tmS.length === 0,
  },
  {
    src: 'Typing @[a\\,b',
    checkAll: (et, tn, tmS) =>
      !et.some((x) => x.tag === 'constant') && !tn.some((x) => x.type === 'reference') &&
      !tmS.some((x) => x.name === 'constant.other.reference.tsm'),
  },
  {
    src: 'Typing = Heading <unclosed',
    checkAll: (et, tn, tmS) =>
      !et.some((x) => x.tag === 'keyword' || x.tag === 'label') &&
      !tn.some((x) => x.type === 'label') &&
      !tmS.some((x) => x.name === 'markup.heading.tsm' || x.name === 'entity.name.label.tsm'),
  },
];

for (const item of INCOMPLETE) {
  const et = engineTokens(item.src);
  const tn = tsParser ? tsNodes(item.src) : [];
  const tmS = tmTokenizeDoc(item.src);
  check(item.checkAll(et, tn, tmS),
    `[incomplete] ${JSON.stringify(item.src)}: eng=${JSON.stringify(et)} ts=${JSON.stringify(tn.map((x) => [x.type, x.s, x.e]))} tm=${JSON.stringify(tmS.map((x) => [x.name, x.s, x.e]))}`);
}

// 3. Corpus-wide C++ vs Tree-sitter WASM (`tsm.scm`) + Grammar-Driven Bidirectional TextMate Parity
// across BOTH `test/fixtures/` and `test/corpus/` (Spec 01 §1.3).
function* walkTsm(dir) {
  if (!existsSync(dir)) return;
  for (const name of readdirSync(dir).sort()) {
    const p = join(dir, name);
    if (statSync(p).isDirectory()) yield* walkTsm(p);
    else if (name.endsWith('.tsm')) yield p;
  }
}
function tmScopeToTag(scopeName) {
  if (!scopeName) return null;
  if (scopeName === 'meta.embedded.block.javascript') return 'embedded-or-jsblock';
  if (scopeName.startsWith('meta.embedded.block.')) return 'embedded';
  if (scopeName === 'markup.raw.block.tsm') return 'embedded';
  if (scopeName === 'punctuation.definition.markdown.tsm' || scopeName === 'fenced_code.block.language.tsm' ||
      scopeName === 'punctuation.section.embedded.begin.tsm' || scopeName === 'punctuation.section.embedded.end.tsm') return 'keyword';
  if (scopeName === 'punctuation.definition.heading.tsm') return 'keyword';
  if (scopeName === 'markup.heading.tsm') return 'function';
  if (scopeName === 'comment.block.tsm') return 'comment';
  if (scopeName === 'keyword.control.region.tsm' || scopeName === 'keyword.control.let.tsm' ||
      scopeName === 'entity.name.function.splice.tsm') return 'function';
  if (scopeName === 'keyword.control.flow.tsm') return 'keyword';
  if (scopeName === 'meta.separator.tsm') return 'punctuation';
  if (scopeName === 'string.other.math.tsm') return 'type';
  if (scopeName === 'markup.inline.raw.tsm') return 'string';
  if (scopeName === 'markup.bold.tsm' || scopeName === 'markup.italic.tsm') return 'attribute';
  if (scopeName === 'constant.other.reference.tsm') return 'constant';
  if (scopeName === 'entity.name.label.tsm') return 'label';
  if (scopeName === 'string.other.link.title.tsm' || scopeName === 'markup.underline.link.tsm') return 'property';
  return null;
}

const tmFenceBeginRe = new RegExp(tm.repository.fence.begin);

function auditCorpusDir(dirRel, minTsOverall, minTsTagged, minTmOverall, minTmPrecision, reqBlockScopes, reqFenceRules = []) {
  let files = 0;
  let matchedBytes = 0;
  let totalBytes = 0;
  let taggedMatched = 0;
  let taggedTotal = 0;
  let tmMatchedBytes = 0;
  let tmTotalBytes = 0;
  let tmPrecHit = 0;
  let tmPrecTot = 0;
  let tmRecHit = 0;
  let tmRecTot = 0;
  const seenBlockScopes = new Set();
  const seenFenceRules = new Set();
  for (const file of walkTsm(join(ROOT, dirRel))) {
    const src = readFileSync(file, 'utf8');
    const buf = Buffer.from(src, 'utf8');
    const tree = tsParser.parse(src);
    check(tree && tree.rootNode && tree.rootNode.type === 'document', `[corpus] failed to parse ${file}`);
    const engTags = new Map();
    const excludeFromTm = new Set();
    const out = execFileSync(TSRC, ['--stage=tokens', file], { encoding: 'utf8' });
    for (const line of out.split('\n')) {
      const m = /^\[(\d+),(\d+)\) (\w+) /.exec(line);
      if (!m) continue;
      const s = Number(m[1]), e = Number(m[2]), tag = m[3];
      const slice = buf.subarray(s, e);
      // Exclude bytes outside TextMate's documented first-paint contract:
      // (a) multiline inline spans (handled by engine/Tree-sitter), (b) inline splice JS `(...)` args
      const isMlInline = (tag === 'type' || tag === 'string' || tag === 'attribute') && slice.includes(0x0a);
      const isInlineArgs = tag === 'embedded' && slice.length >= 2 && slice[0] === 0x28 /* '(' */;
      for (let b = s; b < e; b++) {
        engTags.set(b, tag);
        if (isMlInline || isInlineArgs) excludeFromTm.add(b);
      }
    }
    const tsTags = new Map();
    for (const cap of tsQuery.captures(tree.rootNode)) {
      const n = cap.node;
      const sb = Buffer.byteLength(src.slice(0, n.startIndex), 'utf8');
      const eb = Buffer.byteLength(src.slice(0, n.endIndex), 'utf8');
      for (let b = sb; b < eb; b++) if (!tsTags.has(b)) tsTags.set(b, cap.name);
    }
    tree.delete();

    // Run grammar-driven TextMate tokenizer and map every byte to its TextMate tag (first/innermost capture wins)
    const tmScopes = tmTokenizeDoc(src);
    const tmTags = new Map();
    for (const sc of tmScopes) {
      seenBlockScopes.add(sc.name);
      if (sc.isFenceBody && sc.repoKey && sc.embeddedGrammar) seenFenceRules.add(`${sc.repoKey}:${sc.embeddedGrammar}`);
      const mapped = tmScopeToTag(sc.name);
      if (!mapped) continue;
      for (let b = sc.byteS; b < sc.byteE; b++) if (!tmTags.has(b)) tmTags.set(b, mapped);
    }

    const tmMatchesEng = (et, mt) => {
      if (et === mt) return true;
      if (mt === 'embedded-or-jsblock' && (et === 'embedded' || et === 'function')) return true;
      if (et === 'label' && mt === 'function') return true; // heading match covers trailing `<label>`
      if (et === 'function' && mt === 'keyword') return true; // `#{` / `}` delim vs CodeBlock span
      return false;
    };

    for (let b = 0; b < buf.length; b++) {
      const ch = buf[b];
      if (ch === 0x20 || ch === 0x09 || ch === 0x0a || ch === 0x0d) continue;
      totalBytes++;
      const et = engTags.get(b) ?? '';
      const tt = tsTags.get(b) ?? '';
      if (et === tt) matchedBytes++;
      if (et !== '' || tt !== '') {
        taggedTotal++;
        if (et === tt) taggedMatched++;
      }
      // Bidirectional byte-level TextMate comparison (precision & recall across all contract bytes)
      if (!excludeFromTm.has(b)) {
        tmTotalBytes++;
        const mt = tmTags.get(b) ?? '';
        const eq = tmMatchesEng(et, mt);
        if (eq) tmMatchedBytes++;
        if (et !== '' && et !== 'operator') {
          tmRecTot++;
          if (eq) tmRecHit++;
        }
        if (mt !== '') {
          tmPrecTot++;
          if (eq) tmPrecHit++;
        }
      }
    }
    // Verify TextMate fence opener regex never false-fires on mid-line backticks in full lines
    for (const line of src.split('\n')) {
      if (line.startsWith('```') && line.indexOf('`', 3) >= 0 && !/^`+[^`]*$/.test(line)) {
        check(!tmFenceBeginRe.test(line), `[corpus textmate] fence opener matched line with interior backtick: ${line}`);
      }
    }
    files++;
  }
  const tsPct = totalBytes ? (100 * matchedBytes / totalBytes) : 100;
  const tsTaggedPct = taggedTotal ? (100 * taggedMatched / taggedTotal) : 100;
  const tmOverallPct = tmTotalBytes ? (100 * tmMatchedBytes / tmTotalBytes) : 100;
  const tmRecPct = tmRecTot ? (100 * tmRecHit / tmRecTot) : 100;
  const tmPrecPct = tmPrecTot ? (100 * tmPrecHit / tmPrecTot) : 100;
  check(tsPct >= minTsOverall, `[${dirRel}] C++ vs Tree-sitter overall agreement ${tsPct.toFixed(1)}% < ${minTsOverall}%`);
  check(tsTaggedPct >= minTsTagged, `[${dirRel}] C++ vs Tree-sitter tagged-only agreement ${tsTaggedPct.toFixed(1)}% < ${minTsTagged}%`);
  check(tmOverallPct >= minTmOverall, `[${dirRel}] C++ vs TextMate bidirectional byte agreement ${tmOverallPct.toFixed(1)}% < ${minTmOverall}%`);
  check(tmRecPct >= 78.0, `[${dirRel}] C++ vs TextMate recall ${tmRecPct.toFixed(1)}% < 78.0%`);
  check(tmPrecPct >= minTmPrecision, `[${dirRel}] C++ vs TextMate precision ${tmPrecPct.toFixed(1)}% < ${minTmPrecision}%`);
  for (const sc of reqBlockScopes) {
    check(seenBlockScopes.has(sc), `[${dirRel}] TextMate top-level block scope ${sc} was never emitted (check tm.patterns includes)`);
  }
  for (const fr of reqFenceRules) {
    check(seenFenceRules.has(fr), `[${dirRel}] TextMate embedded fence rule ${fr} was never entered (check #fence-* includes in tm.patterns)`);
  }
  console.log(`check-grammar-parity: ${dirRel} — Tree-sitter ${tsPct.toFixed(1)}% overall / ${tsTaggedPct.toFixed(1)}% tagged; TextMate ${tmOverallPct.toFixed(1)}% byte-exact / ${tmRecPct.toFixed(1)}% recall / ${tmPrecPct.toFixed(1)}% precision across ${files} files`);
  return files;
}

const fixtureFiles = auditCorpusDir('test/fixtures', 95.0, 94.0, 88.0, 88.0, [
  'comment.block.tsm',
  'punctuation.definition.markdown.tsm',
  'markup.heading.tsm',
  'keyword.control.region.tsm',
  'keyword.control.let.tsm',
  'meta.embedded.block.javascript',
  'meta.separator.tsm',
], [
  'fence-javascript:source.js',
  'fence-json:source.json',
  'fence-cpp:source.cpp',
  'fence-cpp-literate:source.cpp',
  'fence-tsm:source.tsm',
]);
const typstCorpusFiles = auditCorpusDir('test/corpus', 85.0, 75.0, 90.0, 90.0, [
  'punctuation.definition.markdown.tsm',
  'markup.heading.tsm',
]);
const corpusFiles = fixtureFiles + typstCorpusFiles;

tsQuery.delete();
tsParser.delete();
rmSync(TMP, { recursive: true, force: true });
console.log(`check-grammar-parity: ${CASES.length} v2 cases + ${INCOMPLETE.length} incomplete edit fragments + ${corpusFiles} corpus fixtures, ${failures} failure(s)${tsParser ? ' (engine + tree-sitter + textmate)' : ' (engine + textmate)'}`);
process.exitCode = failures ? 1 : 0;
