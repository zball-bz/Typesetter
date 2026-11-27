#!/usr/bin/env node
// Deterministic v1 -> v2 .tsm AST migrator (Spec 01 §7).
// Uses the Phase 0 frozen v1 frontend binary (`.v1-freeze/tsrc-v1 --stage=astjson`)
// so every rewrite is anchored to exact v1 AST UTF-8 byte spans rather than regex heuristics.
//
// Usage:
//   node tools/migrate-v1-to-v2.mjs [--check | --write] [--fix-emphasis] [--json] [paths...]
import { execFileSync } from 'node:child_process';
import { existsSync, readFileSync, readdirSync, statSync, writeFileSync } from 'node:fs';
import { dirname, join, relative, resolve } from 'node:path';
import { fileURLToPath } from 'node:url';
import { checkV1Reader, getV1ReaderPath } from './v1-reader.mjs';

const ROOT = resolve(join(dirname(fileURLToPath(import.meta.url)), '..'));

function* walkTsm(p) {
  if (!existsSync(p)) return;
  const st = statSync(p);
  if (st.isFile()) {
    if (p.endsWith('.tsm')) yield p;
    return;
  }
  for (const name of readdirSync(p).sort()) {
    yield* walkTsm(join(p, name));
  }
}

function buildLineStarts(buf) {
  const starts = [0];
  for (let i = 0; i < buf.length; i++) {
    if (buf[i] === 0x0a) starts.push(i + 1);
  }
  return starts;
}

function posOf(lineStarts, byteOff) {
  let lo = 0;
  let hi = lineStarts.length - 1;
  while (lo < hi) {
    const mid = (lo + hi + 1) >> 1;
    if (lineStarts[mid] <= byteOff) lo = mid;
    else hi = mid - 1;
  }
  return { line: lo + 1, col: byteOff - lineStarts[lo] + 1 };
}

function isAsciiDigit(b) {
  return b >= 0x30 && b <= 0x39;
}
function isAsciiAlnum(b) {
  return isAsciiDigit(b) || (b >= 0x41 && b <= 0x5a) || (b >= 0x61 && b <= 0x7a);
}
function isBlankByte(b) {
  return b === 0x20 || b === 0x09 || b === 0x0d;
}

function runV1Ast(bin, filePath) {
  const out = execFileSync(bin, ['--stage=astjson', filePath], {
    encoding: 'utf8',
    maxBuffer: 64 * 1024 * 1024,
  });
  return JSON.parse(out);
}

export function migrateSource(filePath, rawBuf, ast, { fixEmphasis = false } = {}) {
  const lineStarts = buildLineStarts(rawBuf);
  const eol = rawBuf.includes(Buffer.from('\r\n')) ? '\r\n' : '\n';
  const edits = []; // { start, end, text, reason }
  const warnings = []; // { file, line, col, code, message }

  const warn = (byteOff, code, message) => {
    const { line, col } = posOf(lineStarts, Math.max(0, Math.min(byteOff, rawBuf.length)));
    warnings.push({ file: filePath, line, col, code, message });
  };

  const addEdit = (start, end, text, reason) => {
    if (start < 0 || end < start || end > rawBuf.length) return;
    edits.push({ start, end, text, reason });
  };

  const hasMathHoles = (node) => (node.kids ?? []).some((k) => k.kind !== 'text');

  // Detect any identifier containing '$' in a non-parenthesized splice head/chain (excluding standalone `$` or `$.prop`).
  const hasDollarInSpliceIdent = (expr) => {
    if (!expr || expr.startsWith('(')) return false;
    const head = expr.split('(')[0];
    for (const seg of head.split('.')) {
      if (seg === '$') continue;
      if (seg.includes('$')) return true;
    }
    return false;
  };

  const walk = (n, ctx) => {
    if (!n || typeof n !== 'object') return;
    const [s, e] = n.span ?? [0, 0];

    // Row 8b (Spec 01 §2.2): CommonMark closing fence indent must be <= 3 spaces from opener container col.
    if (n.kind === 'call' && n.sugar === 'fence' && s < e) {
      let openLs = s;
      while (openLs > 0 && rawBuf[openLs - 1] !== 0x0a) openLs--;
      let closeLs = e;
      while (closeLs > openLs && rawBuf[closeLs - 1] !== 0x0a) closeLs--;
      if (closeLs > openLs) {
        let p = closeLs;
        let spaces = 0;
        while (p < e && (rawBuf[p] === 0x20 || rawBuf[p] === 0x09)) {
          spaces += rawBuf[p] === 0x09 ? 4 : 1;
          p++;
        }
        if (p < e && rawBuf[p] === 0x60 /* '`' */ && spaces > 3) {
          // Match opening fence's leading indent (clamped <= 3 spaces)
          let op = openLs;
          while (op < s && (rawBuf[op] === 0x20 || rawBuf[op] === 0x09)) op++;
          const openIndent = rawBuf.subarray(openLs, op).toString('utf8');
          addEdit(closeLs, p, openIndent, 'fence-close-indent');
        }
      }
    }

    // Row 8: quote prefix `>` directly followed by non-blank/non-newline (`>text` -> `> text`)
    if (n.kind === 'call' && n.sugar === 'quote' && s < e) {
      let lineStart = s;
      while (lineStart > 0 && rawBuf[lineStart - 1] !== 0x0a) lineStart--;
      let p = lineStart;
      while (p < e) {
        let q = p;
        while (q < e && (rawBuf[q] === 0x20 || rawBuf[q] === 0x09)) q++;
        // Walk nested `>` prefixes on this physical line
        while (q < e && rawBuf[q] === 0x3e /* '>' */) {
          const nxt = q + 1 < rawBuf.length ? rawBuf[q + 1] : 0x0a;
          if (nxt !== 0x20 && nxt !== 0x09 && nxt !== 0x0a && nxt !== 0x0d) {
            // Only insert space when this '>' is at/after the quote's own span start
            if (q >= s) addEdit(q + 1, q + 1, ' ', 'quote-space');
            q++;
            // If next char was another '>', continue inspecting nested quotes on this line
            if (nxt === 0x3e) continue;
            break;
          }
          q++;
          if (q < e && (rawBuf[q] === 0x20 || rawBuf[q] === 0x09)) q++;
          while (q < e && (rawBuf[q] === 0x20 || rawBuf[q] === 0x09)) q++;
        }
        while (p < e && rawBuf[p] !== 0x0a) p++;
        if (p < e) p++;
      }
    }

    // Row 1: mid-paragraph display math `$ ... $` split into standalone paragraph
    if (n.kind === 'call' && n.sugar === 'para') {
      const kids = n.kids ?? [];
      const substantive = kids.filter((k) => {
        if (k.kind === 'comment') return false;
        if (k.kind === 'text' && /^[\s\n]*$/.test(k.str ?? '')) return false;
        return true;
      });
      if (substantive.length > 1) {
        const isStandaloneLine = (ms, me) => {
          let a = ms;
          while (a > 0 && isBlankByte(rawBuf[a - 1])) a--;
          let b = me;
          while (b < rawBuf.length && isBlankByte(rawBuf[b])) b++;
          return (a === 0 || rawBuf[a - 1] === 0x0a) && (b === rawBuf.length || rawBuf[b] === 0x0a);
        };
        const allStandaloneDisplay = substantive.every(
          (k) => k.kind === 'call' && k.sugar === 'math' && k.display && isStandaloneLine(k.span[0], k.span[1])
        );
        if (!allStandaloneDisplay) {
          // Group adjacent display-math rows separated only by blanks and at most one newline so
          // both `Before $ a&=1 $\n$ b&=2 $ after.` and `Before $ a&=1 $ $ b&=2 $ after.` preserve
          // a single aligned equations block under v2.
          const betweenBlankBreaks = (aEnd, bStart) => {
            if (bStart < aEnd) return -1;
            let nls = 0;
            for (let p = aEnd; p < bStart; p++) {
              if (rawBuf[p] === 0x0a) nls++;
              else if (!isBlankByte(rawBuf[p])) return -1;
            }
            return nls <= 1 ? nls : -1;
          };
          for (let idx = 0; idx < substantive.length; idx++) {
            const k = substantive[idx];
            if (!(k.kind === 'call' && k.sugar === 'math' && k.display)) continue;
            let runEnd = idx;
            const sameLineGaps = [];
            while (
              runEnd + 1 < substantive.length &&
              substantive[runEnd + 1].kind === 'call' &&
              substantive[runEnd + 1].sugar === 'math' &&
              substantive[runEnd + 1].display
            ) {
              const gapNls = betweenBlankBreaks(substantive[runEnd].span[1], substantive[runEnd + 1].span[0]);
              if (gapNls < 0) break;
              if (gapNls === 0) sameLineGaps.push([substantive[runEnd].span[1], substantive[runEnd + 1].span[0]]);
              runEnd++;
            }
            const ms = substantive[idx].span[0];
            const me = substantive[runEnd].span[1];
            if (ctx.inInlineContainer || ctx.inQuoteOrList) {
              warn(ms, 'mid-para-display-math-nested',
                'display math inside a nested/inline container cannot be safely auto-split into a standalone paragraph');
              idx = runEnd;
              continue;
            }
            // Trim horizontal spaces directly adjacent to the display-math run
            let pre = ms;
            while (pre > s && isBlankByte(rawBuf[pre - 1])) pre--;
            let post = me;
            while (post < e && isBlankByte(rawBuf[post])) post++;
            const hasBefore = pre > s;
            const hasAfter = post < e;
            if (hasBefore) addEdit(pre, ms, eol + eol, 'split-display-math-before');
            for (const [gs, ge] of sameLineGaps) addEdit(gs, ge, eol, 'split-display-math-row');
            if (hasAfter) addEdit(me, post, eol + eol, 'split-display-math-after');
            idx = runEnd;
          }
        }
      }
    }

    // Row 2: inline math immediately followed by ASCII digit (`$x$2` -> `#math("x")2`;
    // prefix `%----%` if preceded by SpliceCont like `4$xx$4` so `PrevIdent` does not suppress `#`).
    // Also check v1 inline math with leading/trailing whitespace (`$x $` or `$ x$`) which fails v2 §3.1.3 guards.
    if (n.kind === 'call' && n.sugar === 'math' && !n.display && s + 2 <= e) {
      const nextIsDigit = e < rawBuf.length && isAsciiDigit(rawBuf[e]);
      const innerFirst = rawBuf[s + 1];
      const innerLast = rawBuf[e - 2];
      const hasEdgeWs = isBlankByte(innerFirst) || innerFirst === 0x0a || isBlankByte(innerLast) || innerLast === 0x0a;
      if (nextIsDigit) {
        if (!hasMathHoles(n)) {
          const prevIdent = s > 0 && (isAsciiAlnum(rawBuf[s - 1]) || rawBuf[s - 1] === 0x5f /* '_' */);
          const prefix = prevIdent ? '%----%' : '';
          addEdit(s, e, `${prefix}#math(${JSON.stringify((n.str ?? '').trim())})`, 'math-before-digit');
        } else {
          warn(s, 'math-before-digit-holes',
            'inline math with splice holes followed by an ASCII digit requires manual rewrite (v2 currency guard)');
        }
      } else if (hasEdgeWs) {
        if (!hasMathHoles(n)) {
          const trimmed = rawBuf.subarray(s + 1, e - 1).toString('utf8').trim();
          if (trimmed.length > 0 && !trimmed.startsWith('$')) {
            addEdit(s + 1, e - 1, trimmed, 'math-trim-edge-ws');
          } else {
            warn(s, 'math-edge-ws',
              'inline math with leading/trailing whitespace will degrade to prose in v2; review manually');
          }
        } else {
          warn(s, 'math-edge-ws',
            'inline math with splice holes and leading/trailing whitespace will degrade to prose in v2; trim whitespace');
        }
      }
    }

    // Row 3: literal `$$` in prose Text nodes (`$$` -> `\$\$`)
    if (n.kind === 'text' && !ctx.inMath && !ctx.inFence && s < e) {
      let p = s;
      while (p < e) {
        if (rawBuf[p] === 0x5c /* '\\' */ && p + 1 < e) {
          p += 2;
          continue;
        }
        if (rawBuf[p] === 0x24 /* '$' */ && p + 1 < e && rawBuf[p + 1] === 0x24) {
          addEdit(p, p + 2, '\\$\\$', 'literal-double-dollar');
          p += 2;
          continue;
        }
        p++;
      }
    }

    // Row 9: bare top-level `|` in non-#!table regions marked by v1 TextP::seps
    if (n.kind === 'text' && ctx.nonTableRegion && n.seps) {
      warn(s, 'v1-region-pipe',
        `bare '|' in non-#!table region '#!${ctx.nonTableRegion}' is literal text in v2 (migrate to #!table or a fence macro if tabular)`);
    }

    // Rows 5, 6, 7: splice rules (`#x\kg`, `#x;tail`, `#x;;`, `#n$x`)
    if (n.kind === 'splice' && !ctx.inMath && s < e) {
      if (hasDollarInSpliceIdent(n.expr ?? '')) {
        warn(s, 'v1-dollar-ident',
          `splice '#${n.expr}' contains '$' inside an identifier (removed from SpliceCont in v2); rename manually`);
      }
      const hadSemi = rawBuf[e - 1] === 0x3b /* ';' */;
      if (hadSemi) {
        const nxt = e < rawBuf.length ? rawBuf[e] : 0;
        if (nxt === 0x5c /* '\\' */ && e + 1 < rawBuf.length && isAsciiAlnum(rawBuf[e + 1])) {
          // `#n;\kg` rendered `5\kg` in v1; dropping `;` would yield `#n\kg` -> `5kg` in v2, so emit `#n\\kg`.
          addEdit(e - 1, e, '\\', 'splice-semi-before-backslash-alnum');
        } else if (isAsciiAlnum(nxt) || nxt === 0x28 /* '(' */ || nxt === 0x5b /* '[' */ || nxt === 0x2e /* '.' */) {
          addEdit(e - 1, e, '\\', 'splice-semi-to-backslash');
        } else if (nxt === 0x5f /* '_' */) {
          if (!(n.kids?.length) && !(n.expr ?? '').startsWith('(')) {
            addEdit(s, e, `#(${n.expr})`, 'splice-semi-before-underscore');
          } else {
            addEdit(e - 1, e, '', 'splice-drop-semi');
          }
        } else {
          addEdit(e - 1, e, '', 'splice-drop-semi');
        }
      } else if (e + 1 < rawBuf.length && rawBuf[e] === 0x5c /* '\\' */ && isAsciiAlnum(rawBuf[e + 1])) {
        // Row 5: v1 `#x\kg` kept `\` as literal; v2 consumes `\` as zero-width terminator -> `#x\\kg`
        addEdit(e, e + 1, '\\\\', 'splice-literal-backslash');
      }
    }

    // Row 10: tight `**bold**` / `__italic__`
    if (n.kind === 'call' && (n.sugar === 'strong' || n.sugar === 'em')) {
      const kids = n.kids ?? [];
      if (kids.length === 1 && kids[0].kind === 'call' && kids[0].sugar === n.sugar) {
        const [cs, ce] = kids[0].span ?? [0, 0];
        if (cs === s + 1 && ce === e - 1) {
          if (fixEmphasis) {
            addEdit(s, s + 1, '', 'fix-double-emphasis-open');
            addEdit(e - 1, e, '', 'fix-double-emphasis-close');
          } else {
            warn(s, 'double-emphasis',
              `tight ${n.sugar === 'strong' ? '**...**' : '__...__'} (pass --fix-emphasis to simplify to single delimiter)`);
          }
        }
      }
    }

    const nextCtx = { ...ctx };
    if (n.kind === 'call') {
      if (n.sugar === 'math') nextCtx.inMath = true;
      if (n.sugar === 'fence') nextCtx.inFence = true;
      if (n.sugar === 'quote' || n.sugar === 'item' || n.sugar === 'list' || n.sugar === 'terms') {
        nextCtx.inQuoteOrList = true;
      }
      if (n.sugar === 'heading' || n.sugar === 'link' || n.sugar === 'note' || n.sugar === 'termpart') {
        nextCtx.inInlineContainer = true;
      }
      if (n.sugar === 'region') {
        nextCtx.nonTableRegion = n.str && n.str !== 'table' ? n.str : null;
      }
    }
    for (const k of n.kids ?? []) walk(k, nextCtx);
  };

  walk(ast, {
    inMath: false,
    inFence: false,
    inQuoteOrList: false,
    inInlineContainer: false,
    nonTableRegion: null,
  });

  // Deduplicate and verify non-overlapping edits, then apply right-to-left on UTF-8 bytes.
  edits.sort((a, b) => (a.start !== b.start ? a.start - b.start : a.end - b.end));
  const clean = [];
  for (const ed of edits) {
    const prev = clean[clean.length - 1];
    if (prev && ed.start === prev.start && ed.end === prev.end && ed.text === prev.text) continue;
    if (prev && ed.start < prev.end) {
      warn(ed.start, 'overlap-edit', `skipped overlapping migration edit (${ed.reason} vs ${prev.reason})`);
      continue;
    }
    clean.push(ed);
  }

  let outBuf = rawBuf;
  if (clean.length) {
    const chunks = [];
    let cursor = 0;
    for (const ed of clean) {
      if (ed.start > cursor) chunks.push(rawBuf.subarray(cursor, ed.start));
      if (ed.text.length) chunks.push(Buffer.from(ed.text, 'utf8'));
      cursor = ed.end;
    }
    if (cursor < rawBuf.length) chunks.push(rawBuf.subarray(cursor));
    outBuf = Buffer.concat(chunks);
  }

  return {
    changed: !outBuf.equals(rawBuf),
    output: outBuf,
    edits: clean,
    warnings,
  };
}

export function migrateFiles(paths, { write = false, fixEmphasis = false } = {}) {
  checkV1Reader();
  const bin = getV1ReaderPath();
  const results = [];
  for (const p of paths) {
    const rawBuf = readFileSync(p);
    const ast = runV1Ast(bin, p);
    const res = migrateSource(p, rawBuf, ast, { fixEmphasis });
    if (write && res.changed) writeFileSync(p, res.output);
    results.push({ file: p, ...res });
  }
  return results;
}

if (process.argv[1] && resolve(process.argv[1]) === fileURLToPath(import.meta.url)) {
  const args = process.argv.slice(2);
  const write = args.includes('--write');
  const check = args.includes('--check');
  const fixEmphasis = args.includes('--fix-emphasis');
  const asJson = args.includes('--json');
  const rawPaths = args.filter((a) => !a.startsWith('--'));
  const targets = rawPaths.length
    ? rawPaths.flatMap((p) => [...walkTsm(resolve(p))])
    : [...walkTsm(join(ROOT, 'test/fixtures')), ...walkTsm(join(ROOT, 'examples/real-world'))];

  const results = migrateFiles(targets, { write, fixEmphasis });
  const changed = results.filter((r) => r.changed);
  const allWarnings = results.flatMap((r) => r.warnings);

  if (asJson) {
    console.log(JSON.stringify({
      files: results.length,
      changed: changed.map((r) => ({
        file: relative(ROOT, r.file),
        edits: r.edits.map((e) => ({ start: e.start, end: e.end, reason: e.reason })),
      })),
      warnings: allWarnings.map((w) => ({ ...w, file: relative(ROOT, w.file) })),
    }, null, 2));
  } else {
    for (const r of changed) {
      const reasons = [...new Set(r.edits.map((e) => e.reason))].join(', ');
      console.log(`${write ? 'MIGRATED' : 'WOULD MIGRATE'} ${relative(ROOT, r.file)} (${r.edits.length} edits: ${reasons})`);
    }
    for (const w of allWarnings) {
      console.warn(`WARN ${relative(ROOT, w.file)}:${w.line}:${w.col} [${w.code}] ${w.message}`);
    }
    console.log(`migrate-v1-to-v2: scanned ${results.length} files, ${changed.length} ${write ? 'migrated' : 'needing migration'}, ${allWarnings.length} warning(s)`);
  }
  if (check && changed.length > 0) process.exit(1);
}
