// print (plan P3-06; design T7 "Shell core + Behavior registry"):
// print-to-PDF is the browser's print engine over the engine's paged
// layout. The sheets come from ops.paginate — a fork of the document at the
// page measure — under an id prefix of their own, so they never share an id
// with the live view; they are injected into the PARENT document under a
// unique print root that @media print shows alone.
const LAYER_ORDER = '@layer tsr-theme, tsr-contract, tsr-metrics, tsr-behaviors;\n';
const LH_VARS = { body: '--tsr-lh-body', cjk: '--tsr-lh-cjk', mono: '--tsr-lh-mono', monoCjk: '--tsr-lh-monocjk' };
let printSeq = 0;

// a prefix no live id starts with and that starts no live id: the two id
// sets cannot meet, whatever the labels
export function derivedPrefix(prefix) {
  for (const c of 'pqrstuvwxyz') {
    const q = `tsr${c}-`;
    if (!q.startsWith(prefix) && !prefix.startsWith(q)) return q;
  }
  return `${prefix}print-`;
}

const activePrints = new WeakMap(); // Document → current { root, style, finish }

export function print(defaults = {}) {
  return {
    name: 'print',
    install(ctx) {
      let ownActive = null;
      let disposed = false;
      ctx.expose('print', async (opts = {}) => {
        if (disposed) return { html: '' };
        const o = { ...defaults, ...opts };
        const pageWidthPx = o.pageWidthPx ?? ctx.setting('page.width');
        const pageHeightPx = o.pageHeightPx ?? ctx.setting('page.height');
        const marginPx = o.marginPx ?? ctx.setting('page.margin');
        // the sheet: the content plus its margins on every side
        const sheetW = pageWidthPx + 2 * marginPx, sheetH = pageHeightPx + 2 * marginPx;
        const { html, paintCss = '', container = null } = await ctx.ops.paginate({
          pageWidthPx, pageHeightPx, idPrefix: derivedPrefix(ctx.setting('render.idPrefix')),
        });
        if (disposed) return { html };
        activePrints.get(document)?.finish();
        ownActive?.finish();
        const printId = String(++printSeq);
        const style = document.createElement('style');
        style.dataset.tsrPrint = 'style';
        // Clamp margins so content box clears sheets with >=3px slack on both
        // axes (Gecko fragments with zero overflow tolerance), and wrap print
        // rules cleanly with Layer 1/2 paintCss from ops.paginate.
        const mx = Math.max(0, Math.min(marginPx, Math.floor((sheetW - pageWidthPx - 3) / 2)));
        const my = Math.max(0, Math.min(marginPx, Math.floor((sheetH - pageHeightPx - 3) / 2)));
        style.textContent =
          LAYER_ORDER +
          (paintCss ? `${paintCss}\n` : '') +
          `@page { size: ${sheetW}px ${sheetH}px; margin: ${my}px ${mx}px }` +
          `[data-tsr-print] { display: none; }` +
          `@media print {` +
          ` body { margin: 0 !important; }` +
          ` body > :not([data-tsr-print="root"][data-tsr-print-id="${printId}"]) { display: none !important; }` +
          ` [data-tsr-print="root"][data-tsr-print-id="${printId}"] { display: block !important; }` +
          ` .tsr-sheet { break-after: page; page-break-after: always; }` +
          ` .tsr-sheet:last-child { break-after: auto; page-break-after: auto; }` +
          `}`;
        document.head.appendChild(style);
        const root = document.createElement('div');
        root.dataset.tsrPrint = 'root';
        root.dataset.tsrPrintId = printId;
        // the measure/render contract, as on the live container
        ctx.applyContract(root);
        root.innerHTML = html;
        const pagedDoc = root.firstElementChild;
        if (pagedDoc && container?.lh) {
          for (const [k, v] of Object.entries(LH_VARS))
            if (typeof container.lh[k] === 'number') pagedDoc.style.setProperty(v, String(container.lh[k]));
        }
        document.body.appendChild(root);
        let settled = false;
        let timer = null, onAfter = null;
        let entry = null;
        let finishWait = () => {};
        const finish = () => {
          if (settled) return;
          settled = true;
          clearTimeout(timer);
          if (onAfter) window.removeEventListener('afterprint', onAfter);
          root.remove();
          style.remove();
          if (activePrints.get(document) === entry) activePrints.delete(document);
          if (ownActive === entry) ownActive = null;
          finishWait();
        };
        entry = { root, style, finish };
        activePrints.set(document, entry);
        ownActive = entry;
        try { await document.fonts.ready; } catch { /* print what settled */ }
        if (disposed || activePrints.get(document) !== entry) {
          finish();
          return { html };
        }
        await new Promise((resolve) => {
          finishWait = resolve;
          onAfter = finish;
          timer = setTimeout(finish, 120000);
          window.addEventListener('afterprint', onAfter, { once: true });
          window.print();
        });
        finish();
        return { html };
      });
      return () => {
        disposed = true;
        ownActive?.finish();
      };
    },
  };
}
