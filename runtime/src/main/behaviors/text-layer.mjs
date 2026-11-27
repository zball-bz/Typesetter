// a11y.textLayer (plan P3-27; design T7 "ContentText projection"): the
// typeset lines are hidden from assistive technology and a visually hidden
// copy of the view's content text — the copy projection, one paragraph per
// block — stands in for them, so a screen reader reads words, not lines,
// hyphens, markers and equation numbers. Incrementally updates changed block
// entries across commits and removes aria-hidden on uninstall.
export function textLayer() {
  return {
    name: 'textLayer',
    css: '.tsr-sr { position: absolute; width: 1px; height: 1px; margin: -1px; padding: 0; border: 0;' +
         ' overflow: hidden; clip-path: inset(50%); white-space: pre-wrap; }',
    install(ctx) {
      let layer = null;
      let entries = [];  // [{ el, p }] aligned with ctx.root().children when built incrementally
      const blockPara = (el) => {
        const range = document.createRange();
        range.selectNodeContents(el);
        const blocks = ctx.ops.contentBlocks(range);
        if (!blocks || !blocks.length || (blocks.length === 1 && blocks[0] === '')) return null;
        const p = document.createElement('p');
        p.textContent = blocks.join('\n\n');
        return p;
      };
      const rebuildAll = (root) => {
        const kids = [...root.children];
        entries = kids.map((el) => ({ el, p: blockPara(el) }));
        layer.replaceChildren(...entries.map((e) => e.p).filter(Boolean));
      };
      const run = (_ranges, info) => {
        const root = ctx.root();
        if (!root || !ctx.setting('a11y.textLayer')) {
          if (layer) root?.removeAttribute('aria-hidden');
          layer?.remove();
          layer = null;
          entries = [];
          return;
        }
        root.setAttribute('aria-hidden', 'true');
        if (!layer) {
          layer = document.createElement('div');
          layer.className = 'tsr-sr';
          layer.dataset.tsrShell = 'text-layer';
          ctx.overlay.appendChild(layer);
          rebuildAll(root);
          return;
        }
        if (!info || info.rebuilt || typeof info.pre !== 'number' || typeof info.suf !== 'number') {
          rebuildAll(root);
          return;
        }
        const kids = root.children;
        const { pre, suf } = info;
        if (entries.length - suf < pre || kids.length - suf < pre) {
          rebuildAll(root);
          return;
        }
        const oldMidEnd = entries.length - suf;
        for (let i = pre; i < oldMidEnd; i++) entries[i].p?.remove();
        let nextRef = null;
        for (let i = oldMidEnd; i < entries.length; i++) {
          if (entries[i].p) { nextRef = entries[i].p; break; }
        }
        const midEntries = [];
        const newMidEnd = kids.length - suf;
        for (let i = pre; i < newMidEnd; i++) {
          const el = kids[i];
          const p = blockPara(el);
          if (p) layer.insertBefore(p, nextRef);
          midEntries.push({ el, p });
        }
        const nextEntries = [
          ...entries.slice(0, pre),
          ...midEntries,
          ...entries.slice(oldMidEnd),
        ];
        // Update el references in case suffix elements kept in place shifted indices
        for (let i = 0; i < nextEntries.length; i++) nextEntries[i].el = kids[i];
        entries = nextEntries;
      };
      run(null, null);
      ctx.onCommit(run);
      return () => {
        ctx.root()?.removeAttribute('aria-hidden');
        layer?.remove();
        layer = null;
        entries = [];
      };
    },
  };
}
