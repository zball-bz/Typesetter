// Regex sources for the tsm grammars — this tree-sitter grammar
// and the VS Code TextMate grammar (tools/gen-grammars.mjs) — derived from
// the engine's syntax table, engine/src/syntax/syntax.def, through
// runtime/src/shared/syntax.gen.json (Spec 01 §1 Single Source of Truth).
const SYN = require('../../runtime/src/shared/syntax.gen.json');

const inline = Object.fromEntries(SYN.inline.map((r) => [r.id, r]));
const block = Object.fromEntries(SYN.block.map((r) => [r.id, r]));
const esc = (s) => s.replace(/[.*+?^${}()|[\]\\/]/g, '\\$&');
const cls = (name) => SYN.classes[name];          // a character-class body, e.g. A-Za-z_
const word = (starter) => starter.split(' ')[0];   // "``` INFO" → "```"
const literal = (s) => s.replace(/[A-Z][A-Z_]+$/, '');  // "#!NAME" → "#!"
// everything up to a multi-character closer c0c1c2: ([^c0]|c0[^c1]|c0c1[^c2])*
const notCloser = (c) =>
  '(' + [...c].map((ch, k) => esc(c.slice(0, k)) + `[^${esc(ch)}]`).join('|') + ')*';

const ident = `[${cls('IdStart')}][${cls('IdCont')}]*`;
const bareId = `[${cls('IdStart')}][${cls('IdCont')}]*(?:[${esc(cls('IdJoin'))}][${cls('IdCont')}]+)*`;
const nonLabelWs = '\\x00-\\x20\\x7f\\u0085\\u00a0\\u1680\\u2000-\\u200a\\u2028\\u2029\\u202f\\u205f\\u3000';
const labelInner = `[^${nonLabelWs}<>\\[\\]@,;\\\\]+`;
const headingMax = Number(/\{1,(\d+)\}/.exec(block.heading.starter)[1]);

module.exports = {
  version: SYN.version,
  classes: SYN.classes,
  // block lines
  headingMarker: `={1,${headingMax}} `,
  headingMax,
  ruleLine: `${esc(block.rule.starter[0])}{${block.rule.starter.length},}[ \\t]*`,
  regionOpen: `${esc(literal(word(block.region.starter)))}${ident}`,
  regionClose: `#${ident}!`,  // an Explicit container's named closer
  regionArgs: '\\([^\\n]*\\)',
  statement: `(?:#let|#export) [^\\n]*`,
  stmtOpen: esc(block.stmt.starter),
  // #{ … }: closed on its own line, or up to the first line that starts
  // with '}' (a JS block's body is indented)
  stmtBlock: `${esc(block.stmt.starter)}([^\\n]*\\}[ \\t]*|([^\\n]*[^}\\n \\t])?[ \\t]*(\\n([^}\\n][^\\n]*)?)*\\n\\}[ \\t]*)`,
  fenceDelim: `[ ]{0,3}${esc(word(block.fence.starter))}[` + '`' + `]*[^` + '`' + `\\n]*`,
  fenceRun: `${esc(word(block.fence.starter)[0])}{${word(block.fence.starter).length},}`,
  quoteMarker: `${esc(block.quote.starter.trimEnd())}(?:[ \\t]|(?=$))`,
  // (plan P3-34) `/ ` a description item's (its term up to `: ` is text here)
  listMarker: '([-+/]|[0-9]+\\.) ',
  comment: `${esc(inline.comment.open)}${notCloser(inline.comment.close)}${esc(inline.comment.close)}`,
  commentOpen: esc(inline.comment.open),
  commentClose: esc(inline.comment.close),
  // inline atoms and pairs (Spec 01 §3)
  code: '`+[^`\\n]*`+',
  escapedDollar: '\\$\\$|\\\\\\$',
  mathDisplay: '^[ \\t]*\\$[ \\t]+(?=(?:\\\\\\$|[^$\\n \\t]))(?:\\\\\\$|[^$\\n])*[ \\t]+\\$(?=[ \\t]*(?:<' + labelInner + '>)?[ \\t]*$)',
  mathInline: '\\$(?![ \\t$])(?:\\\\\\$|[^$\\n])*?(?<![ \\t\\\\])\\$(?![0-9])',
  // Multiline inline math for TextMate: exclude currency amounts ($5, $50/yr., $1,000.00, $50 per year)
  // while keeping valid digit-led math ($2 +\nx$); close at first valid unescaped `$` or abort before first invalid `$`.
  mathInlineOpen: '\\$(?![ \\t$\\n]|$)(?![0-9]+(?:[.,][0-9]+)*(?:(?:[KMBkmb%]|/[A-Za-z]+)[.,;:!?)\\]\'"]*(?:[ \\t]|$)|[.,;:!?)\\]\'"]*(?:$|[ \\t]+[A-Za-z])))(?:\\\\[^\\n]|[^$\\\\\\n])*$',
  mathInlineClose: '^(?=[ \\t]*(?:$|={1,6} |>(?:[ \\t]|$)|`{3,}|(?:[-+]|[0-9]+\\.) |#(?:!|(?:let|export)(?:[ \\t]|$)|\\{|[A-Za-z_][A-Za-z0-9_]*![ \\t]*$)|%--|---))|^(?:\\\\[^\\n]|[^$\\\\\\n])*(?:(?<![ \\t])(?<!^)\\$(?![0-9])|(?=\\$))',
  note: `${esc(inline.note.open)}[^\\]\\n]*${esc(inline.note.close)}`,
  strong: '(?<![A-Za-z0-9)\\]}])\\*(?![ \\t*\\n])(?:\\\\.|[^*\\n])*?(?<![ \\t\\\\])\\*(?![A-Za-z0-9(\\[])',
  em: '(?<![A-Za-z0-9<>*+#./-])_(?![ \\t_\\n])(?:\\\\.|[^_\\n])*?(?<![ \\t\\\\])_(?![A-Za-z0-9<>*+#./-])',
  linkText: `${esc(inline.link.open)}[^\\]\\n]*\\]`,
  url: `[Hh][Tt][Tt][Pp][Ss]?${esc(literal(inline.url.open.replace(/^[A-Z]+/, '')))}` +
    '[!#%&\'()*+,\\-./0-9:;=?@A-Z\\[\\]^_a-z{}~]*[#%&(+\\-/0-9=@A-Z\\[^a-z{}]',
  linkUrl: '\\([^)\\n]*\\)',
  // @id, or @[ids] with PrevIdent lookbehind for TextMate (Spec 01 §3.4);
  // bracketed ids match LabelChar (excluding ASCII/Unicode whitespace and `;<>[]@`) plus escaped `\,`/`\]`/`\\`.
  reference: `(?<![${cls('SpliceCont')}])${esc(inline.ref.open)}(?:${bareId}|` +
    `${esc(inline.refs.open.slice(inline.ref.open.length))}[ \\t]*(?:\\\\[,\\]\\\\]|[^${nonLabelWs}<>\\[\\]@,;\\\\])+(?:[ \\t]*,[ \\t]*(?:\\\\[,\\]\\\\]|[^${nonLabelWs}<>\\[\\]@,;\\\\])+)*[ \\t]*\\])`,
  referenceTs: `${esc(inline.ref.open)}(?:${bareId}|` +
    `${esc(inline.refs.open.slice(inline.ref.open.length))}[ \\t]*(?:\\\\[,\\]\\\\]|[^${nonLabelWs}<>\\[\\]@,;\\\\])+(?:[ \\t]*,[ \\t]*(?:\\\\[,\\]\\\\]|[^${nonLabelWs}<>\\[\\]@,;\\\\])+)*[ \\t]*\\])`,
  label: `<${labelInner}>`,
  splice: `(?<![${cls('SpliceCont')}])${esc(literal(inline.splice.open))}(?:\\(|\\$(?![${cls('SpliceCont')}])|[${cls('SpliceHead')}][${cls('SpliceCont')}.]*)`,
  spliceTs: `${esc(literal(inline.splice.open))}(?:\\(|\\$(?:\\.[${cls('SpliceHead')}][${cls('SpliceCont')}.]*)?|[${cls('SpliceHead')}][${cls('SpliceCont')}.]*)`,
  keywordHead: `(?<![${cls('SpliceCont')}])${esc(literal(inline.splice.open))}(${SYN.keywords.map((k) => k.keyword).join('|')})`,
  keywordHeadTs: `${esc(literal(inline.splice.open))}(${SYN.keywords.map((k) => k.keyword).join('|')})`,
  // a splice's JS arguments, on one line, parentheses nested two deep
  spliceArgs: '\\(([^()\\n]|\\(([^()\\n]|\\([^()\\n]*\\))*\\))*\\)',
};
