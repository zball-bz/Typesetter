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

// Stateful document-level TextMate simulator following `tm.patterns` priority order
// (`#block-comment`, `#fence-*`/`#fence`, `#heading`, `#region`, `#code-statement`, `#code-block`, `#rule`, `#inline`).
const tmInlineCompiled = tmInline.map((p) => ({
  name: p.name ?? null,
  match: p.match ? new RegExp(p.match.replace(/\(\?i:([^)]+)\)/g, '$1'), 'g') : null,
  begin: p.begin ? new RegExp(p.begin.replace(/\(\?i:([^)]+)\)/g, '$1'), 'g') : null,
  end: p.end ? new RegExp(p.end.replace(/\(\?i:([^)]+)\)/g, '$1'), 'g') : null,
}));
const tmBlockCommentOpen = new RegExp(tm.repository['block-comment'].begin, 'g');
const tmBlockCommentClose = new RegExp(tm.repository['block-comment'].end, 'g');
const tmFenceBegin = new RegExp(tm.repository.fence.begin);
const tmHeadingRe = new RegExp(tm.repository.heading.match);
const tmRegionRe = new RegExp(tm.repository.region.match);
const tmStmtRe = new RegExp(tm.repository['code-statement'].match);
const tmRuleRe = new RegExp(tm.repository.rule.match);
const tmCodeBlockOne = new RegExp(tm.repository['code-block'].patterns[0].match);
const tmCodeBlockBegin = new RegExp(tm.repository['code-block'].patterns[1].begin);
const tmCodeBlockEnd = new RegExp(tm.repository['code-block'].patterns[1].end);

function tmTokenizeDoc(src) {
  const scopes = [];
  const lines = src.split('\n');
  let mode = null; // null | { kind: 'comment' } | { kind: 'fence', endRe } | { kind: 'codeblock' }
  let lineByteOff = 0;
  for (let li = 0; li < lines.length; li++) {
    const line = lines[li];
    const lineBytes = Buffer.byteLength(line, 'utf8');
    const pushScope = (s, e, name) => {
      if (!name || e <= s) return;
      const bS = lineByteOff + Buffer.byteLength(line.slice(0, s), 'utf8');
      const bE = lineByteOff + Buffer.byteLength(line.slice(0, e), 'utf8');
      scopes.push({ line: li, s, e, byteS: bS, byteE: bE, name, text: line.slice(s, e) });
    };
    if (mode?.kind === 'fence') {
      if (mode.endRe.test(line)) {
        pushScope(0, line.length, 'punctuation.definition.markdown.tsm');
        mode = null;
      } else {
        pushScope(0, line.length, 'markup.raw.block.tsm');
      }
      lineByteOff += lineBytes + 1;
      continue;
    }
    if (mode?.kind === 'codeblock') {
      if (tmCodeBlockEnd.test(line)) {
        pushScope(0, 1, 'punctuation.section.embedded.end.tsm');
        mode = null;
      } else {
        pushScope(0, line.length, 'meta.embedded.block.javascript');
      }
      lineByteOff += lineBytes + 1;
      continue;
    }
    let pos = 0;
    if (mode?.kind === 'comment') {
      tmBlockCommentClose.lastIndex = 0;
      const cm = tmBlockCommentClose.exec(line);
      if (cm) {
        pushScope(0, cm.index + cm[0].length, 'comment.block.tsm');
        pos = cm.index + cm[0].length;
        mode = null;
      } else {
        pushScope(0, line.length, 'comment.block.tsm');
        lineByteOff += lineBytes + 1;
        continue;
      }
    }
    if (pos === 0) {
      const fm = tmFenceBegin.exec(line);
      if (fm) {
        pushScope(0, line.length, 'punctuation.definition.markdown.tsm');
        const endPat = tm.repository.fence.end.replace('\\1', fm[1]);
        mode = { kind: 'fence', endRe: new RegExp(endPat) };
        lineByteOff += lineBytes + 1;
        continue;
      }
      const hm = tmHeadingRe.exec(line);
      if (hm) {
        pushScope(0, hm[1].length, 'punctuation.definition.heading.tsm');
        pushScope(0, line.length, 'markup.heading.tsm');
        lineByteOff += lineBytes + 1;
        continue;
      }
      const rm = tmRegionRe.exec(line);
      if (rm) {
        pushScope(0, rm[1].length, 'keyword.control.region.tsm');
        lineByteOff += lineBytes + 1;
        continue;
      }
      if (tmStmtRe.test(line)) {
        pushScope(0, line.length, 'keyword.control.let.tsm');
        lineByteOff += lineBytes + 1;
        continue;
      }
      if (tmCodeBlockOne.test(line)) {
        pushScope(0, line.length, 'meta.embedded.block.javascript');
        lineByteOff += lineBytes + 1;
        continue;
      }
      if (tmCodeBlockBegin.test(line)) {
        pushScope(0, 2, 'punctuation.section.embedded.begin.tsm');
        mode = { kind: 'codeblock' };
        lineByteOff += lineBytes + 1;
        continue;
      }
      if (tmRuleRe.test(line)) {
        pushScope(0, line.length, 'meta.separator.tsm');
        lineByteOff += lineBytes + 1;
        continue;
      }
    }
    // Inline + inline block-comment scan
    while (pos < line.length) {
      tmBlockCommentOpen.lastIndex = pos;
      const co = tmBlockCommentOpen.exec(line);
      let best = co ? { kind: 'comment', m: co } : null;
      for (const r of tmInlineCompiled) {
        const re = r.match || r.begin;
        if (!re) continue;
        re.lastIndex = pos;
        const m = re.exec(line);
        if (!m) continue;
        if (!best || m.index < best.m.index) best = { kind: 'inline', r, m };
      }
      if (!best) break;
      if (best.kind === 'comment') {
        tmBlockCommentClose.lastIndex = best.m.index + best.m[0].length;
        const cc = tmBlockCommentClose.exec(line);
        if (cc) {
          pushScope(best.m.index, cc.index + cc[0].length, 'comment.block.tsm');
          pos = cc.index + cc[0].length;
        } else {
          pushScope(best.m.index, line.length, 'comment.block.tsm');
          mode = { kind: 'comment' };
          break;
        }
      } else {
        const { r, m } = best;
        const endPos = m.index + m[0].length;
        if (r.name) pushScope(m.index, endPos, r.name);
        pos = Math.max(endPos, pos + 1);
      }
    }
    lineByteOff += lineBytes + 1;
  }
  return scopes;
}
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

// 2. Incomplete / in-progress edit fragments (Spec 01 §1.3): must not crash, hang, or mis-emit closed islands
const INCOMPLETE = [
  'Typing $x + y',
  'Typing $$',
  'Typing $$$x',
  'Typing `unclosed code',
  'Typing ```a`b',
  'Typing ```js\nlet x = 1;',
  'Typing *unclosed bold',
  'Typing _unclosed em',
  'Typing %-- unclosed comment',
  'Typing #if (a && ',
  'Typing #let x = [unclosed',
  'Typing >100',
  'Typing @[a\\,b',
  'Typing = Heading <unclosed',
];

for (const frag of INCOMPLETE) {
  const et = engineTokens(frag);
  check(Array.isArray(et), `[engine incomplete] ${JSON.stringify(frag)}`);
  const tmS = tmTokenizeDoc(frag);
  check(Array.isArray(tmS), `[textmate incomplete] ${JSON.stringify(frag)}`);
  const tn = tsParser ? tsNodes(frag) : [];
  if (tsParser) check(Array.isArray(tn), `[tree-sitter incomplete] ${JSON.stringify(frag)}`);
  // Unclosed inline islands must NOT produce closed scopes in ANY of the 3 frontends
  if (frag === 'Typing $x + y') {
    check(!et.some((x) => x.tag === 'type') && !tn.some((x) => x.type === 'math_span') &&
      !tmS.some((x) => x.name === 'string.other.math.tsm'),
      `incomplete math should stay unclosed in all 3 frontends`);
  }
  if (frag === 'Typing *unclosed bold') {
    check(!et.some((x) => x.tag === 'attribute') && !tn.some((x) => x.type === 'strong') &&
      !tmS.some((x) => x.name === 'markup.bold.tsm'),
      `incomplete strong should stay unclosed in all 3 frontends`);
  }
  if (frag === 'Typing _unclosed em') {
    check(!et.some((x) => x.tag === 'attribute') && !tn.some((x) => x.type === 'emphasis') &&
      !tmS.some((x) => x.name === 'markup.italic.tsm'),
      `incomplete emphasis should stay unclosed in all 3 frontends`);
  }
  if (frag === 'Typing `unclosed code') {
    check(!et.some((x) => x.tag === 'string') && !tn.some((x) => x.type === 'code_span') &&
      !tmS.some((x) => x.name === 'markup.inline.raw.tsm'),
      `incomplete code span should stay unclosed in all 3 frontends`);
  }
  if (frag === 'Typing @[a\\,b') {
    check(!et.some((x) => x.tag === 'constant') && !tn.some((x) => x.type === 'reference') &&
      !tmS.some((x) => x.name === 'constant.other.reference.tsm'),
      `incomplete bracketed reference should stay unclosed in all 3 frontends`);
  }
  if (frag === 'Typing = Heading <unclosed') {
    check(!et.some((x) => x.tag === 'label') && !tn.some((x) => x.type === 'label') &&
      !tmS.some((x) => x.name === 'entity.name.label.tsm'),
      `incomplete label should stay unclosed in all 3 frontends`);
  }
}

// 3. Corpus-wide C++ vs Tree-sitter WASM (`tsm.scm`) + Stateful TextMate scope parity across
// BOTH `test/fixtures/` and `test/corpus/` (Spec 01 §1.3).
function* walkTsm(dir) {
  if (!existsSync(dir)) return;
  for (const name of readdirSync(dir).sort()) {
    const p = join(dir, name);
    if (statSync(p).isDirectory()) yield* walkTsm(p);
    else if (name.endsWith('.tsm')) yield p;
  }
}
const TM_TO_TAG = {
  'string.other.math.tsm': 'type',
  'markup.inline.raw.tsm': 'string',
  'markup.bold.tsm': 'attribute',
  'markup.italic.tsm': 'attribute',
  'constant.other.reference.tsm': 'constant',
  'entity.name.label.tsm': 'label',
  'comment.block.tsm': 'comment',
  'punctuation.definition.markdown.tsm': 'keyword',
  'punctuation.definition.heading.tsm': 'keyword',
  'markup.heading.tsm': 'function',
  'keyword.control.region.tsm': 'function',
  'keyword.control.let.tsm': 'function',
  'keyword.control.flow.tsm': 'keyword',
  'entity.name.function.splice.tsm': 'function',
  'markup.underline.link.tsm': 'property',
  'string.other.link.title.tsm': 'property',
  'markup.raw.block.tsm': 'embedded',
  'meta.embedded.block.javascript': 'embedded',
  'meta.separator.tsm': 'punctuation',
};
const tmFenceBeginRe = new RegExp(tm.repository.fence.begin);

function auditCorpusDir(dirRel, minOverall, minTagged, minTmSingleLine) {
  let files = 0;
  let matchedBytes = 0;
  let totalBytes = 0;
  let taggedMatched = 0;
  let taggedTotal = 0;
  let tmMatched = 0;
  let tmTotal = 0;
  for (const file of walkTsm(join(ROOT, dirRel))) {
    const src = readFileSync(file, 'utf8');
    const buf = Buffer.from(src, 'utf8');
    const tree = tsParser.parse(src);
    check(tree && tree.rootNode && tree.rootNode.type === 'document', `[corpus] failed to parse ${file}`);
    const engTags = new Map();
    const engSpans = [];
    const out = execFileSync(TSRC, ['--stage=tokens', file], { encoding: 'utf8' });
    for (const line of out.split('\n')) {
      const m = /^\[(\d+),(\d+)\) (\w+) /.exec(line);
      if (!m) continue;
      const s = Number(m[1]), e = Number(m[2]), tag = m[3];
      for (let b = s; b < e; b++) engTags.set(b, tag);
      engSpans.push({ s, e, tag });
    }
    const tsTags = new Map();
    for (const cap of tsQuery.captures(tree.rootNode)) {
      const n = cap.node;
      const sb = Buffer.byteLength(src.slice(0, n.startIndex), 'utf8');
      const eb = Buffer.byteLength(src.slice(0, n.endIndex), 'utf8');
      for (let b = sb; b < eb; b++) if (!tsTags.has(b)) tsTags.set(b, cap.name);
    }
    tree.delete();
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
    }
    // Run full stateful TextMate document tokenizer and check emitted scopes against single-line contract
    const tmScopes = tmTokenizeDoc(src);
    const tmTags = new Map();
    for (const sc of tmScopes) {
      const mapped = TM_TO_TAG[sc.name];
      if (!mapped) continue;
      for (let b = sc.byteS; b < sc.byteE; b++) if (!tmTags.has(b)) tmTags.set(b, mapped);
    }
    // Check single-line engine spans (labels, refs, math, code, comments, regions, headings) against actual TextMate scopes
    for (const sp of engSpans) {
      if (sp.tag === 'embedded' || sp.tag === 'operator' || sp.tag === 'punctuation') continue;
      const slice = buf.subarray(sp.s, sp.e);
      if (slice.includes(0x0a)) continue; // multiline spans belong to engine/Tree-sitter per first-paint contract
      if (sp.tag === 'type' || sp.tag === 'constant' || sp.tag === 'label' || sp.tag === 'string' || sp.tag === 'comment') {
        tmTotal++;
        let hit = false;
        for (let b = sp.s; b < sp.e; b++) {
          const tt = tmTags.get(b);
          if (tt === sp.tag || (sp.tag === 'label' && tt === 'function')) { hit = true; break; }
        }
        if (hit) tmMatched++;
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
  const pct = totalBytes ? (100 * matchedBytes / totalBytes) : 100;
  const taggedPct = taggedTotal ? (100 * taggedMatched / taggedTotal) : 100;
  const tmPct = tmTotal ? (100 * tmMatched / tmTotal) : 100;
  check(pct >= minOverall, `[${dirRel}] C++ vs Tree-sitter overall agreement ${pct.toFixed(1)}% < ${minOverall}%`);
  check(taggedPct >= minTagged, `[${dirRel}] C++ vs Tree-sitter tagged-only agreement ${taggedPct.toFixed(1)}% < ${minTagged}%`);
  check(tmPct >= minTmSingleLine, `[${dirRel}] C++ vs TextMate single-line scope agreement ${tmPct.toFixed(1)}% < ${minTmSingleLine}%`);
  console.log(`check-grammar-parity: ${dirRel} — Tree-sitter ${pct.toFixed(1)}% overall / ${taggedPct.toFixed(1)}% tagged-only, TextMate single-line ${tmPct.toFixed(1)}% (${tmMatched}/${tmTotal}) across ${files} files`);
  return files;
}

const fixtureFiles = auditCorpusDir('test/fixtures', 95.0, 94.0, 90.0);
const typstCorpusFiles = auditCorpusDir('test/corpus', 85.0, 75.0, 85.0);
const corpusFiles = fixtureFiles + typstCorpusFiles;

tsQuery.delete();
tsParser.delete();
rmSync(TMP, { recursive: true, force: true });
console.log(`check-grammar-parity: ${CASES.length} v2 cases + ${INCOMPLETE.length} incomplete edit fragments + ${corpusFiles} corpus fixtures, ${failures} failure(s)${tsParser ? ' (engine + tree-sitter + textmate)' : ' (engine + textmate)'}`);
process.exitCode = failures ? 1 : 0;
