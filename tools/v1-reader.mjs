#!/usr/bin/env node
// Freeze & inspect the v1 frontend reader (`.v1-freeze/tsrc-v1`) so Phase 4's
// `v1 -> v2` AST migrator and dual-frontend oracle can always invoke the exact
// v1 parser/bundler even after engine/src switches to v2 grammar.
//
//   node tools/v1-reader.mjs --freeze [--ref v1-frontend-freeze]
//   node tools/v1-reader.mjs --check
import { execFileSync } from 'node:child_process';
import { createHash } from 'node:crypto';
import { chmodSync, copyFileSync, existsSync, mkdirSync, mkdtempSync, readFileSync, rmSync, statSync, writeFileSync } from 'node:fs';
import { tmpdir } from 'node:os';
import { dirname, join, resolve } from 'node:path';
import { fileURLToPath } from 'node:url';

const ROOT = resolve(join(dirname(fileURLToPath(import.meta.url)), '..'));
const FREEZE_DIR = join(ROOT, '.v1-freeze');
const BIN_PATH = join(FREEZE_DIR, 'tsrc-v1');
const MANIFEST_PATH = join(FREEZE_DIR, 'manifest.json');
const DEFAULT_FREEZE_SHA = '1a47c8cbdf6b64d54c502ec3358a69e2bf16825b';

export function getV1ReaderPath() {
  return BIN_PATH;
}

function gitStdout(args) {
  return execFileSync('git', ['-C', ROOT, ...args], { encoding: 'utf8' }).trim();
}

function resolveFreezeRef(ref) {
  try {
    return gitStdout(['rev-parse', '--verify', `${ref}^{commit}`]);
  } catch {
    if (ref === 'v1-frontend-freeze') {
      return gitStdout(['rev-parse', '--verify', `${DEFAULT_FREEZE_SHA}^{commit}`]);
    }
    throw new Error(`Unable to resolve freeze ref '${ref}'`);
  }
}

function cmakeGenArgs() {
  try {
    execFileSync('ninja', ['--version'], { stdio: 'ignore' });
    return ['-G', 'Ninja'];
  } catch {
    return ['-G', 'Unix Makefiles'];
  }
}

export function freezeV1Reader({ ref = 'v1-frontend-freeze' } = {}) {
  mkdirSync(FREEZE_DIR, { recursive: true });
  const targetSha = resolveFreezeRef(ref);
  const headSha = gitStdout(['rev-parse', 'HEAD']);
  const dirtyEngine = gitStdout(['status', '--porcelain', '--', 'engine', 'tools/gen-*.mjs']);

  let builtBin;
  let tempWorktree = null;
  try {
    if (targetSha === headSha && !dirtyEngine && existsSync(join(ROOT, 'engine/build/tsrc'))) {
      execFileSync('cmake', ['--build', join(ROOT, 'engine/build'), '-j', '--target', 'tsrc'], { stdio: 'inherit' });
      builtBin = join(ROOT, 'engine/build/tsrc');
    } else if (targetSha === headSha && !dirtyEngine) {
      execFileSync('cmake', ['-S', join(ROOT, 'engine'), '-B', join(ROOT, 'engine/build'), ...cmakeGenArgs()], { stdio: 'inherit' });
      execFileSync('cmake', ['--build', join(ROOT, 'engine/build'), '-j', '--target', 'tsrc'], { stdio: 'inherit' });
      builtBin = join(ROOT, 'engine/build/tsrc');
    } else {
      tempWorktree = mkdtempSync(join(tmpdir(), 'tsrc-v1-'));
      execFileSync('git', ['-C', ROOT, 'worktree', 'add', '--detach', tempWorktree, targetSha], { stdio: 'inherit' });
      const buildDir = join(tempWorktree, 'engine/build-v1');
      execFileSync('cmake', ['-S', join(tempWorktree, 'engine'), '-B', buildDir, ...cmakeGenArgs()], { stdio: 'inherit' });
      execFileSync('cmake', ['--build', buildDir, '-j', '--target', 'tsrc'], { stdio: 'inherit' });
      builtBin = join(buildDir, 'tsrc');
    }
    copyFileSync(builtBin, BIN_PATH);
    chmodSync(BIN_PATH, 0o755);
  } finally {
    if (tempWorktree) {
      try {
        execFileSync('git', ['-C', ROOT, 'worktree', 'remove', '--force', tempWorktree], { stdio: 'ignore' });
      } catch {
        rmSync(tempWorktree, { recursive: true, force: true });
      }
    }
  }

  const sha256 = createHash('sha256').update(readFileSync(BIN_PATH)).digest('hex');
  const manifest = {
    ref,
    sha: targetSha,
    sha256,
    frozenAt: new Date().toISOString(),
    binary: '.v1-freeze/tsrc-v1',
  };
  writeFileSync(MANIFEST_PATH, JSON.stringify(manifest, null, 2) + '\n');
  return manifest;
}

export function checkV1Reader() {
  if (!existsSync(BIN_PATH)) {
    throw new Error(`Missing frozen v1 reader at ${BIN_PATH}. Run: node tools/v1-reader.mjs --freeze`);
  }
  if (!existsSync(MANIFEST_PATH)) {
    throw new Error(`Missing frozen v1 reader manifest at ${MANIFEST_PATH}. Run: node tools/v1-reader.mjs --freeze`);
  }
  const manifest = JSON.parse(readFileSync(MANIFEST_PATH, 'utf8'));
  if (!manifest?.ref || !manifest?.sha || !manifest?.sha256) {
    throw new Error(`Incomplete frozen v1 reader manifest at ${MANIFEST_PATH}. Re-run: node tools/v1-reader.mjs --freeze`);
  }
  const refSha = resolveFreezeRef(manifest.ref);
  if (manifest.sha !== refSha) {
    throw new Error(`v1-reader provenance mismatch: manifest sha ${manifest.sha} != ${manifest.ref} (${refSha})`);
  }
  const st = statSync(BIN_PATH);
  if ((st.mode & 0o111) === 0) {
    throw new Error(`Frozen v1 reader is not executable: ${BIN_PATH}`);
  }
  const actualSha256 = createHash('sha256').update(readFileSync(BIN_PATH)).digest('hex');
  if (actualSha256 !== manifest.sha256) {
    throw new Error(`v1-reader binary digest mismatch: expected ${manifest.sha256}, got ${actualSha256}`);
  }
  const sample = join(ROOT, 'test/fixtures/math/inline.tsm');
  const out = execFileSync(BIN_PATH, ['--stage=astjson', sample], { encoding: 'utf8', timeout: 5000 });
  const ast = JSON.parse(out);
  if (!ast || ast.kind !== 'doc' || !Array.isArray(ast.kids) || ast.kids.length === 0) {
    throw new Error(`Unexpected astjson output from ${BIN_PATH}`);
  }
  return { bin: BIN_PATH, manifest, sampleOk: true };
}

if (process.argv[1] && resolve(process.argv[1]) === fileURLToPath(import.meta.url)) {
  const args = process.argv.slice(2);
  const refIdx = args.indexOf('--ref');
  const ref = refIdx >= 0 ? args[refIdx + 1] : 'v1-frontend-freeze';
  if (args.includes('--freeze')) {
    const m = freezeV1Reader({ ref });
    console.log(`v1-reader: froze ${m.binary} (${m.sha.slice(0, 8)} from ${m.ref})`);
  }
  if (args.includes('--check') || !args.includes('--freeze')) {
    const r = checkV1Reader();
    console.log(`v1-reader: ok (${r.manifest?.sha?.slice(0, 8) ?? 'unknown'})`);
  }
}
