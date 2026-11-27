#!/usr/bin/env node
// Records .ops buffers for every fixture: native tsrc compiles (the
// LowerProgram and its hole module, plan P2-02), the real executor runs it
// (testing.md §1). `--check` fails on stale files.
// A fixture for vocabulary without surface syntax (plan P1-13: a hard line
// break, inline raw markup) declares its tree in X.tree.json instead —
// {"emit": [node…]}, node = "text" | {"text", "span"} | {"kind", "args",
// "kids", "span"} — encoded with the runtime's own OpBuf.
import { execFileSync } from 'node:child_process';
import { mkdtempSync, readdirSync, readFileSync, rmSync, writeFileSync, existsSync, statSync } from 'node:fs';
import { tmpdir } from 'node:os';
import { dirname, join, resolve } from 'node:path';
import { fileURLToPath } from 'node:url';
import { execute } from '../runtime/src/worker/executor.mjs';
import { ResourceHost } from '../runtime/src/shared/resources/host.mjs';
import { OpBuf } from '../runtime/src/shared/opbuf.mjs';
import { KIND } from '../runtime/src/shared/ops.gen.mjs';
import { nativeParse } from './lib/native-parse.mjs';

function opsFromTree(tree) {
  const ob = new OpBuf();
  const make = (n) => {
    if (typeof n === 'string') return ob.makeText(n);
    let node;
    if ('text' in n) node = ob.makeText(n.text);
    else {
      if (KIND[n.kind] === undefined) throw new Error(`tree.json: unknown kind ${n.kind}`);
      node = ob.makeNode(KIND[n.kind], n.args ?? {}, (n.kids ?? []).map(make));
    }
    if (n.span) ob.span(node, n.span[0], n.span[1]);
    return node;
  };
  for (const n of tree.emit) ob.emitNode(make(n));
  return ob.finalize();
}

const root = join(dirname(fileURLToPath(import.meta.url)), '..');
const tsrc = join(root, 'engine/build/tsrc');
const parse = nativeParse(tsrc);
const fixtures = join(root, 'test/fixtures');
const check = process.argv.includes('--check');

function* walk(dir) {
  for (const e of readdirSync(dir)) {
    const p = join(dir, e);
    if (statSync(p).isDirectory()) yield* walk(p);
    else if (p.endsWith('.tsm')) yield p;
  }
}

const compileTemplateWithTsrc = (sourceText) => {
  const dir = mkdtempSync(join(tmpdir(), 'tsr-tpl-'));
  try {
    const file = join(dir, 'template.tsm');
    writeFileSync(file, String(sourceText), 'utf8');
    const program = new Uint8Array(execFileSync(tsrc, ['--stage=program', file]));
    const js = execFileSync(tsrc, ['--stage=js', file], { encoding: 'utf8' });
    return { program, js, frontMatter: '' };
  } finally {
    rmSync(dir, { recursive: true, force: true });
  }
};

const resources = new ResourceHost();
let stale = 0, wrote = 0, nondeterministic = 0;
for (const tsm of walk(fixtures)) {
  const treePath = tsm.replace(/\.tsm$/, '.tree.json');
  let ops;
  if (existsSync(treePath)) {
    ops = Buffer.from(opsFromTree(JSON.parse(readFileSync(treePath, 'utf8'))));
  } else {
    const fx = tsm.replace(/\.tsm$/, '.fixture.json');
    const fxData = existsSync(fx) ? JSON.parse(readFileSync(fx, 'utf8')) : null;
    const withFx = fxData ? [`--fixture=${fx}`] : [];
    const execOpts = {
      allowRawHtml: fxData?.settings?.render?.allowRawHtml === true,
      trust: fxData?.settings?.exec?.trust,
      compileTemplate: compileTemplateWithTsrc,
    };
    const program = new Uint8Array(execFileSync(tsrc, ['--stage=program', ...withFx, tsm]));
    const js = () => execFileSync(tsrc, ['--stage=js', ...withFx, tsm], { encoding: 'utf8' });
    const frontMatter = fxData?.settings?.source?.frontMatter
      ? execFileSync(tsrc, ['--stage=frontmatter', ...withFx, tsm], { encoding: 'utf8' })
      : '';
    // (plan P3-21) its loads through a resource host: the fixture's folder
    // as its base, the repository as its root
    const job = resources.job({ bases: { doc: resolve(dirname(tsm)) }, root: resolve(root), trust: execOpts.trust });
    ops = Buffer.from(await execute({ program, js, frontMatter }, { host: job, parse, ...execOpts }));
    // (plan P3-31; D-I08) the determinism check: a second execution in the
    // same process — modules (#use) and the cache warm — writes the same
    // bytes, or a module kept state across executions
    const again = Buffer.from(await execute({ program, js, frontMatter }, {
      host: resources.job({ bases: { doc: resolve(dirname(tsm)) }, root: resolve(root), trust: execOpts.trust }), parse, ...execOpts }));
    if (!again.equals(ops)) {
      console.error(`NONDETERMINISTIC ${tsm}: a second execution wrote other ops`);
      nondeterministic++;
    }
  }
  const opsPath = tsm.replace(/\.tsm$/, '.ops');
  const prev = existsSync(opsPath) ? readFileSync(opsPath) : null;
  if (prev && prev.equals(ops)) continue;
  if (check) {
    console.error(`STALE ${opsPath}`);
    stale++;
  } else {
    writeFileSync(opsPath, ops);
    console.log(`wrote ${opsPath} (${ops.length} bytes)`);
    wrote++;
  }
}
if ((check && stale) || nondeterministic) process.exit(1);
console.log(check ? 'all recordings current' : `${wrote} recording(s) updated`);
