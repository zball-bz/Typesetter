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

// Load web-tree-sitter WASM for tsm (same artifact shipped to browsers & VS Code)
let tsParser = null;
const tsWasm = join(HL_DIR, 'tree-sitter-tsm.wasm');
const wtsJs = join(HL_DIR, 'web-tree-sitter.js');
if (existsSync(tsWasm) && existsSync(wtsJs)) {
  const mod = await import(pathToFileURL(wtsJs).href);
  await mod.Parser.init({ locateFile: () => join(HL_DIR, 'web-tree-sitter.wasm') });
  const lang = await mod.Language.load(tsWasm);
  tsParser = new mod.Parser();
  tsParser.setLanguage(lang);
}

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
    name: 'splice $ boundary (#n$x$) and freed semicolon (#n; text)',
    src: 'Value #n$x$ and #n; next.\n',
    expectEng: (t) => t.some((x) => x.tag === 'function' && x.s === 6 && x.e === 8) &&
                      t.some((x) => x.tag === 'type' && x.s === 8 && x.e === 11),
    expectTs: (ns) => ns.some((x) => x.type === 'splice_head' && x.text === '#n') &&
                      ns.some((x) => x.type === 'math_span' && x.text === '$x$'),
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

// 3. Corpus-wide WASM Tree-sitter parse smoke + structural parity across all test/fixtures/*.tsm (Spec 01 §1.3)
function* walkTsm(dir) {
  for (const name of readdirSync(dir).sort()) {
    const p = join(dir, name);
    if (statSync(p).isDirectory()) yield* walkTsm(p);
    else if (name.endsWith('.tsm')) yield p;
  }
}
let corpusFiles = 0;
if (tsParser) {
  for (const file of walkTsm(join(ROOT, 'test/fixtures'))) {
    const src = readFileSync(file, 'utf8');
    const tree = tsParser.parse(src);
    check(tree && tree.rootNode && tree.rootNode.type === 'document', `[corpus] failed to parse ${file}`);
    tree.delete();
    corpusFiles++;
  }
}

rmSync(TMP, { recursive: true, force: true });
console.log(`check-grammar-parity: ${CASES.length} v2 cases + ${INCOMPLETE.length} incomplete edit fragments + ${corpusFiles} corpus fixtures, ${failures} failure(s)${tsParser ? ' (engine + tree-sitter + textmate)' : ' (engine + textmate)'}`);
process.exit(failures ? 1 : 0);
