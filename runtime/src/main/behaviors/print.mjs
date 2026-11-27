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
        if (disposed) return { html: '', pageGeom: null };
        const o = { ...defaults, ...opts };
        const hasExplicitW = Number.isFinite(o.pageWidthPx) && o.pageWidthPx > 0;
        const hasExplicitH = Number.isFinite(o.pageHeightPx) && o.pageHeightPx > 0;
        const hasExplicitM = Number.isFinite(o.marginPx) && o.marginPx >= 0;
        const { html, paintCss = '', pageGeom = null, container = null } = await ctx.ops.paginate({
          ...(hasExplicitW ? { pageWidthPx: o.pageWidthPx } : {}),
          ...(hasExplicitH ? { pageHeightPx: o.pageHeightPx } : {}),
          ...(hasExplicitM ? { marginPx: o.marginPx } : {}),
          idPrefix: derivedPrefix(ctx.setting('render.idPrefix')),
        });
        if (disposed) return { html, pageGeom };
        activePrints.get(document)?.finish();
        ownActive?.finish();
        const printId = String(++printSeq);
        const style = document.createElement('style');
        style.dataset.tsrPrint = 'style';
        const safePx = (v, fb = 0) => (Number.isFinite(v) && v >= 0 ? v : fb);
        const fallbackW = safePx(hasExplicitW ? o.pageWidthPx : ctx.setting('page.width'), 666);
        const fallbackH = safePx(hasExplicitH ? o.pageHeightPx : ctx.setting('page.height'), 960);
        const fallbackM = safePx(hasExplicitM ? o.marginPx : ctx.setting('page.margin'), 64);
        const printableW = pageGeom?.printableW > 0 ? safePx(pageGeom.printableW, fallbackW) : fallbackW;
        const printableH = pageGeom?.printableH > 0 ? safePx(pageGeom.printableH, fallbackH) : fallbackH;
        const rawSheetW = pageGeom?.sheetW > 0 ? safePx(pageGeom.sheetW, printableW + 2 * fallbackM) : (printableW + 2 * fallbackM);
        const rawSheetH = pageGeom?.sheetH > 0 ? safePx(pageGeom.sheetH, printableH + 2 * fallbackM) : (printableH + 2 * fallbackM);
        const mt = safePx(pageGeom ? pageGeom.marginTop : fallbackM, fallbackM);
        const mb = safePx(pageGeom ? pageGeom.marginBottom : fallbackM, fallbackM);
        const ml = safePx(pageGeom ? pageGeom.marginLeft : fallbackM, fallbackM);
        const mr = safePx(pageGeom ? pageGeom.marginRight : fallbackM, fallbackM);
        const mi = safePx(pageGeom ? pageGeom.marginInner : ml, ml);
        const mo = safePx(pageGeom ? pageGeom.marginOuter : mr, mr);
        // Enforce >=3px slack on both axes so Gecko never splits sheets over subpixel rounding.
        const maxHoriz = Math.max(0, Math.floor(rawSheetW - printableW - 3));
        const maxVert = Math.max(0, Math.floor(rawSheetH - printableH - 3));
        const clampPair = (a, b, cap) => {
          if (a + b <= cap) return [a, b];
          const s = cap / (a + b || 1);
          return [Math.floor(a * s), Math.floor(b * s)];
        };
        const [cssML, cssMR] = clampPair(ml, mr, maxHoriz);
        const [cssMT, cssMB] = clampPair(mt, mb, maxVert);
        const [cssInner, cssOuter] = clampPair(mi, mo, maxHoriz);
        const cssSheetW = safePx(Math.max(rawSheetW, printableW + cssML + cssMR + 3), rawSheetW);
        const cssSheetH = safePx(Math.max(rawSheetH, printableH + cssMT + cssMB + 3), rawSheetH);
        const mirroredCss = pageGeom?.mirrored === true
          ? ` @page :first { margin: ${cssMT}px ${cssOuter}px ${cssMB}px ${cssInner}px; }` +
            ` @page :right { margin: ${cssMT}px ${cssOuter}px ${cssMB}px ${cssInner}px; }` +
            ` @page :left { margin: ${cssMT}px ${cssInner}px ${cssMB}px ${cssOuter}px; }`
          : '';
        style.textContent =
          LAYER_ORDER +
          (paintCss ? `${paintCss}\n` : '') +
          `@page { size: ${cssSheetW}px ${cssSheetH}px; margin: ${cssMT}px ${cssMR}px ${cssMB}px ${cssML}px; }` +
          mirroredCss +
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
          return { html, pageGeom };
        }
        await new Promise((resolve) => {
          finishWait = resolve;
          onAfter = finish;
          timer = setTimeout(finish, 120000);
          window.addEventListener('afterprint', onAfter, { once: true });
          window.print();
        });
        finish();
        return { html, pageGeom };
      });
      return () => {
        disposed = true;
        ownActive?.finish();
      };
    },
  };
}
