// GENERATED from engine/schema/schema.json by tools/gen-schema.mjs — do not edit.
// Host settings (schema "settings"; plan P1-03) and host policy.
export const SETTINGS = Object.freeze(Object.assign(Object.create(null), {
  "host.width": {
    "dom": "num:1:100000",
    "def": 300,
    "prec": "HostOnly",
    "affects": [
      "Layout",
      "Paint"
    ]
  },
  "host.dppx": {
    "dom": "num:0.25:16",
    "def": 1,
    "prec": "HostOnly",
    "affects": [
      "Measure"
    ]
  },
  "host.loadedFaces": {
    "dom": "str",
    "def": "",
    "prec": "HostOnly",
    "affects": [
      "Measure"
    ]
  },
  "host.epsilonSu": {
    "dom": "num:0:64",
    "def": 1,
    "prec": "HostOnly",
    "affects": [
      "Emit",
      "Measure"
    ]
  },
  "doc.lang": {
    "dom": "lang",
    "def": "auto",
    "prec": "HostDefault",
    "affects": [
      "Resolve",
      "BoxTree",
      "Emit",
      "Measure",
      "Paint"
    ]
  },
  "doc.baseSize": {
    "dom": "num:4:96",
    "def": 18,
    "prec": "HostDefault",
    "affects": [
      "BoxTree",
      "Emit",
      "Measure",
      "Layout",
      "Paint"
    ]
  },
  "doc.leading": {
    "dom": "num:0.5:4",
    "def": 1.5,
    "prec": "HostDefault",
    "affects": [
      "Emit",
      "Layout",
      "Paint"
    ]
  },
  "doc.parGap": {
    "dom": "num:0:10",
    "def": 1.2,
    "prec": "HostDefault",
    "affects": [
      "Layout",
      "Paint"
    ]
  },
  "doc.cjkJustify": {
    "dom": "num:0:4",
    "def": 0.6,
    "prec": "HostDefault",
    "affects": [
      "Emit"
    ]
  },
  "doc.autoNotes": {
    "dom": "bool",
    "def": true,
    "prec": "HostDefault",
    "affects": [
      "Resolve"
    ]
  },
  "fonts.body": {
    "dom": "font",
    "def": "\"Crimson Text\", Georgia, serif",
    "prec": "HostDefault",
    "affects": [
      "Measure",
      "Paint"
    ]
  },
  "fonts.cjk": {
    "dom": "font",
    "def": "\"Noto Serif CJK SC\", \"Source Han Serif SC\", \"Songti SC\", SimSun, serif",
    "prec": "HostDefault",
    "affects": [
      "Measure",
      "Paint"
    ]
  },
  "fonts.mono": {
    "dom": "font",
    "def": "monospace",
    "prec": "HostDefault",
    "affects": [
      "Measure",
      "Paint"
    ]
  },
  "fonts.monoCjk": {
    "dom": "font",
    "def": "",
    "prec": "HostDefault",
    "affects": [
      "Measure",
      "Paint"
    ]
  },
  "par.indent": {
    "dom": "num:0:20",
    "def": 0,
    "prec": "HostDefault",
    "affects": [
      "Ingest"
    ]
  },
  "list.indent": {
    "dom": "num:0:20",
    "def": 1.5,
    "prec": "HostDefault",
    "affects": [
      "Ingest"
    ]
  },
  "quote.indent": {
    "dom": "num:0:20",
    "def": 1,
    "prec": "HostDefault",
    "affects": [
      "Ingest"
    ]
  },
  "cjk.punctCompress": {
    "dom": "enum:full|book|none",
    "def": "book",
    "prec": "HostDefault",
    "affects": [
      "Emit"
    ]
  },
  "break.hyphenPenalty": {
    "dom": "num:0:1e18",
    "def": 0.7,
    "prec": "HostDefault",
    "affects": [
      "Emit"
    ]
  },
  "break.exHyphenPenalty": {
    "dom": "num:0:1e18",
    "def": 0.7,
    "prec": "HostDefault",
    "affects": [
      "Emit"
    ]
  },
  "break.urlPenalty": {
    "dom": "num:0:1e18",
    "def": 1.2,
    "prec": "HostDefault",
    "affects": [
      "Emit"
    ]
  },
  "break.urlMinLen": {
    "dom": "int:1:100000",
    "def": 20,
    "prec": "HostDefault",
    "affects": [
      "Emit"
    ]
  },
  "math.fonts": {
    "dom": "json:array",
    "def": [],
    "prec": "HostDefault",
    "affects": [
      "Resolve"
    ]
  },
  "math.referenceInk": {
    "dom": "bool",
    "def": true,
    "prec": "HostDefault",
    "affects": [
      "Emit"
    ]
  },
  "math.breakAfter": {
    "dom": "classmap:0:1e18",
    "def": {
      "rel": 0.8,
      "bin": 0.95
    },
    "prec": "HostDefault",
    "affects": [
      "Emit"
    ]
  },
  "math.breakBefore": {
    "dom": "classmap:0:1e18",
    "def": {
      "rel": 0.85
    },
    "prec": "HostDefault",
    "affects": [
      "Emit"
    ]
  },
  "cost.exponent": {
    "dom": "int:1:4",
    "def": 3,
    "prec": "HostDefault",
    "affects": [
      "Layout"
    ]
  },
  "cost.shrinkThreshold": {
    "dom": "num:0:1",
    "def": 0.37,
    "prec": "HostDefault",
    "affects": [
      "Layout"
    ]
  },
  "cost.shrinkCoeff": {
    "dom": "num:0:100",
    "def": 0.6,
    "prec": "HostDefault",
    "affects": [
      "Layout"
    ]
  },
  "cost.cap": {
    "dom": "num:1:1e12",
    "def": 10000,
    "prec": "HostDefault",
    "affects": [
      "Layout"
    ]
  },
  "code.scale": {
    "dom": "num:0.1:4",
    "def": 0.85,
    "prec": "HostDefault",
    "affects": [
      "Ingest",
      "Layout"
    ]
  },
  "code.contIndent": {
    "dom": "int:0:40",
    "def": 2,
    "prec": "HostDefault",
    "affects": [
      "Ingest"
    ]
  },
  "code.sidecarFrac": {
    "dom": "num:0.1:0.9",
    "def": 0.4,
    "prec": "HostDefault",
    "affects": [
      "Ingest"
    ]
  },
  "code.snapKerning": {
    "dom": "bool",
    "def": false,
    "prec": "HostDefault",
    "affects": [
      "Ingest"
    ]
  },
  "code.breakAfter": {
    "dom": "str",
    "def": " \t,;)}]>",
    "prec": "HostDefault",
    "affects": [
      "Layout"
    ]
  },
  "code.commentAware": {
    "dom": "bool",
    "def": true,
    "prec": "HostDefault",
    "affects": [
      "Layout"
    ]
  },
  "code.minCols": {
    "dom": "int:1:1000",
    "def": 8,
    "prec": "HostDefault",
    "affects": [
      "Layout"
    ]
  },
  "code.snapTolerance": {
    "dom": "num:0:1",
    "def": 0.1,
    "prec": "HostDefault",
    "affects": [
      "Layout"
    ]
  },
  "code.snapMaxQ": {
    "dom": "int:1:64",
    "def": 7,
    "prec": "HostDefault",
    "affects": [
      "Layout"
    ]
  },
  "code.fontFeatures": {
    "dom": "features",
    "def": "",
    "prec": "HostDefault",
    "affects": [
      "Ingest"
    ]
  },
  "code.fontFeaturesByLang": {
    "dom": "map:features",
    "def": {},
    "prec": "HostDefault",
    "affects": [
      "Ingest"
    ]
  },
  "layout.minWrapWidth": {
    "dom": "num:0:100",
    "def": 8,
    "prec": "HostDefault",
    "affects": [
      "Layout"
    ]
  },
  "table.cellPad": {
    "dom": "num:0:10",
    "def": 0.4,
    "prec": "HostDefault",
    "affects": [
      "Layout"
    ]
  },
  "table.rowPad": {
    "dom": "num:0:10",
    "def": 0.3,
    "prec": "HostDefault",
    "affects": [
      "Layout"
    ]
  },
  "terms.heading": {
    "dom": "str",
    "def": "",
    "prec": "HostDefault",
    "affects": [
      "Resolve"
    ]
  },
  "terms.table": {
    "dom": "str",
    "def": "",
    "prec": "HostDefault",
    "affects": [
      "Resolve"
    ]
  },
  "terms.figure": {
    "dom": "str",
    "def": "",
    "prec": "HostDefault",
    "affects": [
      "Resolve"
    ]
  },
  "terms.equation": {
    "dom": "str",
    "def": "",
    "prec": "HostDefault",
    "affects": [
      "Resolve"
    ]
  },
  "terms.captionSep": {
    "dom": "str",
    "def": "",
    "prec": "HostDefault",
    "affects": [
      "Resolve"
    ]
  },
  "page.height": {
    "dom": "num:16:100000",
    "def": 995,
    "prec": "HostDefault",
    "affects": [
      "Paginate"
    ]
  },
  "page.width": {
    "dom": "num:16:100000",
    "def": 666,
    "prec": "HostDefault",
    "affects": [
      "Paginate"
    ]
  },
  "page.margin": {
    "dom": "num:0:10000",
    "def": 64,
    "prec": "HostDefault",
    "affects": [
      "Paginate"
    ]
  },
  "page.margins": {
    "dom": "json",
    "def": {},
    "prec": "HostDefault",
    "affects": [
      "Paginate"
    ]
  },
  "page.size": {
    "dom": "str",
    "def": "",
    "prec": "HostDefault",
    "affects": [
      "Paginate"
    ]
  },
  "page.header": {
    "dom": "json",
    "def": {},
    "prec": "HostDefault",
    "affects": [
      "Measure",
      "Paginate"
    ]
  },
  "page.footer": {
    "dom": "json",
    "def": {},
    "prec": "HostDefault",
    "affects": [
      "Measure",
      "Paginate"
    ]
  },
  "semantics.elements": {
    "dom": "json",
    "def": {},
    "prec": "HostDefault",
    "affects": [
      "Ingest"
    ]
  },
  "semantics.counters": {
    "dom": "json",
    "def": {},
    "prec": "HostDefault",
    "affects": [
      "Ingest"
    ]
  },
  "semantics.collectors": {
    "dom": "json",
    "def": {},
    "prec": "HostDefault",
    "affects": [
      "Ingest"
    ]
  },
  "semantics.html": {
    "dom": "json",
    "def": {},
    "prec": "HostDefault",
    "affects": [
      "Ingest"
    ]
  },
  "semantics.systems": {
    "dom": "json",
    "def": {},
    "prec": "HostDefault",
    "affects": [
      "Ingest"
    ]
  },
  "project.doc": {
    "dom": "str",
    "def": "",
    "prec": "HostOnly",
    "affects": [
      "Resolve"
    ]
  },
  "project.starts": {
    "dom": "json",
    "def": {},
    "prec": "HostOnly",
    "affects": [
      "Resolve"
    ]
  },
  "project.urls": {
    "dom": "json",
    "def": {},
    "prec": "HostOnly",
    "affects": [
      "Paint"
    ]
  },
  "render.idPrefix": {
    "dom": "ident",
    "def": "tsr-",
    "prec": "HostOnly",
    "affects": [
      "Paint"
    ]
  },
  "source.frontMatter": {
    "dom": "bool",
    "def": false,
    "prec": "HostOnly",
    "affects": [
      "Compile"
    ]
  },
  "render.runWidths": {
    "dom": "bool",
    "def": false,
    "prec": "HostDefault",
    "affects": [
      "Paint"
    ]
  },
  "render.math": {
    "dom": "enum:boxes|source",
    "def": "boxes",
    "prec": "HostDefault",
    "affects": [
      "Paint"
    ]
  },
  "render.profile": {
    "dom": "enum:page|feed",
    "def": "page",
    "prec": "HostDefault",
    "affects": [
      "Paint"
    ]
  },
  "a11y.mathLabel": {
    "dom": "bool",
    "def": true,
    "prec": "HostOnly",
    "affects": [
      "Paint"
    ]
  },
  "a11y.textLayer": {
    "dom": "bool",
    "def": false,
    "prec": "HostOnly",
    "affects": [
      "Paint"
    ]
  },
  "exec.trust": {
    "dom": "enum:trusted|safe",
    "def": "trusted",
    "prec": "HostOnly",
    "affects": [
      "Compile"
    ]
  },
  "render.allowRawHtml": {
    "dom": "bool",
    "def": false,
    "prec": "HostOnly",
    "affects": [
      "Ingest"
    ]
  },
  "style.rules": {
    "dom": "json:array",
    "def": [],
    "prec": "HostDefault",
    "affects": [
      "Ingest"
    ]
  }
}));
export const SETTINGS_DEFAULTS = Object.freeze({
  "host": {
    "width": 300,
    "dppx": 1,
    "loadedFaces": "",
    "epsilonSu": 1
  },
  "doc": {
    "lang": "auto",
    "baseSize": 18,
    "leading": 1.5,
    "parGap": 1.2,
    "cjkJustify": 0.6,
    "autoNotes": true
  },
  "fonts": {
    "body": "\"Crimson Text\", Georgia, serif",
    "cjk": "\"Noto Serif CJK SC\", \"Source Han Serif SC\", \"Songti SC\", SimSun, serif",
    "mono": "monospace",
    "monoCjk": ""
  },
  "par": {
    "indent": 0
  },
  "list": {
    "indent": 1.5
  },
  "quote": {
    "indent": 1
  },
  "cjk": {
    "punctCompress": "book"
  },
  "break": {
    "hyphenPenalty": 0.7,
    "exHyphenPenalty": 0.7,
    "urlPenalty": 1.2,
    "urlMinLen": 20
  },
  "math": {
    "fonts": [],
    "referenceInk": true,
    "breakAfter": {
      "rel": 0.8,
      "bin": 0.95
    },
    "breakBefore": {
      "rel": 0.85
    }
  },
  "cost": {
    "exponent": 3,
    "shrinkThreshold": 0.37,
    "shrinkCoeff": 0.6,
    "cap": 10000
  },
  "code": {
    "scale": 0.85,
    "contIndent": 2,
    "sidecarFrac": 0.4,
    "snapKerning": false,
    "breakAfter": " \t,;)}]>",
    "commentAware": true,
    "minCols": 8,
    "snapTolerance": 0.1,
    "snapMaxQ": 7,
    "fontFeatures": "",
    "fontFeaturesByLang": {}
  },
  "layout": {
    "minWrapWidth": 8
  },
  "table": {
    "cellPad": 0.4,
    "rowPad": 0.3
  },
  "terms": {
    "heading": "",
    "table": "",
    "figure": "",
    "equation": "",
    "captionSep": ""
  },
  "page": {
    "height": 995,
    "width": 666,
    "margin": 64,
    "margins": {},
    "size": "",
    "header": {},
    "footer": {}
  },
  "semantics": {
    "elements": {},
    "counters": {},
    "collectors": {},
    "html": {},
    "systems": {}
  },
  "project": {
    "doc": "",
    "starts": {},
    "urls": {}
  },
  "render": {
    "idPrefix": "tsr-",
    "runWidths": false,
    "math": "boxes",
    "profile": "page",
    "allowRawHtml": false
  },
  "source": {
    "frontMatter": false
  },
  "a11y": {
    "mathLabel": true,
    "textLayer": false
  },
  "exec": {
    "trust": "trusted"
  },
  "style": {
    "rules": []
  }
});
export const LEGACY_OPTIONS = Object.freeze(Object.assign(Object.create(null), {
  "widthPx": "host.width",
  "lang": "doc.lang",
  "baseSizePx": "doc.baseSize",
  "lineHeight": "doc.leading",
  "fontFamily": "fonts.body",
  "cjkFontFamily": "fonts.cjk",
  "paraIndentEm": "par.indent",
  "punctCompress": "cjk.punctCompress",
  "verbatimSnapKerning": "code.snapKerning",
  "codeFontFeatures": "code.fontFeatures",
  "codeFontFeaturesByLang": "code.fontFeaturesByLang",
  "trust": "exec.trust",
  "allowRawHtml": "render.allowRawHtml"
}));
export const POLICY = Object.freeze(Object.assign(Object.create(null), {
  "maxRounds": 64,
  "fontDeadlineMs": 4000,
  "fontRetryMs": 30000,
  "grammarRetryMs": 30000,
  "imageTimeoutMs": 15000,
  "sessionBudgetBytes": 67108864,
  "nativeImagePx": [
    512,
    384
  ],
  "resourceCacheEntries": 512,
  "resourceCacheBytes": 33554432,
  "resourceTtlMs": 300000,
  "resourceFailureTtlMs": 10000,
  "checkExecution": false
}));
export const STAGES = Object.freeze(["Compile","Execute","Ingest","Resolve","SoftBreak","BoxTree","Emit","Measure","Layout","Paginate","Paint"]);
const isSafeKey = (k) => k !== '__proto__' && k !== 'constructor' && k !== 'prototype';
// the value of a dotted setting in a (partial) settings document, else its default
export function settingOf(settings, path) {
  const [a, b] = path.split('.');
  const sec = settings && isSafeKey(a) && Object.hasOwn(settings, a) ? settings[a] : null;
  const v = sec && isSafeKey(b) && Object.hasOwn(sec, b) ? sec[b] : undefined;
  return v !== undefined ? v : (Object.hasOwn(SETTINGS, path) ? SETTINGS[path].def : undefined);
}
// one settings document from createEngine's legacy named options (MD-06) and
// an explicit `settings` object, which wins
export function settingsFromOptions(opts = {}) {
  const out = {};
  for (const [opt, path] of Object.entries(LEGACY_OPTIONS)) {
    if (!Object.hasOwn(opts, opt) || opts[opt] === undefined || opts[opt] === null) continue;
    const [a, b] = path.split('.');
    if (!isSafeKey(a) || !isSafeKey(b)) continue;
    if (!Object.hasOwn(out, a)) out[a] = {};
    out[a][b] = opts[opt];
  }
  if (opts.settings && typeof opts.settings === 'object') {
    for (const [a, sec] of Object.entries(opts.settings)) {
      if (!isSafeKey(a)) continue;
      if (sec && typeof sec === 'object' && !Array.isArray(sec)) {
        const dst = Object.hasOwn(out, a) && out[a] && typeof out[a] === 'object' ? { ...out[a] } : {};
        for (const [k, v] of Object.entries(sec)) if (isSafeKey(k)) dst[k] = v;
        out[a] = dst;
      } else out[a] = sec;
    }
  }
  return out;
}
