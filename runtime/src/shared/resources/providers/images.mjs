// The built-in image-box provider (plan P3-21; design T9 A2 boxInfo; v2 Phase 1B):
// abortable fetch timeouts and stale-cancellation without poisoning cache.
import { sniffImageSize } from '../../../worker/image_sniff.mjs';
import { isSafeRemoteUrl } from '../locator.mjs';

export function imageProvider({ timeoutMs = 4000 } = {}) {
  return {
    match: (row) => row.kind === 0,
    async resolve(rows, { job, host, capability, stale }) {
      const dims = await Promise.all(rows.map((r) => sizeOf(r.ref, job, host, capability, timeoutMs, stale)));
      return rows.map((r, k) => ({ resId: r.resId, w: dims[k].w, h: dims[k].h, baseline: dims[k].h }));
    },
  };
}

async function sizeOf(src, job, host, capability, timeoutMs, stale) {
  const where = job.locator.resolve(src, { requester: 'image', use: 'image' });
  if (where.denied || !where.url) {
    job.note({ url: String(src), role: 'image', source: 'doc', requester: 'image', status: 'denied' });
    return { w: 0, h: 0 };
  }
  const safe = job.trust === 'safe';
  const url = where.url;
  const key = `image-size\0${safe ? 'safe' : 'trusted'}\0${url}`;
  const hit = host.cache.get(key);
  if (hit && host.cache.fresh(hit)) return hit.value;
  let dims;
  try {
    dims = await fetchSize(url, timeoutMs, stale, safe);
  } catch (e) {
    if (stale?.()) return { w: 0, h: 0 };
    dims = (!safe && capability)
      ? await capability('imageDims', { src: url }, timeoutMs).catch(() => ({ w: 0, h: 0 }))
      : { w: 0, h: 0 };
    if (!(dims.w > 0)) console.warn(`tsr: image failed to load: ${url}`, e);
  }
  if (stale?.()) return { w: 0, h: 0 };
  const ok = dims.w > 0 && dims.h > 0;
  host.cache.set(key, ok ? dims : { w: 0, h: 0 }, { failed: !ok });
  job.note({ url, role: 'image', source: 'doc', requester: 'image', status: ok ? 'ok' : 'failed' });
  return ok ? dims : { w: 0, h: 0 };
}

async function fetchSize(url, timeoutMs, stale, safe = false) {
  const ac = new AbortController();
  const timer = timeoutMs > 0 ? setTimeout(() => ac.abort(new Error('image fetch timeout')), timeoutMs) : null;
  const checkStale = () => {
    if (stale?.()) {
      ac.abort(new Error('stale'));
      throw new Error('stale');
    }
  };
  try {
    checkStale();
    const res = await fetch(url, { signal: ac.signal, ...(safe ? { redirect: 'error' } : {}) });
    if (safe && /^https?:/i.test(res.url || url) && !isSafeRemoteUrl(res.url || url)) {
      throw new Error('unsafe redirect target in trust: "safe" mode');
    }
    if (!res.ok) throw new Error(`HTTP ${res.status}`);
    const chunks = [];
    let have = 0;
    if (res.body) {
      const reader = res.body.getReader();
      try {
        for (;;) {
          checkStale();
          const { done, value } = await reader.read();
          if (done) break;
          chunks.push(value);
          have += value.length;
          const head = chunks.length === 1 ? value : concat(chunks, have);
          const r = sniffImageSize(head);
          if (r && !r.more) {
            reader.cancel().catch(() => {});
            if (r.w > 0 && r.h > 0) return r;
            break;
          }
          if (!r) break;
        }
        for (;;) {
          checkStale();
          const { done, value } = await reader.read();
          if (done) break;
          chunks.push(value);
          have += value.length;
        }
      } catch (e) {
        reader.cancel().catch(() => {});
        throw e;
      }
    }
    checkStale();
    const blob = res.body ? new Blob(chunks, { type: res.headers.get('content-type') ?? '' }) : await res.blob();
    const bm = await createImageBitmap(blob);
    const dims = { w: bm.width, h: bm.height };
    bm.close();
    return dims;
  } finally {
    if (timer !== null) clearTimeout(timer);
  }
}

function concat(chunks, n) {
  const out = new Uint8Array(n);
  let at = 0;
  for (const c of chunks) {
    out.set(c, at);
    at += c.length;
  }
  return out;
}
