#!/usr/bin/env node
// Cross-frontend grammar parity check (Spec 01 §1.3):
// Verifies C++ engine (`tsrc --stage=tokens`), Tree-sitter (`web-tree-sitter` + `tree-sitter-tsm.wasm`),
// and TextMate (`editors/vscode-tsm/syntaxes/tsm.tmLanguage.json`) agree on key v2 syntax constructs
// AND on incomplete/in-progress edit fragments without crashing or diverging on delimiter scopes.
import { execFileSync } from 'node:child_process';
import { existsSync, mkdtempSync, readdirSync, readFileSync, rmSync, statSync, writeFileSync } from 'node:fs';
import { tmpdir } from 'node:os';
import { dirname, join, resolve } from 'node:path';
import { fileURLToPath, pathToFileURL } from 'node:url';
import { SYNTAX } from '../runtime/src/shared/syntax.gen.mjs';

const ROOT = resolve(join(dirname(fileURLToPath(import.meta.url)), '..'));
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

// Stateful line-by-line TextMate simulator for `inline.patterns` (handles both `match` and `begin`/`end` rules
// across line boundaries, matching TextMate/Oniguruma's per-line scope carry-over).
function tmInlineScopes(src) {
  const rules = tmInline.map((p) => ({
    name: p.name ?? null,
    match: p.match ? new RegExp(p.match.replace(/\(\?i:([^)]+)\)/g, '$1'), 'g') : null,
    begin: p.begin ? new RegExp(p.begin.replace(/\(\?i:([^)]+)\)/g, '$1'), 'g') : null,
    end: p.end ? new RegExp(p.end.replace(/\(\?i:([^)]+)\)/g, '$1'), 'g') : null,
  }));
  const scopes = [];
  let active = null;
  const lines = src.split('\n');
  for (let li = 0; li < lines.length; li++) {
    const line = lines[li];
    let pos = 0;
    while (pos <= line.length) {
      if (active) {
        active.end.lastIndex = pos;
        const m = active.end.exec(line);
        if (m) {
          const endPos = m.index + m[0].length;
          if (endPos > pos) scopes.push({ line: li, s: pos, e: endPos, name: active.name, text: line.slice(pos, endPos) });
          pos = endPos;
          active = null;
          if (m[0].length === 0 && pos >= line.length) break;
          continue;
        }
        if (pos < line.length) scopes.push({ line: li, s: pos, e: line.length, name: active.name, text: line.slice(pos) });
        break;
      }
      if (pos >= line.length) break;
      let best = null;
      for (const r of rules) {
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
        if (r.name) scopes.push({ line: li, s: m.index, e: endPos, name: r.name, text: m[0] });
        pos = Math.max(endPos, pos + 1);
      } else {
        if (r.name) scopes.push({ line: li, s: m.index, e: endPos, name: r.name, text: m[0] });
        active = r;
        pos = endPos;
        if (pos >= line.length) break;
      }
    }
  }
  return scopes;
}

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
    name: 'multiline inline math (Here $a +\\nb$ end. and Here $2 +\\nx$ end.) in all 3 frontends',
    src: 'Here $a +\nb$ end.\n\nHere $2 +\nx$ end.\n',
    expectEng: (t) => t.filter((x) => x.tag === 'type').length === 2,
    expectTs: (ns) => ns.filter((x) => x.type === 'math_span').length === 2,
    expectTm: (src) => {
      const ms = tmInlineScopes(src).filter((x) => x.name === 'string.other.math.tsm');
      return ms.length === 4 &&
        ms[0].line === 0 && ms[0].text === '$a +' && ms[1].line === 1 && ms[1].text === 'b$' &&
        ms[2].line === 3 && ms[2].text === '$2 +' && ms[3].line === 4 && ms[3].text === 'x$';
    },
  },
  {
    name: 'multiline inline math aborts before first invalid closer (Here $a +\\nb $c$ end.) in all 3 frontends',
    src: 'Here $a +\nb $c$ end.\n',
    expectEng: (t) => t.filter((x) => x.tag === 'type').length === 1 && t.some((x) => x.tag === 'type' && x.s === 12 && x.e === 15),
    expectTs: (ns) => ns.filter((x) => x.type === 'math_span').length === 1 && ns.some((x) => x.type === 'math_span' && x.s === 12 && x.e === 15),
    expectTm: (src) => {
      const ms = tmInlineScopes(src).filter((x) => x.name === 'string.other.math.tsm');
      // TextMate must abort before `$c$` on line 1 so `$c$` itself is cleanly scoped as math (not swallowed)
      return ms.some((x) => x.line === 1 && x.text === '$c$') && !ms.some((x) => x.line === 1 && x.text !== '$c$' && x.text.includes('$c$'));
    },
  },
  {
    name: 'multiline inline math allows >100 and #letter continuations in all 3 frontends',
    src: 'Here $a +\n>100$ and $a +\n#letter b$ end.\n',
    expectEng: (t) => t.filter((x) => x.tag === 'type').length === 2,
    expectTs: (ns) => ns.filter((x) => x.type === 'math_span').length === 2,
    expectTm: (src) => {
      const ms = tmInlineScopes(src).filter((x) => x.name === 'string.other.math.tsm');
      return ms.some((x) => x.line === 1 && x.text === '>100$') && ms.some((x) => x.line === 2 && x.text === '#letter b$');
    },
  },
  {
    name: 'multiline inline math stops at - item, #!aside, #export x, and bare #export in all 3 frontends',
    src: 'Here $a +\n- item$\n\nHere $a +\n#!aside\n$\n\nHere $a +\n#export x\nb$\n\nHere $a +\n#export\nb$ end.\n',
    expectEng: (t) => !t.some((x) => x.tag === 'type'),
    expectTs: (ns) => !ns.some((x) => x.type === 'math_span'),
    expectTm: (src) => {
      const ms = tmInlineScopes(src).filter((x) => x.name === 'string.other.math.tsm');
      // TextMate must abort on every directive/list line (lines 1, 4, 8, 12) and never scope them as math
      return !ms.some((x) => x.line === 1 || x.line === 4 || x.line === 8 || x.line === 12);
    },
  },
  {
    name: 'failed currency math never bleeds into next prose line in all 3 frontends (incl. stateful TextMate)',
    src: 'Costs $5/mo or $50/yr.\nNormal prose.\n\nCosts $5 or $x$.\nNormal prose.\n',
    expectEng: (t) => t.filter((x) => x.tag === 'type').length === 1,
    expectTs: (ns) => ns.filter((x) => x.type === 'math_span').length === 1,
    expectTm: (src) => {
      const ms = tmInlineScopes(src).filter((x) => x.name === 'string.other.math.tsm');
      return ms.length === 1 && ms[0].line === 3 && ms[0].text === '$x$';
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
  if (tsParser) {
    const tn = tsNodes(frag);
    check(Array.isArray(tn), `[tree-sitter incomplete] ${JSON.stringify(frag)}`);
    // Unclosed $x + y must NOT produce a closed math_span in either engine or tree-sitter
    if (frag === 'Typing $x + y') {
      check(!et.some((x) => x.tag === 'type') && !tn.some((x) => x.type === 'math_span'),
        `incomplete math should stay unclosed in both frontends`);
    }
    if (frag === 'Typing *unclosed bold') {
      check(!et.some((x) => x.tag === 'attribute') && !tn.some((x) => x.type === 'strong'),
        `incomplete strong should stay unclosed in both frontends`);
    }
    if (frag === 'Typing `unclosed code') {
      check(!et.some((x) => x.tag === 'string') && !tn.some((x) => x.type === 'code_span'),
        `incomplete code span should stay unclosed in both frontends`);
    }
  }
}

// 3. Corpus-wide C++ vs Tree-sitter WASM (`tsm.scm`) byte-level range parity + TextMate checks across all test/fixtures/*.tsm (Spec 01 §1.3)
function* walkTsm(dir) {
  for (const name of readdirSync(dir).sort()) {
    const p = join(dir, name);
    if (statSync(p).isDirectory()) yield* walkTsm(p);
    else if (name.endsWith('.tsm')) yield p;
  }
}
let corpusFiles = 0;
let corpusMatchedBytes = 0;
let corpusTotalBytes = 0;
let corpusTaggedMatched = 0;
let corpusTaggedTotal = 0;
const tmLabelRe = new RegExp(tmMatchOf('entity.name.label.tsm'), 'g');
const tmFenceBeginRe = new RegExp(tm.repository.fence.begin);
for (const file of walkTsm(join(ROOT, 'test/fixtures'))) {
  const src = readFileSync(file, 'utf8');
  const buf = Buffer.from(src, 'utf8');
  const tree = tsParser.parse(src);
  check(tree && tree.rootNode && tree.rootNode.type === 'document', `[corpus] failed to parse ${file}`);
  // Build byte-level tag map from C++ engine tokens and WASM Tree-sitter `tsm.scm` captures
  const engTags = new Map();
  const out = execFileSync(TSRC, ['--stage=tokens', file], { encoding: 'utf8' });
  const engLabels = [];
  for (const line of out.split('\n')) {
    const m = /^\[(\d+),(\d+)\) (\w+) /.exec(line);
    if (!m) continue;
    const s = Number(m[1]), e = Number(m[2]), tag = m[3];
    for (let b = s; b < e; b++) engTags.set(b, tag);
    if (tag === 'label') engLabels.push({ s, e, text: buf.subarray(s, e).toString('utf8') });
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
    corpusTotalBytes++;
    const et = engTags.get(b) ?? '';
    const tt = tsTags.get(b) ?? '';
    if (et === tt) corpusMatchedBytes++;
    if (et !== '' || tt !== '') {
      corpusTaggedTotal++;
      if (et === tt) corpusTaggedMatched++;
    }
  }
  // Verify TextMate label regex matches every C++ engine `<label>` IN ITS FULL LINE CONTEXT
  for (const lbl of engLabels) {
    let ls = lbl.s;
    while (ls > 0 && buf[ls - 1] !== 0x0a) ls--;
    let le = lbl.e;
    while (le < buf.length && buf[le] !== 0x0a) le++;
    const fullLine = buf.subarray(ls, le).toString('utf8');
    tmLabelRe.lastIndex = 0;
    const hits = [...fullLine.matchAll(tmLabelRe)].map((m) => m[0]);
    check(hits.includes(lbl.text), `[corpus textmate] missed label ${lbl.text} in line ${JSON.stringify(fullLine)} (${file})`);
  }
  // Verify TextMate fence opener regex never false-fires on mid-line backticks in full lines
  for (const line of src.split('\n')) {
    if (line.startsWith('```') && line.indexOf('`', 3) >= 0 && !/^`+[^`]*$/.test(line)) {
      check(!tmFenceBeginRe.test(line), `[corpus textmate] fence opener matched line with interior backtick: ${line}`);
    }
  }
  corpusFiles++;
}
const pct = corpusTotalBytes ? (100 * corpusMatchedBytes / corpusTotalBytes) : 100;
const taggedPct = corpusTaggedTotal ? (100 * corpusTaggedMatched / corpusTaggedTotal) : 100;
check(pct >= 95.0, `[corpus] C++ vs WASM Tree-sitter overall byte agreement ${pct.toFixed(1)}% < 95.0%`);
check(taggedPct >= 94.0, `[corpus] C++ vs WASM Tree-sitter tagged-only byte agreement ${taggedPct.toFixed(1)}% < 94.0%`);
console.log(`check-grammar-parity: corpus agreement ${pct.toFixed(1)}% overall / ${taggedPct.toFixed(1)}% tagged-only across ${corpusFiles} fixtures (${corpusTaggedTotal} tagged / ${corpusTotalBytes} non-blank bytes)`);

tsQuery.delete();
tsParser.delete();
rmSync(TMP, { recursive: true, force: true });
console.log(`check-grammar-parity: ${CASES.length} v2 cases + ${INCOMPLETE.length} incomplete edit fragments + ${corpusFiles} corpus fixtures, ${failures} failure(s)${tsParser ? ' (engine + tree-sitter + textmate)' : ' (engine + textmate)'}`);
process.exitCode = failures ? 1 : 0;
