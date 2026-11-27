// The resource host (plan P3-21; design T9 A2 ResourceHost; v2 Phase 1B).
import { RES_KINDS } from '../resources.gen.mjs';
import { POLICY } from '../settings.gen.mjs';
import { LruCache } from './lru.mjs';
import { ResourceLocator, within, isSafeRemoteUrl } from './locator.mjs';

const FAILED = {
  boxInfo: (r, msg) => ({ resId: r.resId, w: 0, h: 0, baseline: 0, failed: true, msg }),
  codeTokens: (r, msg) => ({ resId: r.resId, runs: [], failed: true, msg }),
  hyphPatterns: (r, msg) => ({ resId: r.resId, failed: true, msg }),
};

export class ResourceHost {
  constructor({ policy = POLICY, cache = new LruCache(policy) } = {}) {
    this.policy = policy;
    this.cache = cache;
    this.providers = new Map();
    this.seeded = new Map();
  }
  register(kind, provider, { document = false } = {}) {
    const k = RES_KINDS[kind];
    if (!k) throw new TypeError(`resource provider: no kind ${kind}`);
    if (document && !k.docProviders)
      throw new TypeError(`resource provider: a document may not answer ${kind} (only kinds of authored content)`);
    this.providers.set(kind, [{ provider, document }, ...(this.providers.get(kind) ?? [])]);
    return this;
  }
  seed(entries) {
    for (const [key, value] of Object.entries(entries ?? {})) this.seeded.set(key, value);
  }
  job({ bases = {}, root = null, trust = 'trusted' } = {}) {
    const mode = trust === 'safe' ? 'safe' : 'trusted';
    return new ResourceJob(this, new ResourceLocator({ bases, root, trust: mode }), mode);
  }
}

class ResourceJob {
  constructor(host, locator, trust = 'trusted') {
    this.host = host;
    this.locator = locator;
    this.trust = trust;
    this.log = [];
  }
  note(entry) {
    this.log.push(entry);
  }
  manifest() {
    const seen = new Set();
    return this.log.filter((e) => {
      const k = `${e.role}\0${e.url}`;
      if (seen.has(k)) return false;
      seen.add(k);
      return true;
    });
  }

  async answer(req, ctx = {}) {
    const ans = { batch: req.batch, kinds: {} };
    const entriesList = Object.entries(req.kinds).filter(([, rows]) => rows.length);
    await Promise.all(entriesList.map(async ([kind, rows]) => {
      const entries = [...(this.own?.get(kind) ?? []), ...(this.host.providers.get(kind) ?? [])];
      if (!entries.length) throw new Error(`resource host: no provider for ${kind}`);
      const shares = new Map();
      for (const r of rows) {
        const entry = entries.find((x) => !x.provider.match || x.provider.match(r)) ?? entries[entries.length - 1];
        if (!shares.has(entry)) shares.set(entry, []);
        shares.get(entry).push(r);
      }
      const t0 = ctx.tm ? performance.now() : 0;
      const parts = await Promise.all([...shares.entries()].map(async ([entry, mine]) => {
        try {
          const out = await entry.provider.resolve(mine, { ...ctx, req, job: this, host: this.host });
          return entry.document ? out.map((r) => ({ ...r, store: false })) : out;
        } catch (e) {
          const fail = FAILED[kind];
          if (!fail) throw e;
          return mine.map((r) => fail(r, String(e?.message ?? e)));
        }
      }));
      if (ctx.tm) ctx.tm[`${kind}Ms`] = (ctx.tm[`${kind}Ms`] ?? 0) + performance.now() - t0;
      if (ctx.stale?.()) return;
      ans.kinds[kind] = parts.flat();
    }));
    return ctx.stale?.() ? null : ans;
  }

  async module(src, { source = 'doc' } = {}) {
    if (this.trust === 'safe') {
      this.note({ url: String(src), ref: String(src), role: 'module', source, requester: 'exec', status: 'denied' });
      throw new Error('module loading is disabled in trust: "safe" mode');
    }
    const where = this.locator.resolve(src, { source, requester: 'exec', use: 'load' });
    if (where.denied) {
      this.note({ url: String(src), ref: String(src), role: 'module', source, requester: 'exec', status: 'denied' });
      throw new Error(`module ${where.denied}`);
    }
    const key = where.url ?? where.file;
    let bytes;
    try {
      bytes = await this.read(where);
    } catch (e) {
      this.note({ url: key, ref: String(src), role: 'module', source, requester: 'exec', status: 'failed' });
      throw e;
    }
    this.note({ url: key, ref: String(src), role: 'module', source, requester: 'exec', status: 'ok' });
    let url = where.url;
    if (!url) url = (await import('node:url')).pathToFileURL(where.file).href;
    return import(/* @vite-ignore */ `${url}${url.includes('?') ? '&' : '?'}h=${contentHash(bytes)}`);
  }

  register(kind, provider) {
    const k = RES_KINDS[kind];
    if (!k) throw new TypeError(`resource provider: no kind ${kind}`);
    if (!k.docProviders) throw new TypeError(`resource provider: a document may not answer ${kind} (only kinds of authored content)`);
    (this.own ??= new Map()).set(kind, [{ provider, document: true }, ...(this.own.get(kind) ?? [])]);
    return this;
  }

  async load(src, { as = 'text', source = 'doc', requester = 'exec', role = 'load' } = {}) {
    const where = this.locator.resolve(src, { source, requester, use: 'load' });
    if (where.denied) {
      this.note({ url: String(src), ref: String(src), role, source, requester, status: 'denied' });
      throw new Error(`resource ${where.denied}`);
    }
    const key = where.url ?? where.file;
    try {
      const bytes = await this.read(where);
      this.note({ url: key, ref: String(src), role, source, requester, status: 'ok' });
      return as === 'bytes' ? bytes : as === 'json' ? JSON.parse(utf8(bytes)) : utf8(bytes);
    } catch (e) {
      this.note({ url: key, ref: String(src), role, source, requester, status: 'failed' });
      throw e;
    }
  }

  async read(where) {
    const host = this.host;
    const rawKey = where.url ?? where.file;
    if (host.seeded.has(rawKey)) return toBytes(host.seeded.get(rawKey));
    const key = `${this.trust}\0${where.requester ?? 'exec'}\0${rawKey}`;
    const hit = host.cache.get(key);
    if (hit && host.cache.fresh(hit)) {
      if (hit.failed) throw new Error(hit.value);
      return hit.value;
    }
    try {
      const got = where.file
        ? await readFileConfined(where, hit)
        : await fetchValidated(where.url, hit, { safe: this.locator.trust === 'safe' });
      if (got.unchanged) {
        host.cache.touch(key);
        return hit.value;
      }
      host.cache.set(key, got.bytes, { bytes: got.bytes.length, validator: got.validator });
      return got.bytes;
    } catch (e) {
      host.cache.set(key, String(e?.message ?? e), { failed: true });
      throw e;
    }
  }
}

const utf8 = (b) => new TextDecoder().decode(b);
const contentHash = (bytes) => {
  let h = 0xcbf29ce484222325n;
  for (const b of bytes) h = ((h ^ BigInt(b)) * 0x100000001b3n) & 0xffffffffffffffffn;
  return h.toString(16).padStart(16, '0');
};
const toBytes = (v) => (v instanceof Uint8Array ? v : new TextEncoder().encode(typeof v === 'string' ? v : JSON.stringify(v)));

async function fetchValidated(url, hit, { safe = false } = {}) {
  if (safe && !isSafeRemoteUrl(url)) throw new Error('unsafe remote URL in trust: "safe" mode');
  const headers = {};
  if (hit?.validator?.etag) headers['If-None-Match'] = hit.validator.etag;
  if (hit?.validator?.modified) headers['If-Modified-Since'] = hit.validator.modified;
  const res = await fetch(url, { headers, ...(safe ? { redirect: 'error' } : {}) });
  if (res.status === 304 && hit) return { unchanged: true };
  if (!res.ok) throw new Error(`HTTP ${res.status}`);
  const bytes = new Uint8Array(await res.arrayBuffer());
  const validator = { etag: res.headers.get('etag'), modified: res.headers.get('last-modified') };
  return { bytes, validator };
}

async function readFileConfined(where, hit) {
  const { readFile, realpath, stat } = await import('node:fs/promises');
  const real = await realpath(where.file);
  const roots = await Promise.all(where.roots.map((d) => realpath(d).catch(() => d)));
  if (!roots.some((d) => within(real, d))) throw new Error('resource outside the document root');
  const st = await stat(real);
  const validator = { mtime: st.mtimeMs, size: st.size };
  if (hit?.validator && hit.validator.mtime === validator.mtime && hit.validator.size === validator.size)
    return { unchanged: true };
  return { bytes: new Uint8Array(await readFile(real)), validator };
}
