// Executes a compiled document — its LowerProgram (run by shared/lower.mjs)
// and its strict-mode AsyncFunction hole runner (v2 Phase 1B).
import { ResourceHost } from '../shared/resources/host.mjs';
import { KIND } from '../shared/ops.gen.mjs';
import { OpBuf, isNode } from '../shared/opbuf.mjs';
import { createStd, styleAttrs, ruleAttrs, NULLARY, CONTENT } from '../shared/stdlib.mjs';
import { decodeProgram, Lowering, STUB, SCOPED, isScoped, fragmentRequest, fragmentResponse } from '../shared/lower.mjs';
import { BFLAG, LPIECE } from '../shared/lower.gen.mjs';

export { formatEntryDefault } from '../shared/stdlib.mjs';
export { NULLARY, CONTENT };

const AsyncFunction = Object.getPrototypeOf(async function () {}).constructor;
const BAD_SCOPE_KEYS = new Set(['__proto__', 'prototype', 'constructor']);

async function jobOf(opts) {
  if (opts.host) return opts.host;
  if (opts._job) return opts._job;
  let bases = {};
  let root = null;
  if (typeof process !== 'undefined' && process.versions?.node) {
    const { resolve } = await import('node:path');
    root = resolve(opts.rootDir ?? process.cwd());
    bases = { doc: resolve(opts.baseDir ?? root) };
  } else if (opts.baseUrl) {
    bases = { doc: opts.baseUrl };
  }
  return (opts._job = new ResourceHost().job({ bases, root, trust: opts.trust }));
}

export function buildContext(ob, opts = {}, prog = { blocks: [], docEnd: 0 }) {
  const pendingInputs = [];
  const blocks = prog.blocks;
  const docEnd = prog.docEnd;
  const trust = opts.trust === 'safe' ? 'safe' : 'trusted';
  const allowRawHtml = trust === 'safe' ? false : opts.allowRawHtml === true;
  let current = blocks.findIndex((b) => b.flags & BFLAG.User);
  const here = { s: 0, e: 0 };

  const S = createStd({
    ob,
    here,
    allowRawHtml,
    height: () => styleStack.length,
    popTo: (h) => dollar.style.popTo(h),
    fragments: (texts, o) => runFragments(texts, o),
    load: async (src, o = {}) => (await jobOf(opts)).load(String(src), { as: o.as ?? 'text' }),
    input: async (name, src) => {
      if (trust === 'safe') throw new Error('$.labels.import is disabled in trust: "safe" mode');
      const text = await (await jobOf(opts)).load(String(src), { as: 'text', requester: 'input', role: name });
      if (opts.inputs) (opts.inputs[name] ??= []).push(text);
    },
    wait: (p) => pendingInputs.push(p),
    use: async (spec) => {
      if (trust === 'safe') throw new Error('#use is disabled in trust: "safe" mode');
      const job = await jobOf(opts);
      const mod = await job.module(String(spec));
      if (typeof mod.default === 'function') await mod.default(dollar, S.std);
      for (const [tag, fn] of Object.entries(mod.fences ?? {})) dollar.fence(tag, fn);
      for (const [name, fn] of Object.entries(mod.regions ?? {})) dollar.region(name, fn);
      for (const { kind, provider } of mod.providers ?? []) job.register?.(kind, provider);
    },
    bibliography: async (src, o, s, e) => {
      const cited = o.cited ?? (o.all ? 'cited-then-all' : undefined);
      if (cited !== undefined && cited !== 'cited' && cited !== 'cited-then-all')
        throw new TypeError("bibliography: cited is 'cited' or 'cited-then-all'");
      const node = ob.makeNode(KIND.collect, { what: 'bibliography', cited }, []);
      const key = String(src);
      if (bibLoaded.has(key)) return node;
      bibLoaded.add(key);
      let entries;
      try {
        entries = await (await jobOf(opts)).load(key, { as: 'json', role: 'bibliography' });
        if (!Array.isArray(entries)) throw new Error('CSL-JSON array expected');
      } catch (err) {
        const message = `bibliography ${key}: ${err?.message ?? err}`;
        const n = ob.makeNode(KIND.error, { message, code: 'bib-load' }, []);
        ob.span(n, s, e);
        ob.diag(2, 'bib-load', message, s, e);
        return ob.makeNode(KIND.seq, {}, [node, n]);
      }
      const fmt = S.api.formatOf('bib');
      for (const en of entries) {
        if (!en || !en.id) continue;
        let inline;
        try { inline = fmt(en, std); }
        catch (err) {
          ob.diag(1, 'bib-load', `bibliography ${key}: entry ${en.id}: ${err?.message ?? err}`, s, e);
          inline = [std.text(`⚠ ${err?.message ?? err}`)];
        }
        const row = ob.makeNode(KIND.entry, { role: 'bibentry', key: String(en.id) }, kidsOf([inline]));
        ob.span(row, s, e);
        ob.emitNode(row);
      }
      return node;
    },
  });

  const { std, kidsOf } = S;
  const styleStack = [];
  const bibLoaded = new Set();
  const dollar = {
    ctor: S.api.ctor,
    region: S.api.region,
    fence: S.api.fence,
    declare: S.api.declare,
    math: S.api.math,
    doc: S.api.doc,
    locale: S.api.locale,
    element: S.api.element,
    counter: Object.assign((name, spec) => S.api.counter(name, spec), {
      system: S.api.counterSystem,
      update: std.counterUpdate,
    }),
    collector: S.api.collector,
    labels: Object.freeze({ import: S.api.labelsImport }),
    load: S.api.load,
    bib: {
      set format(fn) { S.api.format('bib', fn); },
      get format() { return S.api.formatOf('bib'); },
    },
    std: Object.freeze({ base: S.base, plain: S.plain, manifest: S.api.manifest }),
    set(sel, patch) {
      const d = ob.makeNode(KIND.styled, ruleAttrs(sel, patch, (k) => ob.diag(1, 'ctor-arg', `$.set: unknown style key ${k}`, here.s, here.e)), []);
      styleStack.push(d);
      ob.stylePush(d);
    },
    style: {
      push(x) {
        if (x === null || typeof x !== 'object') throw new TypeError('$.style.push takes a style patch object');
        const d = ob.makeNode(KIND.styled, styleAttrs(x, (k) => ob.diag(1, 'ctor-arg', `$.style.push: unknown style key ${k}`, here.s, here.e)), []);
        styleStack.push(d);
        ob.stylePush(d);
      },
      get height() { return styleStack.length; },
      popTo(h) {
        const t = Math.min(Math.max(0, Math.trunc(Number(h)) || 0), styleStack.length);
        styleStack.length = t;
        ob.stylePopTo(Number(h) > styleStack.length ? Math.trunc(Number(h)) : t);
      },
    },
  };

  const errorSpan = (s, e, code, message) => {
    const n = ob.makeNode(KIND.error, { message, code }, []);
    ob.span(n, s, e);
    ob.diag(2, code, message, s, e);
    ob.emitNode(n);
  };
  const errorAt = (i, code, message, toEnd = false) => {
    const u = blocks[i];
    if (!u) return errorSpan(0, 0, code, message);
    errorSpan(u.s, toEnd ? Math.max(docEnd, u.e) : u.e, code, message);
  };
  const describe = (e) => `${e?.name ?? 'Error'}: ${e?.message ?? String(e)}`;
  const SYNTAX_MSG = 'SyntaxError: invalid JavaScript in this block';
  const failure = (err, h) => {
    if (styleStack.length > h) dollar.style.popTo(h);
    return err === STUB ? ['script-syntax', SYNTAX_MSG] : ['script-error', describe(err)];
  };

  const env = {
    ob,
    here,
    std,
    call: S.call,
    region: S.region,
    fence: S.fence,
    val: std.val,
    emit: (n) => { for (const x of S.toContent(n)) ob.emitNode(x); },
    loop: (rs) => {
      const xs = [];
      for (const r of rs) {
        if (isScoped(r)) continue;
        for (const x of S.toContent(r)) {
          if (x.kind === KIND.seq && Object.keys(x.args).length === 0) xs.push(...x.children);
          else xs.push(x);
        }
      }
      const out = [];
      for (let i = 0; i < xs.length;) {
        const x = xs[i];
        let j = i + 1;
        if (x.kind === KIND.list) {
          while (j < xs.length && xs[j].kind === KIND.list && !!xs[j].args.ordered === !!x.args.ordered) j++;
        }
        out.push(j - i > 1 ? ob.makeNode(KIND.list, x.args, xs.slice(i, j).flatMap((l) => l.children)) : x);
        i = j;
      }
      return out.length === 0 ? undefined : out.length === 1 ? out[0] : ob.makeNode(KIND.seq, {}, out);
    },
    at: (n, s, e, fresh) => {
      if (!isNode(n)) return n;
      if (n.opId >= fresh) {
        if (!ob.spans.has(n.opId)) ob.span(n, s, e);
        return n;
      }
      return ob.at(n, s, e);
    },
    height: () => styleStack.length,
    styleInValue: (h) => {
      const pushed = styleStack.slice(h);
      dollar.style.popTo(h);
      const rules = pushed.filter((d) => Object.keys(d.args).some((k) => k.startsWith('match')));
      if (rules.length < pushed.length)
        ob.diag(1, 'style-in-value', 'a style pushed inside nested content ends with its statement (a rule for the rest of it: $.set)',
                here.s, here.e);
      return rules.length ? { [SCOPED]: rules } : undefined;
    },
    where: (rule, kids) => ob.makeNode(KIND.styled, rule.args, kids),
    setCurrent: (i) => { current = i; },
    failBlock: (err, h, i) => errorAt(i, ...failure(err, h)),
    fail: (err, h, s, e) => {
      const [code, message] = failure(err, h);
      const n = ob.makeNode(KIND.error, { message, code }, []);
      ob.span(n, s, e);
      ob.diag(2, code, message, s, e);
      return n;
    },
  };
  const helpers = {
    syntax: (i) => errorAt(i, 'script-syntax', SYNTAX_MSG),
    failRest: (e) => {
      if (styleStack.length) dollar.style.popTo(0);
      errorAt(current, 'script-error',
              `${describe(e)} (the rest of the document was not executed)`, true);
    },
  };

  const ownOrStd = (scope, k) => {
    if (BAD_SCOPE_KEYS.has(k)) return undefined;
    if (scope !== null && (typeof scope === 'object' || typeof scope === 'function') && Object.hasOwn(scope, k)) {
      return scope[k];
    }
    return Object.hasOwn(std, k) ? std[k] : undefined;
  };
  const runFragments = (texts, o = {}) => {
    if (typeof opts.parse !== 'function') throw new Error('m: this host has no fragment parser (opts.parse)');
    const { program, info } = fragmentResponse(opts.parse(fragmentRequest(texts, o.bases, o.bases ? null : [here.s, here.e])));
    if (info.error) throw new Error(`m: ${info.error}`);
    for (const d of info.diags) {
      const own = d.code === 'fragment-splice';
      ob.diag(d.sev, own ? d.code : 'fragment-parse', own ? d.msg : `${d.code}: ${d.msg}`, d.s, d.e);
    }
    const vals = o.vals ?? [];
    const lookup = (path) => {
      const ks = path.split('.');
      if (BAD_SCOPE_KEYS.has(ks[0])) return undefined;
      let v = ownOrStd(o.scope, ks[0]);
      for (let i = 1; i < ks.length && v !== undefined && v !== null; i++) {
        if (BAD_SCOPE_KEYS.has(ks[i]) || (typeof v !== 'object' && typeof v !== 'function') || !Object.hasOwn(v, ks[i])) {
          return undefined;
        }
        v = v[ks[i]];
      }
      return v;
    };
    const call = (path, kids) => {
      const f = lookup(path);
      if (typeof f !== 'function') throw new TypeError(`#${path} is not a function`);
      return f(...kids);
    };
    const h = info.holes.map((d) => {
      if (d.v !== undefined) return () => vals[d.v];
      if (!d.k) return () => lookup(d.p);
      return d.a ? async (k) => call(d.p, await k()) : (k) => call(d.p, k());
    });
    const decoded = decodeProgram(program);
    const L = new Lowering(decoded, env);
    const runOne = (i) => {
      const blk = decoded.blocks[i];
      const h0 = styleStack.length;
      const ps = here.s, pe = here.e;
      here.s = blk.s;
      here.e = blk.e;
      try {
        const r = L.fragment(i, h);
        if (r instanceof Promise) {
          return r.then(
            (v) => { here.s = ps; here.e = pe; return v; },
            (err) => { here.s = ps; here.e = pe; return env.fail(err, h0, blk.s, blk.e); }
          );
        }
        here.s = ps;
        here.e = pe;
        return r;
      } catch (err) {
        here.s = ps;
        here.e = pe;
        return env.fail(err, h0, blk.s, blk.e);
      }
    };
    let chain = null;
    return texts.map((_, i) => {
      if (chain) return (chain = chain.then(() => runOne(i)));
      const r = runOne(i);
      if (r instanceof Promise) chain = r;
      return r;
    });
  };

  return { std, dollar, helpers, env, pendingInputs };
}

const isSyntaxError = (e) => e?.name === 'SyntaxError' || e instanceof SyntaxError;

const MODULE_CACHE = 16;
const moduleCache = new Map();
export const lowerStats = { imports: 0 };
const knownGood = new Set();
const remember = (texts) => {
  if (knownGood.size > 20000) knownGood.clear();
  for (const t of texts) knownGood.add(t);
};

function compileHoleFn(jsText) {
  lowerStats.imports++;
  return new AsyncFunction('__rt', '$', jsText);
}

function isolateSyntax(text, pieces) {
  const stubText = (pc) => (pc.kind === LPIECE.Hole ? 'null' : `__rt.syntax(${pc.ref});`);
  const build = (stubbed) => {
    let t = text;
    const order = [...stubbed].map((i) => pieces[i]).sort((a, b) => b.js0 - a.js0);
    for (const pc of order) t = t.slice(0, pc.js0) + stubText(pc) + t.slice(pc.js1);
    return t;
  };
  const tryCompile = (stubbed) => {
    try { return compileHoleFn(build(stubbed)); }
    catch (e) { if (isSyntaxError(e)) return null; throw e; }
  };
  let suspects = pieces.filter((pc) => !knownGood.has(pc.text)).map((pc) => pc.i);
  let stubbed = new Set(suspects);
  let fn = suspects.length ? tryCompile(stubbed) : null;
  if (!fn && suspects.length < pieces.length) {
    suspects = pieces.map((pc) => pc.i);
    stubbed = new Set(suspects);
    fn = tryCompile(stubbed);
  }
  if (!fn) throw new SyntaxError('document program is invalid outside user code');
  let budget = 2 * Math.ceil(Math.log2(suspects.length + 1)) + 4;
  const visit = (group, knownBad) => {
    if (!group.length || budget <= 0) return;
    if (!knownBad) {
      budget--;
      const nextFn = tryCompile(new Set([...stubbed].filter((i) => !group.includes(i))));
      if (nextFn) {
        for (const i of group) stubbed.delete(i);
        fn = nextFn;
        return;
      }
    }
    if (group.length === 1) return;
    const mid = group.length >> 1, a = group.slice(0, mid);
    visit(a, false);
    visit(group.slice(mid), a.every((i) => !stubbed.has(i)));
  };
  visit(suspects, true);
  remember(pieces.filter((pc) => !stubbed.has(pc.i)).map((pc) => pc.text));
  return fn;
}

function loadHoleFn(prog, js) {
  const hit = moduleCache.get(prog.hash);
  if (hit) {
    moduleCache.delete(prog.hash);
    moduleCache.set(prog.hash, hit);
    return hit;
  }
  const text = typeof js === 'function' ? js() : js;
  const pieces = prog.pieces.map((pc, i) => ({ ...pc, i, text: text.slice(pc.js0, pc.js1) }));
  let fn;
  try {
    fn = compileHoleFn(text);
    remember(pieces.map((pc) => pc.text));
  } catch (e) {
    if (!isSyntaxError(e) || !pieces.length) throw e;
    fn = isolateSyntax(text, pieces);
  }
  moduleCache.set(prog.hash, fn);
  if (moduleCache.size > MODULE_CACHE) moduleCache.delete(moduleCache.keys().next().value);
  return fn;
}

export async function execute(compiled, opts = {}) {
  const prog = decodeProgram(compiled.program);
  const trust = opts.trust === 'safe' ? 'safe' : 'trusted';
  const allowRawHtml = trust === 'safe' ? false : opts.allowRawHtml === true;
  const ob = new OpBuf();
  if (trust === 'safe' && (prog.module || prog.holes > 0 || prog.contents.some((c) => c.nHoles > 0))) {
    const msg = 'JavaScript execution is disabled in trust: "safe" mode';
    const err = ob.makeNode(KIND.error, { message: msg, code: 'unsafe-script' }, []);
    ob.span(err, 0, prog.docEnd);
    ob.diag(2, 'unsafe-script', msg, 0, prog.docEnd);
    ob.emitNode(err);
    return ob.finalize();
  }
  const { std, dollar, helpers, env, pendingInputs } = buildContext(ob, { ...opts, trust, allowRawHtml }, prog);
  const fn = prog.module ? loadHoleFn(prog, compiled.js) : null;
  const lowering = new Lowering(prog, env);
  const rt = {
    std,
    run: (h, seg) => lowering.run(h, seg),
    syntax: helpers.syntax,
    content: (idx, table) => lowering.content(idx, table),
  };
  try {
    if (fn) await fn(rt, dollar);
    else await lowering.run([], 0);
  } catch (e) {
    helpers.failRest(e);
  }
  await Promise.all(pendingInputs);
  if (!opts.check) return ob.finalize();
  const first = ob.finalize();
  const again = await execute(compiled, { ...opts, host: opts.check(), inputs: {}, check: null });
  if (sameBytes(first, again)) return first;
  ob.diag(1, 'exec-nondeterministic',
          'a second execution wrote other ops: a #use module keeps state across executions, or the document reads a clock');
  return ob.finalize();
}

const sameBytes = (a, b) => a.length === b.length && a.every((x, i) => x === b[i]);
