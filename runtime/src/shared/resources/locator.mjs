// The locator (plan P3-21; design T9 A2 ResourceLocator; v2 Phase 1B hardened).
import { urlAllowed } from '../url_policy.gen.mjs';

const isUrl = (s) => /^[a-z][a-z0-9+.-]*:/i.test(s);

export class ResourceLocator {
  constructor({ bases = {}, root = null, trust = 'trusted' } = {}) {
    this.bases = bases;
    this.root = root;
    this.trust = trust === 'safe' ? 'safe' : 'trusted';
  }

  resolve(src, { source = 'doc', requester = 'exec', use = 'load' } = {}) {
    const s = String(src).replace(/\\/g, '/');
    if (this.trust === 'safe' && requester === 'exec') {
      return { denied: 'exec loads are disabled in trust: "safe" mode' };
    }
    if ((requester === 'image' && use !== 'image') || (requester === 'input' && use === 'module')) {
      return { denied: `requester ${requester} cannot perform ${use}` };
    }
    if (!urlAllowed(s, use)) return { denied: `scheme not allowed for a ${use}` };
    if (isUrl(s)) {
      try {
        const u = new URL(s);
        if (!urlAllowed(u.href, use)) return { denied: `scheme not allowed for a ${use}` };
        return { url: u.href, requester };
      } catch {
        return { denied: 'not a URL' };
      }
    }
    const base = this.bases[source] ?? this.bases.doc;
    if (base && isUrl(String(base))) {
      try {
        const resolved = new URL(s, String(base)).href;
        if (!urlAllowed(resolved, use)) return { denied: `scheme not allowed for a ${use}` };
        return { url: resolved, requester };
      } catch {
        return { denied: 'not a URL' };
      }
    }
    if (base == null && this.root == null) return { url: s, requester };
    return fileOf(s, base, this.root, requester);
  }
}

function fileOf(s, base, root, requester) {
  const join = (...parts) => normalize(parts.join('/'));
  const rootDir = root ?? base;
  const baseDir = base ?? rootDir;
  const file = s.startsWith('/') ? join(rootDir, s) : join(baseDir, s);
  const roots = [...new Set([rootDir, baseDir].filter(Boolean).map(normalize))];
  if (!roots.some((d) => within(file, d))) return { denied: 'outside the document root' };
  return { file, roots, requester };
}

export function normalize(p) {
  const s = String(p).replace(/\\/g, '/');
  const abs = s.startsWith('/');
  const out = [];
  for (const seg of s.split('/')) {
    if (!seg || seg === '.') continue;
    if (seg === '..') out.pop();
    else out.push(seg);
  }
  return (abs ? '/' : '') + out.join('/');
}

export const within = (p, d) => {
  const np = normalize(p);
  const nd = normalize(d);
  if (np === nd) return true;
  if (nd === '/') return np.startsWith('/');
  return np.startsWith(nd + '/');
};
