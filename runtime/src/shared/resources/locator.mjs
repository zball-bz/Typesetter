// The locator (plan P3-21; design T9 A2 ResourceLocator; v2 Phase 1B hardened).
import { urlAllowed } from '../url_policy.gen.mjs';

const isUrl = (s) => /^[a-z][a-z0-9+.-]*:/i.test(s);

function isPrivateIpv4U32(val) {
  const a = (val >>> 24) & 0xff;
  const b = (val >>> 16) & 0xff;
  if (a === 0 || a === 10 || a === 127 || a >= 224) return true;
  if (a === 100 && b >= 64 && b <= 127) return true;
  if (a === 169 && b === 254) return true;
  if (a === 172 && b >= 16 && b <= 31) return true;
  if (a === 192 && b === 168) return true;
  return false;
}

function parseIpv6Words(v6) {
  const clean = v6.split('%')[0];
  if (!clean) return null;
  let hexStr = clean;
  const lastColon = clean.lastIndexOf(':');
  if (clean.includes('.')) {
    if (lastColon < 0) return null;
    const ip4 = clean.slice(lastColon + 1).split('.');
    if (ip4.length !== 4 || ip4.some((p) => !/^(?:0|[1-9]\d*)$/.test(p) || Number(p) > 255)) return null;
    const n = ip4.map(Number);
    const prefix = clean.slice(0, lastColon);
    const sep = prefix.endsWith(':') ? '' : (prefix ? ':' : '');
    hexStr = `${prefix}${sep}${((n[0] << 8) | n[1]).toString(16)}:${((n[2] << 8) | n[3]).toString(16)}`;
  }
  const halves = hexStr.split('::');
  if (halves.length > 2) return null;
  const parseSide = (s) => (s === '' ? [] : s.split(':'));
  const left = parseSide(halves[0]);
  const right = halves.length === 2 ? parseSide(halves[1]) : null;
  if (right === null && left.length !== 8) return null;
  if (right !== null && left.length + right.length > 8) return null;
  const fill = right === null ? [] : new Array(8 - left.length - right.length).fill('0');
  const groups = right === null ? left : [...left, ...fill, ...right];
  if (groups.length !== 8) return null;
  const words = new Array(8);
  for (let i = 0; i < 8; i++) {
    if (!/^[0-9a-f]{1,4}$/i.test(groups[i])) return null;
    words[i] = parseInt(groups[i], 16);
  }
  return words;
}

function isPrivateIpOrHost(hostname) {
  let h = String(hostname ?? '').toLowerCase().replace(/\.+$/, '');
  if (!h) return true;
  if (h.startsWith('[') && h.endsWith(']')) {
    const w = parseIpv6Words(h.slice(1, -1));
    if (!w) return true;
    const z4 = w[0] === 0 && w[1] === 0 && w[2] === 0 && w[3] === 0;
    const z6 = z4 && w[4] === 0 && w[5] === 0;
    if (z6 && w[6] === 0 && (w[7] === 0 || w[7] === 1)) return true; // :: or ::1
    if ((w[0] & 0xffc0) === 0xfe80) return true; // link-local fe80::/10
    if ((w[0] & 0xfe00) === 0xfc00) return true; // ULA fc00::/7
    if ((w[0] & 0xff00) === 0xff00) return true; // multicast ff00::/8
    const isEmbedded4 =
      z6 || // ::/96 IPv4-compatible
      (z4 && w[4] === 0 && w[5] === 0xffff) || // ::ffff:0:0/96
      (z4 && w[4] === 0xffff && w[5] === 0) || // ::ffff:0:0:0/96
      (w[0] === 0x0064 && w[1] === 0xff9b && w[2] === 0 && w[3] === 0 && w[4] === 0 && w[5] === 0); // 64:ff9b::/96 NAT64
    if (isEmbedded4) return isPrivateIpv4U32(((w[6] << 16) | w[7]) >>> 0);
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
    return isPrivateIpv4U32(val);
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
