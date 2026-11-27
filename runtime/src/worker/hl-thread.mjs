// The code-token provider of the browser worker (plan P5-02; v2 Phase 1B):
// adds timeout + auto-detach fallback and buffers prefetch requests until the
// lazy highlighter thread attaches.
import { tokenProvider } from '../shared/resources/providers/tokens.mjs';

let port = null;       // null = unattached yet; false = detached/failed; MessagePort = active
let nextId = 1;
const waiting = new Map();  // id → { resolve, timer }
const queuedPrefetch = new Set();

export function attachHighlighter(p) {
  port = p;
  p.onmessage = ({ data }) => {
    const entry = waiting.get(data.id);
    if (!entry) return;
    waiting.delete(data.id);
    clearTimeout(entry.timer);
    entry.resolve(data.runs);
  };
  p.onmessageerror = () => detachHighlighter();
  for (const lang of queuedPrefetch) p.postMessage({ op: 'prefetch', lang });
  queuedPrefetch.clear();
}

export function detachHighlighter() {
  port = false;
  queuedPrefetch.clear();
  for (const entry of waiting.values()) {
    clearTimeout(entry.timer);
    entry.resolve(null);
  }
  waiting.clear();
}

function tokenizeThere(lang, text, timeoutMs = 10000) {
  if (!port) return Promise.resolve(null);
  const id = nextId++;
  return new Promise((resolve) => {
    const timer = setTimeout(() => {
      if (waiting.delete(id)) {
        detachHighlighter();
        resolve(null);
      }
    }, timeoutMs);
    waiting.set(id, { resolve, timer });
    port.postMessage({ op: 'tokenize', id, lang, text });
  });
}

export const threadedTokenProvider = {
  prefetch(lang) {
    if (port) port.postMessage({ op: 'prefetch', lang });
    else if (port === false) tokenProvider.prefetch(lang);
    else queuedPrefetch.add(lang);
  },
  async resolve(rows, ctx) {
    if (!port) return tokenProvider.resolve(rows, ctx);
    const runs = await Promise.all(rows.map((r) => tokenizeThere(r.lang, r.text)));
    if (runs.some((r) => r === null)) return tokenProvider.resolve(rows, ctx);
    return rows.map((r, i) => ({ resId: r.resId, runs: runs[i] }));
  },
};
