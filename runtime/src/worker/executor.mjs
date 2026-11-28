// Executes a compiled document — its LowerProgram (run by shared/lower.mjs)
// and its strict-mode AsyncFunction hole runner (v2 Phase 2B).
import { ResourceHost } from '../shared/resources/host.mjs';
import { normalize, within } from '../shared/resources/locator.mjs';
import { KIND, DECLS } from '../shared/ops.gen.mjs';
import { OpBuf, isNode, EMPTY_ARGS } from '../shared/opbuf.mjs';
import { createStd, styleAttrs, ruleAttrs, NULLARY, CONTENT } from '../shared/stdlib.mjs';
import { isSafeKey, isPlainObject } from '../shared/stdlib-pure.mjs';
import {
  decodeProgram, Lowering, STUB, SCOPED, isScoped,
  fragmentRequest, fragmentResponse, hasTopLevelTemplateCall,
} from '../shared/lower.mjs';
import { BFLAG, LPIECE, PROGRAM_ABI } from '../shared/lower.gen.mjs';
import {
  defineTemplate, definePackage, isTemplateDef, isPackageDef, BODY_NODE,
  parseFrontMatter, assertPureDataOpts, normalizeTemplateSettings,
  templateCacheKey, getCachedTemplateCompile, setCachedTemplateCompile,
} from '../shared/templates/core.mjs';
import { getBuiltinTemplate } from '../shared/templates/builtins.mjs';

export { formatEntryDefault } from '../shared/stdlib.mjs';
export { NULLARY, CONTENT };

const AsyncFunction = Object.getPrototypeOf(async function () {}).constructor;
const BAD_SCOPE_KEYS = new Set(['__proto__', 'prototype', 'constructor']);
const DECL_BY_ID = Object.create(null);
for (const d of Object.values(DECLS)) DECL_BY_ID[d.id] = d;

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

function resolveRelSpecifier(baseSpec, spec) {
  if (!baseSpec || !spec) return String(spec ?? '');
  const s = String(spec).replace(/\\/g, '/');
  const b = String(baseSpec).replace(/\\/g, '/');
  if (/^[a-z][a-z0-9+.-]*:/i.test(s) || s.startsWith('/')) return s;
  if (/^[a-z][a-z0-9+.-]*:/i.test(b)) {
    try { return new URL(s, b).href; } catch { return s; }
  }
  const isAbs = b.startsWith('/');
  const baseParts = b.split('/');
  baseParts.pop();
  const out = [];
  for (const seg of [...baseParts, ...s.split('/')]) {
    if (!seg || seg === '.') continue;
    if (seg === '..') {
      if (out.length > 0 && out[out.length - 1] !== '..') out.pop();
      else if (!isAbs) out.push('..');
    } else {
      out.push(seg);
    }
  }
  return (isAbs ? '/' : '') + (out.length ? out.join('/') : '.');
}

export function buildContext(ob, opts = {}, prog = { blocks: [], docEnd: 0 }, metaRaw = '') {
  const pendingInputs = [];
  const blocks = prog.blocks;
  const docEnd = prog.docEnd;
  const trust = opts.trust === 'safe' ? 'safe' : 'trusted';
  const allowRawHtml = trust === 'safe' ? false : opts.allowRawHtml === true;
  const meta = parseFrontMatter(metaRaw);
  let current = blocks.findIndex((b) => b.flags & BFLAG.User);
  const here = { s: 0, e: 0 };

  const styleStack = []; // [{ node, captureScope, ownerFrame }]
  const captureStack = [];
  const baseStack = [];
  const activeModules = new Set();
  const bibLoaded = new Set();
  let nextSourceId = 1;
  let layoutFloorHeight = 0;
  let emittedTopLevel = false;
  let globalPushCount = 0;

  const spanUnion = (nodes) => {
    let minS = Infinity, maxE = -1;
    for (const k of nodes) {
      if (!k || k.opId === undefined || ob.nodeSources.has(k.opId)) continue;
      const s0 = ob.spanStart(k.opId);
      if (s0 >= 0) {
        const e0 = ob.spanEnd(k.opId);
        if (s0 < e0 || s0 > 0) {
          if (s0 < minS) minS = s0;
          if (e0 > maxE) maxE = e0;
        }
      }
    }
    return minS !== Infinity && maxE >= minS ? [minS, maxE] : null;
  };

  const isBlankStr = (s) => {
    for (let i = 0; i < s.length; i++) {
      const c = s.charCodeAt(i);
      if (c === 32 || (c >= 9 && c <= 13)) continue;
      if (c >= 0xa0 && (c === 0xa0 || c === 0x1680 || (c >= 0x2000 && c <= 0x200a) ||
          c === 0x2028 || c === 0x2029 || c === 0x202f || c === 0x205f || c === 0x3000 || c === 0xfeff)) continue;
      return false;
    }
    return true;
  };
  const isBlankContent = (n) => {
    if (n === undefined || n === null) return true;
    if (!isNode(n)) return false;
    if (n.kind === KIND.text) return isBlankStr(n.text);
    if (n.kind === KIND.seq) {
      const ch = n.children;
      for (let i = 0; i < ch.length; i++) if (!isBlankContent(ch[i])) return false;
      return true;
    }
    if (n.kind === KIND.comment || n.kind === KIND.decl_mark) return true;
    return false;
  };
  const isEmptyAutoPara = (n) => {
    if (!isNode(n) || n.kind !== KIND.para) return false;
    if (n.args !== EMPTY_ARGS) {
      for (const k in n.args) if (Object.hasOwn(n.args, k)) return false;
    }
    const ch = n.children;
    for (let i = 0; i < ch.length; i++) if (!isBlankContent(ch[i])) return false;
    return true;
  };
  const isNonSubstantive = (n) =>
    isEmptyAutoPara(n) || (isNode(n) && (n.kind === KIND.comment || n.kind === KIND.decl_mark));

  const appendCaptured = (node) => {
    const top = captureStack[captureStack.length - 1];
    if (top) top.append(node);
  };

  ob.onDecl = (type, declId) => {
    if (captureStack.length > 0) {
      const def = DECL_BY_ID[type];
      if (def && !def.hoisted) {
        captureStack[captureStack.length - 1].append(ob.makeNode(KIND.decl_mark, { epoch: declId + 1 }, []));
      }
    }
  };

  const createCaptureFrame = ({ def, opts: mergedOpts, callCs, callCe, preSetupHeight, floorHeight, sourceInfo, cleanup }) => {
    const frame = {
      def,
      opts: mergedOpts,
      callCs,
      callCe,
      preSetupHeight,
      floorHeight,
      sourceInfo,
      cleanup,
      bodyKids: [],
      openScopes: [],
      append(node) {
        if (isEmptyAutoPara(node)) return;
        if (frame.openScopes.length > 0) {
          frame.openScopes[frame.openScopes.length - 1].kids.push(node);
        } else {
          frame.bodyKids.push(node);
        }
      },
      closeScopesTo(targetHeight) {
        while (frame.openScopes.length > 0 && styleStack.length > targetHeight) {
          const topEntry = styleStack[styleStack.length - 1];
          if (topEntry.ownerFrame !== frame ||
              topEntry.captureScope !== frame.openScopes[frame.openScopes.length - 1]) {
            break;
          }
          styleStack.pop();
          const scope = frame.openScopes.pop();
          if (scope.kids.length > 0) {
            const styled = ob.makeNode(KIND.styled, scope.rule.args, scope.kids);
            const sp = spanUnion(scope.kids);
            if (sp) ob.span(styled, sp[0], sp[1]);
            frame.append(styled);
          }
        }
      },
    };
    return frame;
  };

  const popToInternal = (h, { clampToFloor = true } = {}) => {
    const raw = Math.trunc(Number(h)) || 0;
    const minH = clampToFloor ? layoutFloorHeight : 0;
    if (clampToFloor && raw < minH) {
      ob.diag(1, 'style-underflow',
              `$.style.popTo(${raw}) cannot pop below template floor height ${minH}`, here.s, here.e);
    }
    const target = Math.min(Math.max(minH, raw), styleStack.length);
    while (styleStack.length > target) {
      const topEntry = styleStack[styleStack.length - 1];
      if (topEntry.ownerFrame) {
        topEntry.ownerFrame.closeScopesTo(target);
      } else {
        styleStack.pop();
        if (globalPushCount > 0) globalPushCount--;
      }
    }
    ob.stylePopTo(globalPushCount);
  };

  const pushRuleOrStyle = (node) => {
    if (captureStack.length > 0) {
      const ownerFrame = captureStack[captureStack.length - 1];
      const scope = { rule: node, kids: [] };
      styleStack.push({ node, captureScope: scope, ownerFrame });
      ownerFrame.openScopes.push(scope);
    } else {
      styleStack.push({ node, captureScope: null, ownerFrame: null });
      globalPushCount++;
      ob.stylePush(node);
    }
  };

  const applyTemplateProps = (def, mergedOpts, sourceInfo, cs, ce) => {
    const apply = () => {
      if (def.settings !== undefined) {
        const rawSet = typeof def.settings === 'function' ? def.settings(mergedOpts, meta) : def.settings;
        if (isPlainObject(rawSet)) {
          ob.setting(0, normalizeTemplateSettings(rawSet), cs, ce);
        }
      }
      if (def.tokens !== undefined) {
        const rawTok = typeof def.tokens === 'function' ? def.tokens(mergedOpts) : def.tokens;
        if (isPlainObject(rawTok)) {
          for (const [k, v] of Object.entries(rawTok)) {
            if (isSafeKey(k)) S.api.token(k, v);
          }
        }
      }
      if (def.fonts !== undefined) {
        const rawFonts = typeof def.fonts === 'function' ? def.fonts(mergedOpts) : def.fonts;
        const list = Array.isArray(rawFonts) ? rawFonts : (isPlainObject(rawFonts) ? [rawFonts] : []);
        for (const f of list) if (isPlainObject(f) && f.family) ob.font(f, cs, ce);
      }
    };
    if (sourceInfo) {
      ob.pushSource(sourceInfo.sourceId, sourceInfo.uri, cs, ce);
      try { apply(); } finally { ob.popSource(); }
    } else {
      apply();
    }
  };

  const mergeTemplateOpts = (def, rawOpts) => {
    const out = Object.assign(Object.create(null), def.defaults ?? {});
    if (rawOpts !== undefined && rawOpts !== null) {
      if (!isPlainObject(rawOpts)) throw new TypeError(`${def.name}: options must be a plain object`);
      for (const [k, v] of Object.entries(rawOpts)) {
        if (isSafeKey(k) && v !== undefined) out[k] = v;
      }
    }
    return out;
  };

  const runTsmModule = async (uri, logicalSpec, sourceText, cs, ce) => {
    const key = templateCacheKey(uri, sourceText, { trust: 'trusted' });
    let entry = getCachedTemplateCompile(key);
    if (!entry) {
      if (typeof opts.compileTemplate !== 'function') {
        throw new Error(`cannot compile template '${uri}': compileTemplate unavailable`);
      }
      const res = await opts.compileTemplate(sourceText);
      const tProg = decodeProgram(res.program);
      const tFn = tProg.module ? loadHoleFn(tProg, res.js) : null;
      entry = setCachedTemplateCompile(key, { prog: tProg, fn: tFn });
    }
    const sourceId = nextSourceId++;
    let exported = null;
    const tLowering = new Lowering(entry.prog, {
      ...env,
      isNested: () => tLowering.isNested(),
      emit: () => {},
    });
    const tRt = {
      std,
      run: (h, seg) => tLowering.run(h, seg),
      syntax: (i) => {
        const u = entry.prog.blocks[i];
        ob.diag(2, 'script-syntax', SYNTAX_MSG, u?.s ?? 0, u?.e ?? 0);
        return ob.makeNode(KIND.error, { message: SYNTAX_MSG, code: 'script-syntax' }, []);
      },
      content: (idx, table) => tLowering.content(idx, table),
      export: (v) => { exported = v; },
      defineTemplate,
      definePackage,
    };
    ob.pushSource(sourceId, uri, cs, ce);
    baseStack.push(logicalSpec);
    try {
      if (entry.fn) await entry.fn(tRt, dollar);
      else await tLowering.run([], 0);
    } finally {
      baseStack.pop();
      ob.popSource();
    }
    return { def: exported, sourceInfo: { sourceId, uri, logicalSpec } };
  };

  const loadModuleOrTemplate = async (spec, rawOpts, cs, ce, wantKind) => {
    if (isTemplateDef(spec) || isPackageDef(spec)) {
      return { def: spec, canonKey: null, sourceInfo: null, cleanup: () => {} };
    }
    const rawSpec = String(spec);
    const directBuiltin = getBuiltinTemplate(rawSpec);
    if (directBuiltin) {
      return { def: directBuiltin, canonKey: rawSpec, sourceInfo: null, cleanup: () => {} };
    }
    if (opts.templates && isSafeKey(rawSpec) && Object.hasOwn(opts.templates, rawSpec)) {
      const reg = opts.templates[rawSpec];
      const def = typeof reg === 'function' ? reg({ defineTemplate, definePackage }) : reg;
      return { def, canonKey: `host:${rawSpec}`, sourceInfo: null, cleanup: () => {} };
    }

    const baseSpec = typeof spec === 'string' && baseStack.length
      ? resolveRelSpecifier(baseStack[baseStack.length - 1], spec)
      : spec;
    const specStr = String(baseSpec);
    const builtin = getBuiltinTemplate(specStr);
    if (builtin) {
      return { def: builtin, canonKey: specStr, sourceInfo: null, cleanup: () => {} };
    }
    if (opts.templates && isSafeKey(specStr) && Object.hasOwn(opts.templates, specStr)) {
      const reg = opts.templates[specStr];
      const def = typeof reg === 'function' ? reg({ defineTemplate, definePackage }) : reg;
      return { def, canonKey: `host:${specStr}`, sourceInfo: null, cleanup: () => {} };
    }
    if (trust === 'safe') {
      const err = new Error(`#${wantKind}(${JSON.stringify(rawSpec)}) is disabled for untrusted paths in trust: "safe" mode`);
      err.code = 'unsafe-script';
      throw err;
    }

    const job = await jobOf(opts);
    const where = job.locator.resolve(specStr, { source: 'doc', requester: 'exec', use: 'load' });
    if (where.denied) throw new Error(`module ${where.denied}`);
    let canonKey = where.url ?? where.file ?? specStr;
    if (where.file && typeof process !== 'undefined' && process.versions?.node) {
      try {
        const { realpath } = await import('node:fs/promises');
        canonKey = await realpath(where.file);
      } catch {}
    }
    let sourceUri = where.url ?? specStr;
    if (where.file) {
      const nFile = normalize(where.file);
      const roots = [job?.locator?.root, job?.locator?.bases?.doc, ...(where.roots ?? [])].filter(Boolean);
      for (const r of roots) {
        const nr = normalize(r);
        if (within(nFile, nr)) {
          sourceUri = nFile === nr ? '.' : (nr === '/' ? nFile.slice(1) : nFile.slice(nr.length + 1));
          break;
        }
      }
    }
    if (activeModules.has(canonKey)) {
      const msg = `circular ${wantKind} import detected for '${specStr}'`;
      ob.diag(2, 'use-cycle', msg, cs, ce);
      const err = new Error(msg);
      err.code = 'use-cycle';
      throw err;
    }
    activeModules.add(canonKey);
    const cleanup = () => activeModules.delete(canonKey);

    try {
      const cleanPath = specStr.split(/[?#]/)[0].toLowerCase();
      if (cleanPath.endsWith('.tsm')) {
        const srcText = await job.load(specStr, { as: 'text', role: 'module' });
        const { def, sourceInfo } = await runTsmModule(sourceUri, specStr, srcText, cs, ce);
        return { def, canonKey, sourceInfo, cleanup };
      }
      baseStack.push(specStr);
      let mod;
      try {
        mod = await job.module(specStr);
      } finally {
        baseStack.pop();
      }
      return { mod, def: mod?.default, canonKey, sourceInfo: { sourceId: nextSourceId++, uri: sourceUri, logicalSpec: specStr }, cleanup };
    } catch (e) {
      cleanup();
      throw e;
    }
  };

  const applyTemplate = async (spec, rawOpts = {}) => {
    const cs = here.s, ce = here.e;
    if (loweringRef?.isNested() || emittedTopLevel) {
      const msg = `#template(${JSON.stringify(String(spec))}) must appear at top level before document body`;
      ob.diag(2, 'template-position', msg, cs, ce);
      const errNode = ob.makeNode(KIND.error, { message: msg, code: 'template-position' }, []);
      ob.span(errNode, cs, ce);
      return errNode;
    }
    if (trust === 'safe') {
      try {
        assertPureDataOpts(rawOpts, '#template opts');
      } catch (e) {
        const msg = e?.message ?? String(e);
        ob.diag(2, 'unsafe-script', msg, cs, ce);
        const errNode = ob.makeNode(KIND.error, { message: msg, code: 'unsafe-script' }, []);
        ob.span(errNode, cs, ce);
        return errNode;
      }
    }
    let loaded;
    try {
      loaded = await loadModuleOrTemplate(spec, rawOpts, cs, ce, 'template');
    } catch (e) {
      if (e?.code === 'use-cycle') {
        const errNode = ob.makeNode(KIND.error, { message: e.message, code: 'use-cycle' }, []);
        ob.span(errNode, cs, ce);
        return errNode;
      }
      const code = (trust === 'safe' || e?.code === 'unsafe-script') ? 'unsafe-script' : 'template-load';
      const msg = `#template(${JSON.stringify(String(spec))}): ${e?.message ?? e}`;
      ob.diag(2, code, msg, cs, ce);
      const errNode = ob.makeNode(KIND.error, { message: msg, code }, []);
      ob.span(errNode, cs, ce);
      return errNode;
    }
    const { def, sourceInfo, cleanup } = loaded;
    const preSetupHeight = styleStack.length;
    try {
      if (!isTemplateDef(def)) {
        const msg = `#template(${JSON.stringify(String(spec))}): expected a defineTemplate(...) export`;
        ob.diag(2, 'template-invalid', msg, cs, ce);
        const errNode = ob.makeNode(KIND.error, { message: msg, code: 'template-invalid' }, []);
        ob.span(errNode, cs, ce);
        cleanup();
        return errNode;
      }
      const mergedOpts = mergeTemplateOpts(def, rawOpts);
      applyTemplateProps(def, mergedOpts, sourceInfo, cs, ce);
      if (def.setup) {
        if (sourceInfo) ob.pushSource(sourceInfo.sourceId, sourceInfo.uri, cs, ce);
        if (sourceInfo?.logicalSpec) baseStack.push(sourceInfo.logicalSpec);
        try {
          await def.setup({ $, std, meta }, mergedOpts);
        } finally {
          if (sourceInfo?.logicalSpec) baseStack.pop();
          if (sourceInfo) ob.popSource();
        }
      }
      const floorHeight = styleStack.length;
      layoutFloorHeight = Math.max(layoutFloorHeight, floorHeight);
      captureStack.push(createCaptureFrame({
        def,
        opts: mergedOpts,
        callCs: cs,
        callCe: ce,
        preSetupHeight,
        floorHeight,
        sourceInfo,
        cleanup,
      }));
      return [];
    } catch (e) {
      if (styleStack.length > preSetupHeight) popToInternal(preSetupHeight, { clampToFloor: false });
      cleanup();
      const msg = `#template(${JSON.stringify(String(spec))}) setup failed: ${e?.message ?? e}`;
      ob.diag(2, 'script-error', msg, cs, ce);
      const errNode = ob.makeNode(KIND.error, { message: msg, code: 'script-error' }, []);
      ob.span(errNode, cs, ce);
      return errNode;
    }
  };

  let currentTier = 1;
  const S = createStd({
    ob,
    here,
    allowRawHtml,
    safe: trust === 'safe',
    allowSafeMacroRegister: () => currentTier === 0,
    tier: () => currentTier,
    height: () => styleStack.length,
    popTo: (h) => popToInternal(h, { clampToFloor: true }),
    fragments: (texts, o) => runFragments(texts, o),
    load: async (src, o = {}) => (await jobOf(opts)).load(String(src), { as: o.as ?? 'text' }),
    input: async (name, src) => {
      if (trust === 'safe') throw new Error('$.labels.import is disabled in trust: "safe" mode');
      const text = await (await jobOf(opts)).load(String(src), { as: 'text', requester: 'input', role: name });
      if (opts.inputs) (opts.inputs[name] ??= []).push(text);
    },
    wait: (p) => pendingInputs.push(p),
    template: async (spec, rawOpts) => {
      currentTier = 0;
      try {
        return await applyTemplate(spec, rawOpts ?? {});
      } finally {
        currentTier = 1;
      }
    },
    use: async (spec, rawOpts) => {
      const cs = here.s, ce = here.e;
      if (trust === 'safe') assertPureDataOpts(rawOpts, '#use opts');
      const loaded = await loadModuleOrTemplate(spec, rawOpts, cs, ce, 'use');
      const { mod, def, sourceInfo, cleanup } = loaded;
      const prevTier = currentTier;
      currentTier = 0;
      try {
        if (mod && !isPackageDef(def) && !isTemplateDef(def)) {
          if (typeof mod.default === 'function') await mod.default(dollar, S.std);
          for (const [tag, fn] of Object.entries(mod.fences ?? {})) dollar.fence(tag, fn);
          for (const [tag, fn] of Object.entries(mod.macros ?? {})) dollar.macro(tag, fn);
          for (const [name, fn] of Object.entries(mod.regions ?? {})) dollar.region(name, fn);
          const job = await jobOf(opts);
          for (const { kind, provider } of mod.providers ?? []) job.register?.(kind, provider);
          return mod.exports ?? {};
        }
        if (isPackageDef(def) || isTemplateDef(def)) {
          const mergedOpts = mergeTemplateOpts(def, rawOpts);
          applyTemplateProps(def, mergedOpts, sourceInfo, cs, ce);
          let setupExports = null;
          if (def.setup) {
            if (sourceInfo) ob.pushSource(sourceInfo.sourceId, sourceInfo.uri, cs, ce);
            if (sourceInfo?.logicalSpec) baseStack.push(sourceInfo.logicalSpec);
            try {
              setupExports = await def.setup({ $, std, meta }, mergedOpts);
            } finally {
              if (sourceInfo?.logicalSpec) baseStack.pop();
              if (sourceInfo) ob.popSource();
            }
          }
          const out = Object.create(null);
          for (const src of [def.exports, setupExports]) {
            if (src && typeof src === 'object') {
              for (const k of Object.keys(src)) if (isSafeKey(k)) out[k] = src[k];
            }
          }
          return out;
        }
        return {};
      } finally {
        currentTier = prevTier;
        cleanup();
      }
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
        entries = await (await jobOf(opts)).load(key, { as: 'json', role: 'bibliography', requester: 'bib' });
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
  const dollar = {
    ctor: S.api.ctor,
    region: S.api.region,
    fence: S.api.fence,
    macro: S.api.macro,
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
    font: S.api.font,
    token: S.api.token,
    settings: S.api.settings,
    meta,
    bib: {
      set format(fn) { S.api.format('bib', fn); },
      get format() { return S.api.formatOf('bib'); },
    },
    std: Object.freeze({ base: S.base, plain: S.plain, manifest: S.api.manifest }),
    set(sel, patch) {
      const d = ob.makeNode(KIND.styled, ruleAttrs(sel, patch, (k) => ob.diag(1, 'ctor-arg', `$.set: unknown style key ${k}`, here.s, here.e)), []);
      pushRuleOrStyle(d);
    },
    style: {
      push(x) {
        if (x === null || typeof x !== 'object') throw new TypeError('$.style.push takes a style patch object');
        const d = ob.makeNode(KIND.styled, styleAttrs(x, (k) => ob.diag(1, 'ctor-arg', `$.style.push: unknown style key ${k}`, here.s, here.e)), []);
        pushRuleOrStyle(d);
      },
      get height() { return styleStack.length; },
      popTo(h) { popToInternal(h, { clampToFloor: true }); },
    },
  };
  const $ = dollar;

  const errorSpan = (s, e, code, message) => {
    const n = ob.makeNode(KIND.error, { message, code }, []);
    ob.span(n, s, e);
    ob.diag(2, code, message, s, e);
    env.emit(n);
  };
  const errorAt = (i, code, message, toEnd = false) => {
    const u = blocks[i];
    if (!u) return errorSpan(0, 0, code, message);
    errorSpan(u.s, toEnd ? Math.max(docEnd, u.e) : u.e, code, message);
  };
  const describe = (e) => `${e?.name ?? 'Error'}: ${e?.message ?? String(e)}`;
  const SYNTAX_MSG = 'SyntaxError: invalid JavaScript in this block';
  const failure = (err, h) => {
    if (styleStack.length > h) popToInternal(h, { clampToFloor: false });
    return err === STUB ? ['script-syntax', SYNTAX_MSG] : ['script-error', describe(err)];
  };

  let loweringRef = null;
  const emitSingle = (x) => {
    if (!emittedTopLevel && !isNonSubstantive(x)) emittedTopLevel = true;
    if (captureStack.length > 0) captureStack[captureStack.length - 1].append(x);
    else ob.emitNode(x);
  };
  const emitNodeList = (list) => {
    for (let i = 0; i < list.length; i++) emitSingle(list[i]);
  };

  const env = {
    ob,
    here,
    std,
    call: S.call,
    region: S.region,
    fence: S.fence,
    val: std.val,
    isBlankContent,
    isNested: () => loweringRef?.isNested() ?? false,
    emit: (n) => {
      if (isNode(n)) emitSingle(n);
      else if (n !== undefined && n !== null && n !== false) emitNodeList(S.toContent(n));
    },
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
      if (ob.sourceStack.length > 0 && n.opId < fresh && !ob.nodeSources.has(n.opId)) {
        return n;
      }
      if (n.opId >= fresh) {
        if (!ob.hasSpan(n.opId)) ob.span(n, s, e);
        return n;
      }
      return ob.at(n, s, e);
    },
    height: () => styleStack.length,
    styleInValue: (h) => {
      const pushed = styleStack.slice(h).map((entry) => entry.node);
      popToInternal(h, { clampToFloor: false });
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
      if (captureStack.length === 0 && styleStack.length) popToInternal(0, { clampToFloor: false });
      errorAt(current, 'script-error',
              `${describe(e)} (the rest of the document was not executed)`, true);
    },
    setLowering: (l) => { loweringRef = l; },
    maybeAutoFrontMatterTemplate: async (rawJs = '') => {
      if (opts.allowFrontMatterTemplate === false) return;
      const spec = typeof meta.template === 'string' ? meta.template.trim() : '';
      if (!spec) return;
      const resolvedSpec = (opts.frontMatterTemplates && isSafeKey(spec) && Object.hasOwn(opts.frontMatterTemplates, spec))
        ? opts.frontMatterTemplates[spec]
        : spec;
      if (typeof resolvedSpec !== 'string' && !isTemplateDef(resolvedSpec)) return;
      const jsText = prog.module ? (typeof rawJs === 'function' ? rawJs() : String(rawJs ?? '')) : '';
      const strippedJs = jsText
        .replace(/\/\/[^\n]*|\/\*[\s\S]*?\*\/|'(?:\\.|[^'\\])*'|"(?:\\.|[^"\\])*"|`(?:\\.|(?!\$\{)[^`\\])*`/g, '""');
      const docHasTemplateCall = hasTopLevelTemplateCall(prog) ||
        (prog.module && /(?:^|[^\w.$])template\s*\(/.test(strippedJs));
      if (!docHasTemplateCall) {
        currentTier = 0;
        try {
          await applyTemplate(resolvedSpec, meta);
        } finally {
          currentTier = 1;
        }
      }
    },
    unwindTemplates: async () => {
      while (captureStack.length > 0) {
        const frame = captureStack[captureStack.length - 1];
        frame.closeScopesTo(frame.floorHeight);
        if (styleStack.length > frame.floorHeight) popToInternal(frame.floorHeight, { clampToFloor: false });
        captureStack.pop();
        layoutFloorHeight = frame.floorHeight;

        const emitToOuter = (x) => {
          if (captureStack.length > 0) captureStack[captureStack.length - 1].append(x);
          else ob.emitNode(x);
        };

        let rawBodyNode;
        if (frame.bodyKids.length === 1) {
          rawBodyNode = frame.bodyKids[0];
        } else {
          rawBodyNode = ob.makeNode(KIND.seq, {}, frame.bodyKids);
          const sp = spanUnion(frame.bodyKids);
          ob.span(rawBodyNode, ...(sp ?? [frame.callCs, frame.callCe]));
        }
        if (typeof frame.def.layout !== 'function') {
          try {
            emitToOuter(rawBodyNode);
            if (styleStack.length > frame.preSetupHeight) popToInternal(frame.preSetupHeight, { clampToFloor: false });
          } finally {
            frame.cleanup();
            layoutFloorHeight = captureStack.length ? captureStack[captureStack.length - 1].floorHeight : 0;
          }
          continue;
        }

        let bodyConsumed = false;
        const bodyArg = Object.freeze({
          [BODY_NODE]: rawBodyNode,
          [CONTENT]: () => {
            if (bodyConsumed) {
              ob.diag(2, 'duplicate-body', `#body can only be used once in template '${frame.def.name}'`,
                      frame.callCs, frame.callCe);
              return ob.makeNode(KIND.error, { message: 'duplicate #body', code: 'duplicate-body' }, []);
            }
            bodyConsumed = true;
            return rawBodyNode;
          },
        });

        let sourceActive = false;
        let logicalActive = false;
        if (frame.sourceInfo) {
          ob.pushSource(frame.sourceInfo.sourceId, frame.sourceInfo.uri, frame.callCs, frame.callCe);
          sourceActive = true;
        }
        if (frame.sourceInfo?.logicalSpec) {
          baseStack.push(frame.sourceInfo.logicalSpec);
          logicalActive = true;
        }
        try {
          const out = await frame.def.layout(bodyArg, { $, std, m: std.m, meta }, frame.opts);
          const nodes = S.toContent(out);
          for (const x of nodes) emitToOuter(x);
          if (styleStack.length > frame.preSetupHeight) popToInternal(frame.preSetupHeight, { clampToFloor: false });
        } catch (err) {
          if (styleStack.length > frame.floorHeight) popToInternal(frame.floorHeight, { clampToFloor: false });
          const originSuffix = frame.sourceInfo ? ` [origin ${frame.sourceInfo.uri}]` : '';
          if (logicalActive) { baseStack.pop(); logicalActive = false; }
          if (sourceActive) { ob.popSource(); sourceActive = false; }
          const msg = `template '${frame.def.name}' layout failed${originSuffix}: ${describe(err)}`;
          ob.diag(2, 'script-error', msg, frame.callCs, frame.callCe);
          emitToOuter(rawBodyNode);
          if (styleStack.length > frame.preSetupHeight) popToInternal(frame.preSetupHeight, { clampToFloor: false });
        } finally {
          if (logicalActive) baseStack.pop();
          if (sourceActive) ob.popSource();
          frame.cleanup();
          layoutFloorHeight = captureStack.length ? captureStack[captureStack.length - 1].floorHeight : 0;
        }
      }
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
    const { program, info } = fragmentResponse(opts.parse(fragmentRequest(texts, o.bases, o.bases ? null : (o.fallback ?? [here.s, here.e]))));
    if (info.error) throw new Error(`m: ${info.error}`);
    for (const d of info.diags) {
      const own = d.code === 'fragment-splice';
      const [ds, de] = o.mapSpan ? o.mapSpan(d.s, d.e) : [d.s, d.e];
      ob.diag(d.sev, own ? d.code : 'fragment-parse', own ? d.msg : `${d.code}: ${d.msg}`, ds, de);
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
  const cacheKey = `${PROGRAM_ABI}:${prog.hash}`;
  const hit = moduleCache.get(cacheKey);
  if (hit) {
    moduleCache.delete(cacheKey);
    moduleCache.set(cacheKey, hit);
    return hit;
  }
  const text = typeof js === 'function' ? js() : js;
  let fn;
  try {
    fn = compileHoleFn(text);
    const rawPieces = prog.pieces;
    if (knownGood.size + rawPieces.length > 20000) knownGood.clear();
    for (let i = 0; i < rawPieces.length; i++) {
      const pc = rawPieces[i];
      knownGood.add(text.slice(pc.js0, pc.js1));
    }
  } catch (e) {
    if (!isSyntaxError(e) || !prog.pieces.length) throw e;
    const pieces = prog.pieces.map((pc, i) => ({ ...pc, i, text: text.slice(pc.js0, pc.js1) }));
    fn = isolateSyntax(text, pieces);
  }
  moduleCache.set(cacheKey, fn);
  if (moduleCache.size > MODULE_CACHE) moduleCache.delete(moduleCache.keys().next().value);
  return fn;
}

export async function execute(compiled, opts = {}) {
  const prog = decodeProgram(compiled.program);
  const trust = opts.trust === 'safe' ? 'safe' : 'trusted';
  const allowRawHtml = trust === 'safe' ? false : opts.allowRawHtml === true;
  const ob = new OpBuf(Math.max(1024, prog.body.length));
  if (trust === 'safe' && (prog.module || prog.holes > 0 || prog.contents.some((c) => c.nHoles > 0))) {
    const msg = 'JavaScript execution is disabled in trust: "safe" mode';
    const err = ob.makeNode(KIND.error, { message: msg, code: 'unsafe-script' }, []);
    ob.span(err, 0, prog.docEnd);
    ob.diag(2, 'unsafe-script', msg, 0, prog.docEnd);
    ob.emitNode(err);
    return ob.finalize();
  }
  const { std, dollar, helpers, env, pendingInputs } = buildContext(ob, { ...opts, trust, allowRawHtml }, prog, compiled.frontMatter ?? '');
  const fn = prog.module ? loadHoleFn(prog, compiled.js) : null;
  const lowering = new Lowering(prog, env);
  helpers.setLowering(lowering);
  const rt = {
    std,
    run: (h, seg) => lowering.run(h, seg),
    syntax: helpers.syntax,
    content: (idx, table) => lowering.content(idx, table),
    export: (v) => {
      if (opts.exportOut) opts.exportOut(v);
      else ob.diag(2, 'export-not-template', '#export is only valid in template or package files', env.here.s, env.here.e);
    },
    defineTemplate,
    definePackage,
  };
  await helpers.maybeAutoFrontMatterTemplate(compiled.js);
  try {
    if (fn) await fn(rt, dollar);
    else await lowering.run([], 0);
  } catch (e) {
    helpers.failRest(e);
  }
  await Promise.all(pendingInputs);
  await helpers.unwindTemplates();
  if (Array.isArray(opts.fontsOut)) {
    opts.fontsOut.length = 0;
    opts.fontsOut.push(...ob.declaredFonts);
  }
  if (!opts.check) return ob.finalize();
  const first = ob.finalize();
  const again = await execute(compiled, { ...opts, host: opts.check(), inputs: {}, check: null, fontsOut: null });
  if (sameBytes(first, again)) return first;
  ob.diag(1, 'exec-nondeterministic',
          'a second execution wrote other ops: a #use module keeps state across executions, or the document reads a clock');
  return ob.finalize();
}

const sameBytes = (a, b) => a.length === b.length && a.every((x, i) => x === b[i]);
