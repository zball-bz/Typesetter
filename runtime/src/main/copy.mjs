// Copy (document-model §9.3, normative; plan P3-07, design T7 "ContentText
// projection + CopyPolicy"): CONTENT text from the typeset DOM. The engine
// decides what copy takes of each run and encodes it; this is the DOM
// mirror, a plain concatenator.

const SEP = { space: ' ', none: '', tab: '\t', row: '\n', para: '\n\n' };
const sepOf = (line) => SEP[line.dataset.join] ?? '\n';

// the block a line belongs to (its identity across a sheet cut: data-b)
function blockOf(line) {
  const b = line.closest('.tsr-para, .tsr-band');
  if (!b) return null;
  return b.classList.contains('tsr-band') ? `b${b.dataset.b}` : b;
}

// the selected part of a text node
function selected(range, tn) {
  if (!range.intersectsNode(tn)) return '';
  let text = tn.data;
  if (range.endContainer === tn) text = text.slice(0, range.endOffset);
  if (range.startContainer === tn) text = text.slice(range.startOffset);
  return text;
}

function atContentBoundary(node, target, offset, forward) {
  let cur = target;
  if (cur.nodeType === 3) {
    if (forward ? offset < cur.data.length : offset > 0) return false;
  } else {
    const ch = cur.childNodes;
    for (let i = forward ? offset : 0, end = forward ? ch.length : offset; i < end; i++) {
      if (ch[i].nodeType !== 3 || ch[i].data.length > 0) return false;
    }
  }
  while (cur && cur !== node) {
    let sib = forward ? cur.nextSibling : cur.previousSibling;
    while (sib) {
      if (sib.nodeType !== 3 || sib.data.length > 0) return false;
      sib = forward ? sib.nextSibling : sib.previousSibling;
    }
    cur = cur.parentNode;
  }
  return true;
}

// True when `range` strictly overlaps `node`'s contents (excluding 0-width
// boundary touches at node start or end, including offset 0 in a first child text node).
function rangeHitsNode(range, node) {
  if (!range.intersectsNode(node)) return false;
  const r = node.ownerDocument.createRange();
  r.selectNodeContents(node);
  // WHATWG Range.compareBoundaryPoints:
  // START_TO_END compares this.end vs source.start; END_TO_START compares this.start vs source.end.
  if (range.compareBoundaryPoints(Range.START_TO_END, r) <= 0) return false;
  if (range.compareBoundaryPoints(Range.END_TO_START, r) >= 0) return false;
  if (node.contains(range.endContainer) && atContentBoundary(node, range.endContainer, range.endOffset, false))
    return false;
  if (node.contains(range.startContainer) && atContentBoundary(node, range.startContainer, range.startOffset, true))
    return false;
  return true;
}

// a line's items (its runs, not the gutter marker or an empty anchor), and
// what copy takes of them in the range: null when every item is omitted;
// first / last: the copy group its first and last kept items belong to.
function lineText(line, range, groups, block) {
  let text = '', items = 0, kept = 0, first, last;
  const visitRun = (node) => {
    const syn = node.dataset.syn;
    if (syn === 'anchor' || node.classList.contains('tsr-marker')) return;
    if (syn !== undefined) {
      items++;
      const copy = node.dataset.copy;
      if (copy === undefined) return;  // omitted
      const g = node.dataset.copyGroup ?? null;
      if (!kept++) first = g;
      last = g;
      if (!rangeHitsNode(range, node)) return;
      if (g !== null) {
        let seen = groups.get(block);
        if (!seen) groups.set(block, (seen = new Set()));
        if (seen.has(g)) return;
        seen.add(g);
      }
      text += copy;
      return;
    }
    let hasNestedRun = false;
    for (const ch of node.children) {
      if (ch.dataset?.syn !== undefined || ch.classList?.contains('tsr-r') || ch.classList?.contains('tsr-math')) {
        hasNestedRun = true;
        visitRun(ch);
      }
    }
    if (!hasNestedRun) {
      items++;
      if (!kept++) first = null;
      last = null;
      for (const tn of node.childNodes) if (tn.nodeType === Node.TEXT_NODE) text += selected(range, tn);
    } else {
      for (const ch of node.childNodes) {
        if (ch.nodeType === Node.TEXT_NODE && ch.data) {
          items++;
          if (!kept++) first = null;
          last = null;
          text += selected(range, ch);
        }
      }
    }
  };
  for (const run of line.children) visitRun(run);
  if (items > 0 && kept === 0) return null;
  return { text, first: first ?? null, last: last ?? null };
}

// The content text of a range in a view (a commit root, a print root),
// or null when the range holds no typeset line — not ours: native copy
// applies (a semantic page with marked generated text excepted, below).
export function contentTextFromRange(range, root) {
  return contentBlocksFromRange(range, root)?.join('\n\n') ?? semanticText(range, root);
}

// The same projection one block at a time: the content text of each block
// the range meets, in order (a change of block is the '\n\n' above), or null
// when the range holds no typeset line. The a11y text layer reads it.
export function contentBlocksFromRange(range, root) {
  const anc = range.commonAncestorContainer?.nodeType === 1
    ? range.commonAncestorContainer
    : range.commonAncestorContainer?.parentElement;
  const scope = anc && root.contains(anc) ? anc : root;
  const rawLines = scope.classList?.contains('tsr-line') ? [scope] : [...scope.querySelectorAll('.tsr-line')];
  let lines = rawLines.filter((l) => rangeHitsNode(range, l));
  if (!lines.length) return null;
  if (lines.some((l) => l.dataset.track !== 'sidecar')) lines = lines.filter((l) => l.dataset.track !== 'sidecar');
  const groups = new Map(), blocks = [];
  let prev = null, prevBlock = null, prevLast = null;
  for (const line of lines) {
    const block = blockOf(line);
    const t = lineText(line, range, groups, block);
    if (t === null) continue;
    if (prev === null || block !== prevBlock) blocks.push('');
    else if (prevLast === null || prevLast !== t.first) blocks[blocks.length - 1] += sepOf(prev);
    blocks[blocks.length - 1] += t.text;
    prev = line;
    prevBlock = block;
    prevLast = t.last;
  }
  return blocks;
}

// The semantic page (D-R06): its generated text says what copy takes as the
// typeset view does (data-syn, data-copy). A range holding any is copied as
// the browser would copy it without them; else native copy (null).
function semanticText(range, root) {
  if (!root.querySelector?.('[data-syn], [data-copy]')) return null;
  for (let n = range.commonAncestorContainer; n && n !== root; n = n.parentNode)
    if (n.nodeType === 1 && (n.dataset.syn !== undefined || n.dataset.copy !== undefined)) return n.dataset.copy ?? '';
  const frag = range.cloneContents();
  const marked = frag.querySelectorAll('[data-syn], [data-copy]');
  if (!marked.length) return null;
  for (const el of marked) {
    if (!frag.contains(el)) continue;
    if (el.dataset.copy !== undefined) el.replaceWith(el.dataset.copy);
    else el.remove();
  }
  const box = document.createElement('div');
  const ancEl = range.commonAncestorContainer?.nodeType === 1
    ? range.commonAncestorContainer
    : range.commonAncestorContainer?.parentElement;
  const inPre = !!ancEl?.closest?.('pre');
  box.style.cssText = `position:fixed;left:-99999px;top:0;white-space:${inPre ? 'pre' : 'normal'}`;
  box.appendChild(frag);
  document.body.appendChild(box);
  const text = box.innerText;
  box.remove();
  return text;
}

// Installs the clipboard interception on a container (the core copy
// contract: replaceable, never absent); returns the uninstaller.
export function installCopy(container) {
  const handler = (e) => {
    const sel = container.ownerDocument.getSelection();
    if (!sel || sel.rangeCount === 0 || sel.isCollapsed) return;
    const parts = [];
    for (let i = 0; i < sel.rangeCount; i++) {
      const r = sel.getRangeAt(i);
      if (r.collapsed) continue;
      const t = contentTextFromRange(r, container);
      if (t !== null) parts.push(t);
    }
    if (!parts.length) return;  // not ours: native copy
    e.clipboardData.setData('text/plain', parts.join('\n\n'));
    e.preventDefault();
  };
  container.addEventListener('copy', handler);
  return () => container.removeEventListener('copy', handler);
}
