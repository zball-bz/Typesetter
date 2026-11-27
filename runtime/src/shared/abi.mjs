// The ABI handshake (plan P1-01, D-H06): before writing a single op the host
// checks that the engine reads every buffer version this runtime can write
// and was generated from the same vocabulary schema. A stale wasm next to a
// regenerated runtime (or the reverse) fails here with one clear message
// instead of as scattered ops-invalid diagnostics.
import { OPS_VERSION, OPS_MIN_COMPAT, SCHEMA_HASH } from './ops.gen.mjs';
import { SYNTAX_VERSION } from './syntax.gen.mjs';
import { RES_VERSION } from './resources.gen.mjs';
import { PROGRAM_ABI } from './lower.gen.mjs';

export function checkAbi(M) {
  if (typeof M._tsr2_abi !== 'function') throw new Error('tsr: engine predates the ABI handshake (tsr2_abi)');
  const abi = JSON.parse(M.UTF8ToString(M._tsr2_abi()));
  const [lo, hi] = abi.opsWindow;
  if (lo > OPS_MIN_COMPAT || hi < OPS_VERSION)
    throw new Error(`tsr: the engine reads ops ${lo}..${hi}, this runtime writes ${OPS_MIN_COMPAT}..${OPS_VERSION}`);
  if (abi.schemaHash !== SCHEMA_HASH)
    throw new Error(`tsr: engine schema ${abi.schemaHash} differs from runtime schema ${SCHEMA_HASH}` +
                    ' (rebuild the wasm or re-vendor the runtime)');
  // the runtime's syntax facts (token tags, …) come from the same syntax.def
  if (abi.syntaxVersion !== SYNTAX_VERSION)
    throw new Error(`tsr: engine syntax ${abi.syntaxVersion} differs from runtime syntax ${SYNTAX_VERSION}` +
                    ' (rebuild the wasm or re-vendor the runtime)');
  // the resource pull's wire format (plan P1-19): resources.def on both sides
  if (abi.resVersion !== RES_VERSION)
    throw new Error(`tsr: engine resources ${abi.resVersion} differ from runtime resources ${RES_VERSION}` +
                    ' (rebuild the wasm or re-vendor the runtime)');
  // the LowerProgram and hole-module convention (plan P2-02): lower.def
  if (abi.programAbi !== PROGRAM_ABI)
    throw new Error(`tsr: engine program ABI ${abi.programAbi} differs from runtime ${PROGRAM_ABI}` +
                    ' (rebuild the wasm or re-vendor the runtime)');
  if (abi.renderVersion !== 2)
    throw new Error(`tsr: engine renderVersion ${abi.renderVersion} differs from runtime 2` +
                    ' (rebuild the wasm or re-vendor the runtime)');
  return abi;
}

// A compiled document as the executor takes it (plan P2-02): the
// LowerProgram's bytes, copied out in one crossing, and the hole module as a
// getter — the executor reads it only when the module is not cached.
export function compiledOf(M, doc, { eager = false } = {}) {
  const p = M._tsr2_program(doc);
  const len = new DataView(M.HEAPU8.buffer).getUint32(p, true);
  const program = M.HEAPU8.slice(p + 4, p + 4 + len);
  const fmName = M.stringToNewUTF8('frontmatter');
  let frontMatter = '';
  if (fmName) {
    try {
      frontMatter = M.UTF8ToString(M._tsr2_product(doc, fmName));
    } finally {
      M._free(fmName);
    }
  }
  const js = eager ? M.UTF8ToString(M._tsr_get_js(doc)) : () => M.UTF8ToString(M._tsr_get_js(doc));
  return { program, js, frontMatter };
}

// Compile a standalone .tsm template module safely, materializing JS before
// freeing the transient Doc handle so compiledOf lazy accessors never UAF.
export function compileTemplateWithWasm(M, session, tplSource) {
  const tdoc = M._tsr_doc_new();
  if (!tdoc) throw new Error('wasm allocation failed for template doc');
  try {
    M._tsr2_doc_attach(tdoc, session);
    const tCfg = M.stringToNewUTF8(JSON.stringify({ exec: { trust: 'trusted' } }));
    if (tCfg) {
      try { M._tsr2_set_config(tdoc, tCfg); } finally { M._free(tCfg); }
    }
    const p = M.stringToNewUTF8(String(tplSource));
    if (!p) throw new Error('wasm allocation failed for template source');
    try {
      M._tsr_compile(tdoc, p);
      return compiledOf(M, tdoc, { eager: true });
    } finally {
      M._free(p);
    }
  } finally {
    try { M._tsr_doc_free(tdoc); } catch {}
  }
}

// The fragment parser a host gives the executor (plan P2-13: opts.parse):
// a tsr2_fragments request → its answer, one crossing each way.
export function fragmentsOf(M) {
  return (req) => {
    const n = req.length || 1;
    const p = M._malloc(n);
    if (!p) throw new Error(`wasm allocation failed (${n} bytes)`);
    try {
      if (req.length) M.HEAPU8.set(req, p);
      const r = M._tsr2_fragments(p, req.length);
      const len = new DataView(M.HEAPU8.buffer).getUint32(r, true);
      return M.HEAPU8.slice(r + 4, r + 4 + len);
    } finally {
      M._free(p);
    }
  };
}
