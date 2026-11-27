// Built-in providers of text measurement (plan P3-21; v2 Phase 1B):
// groups by metric key, keys by lang+dppx, and delegates OpenType `features`
// rows to the main-thread `measureTextDom` capability when available.
import { CanvasMeasurer } from '../../../worker/canvas_measure.mjs';

const styleOf = (mk) => ({
  family: (mk.stack && String(mk.stack).trim()) || 'serif',
  sizePx: mk.sizePx,
  weight: mk.weight,
  italic: mk.italic,
  lang: mk.lang ?? '',
  dppx: mk.dppx ?? 1,
  features: mk.features ?? '',
});

const groupByMk = (rows) => {
  const byMk = new Map();
  for (const r of rows) {
    let g = byMk.get(r.mk);
    if (!g) byMk.set(r.mk, (g = []));
    g.push(r);
  }
  return byMk;
};

export function canvasProviders(measurer = new CanvasMeasurer()) {
  const measureFeatureBatch = async (kind, featRows, mks, capability) => {
    if (!featRows.length || !capability) return null;
    try {
      const items = featRows.map((r) => {
        const mk = mks[r.mk];
        return {
          style: styleOf(mk),
          ...(kind === 'width' ? { text: r.text } : {}),
        };
      });
      const ans = await capability('measureTextDom', { kind, items }, 4000);
      if (!Array.isArray(ans) || ans.length !== featRows.length) return null;
      return ans;
    } catch {
      return null;
    }
  };

  return {
    textWidth: {
      async resolve(rows, { req, tm, capability }) {
        if (tm) tm.words = (tm.words ?? 0) + rows.length;
        const out = new Array(rows.length);
        const indexOf = new Map();
        rows.forEach((r, idx) => indexOf.set(r, idx));
        const featRows = [];
        const canvasGroups = [];
        for (const [mkId, group] of groupByMk(rows)) {
          const mk = req.mks[mkId];
          if (mk.features && capability) featRows.push(...group);
          else canvasGroups.push([mk, group]);
        }
        if (featRows.length) {
          const domAns = await measureFeatureBatch('width', featRows, req.mks, capability);
          if (domAns) {
            featRows.forEach((r, i) => {
              out[indexOf.get(r)] = { resId: r.resId, px: domAns[i].px };
            });
          } else {
            for (const [mkId, group] of groupByMk(featRows)) canvasGroups.push([req.mks[mkId], group]);
          }
        }
        const seen = new Map();
        for (const [mk, group] of canvasGroups) {
          measurer.setStyle(styleOf(mk));
          const prefix = `${measurer.fontKey}\0${mk.lang ?? ''}\0${mk.dppx ?? 1}\0${mk.features ?? ''}\0`;
          for (const r of group) {
            const k = prefix + r.text;
            let px = seen.get(k);
            if (px === undefined) seen.set(k, (px = measurer.width(r.text)));
            out[indexOf.get(r)] = { resId: r.resId, px };
          }
        }
        return out;
      },
    },
    fontVmet: {
      async resolve(rows, { req, capability }) {
        const out = new Array(rows.length);
        const indexOf = new Map();
        rows.forEach((r, idx) => indexOf.set(r, idx));
        const featRows = [];
        const canvasGroups = [];
        for (const [mkId, group] of groupByMk(rows)) {
          const mk = req.mks[mkId];
          if (mk.features && capability) featRows.push(...group);
          else canvasGroups.push([mkId, mk, group]);
        }
        if (featRows.length) {
          const domAns = await measureFeatureBatch('vmet', featRows, req.mks, capability);
          if (domAns) {
            featRows.forEach((r, i) => {
              out[indexOf.get(r)] = { resId: r.resId, asc: domAns[i].ascent, desc: domAns[i].descent };
            });
          } else {
            for (const [mkId, group] of groupByMk(featRows)) canvasGroups.push([mkId, req.mks[mkId], group]);
          }
        }
        const seen = new Map();
        for (const [, mk, group] of canvasGroups) {
          measurer.setStyle(styleOf(mk));
          const k = `${measurer.fontKey}\0${mk.lang ?? ''}\0${mk.dppx ?? 1}\0${mk.features ?? ''}`;
          let m = seen.get(k);
          if (!m) seen.set(k, (m = measurer.vmet()));
          for (const r of group) out[indexOf.get(r)] = { resId: r.resId, asc: m.ascent, desc: m.descent };
        }
        return out;
      },
    },
    fontInk: {
      async resolve(rows, { req, capability }) {
        const out = new Array(rows.length);
        const indexOf = new Map();
        rows.forEach((r, idx) => indexOf.set(r, idx));
        const featRows = [];
        const canvasGroups = [];
        for (const [mkId, group] of groupByMk(rows)) {
          const mk = req.mks[mkId];
          if (mk.features && capability) featRows.push(...group);
          else canvasGroups.push([mkId, mk, group]);
        }
        if (featRows.length) {
          const domAns = await measureFeatureBatch('ink', featRows, req.mks, capability);
          if (domAns) {
            featRows.forEach((r, i) => {
              out[indexOf.get(r)] = { resId: r.resId, asc: domAns[i].ascent, desc: domAns[i].descent };
            });
          } else {
            for (const [mkId, group] of groupByMk(featRows)) canvasGroups.push([mkId, req.mks[mkId], group]);
          }
        }
        const seen = new Map();
        for (const [, mk, group] of canvasGroups) {
          measurer.setStyle(styleOf(mk));
          const k = `${measurer.fontKey}\0${mk.lang ?? ''}\0${mk.dppx ?? 1}\0${mk.features ?? ''}`;
          let m = seen.get(k);
          if (!m) seen.set(k, (m = measurer.ink()));
          for (const r of group) out[indexOf.get(r)] = { resId: r.resId, asc: m.ascent, desc: m.descent };
        }
        return out;
      },
    },
  };
}
