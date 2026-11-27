// GENERATED from engine/schema/schema.json by tools/gen-schema.mjs — do not edit.
// The URL policy (engine/schema/url_policy.def; plan P3-20): the locator's table,
// the engine's safeImageSrc and safeLinkUrl. use: 'image' | 'link' | 'load'.
const SCHEMES = Object.freeze(Object.assign(Object.create(null), {"http":[{"uses":["image","link","load"],"prefix":""}],"https":[{"uses":["image","link","load"],"prefix":""}],"mailto":[{"uses":["link"],"prefix":""}],"data":[{"uses":["image"],"prefix":"image/png"},{"uses":["image"],"prefix":"image/jpeg"},{"uses":["image"],"prefix":"image/gif"},{"uses":["image"],"prefix":"image/webp"},{"uses":["image"],"prefix":"image/avif"}]}));
export function urlAllowed(src, use) {
  const s = String(src);
  if (s.length > 0 && s.charCodeAt(0) <= 0x20) return false;
  if (/[\x00-\x1f\x7f]/.test(s)) return false;
  if (/^(?:[\/\\]{2}|\\)/.test(s)) return false;
  const colon = s.indexOf(':');
  if (colon < 0) return true;
  const stop = s.search(/[/?#]/);
  if (stop >= 0 && stop < colon) return true;
  if (colon === 0) return false;
  const scheme = s.slice(0, colon).toLowerCase();
  const rules = Object.hasOwn(SCHEMES, scheme) ? SCHEMES[scheme] : null;
  if (!rules) return false;
  const rest = s.slice(colon + 1);
  const restLow = rest.toLowerCase();
  return rules.some((r) => r.uses.includes(use) && (!r.prefix || (restLow.startsWith(r.prefix) && (restLow[r.prefix.length] === ';' || restLow[r.prefix.length] === ','))));
}
