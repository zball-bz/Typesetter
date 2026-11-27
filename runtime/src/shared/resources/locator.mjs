// The locator (plan P3-21; design T9 A2 ResourceLocator; v2 Phase 1B hardened).
import { urlAllowed } from '../url_policy.gen.mjs';

const isUrl = (s) => /^[a-z][a-z0-9+.-]*:/i.test(s);

function isPrivateIpOrHost(hostname) {
  let h = String(hostname ?? '').toLowerCase().replace(/\.+$/, '');
  if (!h) return true;
  if (h.startsWith('[') && h.endsWith(']')) {
    const v6 = h.slice(1, -1).split('%')[0];
    if (v6 === '::' || v6 === '::1') return true;
    if (/^fe[89ab][0-9a-f]:/i.test(v6) || /^fe[89ab][0-9a-f]$/i.test(v6)) return true; // link-local fe80::/10
    if (/^f[cd]/i.test(v6)) return true; // ULA fc00::/7
    if (v6.startsWith('::ffff:')) return isPrivateIpOrHost(v6.slice(7));
    return false;
  }
  if (h === 'localhost' || h.endsWith('.localhost') || h === 'ip6-localhost' ||
      h === 'local' || h.endsWith('.local') || h.endsWith('.internal')) {
    return true;
  }
  const parts = h.split('.');
  if (parts.length <= 4 && parts.every((p) => /^(?:0x[0-9a-f]+|0[0-7]*|[1-9]\d*)$/i.test(p))) {
    let val = null;
    if (parts.length === 1) {
      val = Number(parts[0]);
      if (!Number.isFinite(val) || val < 0 || val > 0xffffffff) return true;
    } else if (parts.length === 4) {
      const nums = parts.map((p) => Number(p.startsWith('0') && p.length > 1 && !p.startsWith('0x') ? parseInt(p, 8) : p));
      if (nums.some((n) => !Number.isInteger(n) || n < 0 || n > 255)) return true;
      val = ((nums[0] << 24) | (nums[1] << 16) | (nums[2] << 8) | nums[3]) >>> 0;
    } else {
      return true;
    }
    const a = (val >>> 24) & 0xff;
    const b = (val >>> 16) & 0xff;
    if (a === 0 || a === 10 || a === 127 || a >= 224) return true;
    if (a === 100 && b >= 64 && b <= 127) return true;
    if (a === 169 && b === 254) return true;
    if (a === 172 && b >= 16 && b <= 31) return true;
    if (a === 192 && b === 168) return true;
  }
  return false;
}

export function isSafeRemoteUrl(urlStr) {
  try {
    const u = new URL(String(urlStr));
    if (u.protocol !== 'https:' || u.username || u.password) return false;
    return !isPrivateIpOrHost(u.hostname);
  } catch {
    return false;
  }
}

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
    if ((requester === 'image' && use !== 'image') ||
        (requester !== 'exec' && use === 'module') ||
        (requester === 'input' && use === 'module')) {
      return { denied: `requester ${requester} cannot perform ${use}` };
    }
    if (!urlAllowed(s, use)) return { denied: `scheme not allowed for a ${use}` };
    if (isUrl(s)) {
      try {
        const u = new URL(s);
        if (!urlAllowed(u.href, use)) return { denied: `scheme not allowed for a ${use}` };
        if (this.trust === 'safe' && /^https?:/i.test(u.protocol) && !isSafeRemoteUrl(u.href)) {
          return { denied: 'unsafe remote URL in trust: "safe" mode' };
        }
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
        if (this.trust === 'safe' && /^https?:/i.test(resolved) && !isSafeRemoteUrl(resolved)) {
          return { denied: 'unsafe remote URL in trust: "safe" mode' };
        }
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
