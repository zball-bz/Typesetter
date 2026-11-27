// refPreview (plan P3-06; design T7 "Shell core + Behavior registry"):
// hovering or focusing a reference shows what it names — a footnote's body —
// in a popup. Supports hover bridge, viewport flip, Escape dismiss,
// scrollable containers, and aria-describedby linkage.

export const REF_PREVIEW_CSS = `
.tsr-refpop { position: absolute; z-index: 20; box-sizing: border-box;
  width: max-content; max-width: 28em; max-height: 45vh;
  overflow: auto; padding: 0.5em 0.7em; font-size: 0.85em; line-height: 1.45;
  font-family: var(--tsr-pop-font, inherit); background: var(--tsr-pop-bg, #fffdf7);
  color: var(--tsr-pop-fg, #1c1c1a); border: 1px solid rgba(0,0,0,0.18);
  border-radius: 4px; box-shadow: 0 4px 14px rgba(0,0,0,0.12); white-space: normal; }
.tsr-refpop > :first-child { margin-top: 0; }
.tsr-refpop > :last-child { margin-bottom: 0; }
.tsr-refpop p { margin: 0.4em 0; }
@media (prefers-color-scheme: dark) {
  .tsr-refpop { background: var(--tsr-pop-bg, #2a2a28); color: var(--tsr-pop-fg, #e6e4dc);
    border-color: rgba(255,255,255,0.18); } }
`;

let popSeq = 0;
const containerPopIds = new WeakMap();

export function refPreview({ classes } = {}) {
  const wants = (ref) => !!ref && (classes ? classes.includes(ref.cls) : ref.preview === 'block');
  return {
    name: 'refPreview',
    css: REF_PREVIEW_CSS,
    install(ctx) {
      const face = [ctx.setting('fonts.body'), ctx.setting('fonts.cjk')].filter(Boolean).join(', ');
      let pop = null, current = null, ariaTarget = null, ticket = 0, hideTimer = null;
      const cancelHide = () => {
        if (hideTimer !== null) { clearTimeout(hideTimer); hideTimer = null; }
      };
      const hide = () => {
        cancelHide();
        ticket++;
        if (ariaTarget && pop?.id && ariaTarget.getAttribute('aria-describedby') === pop.id) {
          ariaTarget.removeAttribute('aria-describedby');
        }
        ariaTarget = null;
        pop?.remove();
        pop = null;
        current = null;
      };
      const scheduleHide = () => {
        cancelHide();
        hideTimer = setTimeout(hide, 120);
      };
      const refOf = (t) => {
        const a = t?.closest?.('a[href]');
        if (!a || !ctx.root()?.contains(a)) return null;
        const ref = ctx.refAt(a);
        return wants(ref) ? { a, ref } : null;
      };
      const inPop = (t) => !!pop && pop.contains(t);
      const place = (a) => {
        // Compute maxWidth before reading popup dimensions (single read after write)
        const em = (parseFloat(getComputedStyle(ctx.container).fontSize) || 16) * 0.85;
        const or = ctx.overlay.getBoundingClientRect();
        const cr = ctx.container.getBoundingClientRect();
        const mr = a.getBoundingClientRect();
        const docW = document.documentElement.clientWidth;
        const docH = document.documentElement.clientHeight;
        const lo = Math.max(cr.left, 0), hi = Math.min(cr.right, docW);
        pop.style.maxWidth = `${Math.max(0, Math.min(28 * em, hi - lo))}px`;
        const pw = pop.offsetWidth, ph = pop.offsetHeight;
        const left = Math.max(lo, Math.min(mr.left, hi - pw));
        const fitsBelow = mr.bottom + 6 + ph <= docH || mr.top - 6 - ph < 0;
        const top = fitsBelow ? mr.bottom + 6 : mr.top - ph - 6;
        pop.style.left = `${left - or.left}px`;
        pop.style.top = `${top - or.top}px`;
      };
      const fill = async (hit) => {
        const mine = ++ticket;
        const frag = await ctx.ops.fragment(hit.ref.label);
        if (mine !== ticket || current !== hit.a) return;
        if (!frag?.html) { hide(); return; }
        if (!pop) {
          let popId = containerPopIds.get(ctx.container);
          if (!popId) {
            popId = `tsr-refpop-${++popSeq}`;
            containerPopIds.set(ctx.container, popId);
          }
          pop = document.createElement('div');
          pop.id = popId;
          pop.className = 'tsr-refpop';
          pop.setAttribute('role', 'tooltip');
          pop.style.setProperty('--tsr-pop-font', face);
          ctx.overlay.appendChild(pop);
        }
        if (ariaTarget !== hit.a) {
          if (ariaTarget?.getAttribute('aria-describedby') === pop.id) ariaTarget.removeAttribute('aria-describedby');
          hit.a.setAttribute('aria-describedby', pop.id);
          ariaTarget = hit.a;
        }
        pop.dataset.tsrPreview = hit.ref.cls;
        pop.innerHTML = frag.html;
        place(hit.a);
      };
      const show = (hit) => {
        cancelHide();
        if (current === hit.a) return;
        hide();
        current = hit.a;
        fill(hit);
      };
      ctx.listen(ctx.container, 'mouseover', (e) => {
        const hit = refOf(e.target);
        if (hit) show(hit);
        else if (inPop(e.target)) cancelHide();
        else if (current) scheduleHide();
      });
      ctx.listen(ctx.container, 'mouseout', (e) => {
        if ((refOf(e.target) || inPop(e.target)) && !refOf(e.relatedTarget) && !inPop(e.relatedTarget)) scheduleHide();
      });
      ctx.listen(ctx.container, 'focusin', (e) => { const hit = refOf(e.target); if (hit) show(hit); });
      ctx.listen(ctx.container, 'focusout', hide);
      ctx.listen(document, 'keydown', (e) => { if (e.key === 'Escape' && current) hide(); });
      ctx.listen(document, 'scroll', hide, { passive: true, capture: true });
      ctx.onCommit(() => {
        if (!current) return;
        if (!current.isConnected) { hide(); return; }
        const hit = refOf(current);
        if (hit) fill(hit);
        else hide();
      });
      return hide;
    },
  };
}
