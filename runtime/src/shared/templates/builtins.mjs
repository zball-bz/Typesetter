// Built-in tsm:* standard package and template catalog (Spec 02 §1.4).
// All built-ins work seamlessly under trust: 'safe' with pure-data opts,
// keeping opts text out of #raw and validating bibliography paths via ResourceLocator.
import { defineTemplate, definePackage } from './core.mjs';

const THEOREM_KINDS = [
  ['definition', { 'zh-Hans': '定义', 'zh-Hant': '定義', ja: '定義', en: 'Definition' }],
  ['theorem', { 'zh-Hans': '定理', 'zh-Hant': '定理', ja: '定理', en: 'Theorem' }],
  ['lemma', { 'zh-Hans': '引理', 'zh-Hant': '引理', ja: '補題', en: 'Lemma' }],
  ['corollary', { 'zh-Hans': '推论', 'zh-Hant': '推論', ja: '系', en: 'Corollary' }],
  ['proposition', { 'zh-Hans': '命题', 'zh-Hant': '命題', ja: '命題', en: 'Proposition' }],
  ['example', { 'zh-Hans': '例', 'zh-Hant': '例', ja: '例', en: 'Example' }],
  ['remark', { 'zh-Hans': '注', 'zh-Hant': '註', ja: '注意', en: 'Remark' }],
];

const { strong, em, slot, when, para, group, heading, toc, lof, lot, notes, bibliography } =
  {
    strong: (s, ...kids) => s.strong(...kids),
    em: (s, ...kids) => s.em(...kids),
    slot: (s, k) => s.slot(k),
    when: (s, k, ...kids) => s.when(k, ...kids),
    para: (s, ...kids) => s.para(...kids),
    group: (s, opts, ...kids) => s.group(opts, ...kids),
    heading: (s, level, opts, ...kids) => s.heading(level, opts, ...kids),
    toc: (s) => s.toc(),
    lof: (s) => s.lof(),
    lot: (s) => s.lot(),
    notes: (s) => s.notes(),
    bibliography: (s, src, o) => s.bibliography(src, o),
  };

function installTheorems($, std, opts = {}) {
  const within = opts.within === null ? undefined : (opts.within ?? 'heading');
  const sharedCounter = opts.sharedCounter === true;
  const out = Object.create(null);
  if (sharedCounter) {
    $.counter('theorem', within ? { within } : {});
  }
  for (const [name, supplement] of THEOREM_KINDS) {
    out[name] = $.element(name, {
      counter: sharedCounter ? 'theorem' : (within ? { within } : {}),
      numbering: 'always',
      supplement,
      title: { arg: 'title' },
      sites: [{
        where: 'prepend',
        at: 'first-para',
        template: [
          strong(std, slot(std, 'supplement'), ' ', slot(std, 'number'), when(std, 'title', ' (', slot(std, 'title'), ')'), '.'),
          ' ',
        ],
      }],
      html: { element: 'section', typeset: { frame: true } },
    });
  }
  out.proof = $.element('proof', {
    numbering: false,
    title: { arg: 'title' },
    sites: [
      {
        where: 'prepend',
        at: 'first-para',
        template: [
          em(std, String(opts.lang ?? '').startsWith('zh') ? '证明' : 'Proof', when(std, 'title', ' (', slot(std, 'title'), ')'), '.'),
          ' ',
        ],
      },
      {
        where: 'append',
        at: 'last-para',
        template: [' ∎'],
      },
    ],
    html: { element: 'section' },
  });
  return Object.freeze(out);
}

export const tsmTheorems = definePackage({
  name: 'tsm:theorems',
  defaults: { within: 'heading', sharedCounter: false },
  setup({ $, std }, opts) {
    return installTheorems($, std, opts);
  },
  exports: Object.create(null),
});

function buildTitleBlock(std, opts, { keywordsLabel = 'Keywords' } = {}) {
  const items = [];
  if (opts.title !== undefined && opts.title !== null && opts.title !== '') {
    items.push(heading(std, 1, { role: 'doc-title' }, opts.title));
  }
  if (opts.subtitle !== undefined && opts.subtitle !== null && opts.subtitle !== '') {
    items.push(para(std, { role: 'subtitle' }, opts.subtitle));
  }
  const metaParts = [];
  if (opts.author !== undefined && opts.author !== null && opts.author !== '') {
    metaParts.push(Array.isArray(opts.author) ? opts.author.map(String).join(', ') : opts.author);
  }
  if (opts.date !== undefined && opts.date !== null && opts.date !== '') {
    if (metaParts.length) metaParts.push(' · ');
    metaParts.push(opts.date);
  }
  if (metaParts.length) {
    items.push(para(std, { role: 'byline' }, ...metaParts));
  }
  if (opts.abstract !== undefined && opts.abstract !== null && opts.abstract !== '') {
    items.push(group(std, { role: 'abstract' }, para(std, opts.abstract)));
  }
  if (opts.keywords !== undefined && opts.keywords !== null && opts.keywords !== '') {
    const kw = Array.isArray(opts.keywords) ? opts.keywords.join(', ') : opts.keywords;
    items.push(para(std, { role: 'keywords' }, strong(std, `${keywordsLabel}: `), kw));
  }
  return items.length ? group(std, { role: 'title-block' }, ...items) : null;
}

async function standardLayout(body, { std }, opts, layoutOpts = {}) {
  const nodes = [];
  const header = buildTitleBlock(std, opts, layoutOpts);
  if (header) nodes.push(header);
  if (opts.toc) nodes.push(toc(std));
  if (opts.lof) nodes.push(lof(std));
  if (opts.lot) nodes.push(lot(std));
  nodes.push(body);
  if (opts.notes === true) nodes.push(notes(std));
  if (opts.bibliography) {
    const src = typeof opts.bibliography === 'string' ? opts.bibliography : String(opts.bibliography);
    nodes.push(await bibliography(std, src, opts.bibCited ? { cited: opts.bibCited } : {}));
  }
  return nodes;
}

export const tsmArticle = defineTemplate({
  name: 'tsm:article',
  defaults: { lang: 'en', toc: false, accent: '#1d4ed8', autoNotes: true },
  settings: (opts) => ({
    doc: { lang: opts.lang, baseSize: 16, leading: 1.6, autoNotes: opts.autoNotes !== false },
    cjk: { punctCompress: 'book' },
  }),
  tokens: (opts) => ({
    '--tsr-accent': String(opts.accent ?? '#1d4ed8'),
  }),
  setup({ $, std }, opts) {
    if (opts.theorems) installTheorems($, std, typeof opts.theorems === 'object' ? opts.theorems : {});
  },
  layout: (body, ctx, opts) => standardLayout(body, ctx, opts),
});

export const tsmPaper = defineTemplate({
  name: 'tsm:paper',
  defaults: { lang: 'en', toc: false, theorems: true, accent: '#1d4ed8', autoNotes: true },
  settings: (opts) => ({
    doc: { lang: opts.lang, baseSize: 15, leading: 1.55, autoNotes: opts.autoNotes !== false },
    cjk: { punctCompress: 'book' },
    page: {
      size: opts.paperSize ?? 'A4',
      margin: opts.margin ?? '25mm',
      header: opts.header ?? { center: typeof opts.runningTitle === 'string' ? opts.runningTitle : (typeof opts.title === 'string' ? opts.title : ''), skipFirst: true },
      footer: opts.footer ?? { center: '{page} / {pages}' },
    },
  }),
  tokens: (opts) => ({
    '--tsr-accent': String(opts.accent ?? '#1d4ed8'),
  }),
  setup({ $, std }, opts) {
    if (opts.theorems !== false) {
      installTheorems($, std, typeof opts.theorems === 'object' ? opts.theorems : { lang: opts.lang });
    }
    $.set({ kind: 'heading', level: 1 }, { keepWithNext: true });
  },
  layout: (body, ctx, opts) => {
    const kwLabel = String(opts.lang ?? '').startsWith('zh') ? '关键词' : 'Keywords';
    return standardLayout(body, ctx, opts, { keywordsLabel: kwLabel });
  },
});

export const tsmBook = defineTemplate({
  name: 'tsm:book',
  defaults: { lang: 'en', toc: true, lof: false, lot: false, accent: '#1e3a8a', autoNotes: true },
  settings: (opts) => ({
    doc: { lang: opts.lang, baseSize: 16, leading: 1.65, autoNotes: opts.autoNotes !== false },
    cjk: { punctCompress: 'book' },
    page: {
      size: opts.paperSize ?? 'A4',
      margin: opts.margin ?? { top: '24mm', bottom: '26mm', inner: '28mm', outer: '22mm' },
      header: opts.header ?? { left: '{section}', right: '{page}', skipFirst: true, skipChapterStart: true },
      footer: opts.footer ?? { center: '{page}' },
    },
  }),
  tokens: (opts) => ({
    '--tsr-accent': String(opts.accent ?? '#1e3a8a'),
  }),
  setup({ $, std }, opts) {
    installTheorems($, std, typeof opts.theorems === 'object' ? opts.theorems : { lang: opts.lang });
    $.set({ kind: 'heading', level: 1 }, { breakBefore: 'page', keepWithNext: true });
    $.set({ kind: 'heading', level: 2 }, { keepWithNext: true });
  },
  layout: (body, ctx, opts) => standardLayout(body, ctx, opts),
});

export const tsmNote = defineTemplate({
  name: 'tsm:note',
  defaults: { lang: 'en', toc: false, accent: '#0f766e', autoNotes: true },
  settings: (opts) => ({
    doc: { lang: opts.lang, baseSize: 15, leading: 1.5, autoNotes: opts.autoNotes !== false },
    cjk: { punctCompress: 'book' },
  }),
  tokens: (opts) => ({
    '--tsr-accent': String(opts.accent ?? '#0f766e'),
  }),
  setup({ $, std }, opts) {
    if (opts.theorems) installTheorems($, std, typeof opts.theorems === 'object' ? opts.theorems : {});
  },
  layout: (body, ctx, opts) => standardLayout(body, ctx, opts),
});

export const BUILTIN_TEMPLATES = Object.freeze(Object.assign(Object.create(null), {
  'tsm:article': tsmArticle,
  'tsm:paper': tsmPaper,
  'tsm:book': tsmBook,
  'tsm:note': tsmNote,
  'tsm:theorems': tsmTheorems,
}));

export function getBuiltinTemplate(spec) {
  const s = String(spec ?? '');
  return Object.hasOwn(BUILTIN_TEMPLATES, s) ? BUILTIN_TEMPLATES[s] : null;
}
