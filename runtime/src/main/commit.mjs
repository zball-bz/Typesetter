// The RenderResult commit path (plan P3-05; renderVersion 2): the ONE place
// the typeset view's DOM changes. The worker sends a structured frame — every
// block's key, source range and positional metadata (heights, gaps, roles,
// scrollX), deduplicated Layer 1/2 CSS styles, and ONLY inner node HTML for
// blocks the shell does not already hold — and commit() matches an
// order-preserving prefix and suffix on key, replaces only the middle, and
// updates positional DOM properties directly without HTML string slicing.

const utf8 = new TextDecoder();

// a key as a map key (16 bytes, lo then hi, as hex)
const HEX_LUT = Array.from({ length: 256 }, (_, i) => i.toString(16).padStart(2, '0'));
const hex = (bytes, at) =>
  HEX_LUT[bytes[at]] + HEX_LUT[bytes[at + 1]] + HEX_LUT[bytes[at + 2]] + HEX_LUT[bytes[at + 3]] +
  HEX_LUT[bytes[at + 4]] + HEX_LUT[bytes[at + 5]] + HEX_LUT[bytes[at + 6]] + HEX_LUT[bytes[at + 7]] +
  HEX_LUT[bytes[at + 8]] + HEX_LUT[bytes[at + 9]] + HEX_LUT[bytes[at + 10]] + HEX_LUT[bytes[at + 11]] +
  HEX_LUT[bytes[at + 12]] + HEX_LUT[bytes[at + 13]] + HEX_LUT[bytes[at + 14]] + HEX_LUT[bytes[at + 15]];

const escapeAttr = (s) => String(s)
  .replace(/&/g, '&amp;')
  .replace(/</g, '&lt;')
  .replace(/>/g, '&gt;')
  .replace(/"/g, '&quot;')
  .replace(/'/g, '&#39;');

export function blockOpenTag(b) {
  const role = b.role ? ` data-role="${escapeAttr(b.role)}"` : '';
  const mb = b.gap ? `;margin-bottom:${b.gap}` : '';
  const ox = b.scrollX ? ';overflow-x:auto' : '';
  return `<div class="tsr-para"${role} data-pid="${b.pid}" data-s0="${b.s0}" style="position:relative;height:${b.hStr}${mb}${ox}">\n`;
}

// Per-session stylesheet ownership (Layer 1 :where(.tsr-p-*), Layer 2 .tsr-s-*)
const LAYER_ORDER = '@layer tsr-theme, tsr-contract, tsr-metrics, tsr-behaviors;\n';
const STYLE_KEY_RE = /^tsr-([ps])-[0-9a-f]{16}(?:-\d+)?$/;

function buildLayerCss(stylesDict) {
  if (!stylesDict || typeof stylesDict !== 'object') return '';
  let paint = '', metric = '';
  for (const [cls, decls] of Object.entries(stylesDict)) {
    const m = STYLE_KEY_RE.exec(cls);
    if (!m || typeof decls !== 'string' || !decls) continue;
    if (/[{}<>\\@!\x00-\x1f\x7f]/.test(decls) || decls.includes('/*') || decls.includes('*/')) continue;
    if (m[1] === 'p') paint += `:where(.${cls}){${decls}}\n`;
    else metric += `.${cls}{${decls}}\n`;
  }
  if (!paint && !metric) return '';
  let css = LAYER_ORDER;
  if (paint) css += `@layer tsr-theme {\n${paint}}\n`;
  if (metric) css += `@layer tsr-metrics {\n${metric}}\n`;
  return css;
}

const retainedByContainer = new WeakMap();
const retainedSet = new Set();

export function disposeRetainedFor(container) {
  const entry = retainedByContainer.get(container);
  if (!entry) return;
  retainedByContainer.delete(container);
  retainedSet.delete(entry);
  disposeStyles(entry.view);
}

function sweepRetainedStyles() {
  for (const entry of [...retainedSet]) {
    const container = entry.containerRef.deref();
    const root = entry.rootRef.deref();
    if (!container || !container.isConnected || !root || !root.isConnected) {
      retainedSet.delete(entry);
      if (container) retainedByContainer.delete(container);
      disposeStyles(entry.view);
    }
  }
}

export function retainStyles(session) {
  if (!session?.container) return;
  if (!session.sheet && !session.styleEl) return;
  disposeRetainedFor(session.container);
  const entry = {
    containerRef: new WeakRef(session.container),
    rootRef: new WeakRef(session.root),
    view: { ...session },
  };
  session.sheet = null;
  session.sheetTarget = null;
  session.styleEl = null;
  session.styleTarget = null;
  retainedByContainer.set(session.container, entry);
  retainedSet.add(entry);
}

function mountTarget(container) {
  const rn = container?.getRootNode?.();
  if (rn && typeof rn === 'object' && 'adoptedStyleSheets' in rn) return rn;
  return typeof document !== 'undefined' ? document : null;
}

export function applyCssText(session, cssText) {
  sweepRetainedStyles();
  if (!session || typeof cssText !== 'string') return;
  disposeRetainedFor(session.container);
  const target = mountTarget(session.container);
  if (!target) return;
  if (session.cssText === cssText && (session.sheetTarget === target || session.styleTarget === target)) return;
  if (session.sheetTarget && session.sheetTarget !== target) {
    if ('adoptedStyleSheets' in session.sheetTarget)
      session.sheetTarget.adoptedStyleSheets = session.sheetTarget.adoptedStyleSheets.filter((s) => s !== session.sheet);
    session.sheet = null;
    session.sheetTarget = null;
  }
  if (session.styleTarget && session.styleTarget !== target) {
    session.styleEl?.remove();
    session.styleEl = null;
    session.styleTarget = null;
  }
  session.cssText = cssText;
  if (typeof CSSStyleSheet === 'function' && 'adoptedStyleSheets' in target) {
    if (!session.sheet) {
      session.sheet = new CSSStyleSheet();
      target.adoptedStyleSheets = [...target.adoptedStyleSheets, session.sheet];
      session.sheetTarget = target;
    }
    session.sheet.replaceSync(cssText);
    return;
  }
  const host = target === document ? document.head : target;
  if (!host) return;
  if (!session.styleEl) {
    session.styleEl = document.createElement('style');
    session.styleEl.dataset.tsrStyles = '1';
    host.appendChild(session.styleEl);
    session.styleTarget = target;
  }
  session.styleEl.textContent = cssText;
}

export function applyStyles(session, stylesDict) {
  applyCssText(session, buildLayerCss(stylesDict));
}

export function disposeStyles(session) {
  if (!session) return;
  if (session.sheet && session.sheetTarget && 'adoptedStyleSheets' in session.sheetTarget) {
    session.sheetTarget.adoptedStyleSheets = session.sheetTarget.adoptedStyleSheets.filter((s) => s !== session.sheet);
  }
  session.sheet = null;
  session.sheetTarget = null;
  session.styleEl?.remove();
  session.styleEl = null;
  session.styleTarget = null;
  session.cssText = '';
  sweepRetainedStyles();
}

// frame (its head and table) and html (the sent blocks' inner nodes, decoded) →
// { head, all, allSent, blocks: [{ pid, s0, s1, state, scrollX, hPx, hStr,
// gapPx, gap, role, key, keyBytes, html (inner nodes; null: held) }] }
export function decodeResult(frame, html, generationOffset = 0) {
  const u8 = frame instanceof Uint8Array ? frame : new Uint8Array(frame);
  const dv = new DataView(u8.buffer, u8.byteOffset, u8.byteLength);
  if (u8.byteLength < 12 || u8[0] !== 0x54 || u8[1] !== 0x53 || u8[2] !== 0x52 || u8[3] !== 0x52)
    throw new Error('RenderResult: bad frame');
  const hl = dv.getUint32(4, true);
  if (8 + hl + 4 > u8.byteLength) throw new Error('RenderResult: truncated head');
  const head = JSON.parse(utf8.decode(u8.subarray(8, 8 + hl)));
  if (generationOffset && typeof head.generation === 'number') head.generation += generationOffset;
  let at = 8 + hl;
  const n = dv.getUint32(at, true);
  at += 4;
  if (at + 56 * n > u8.byteLength) throw new Error('RenderResult: truncated table');
  // the inner HTML, sliced per block (offsets are in UTF-16 units)
  const all = html ?? utf8.decode(u8.subarray(at + 56 * n));
  const blocks = new Array(n);
  let allSent = true;
  for (let i = 0; i < n; i++, at += 56) {
    const state = dv.getUint32(at + 12, true);
    const hPx = dv.getFloat64(at + 16, true);
    const gapPx = dv.getFloat64(at + 24, true);
    const off = dv.getUint32(at + 48, true), len = dv.getUint32(at + 52, true);
    const sent = len > 0 || (state & 512) !== 0;
    blocks[i] = {
      pid: dv.getUint32(at, true), s0: dv.getUint32(at + 4, true), s1: dv.getUint32(at + 8, true),
      state, scrollX: (state & 256) !== 0,
      hPx, gapPx,
      hStr: head.heights?.[i] ?? `${hPx}px`,
      gap: head.gaps?.[i] ?? '',
      role: head.roles?.[i] ?? '',
      key: hex(u8, at + 32), keyBytes: u8.slice(at + 32, at + 48),
      html: sent ? all.slice(off, off + len) : null,
    };
    allSent = allSent && sent;
  }
  return { head, all, allSent, blocks };
}

// A commit target: one container, its root element and the blocks it holds.
export function createSession(container) {
  return {
    container, root: null, rootTag: '', blocks: [], bodies: new Map(),
    generation: 0, head: null, sheet: null, sheetTarget: null,
    styleEl: null, styleTarget: null, cssText: '',
  };
}

// (plan P3-06) nodes the shell owns inside a container (a behaviour's
// overlay) carry data-tsr-shell: a whole-view swap keeps them
const shellOwned = (n) => n.nodeType === 1 && n.hasAttribute('data-tsr-shell');
function replaceView(container, root, html) {
  if (root && root.parentNode === container) root.remove();
  else for (const n of [...container.childNodes]) if (!shellOwned(n)) n.remove();
  container.insertAdjacentHTML('afterbegin', html);
  return container.firstElementChild;
}

// the keys a session holds, for the next request (16 bytes each)
export function heldKeys(session) {
  const out = new Uint8Array(16 * session.blocks.length);
  session.blocks.forEach((b, i) => out.set(b.keyBytes, 16 * i));
  return out;
}

// the session's document as the canonical HTML string (handle.html)
export function sessionHtml(session) {
  let s = session.rootTag + '\n';
  for (const b of session.blocks) s += blockOpenTag(b) + (session.bodies.get(b.key) ?? '') + '</div>\n';
  return s + '</div>\n';
}

// a frame that names a key the session does not hold (a result computed
// against keys it dropped): the caller asks again holding nothing
export class StaleKeys extends Error {}

// (plan P3-19; design T7 S11) the container's content-height factors on the
// root: the contract's --tsr-lh-* (a run's line box is its content area)
const LH_VARS = { body: '--tsr-lh-body', cjk: '--tsr-lh-cjk', mono: '--tsr-lh-mono', monoCjk: '--tsr-lh-monocjk' };
function applyContainer(session, head) {
  const lh = head?.container?.lh;
  if (!lh || !session.root) return;
  for (const [k, v] of Object.entries(LH_VARS))
    if (typeof lh[k] === 'number') session.root.style.setProperty(v, String(lh[k]));
}

export function commit(session, result) {
  const r = commitFrame(session, result);
  if (!r.ignored) {
    applyStyles(session, session.head?.styles);
    applyContainer(session, session.head);
  }
  return r;
}

function commitFrame(session, result) {
  const { head, blocks } = result;
  if (head.generation <= session.generation)
    return { ranges: [], kept: session.blocks.length, rebuilt: false, ignored: true };
  for (const b of blocks)
    if (b.html === null && !session.bodies.has(b.key)) throw new StaleKeys(`RenderResult: key ${b.key} not held`);
  const innerOf = (b) => b.html ?? session.bodies.get(b.key) ?? '';
  const htmlOf = (b) => blockOpenTag(b) + innerOf(b) + '</div>\n';
  const old = session.blocks;
  const root = session.root;
  // the blocks held are still the root's children, in order (anything else:
  // rebuild the whole view)
  let intact = !!root && root.isConnected && session.rootTag === head.root && root.parentNode === session.container &&
    root.children.length === old.length;
  for (let i = 0; intact && i < old.length; i++) intact = root.children[i] === old[i].el;
  const bodies = new Map();
  for (const b of blocks) bodies.set(b.key, innerOf(b));
  // the order-preserving prefix and suffix on key; the middle is replaced
  let pre = 0, suf = 0;
  if (intact) {
    while (pre < old.length && pre < blocks.length && old[pre].key === blocks[pre].key) pre++;
    while (suf < old.length - pre && suf < blocks.length - pre &&
           old[old.length - 1 - suf].key === blocks[blocks.length - 1 - suf].key) suf++;
  }
  // nothing held in place, or nothing kept (a relayout): one swap of the view
  if (!intact || pre + suf === 0) {
    let html = head.root + '\n';
    for (const b of blocks) html += htmlOf(b);
    session.root = replaceView(session.container, root, html + '</div>\n');
    session.rootTag = head.root;
    session.head = head;
    const kids = session.root.children;
    for (let i = 0; i < blocks.length; i++) {
      blocks[i].el = kids[i];
      blocks[i].html = undefined;
    }
    session.blocks = blocks;
    session.bodies = bodies;
    session.generation = head.generation;
    return { ranges: [{ oldPids: old.map((b) => b.pid), newPids: blocks.map((b) => b.pid) }], kept: 0, rebuilt: true };
  }
  const next = new Array(blocks.length);
  const place = (i, el, was) => {  // update positional metadata & DOM properties directly
    const b = blocks[i], o = el.dataset;
    if (was.pid !== b.pid) o.pid = String(b.pid);
    if (was.s0 !== b.s0) o.s0 = String(b.s0);
    if (was.role !== b.role) {
      if (b.role) o.role = b.role;
      else el.removeAttribute('data-role');
    }
    if (was.hStr !== b.hStr) el.style.height = b.hStr;
    if (was.gap !== b.gap) el.style.marginBottom = b.gap || '';
    if (was.scrollX !== b.scrollX) el.style.overflowX = b.scrollX ? 'auto' : '';
    b.el = el;
    b.html = undefined;
    next[i] = b;
  };
  for (let i = 0; i < pre; i++) place(i, old[i].el, old[i]);
  for (let k = 0; k < suf; k++) place(blocks.length - suf + k, old[old.length - suf + k].el, old[old.length - suf + k]);
  if (old.length - suf > pre) {  // the old middle at once (a Range: no per-node removal cost)
    const range = document.createRange();
    range.setStartBefore(old[pre].el);
    range.setEndAfter(old[old.length - suf - 1].el);
    range.deleteContents();
  }
  let mid = '';
  for (let i = pre; i < blocks.length - suf; i++) mid += htmlOf(blocks[i]);
  if (mid) {
    const ref = suf ? next[blocks.length - suf].el : null;
    if (ref) ref.insertAdjacentHTML('beforebegin', mid);
    else root.insertAdjacentHTML('beforeend', mid);
    const kids = root.children;
    for (let i = pre; i < blocks.length - suf; i++) {
      blocks[i].el = kids[i];
      blocks[i].html = undefined;
      next[i] = blocks[i];
    }
  }
  session.blocks = next;
  session.bodies = bodies;
  session.generation = head.generation;
  session.head = head;
  const replaced = old.length - pre - suf > 0 || blocks.length - pre - suf > 0;
  return {
    ranges: replaced ? [{ oldPids: old.slice(pre, old.length - suf).map((b) => b.pid),
                          newPids: blocks.slice(pre, blocks.length - suf).map((b) => b.pid) }] : [],
    kept: pre + suf, pre, suf, rebuilt: false,
  };
}

// handle.offsetAt(node, offset): the source byte of a DOM position — its
// block's base plus its nearest source-anchored element's start — or null
export function offsetAt(session, node) {
  const el = node?.nodeType === 1 ? node : node?.parentElement;
  if (!el) return null;
  const block = session.blocks.find((b) => b.el === el || b.el.contains(el));
  if (!block) return null;
  const anchored = el.closest('[data-s]');
  const rel = anchored && block.el.contains(anchored) ? +anchored.dataset.s : 0;
  return block.s0 + rel;
}

// handle.elementsAt(byte): the elements that show a source byte — the lines
// of its block whose source range holds it, else the block
export function elementsAt(session, byte) {
  const block = session.blocks.find((b) => b.s0 <= byte && byte < Math.max(b.s1, b.s0 + 1)) ??
    [...session.blocks].reverse().find((b) => b.s0 <= byte);
  if (!block) return [];
  const rel = byte - block.s0;
  const lines = [...block.el.querySelectorAll(':scope > [data-s][data-e]')]
    .filter((l) => +l.dataset.s <= rel && rel < +l.dataset.e);
  return lines.length ? lines : [block.el];
}
