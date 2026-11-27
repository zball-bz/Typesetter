// The built-in hyphenation-pattern provider (plan P4-06; D-X09; v2 Phase 1B):
// evicts rejected cache entries so transient failures retry cleanly and loads
// languages in parallel.
const BASE = new URL('../../../../assets/hyph/', import.meta.url);

export function hyphProvider({ base = BASE, read = (url) => fetch(url).then((r) => {
  if (!r.ok) throw new Error(`${url}: HTTP ${r.status}`);
  return r.text();
}) } = {}) {
  let index = null;
  const files = new Map();
  const json = (name) => Promise.resolve().then(() => read(new URL(name, base))).then(JSON.parse);
  const load = (file) => {
    if (!files.has(file)) {
      files.set(file, json(`${file}.json`).catch((e) => {
        files.delete(file);
        throw e;
      }));
    }
    return files.get(file);
  };
  return {
    async resolve(rows, { stale } = {}) {
      index ??= json('index.json').catch((e) => {
        index = null;
        throw e;
      });
      const map = await index;
      return Promise.all(rows.map(async (r) => {
        if (stale?.()) return { resId: r.resId, failed: true, msg: 'stale' };
        let tag = String(r.lang).toLowerCase().replace(/_/g, '-'), file;
        while (tag && !(file = map[tag])) tag = tag.includes('-') ? tag.slice(0, tag.lastIndexOf('-')) : '';
        if (!file) {
          return { resId: r.resId, failed: true, msg: `no hyphenation patterns for ${r.lang}` };
        }
        const d = await load(file);
        return {
          resId: r.resId,
          patterns: d.patterns,
          exceptions: d.exceptions,
          leftmin: d.leftmin,
          rightmin: d.rightmin,
          hyphenChar: d.hyphenChar,
        };
      }));
    },
  };
}
