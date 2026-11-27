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

export function print(defaults = {}) {
  return {
    name: 'print',
    install(ctx) {
      let active = null;  // { root, style, timer, onAfter } while a print runs
      let disposed = false;
      const cleanup = () => {
        if (!active) return;
        clearTimeout(active.timer);
        if (active.onAfter) window.removeEventListener('afterprint', active.onAfter);
        active.root.remove();
        active.style.remove();
        active = null;
      };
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
        cleanup();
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
        let timer = null, onAfter = null;
        active = { root, style, timer: null, onAfter: null };
        try { await document.fonts.ready; } catch { /* print what settled */ }
        if (disposed || active?.root !== root) {
          root.remove();
          style.remove();
          return { html };
        }
        await new Promise((resolve) => {
          onAfter = () => resolve();
          timer = setTimeout(resolve, 120000);
          active.timer = timer;
          active.onAfter = onAfter;
          window.addEventListener('afterprint', onAfter, { once: true });
          window.print();
        });
        if (active?.root === root) cleanup();
        return { html };
      });
      return () => {
        disposed = true;
        cleanup();
      };
    },
  };
}
