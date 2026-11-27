// The built-in host-box provider (plan P3-28; design T9 M11; v2 Phase 1B):
// batches uncached host-measured raw boxes via `measureHtmlBatch` capability
// (falling back cleanly to per-item `measureHtml`).
export function htmlBoxProvider({ timeoutMs = 4000 } = {}) {
  const norm = (got) => (got && Number.isFinite(got.h) && got.h >= 0
    ? { h: got.h, baseline: Number.isFinite(got.baseline) ? got.baseline : got.h }
    : { failed: true });

  return {
    match: (row) => row.kind !== 0,
    async resolve(rows, { host, capability, scope }) {
      const results = new Array(rows.length);
      const misses = [];
      const missByKey = new Map();
      for (let i = 0; i < rows.length; i++) {
        const r = rows[i];
        const key = `html-box\0${scope ?? ''}\0${r.availPx}\0${r.ref}`;
        const hit = host.cache.get(key);
        if (hit && host.cache.fresh(hit)) {
          results[i] = hit.value;
          continue;
        }
        let m = missByKey.get(key);
        if (!m) {
          m = { key, r, indices: [] };
          missByKey.set(key, m);
          misses.push(m);
        }
        m.indices.push(i);
      }

      if (misses.length) {
        let batchGot = null;
        if (capability) {
          batchGot = await capability(
            'measureHtmlBatch',
            { items: misses.map((m) => ({ html: m.r.ref, widthPx: m.r.availPx, scope })), scope },
            timeoutMs
          ).catch(() => null);
        }
        if (Array.isArray(batchGot) && batchGot.length === misses.length) {
          misses.forEach((m, k) => {
            const v = norm(batchGot[k]);
            host.cache.set(m.key, v, { failed: !!v.failed });
            for (const idx of m.indices) results[idx] = v;
          });
        } else {
          await Promise.all(misses.map(async (m) => {
            const got = capability
              ? await capability('measureHtml', { html: m.r.ref, widthPx: m.r.availPx, scope }, timeoutMs).catch(() => null)
              : null;
            const v = norm(got);
            host.cache.set(m.key, v, { failed: !!v.failed });
            for (const idx of m.indices) results[idx] = v;
          }));
        }
      }

      return rows.map((r, i) => {
        const v = results[i];
        return v?.failed
          ? { resId: r.resId, w: 0, h: 0, baseline: 0, failed: true, msg: 'measureHtml failed' }
          : { resId: r.resId, w: r.availPx, h: v.h, baseline: v.baseline };
      });
    },
  };
}
