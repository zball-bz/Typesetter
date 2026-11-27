// Spec 02 §1.2 Shape A (.mjs parity partner to my-paper.tsm)
import { defineTemplate } from '../../runtime/src/shared/templates/core.mjs';

export default defineTemplate({
  name: 'my-paper',
  defaults: { lang: 'zh-Hans', toc: true },
  settings: (opts) => ({
    doc: { lang: opts.lang, baseSize: 16, leading: 1.6 },
    cjk: { punctCompress: 'book' },
    page: { size: 'A4', margin: '25mm' },
  }),
  tokens: { '--tsr-accent': '#1d4ed8' },
  setup({ $, std }, opts) {
    $.element('theorem', {
      counter: { within: 'heading' },
      numbering: 'always',
      supplement: { 'zh-Hans': '定理', en: 'Theorem' },
      sites: [{ where: 'prepend', at: 'first-para', template: [std.strong(std.slot('supplement'), ' ', std.slot('number'), '.'), ' '] }],
    });
    $.set({ kind: 'heading', level: 1 }, { breakBefore: 'page', keepWithNext: true });
  },
  layout: async (body, { std }, opts) => {
    const titleChildren = [std.heading(1, {}, opts.title ?? 'Untitled')];
    if (opts.abstract) {
      titleChildren.push(std.group({ role: 'abstract' }, std.para(opts.abstract)));
    }
    return [
      std.group({ role: 'title-block' }, ...titleChildren),
      ...(opts.toc ? [std.toc()] : []),
      body,
      ...(opts.bibliography ? [await std.bibliography(opts.bibliography)] : []),
    ];
  },
});
