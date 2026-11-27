// tree-sitter-tsm — highlighting grammar for the Typesetter markup language.
// Single source of truth: delimiters, classes, and scanner guards are generated
// from engine/src/syntax/syntax.def via tools/gen-grammars.mjs (Spec 01 §1).
const R = require('./syntax-regex.js');
const re = (src) => new RegExp(src);

module.exports = grammar({
  name: 'tsm',

  extras: () => [],

  externals: ($) => [
    $.math_span,
    $.escaped_dollar,
    $.fence_open,
    $.code_span,
    $.strong,
    $.emphasis,
    $.label,
    $.quote_marker,
  ],

  rules: {
    document: ($) => repeat(choice($._block, $._newline)),

    _block: ($) => choice(
      $.fenced_block,
      $.block_comment,
      $.heading,
      $.rule_line,
      $.region_open,
      $.region_close,
      $.list_line,
      $.quote_line,
      $.code_statement,
      $.code_block,
      $.paragraph_line,
    ),

    _newline: () => token(/\r?\n/),

    // = 标题 … <label>   (whole line; trailing label captured separately)
    heading: ($) => prec.right(seq(
      field('marker', $.heading_marker),
      repeat($._inline),
    )),
    heading_marker: () => token(prec(3, re(R.headingMarker))),

    rule_line: () => token(prec(3, re(R.ruleLine))),

    // #!name(args…) — args may span lines; approximate as the rest of line
    region_open: () => token(prec(3, re(`${R.regionOpen}(${R.regionArgs})?[ \\t]*`))),
    region_close: () => token(prec(3, re(`${R.regionClose}[ \\t]*`))),

    // #let / #export statement lines
    code_statement: () => token(prec(2, re(R.statement))),
    // #{ … } statement blocks (one token, as the engine colors them)
    code_block: () => token(prec(2, re(R.stmtBlock))),

    // ``` fences: external scanner enforces CommonMark backtick info guard
    fenced_block: ($) => seq(
      field('open', alias($.fence_open, $.fence_delim)),
      token(/\r?\n/),
      repeat(seq(optional($.fence_content), token(/\r?\n/))),
      field('close', alias($.fence_close_delim, $.fence_delim)),
    ),
    fence_close_delim: () => token(prec(4, /[ ]{0,3}`{3,}[ \t]*/)),
    fence_content: () => token(prec(1, /[^`\n][^\n]*|`[^`][^\n]*|`/)),

    block_comment: () => token(prec(4, re(R.comment))),

    list_line: ($) => prec.right(seq(
      field('marker', $.list_marker),
      repeat($._inline),
    )),
    list_marker: () => token(prec(3, re(R.listMarker))),
    quote_line: ($) => prec.right(seq(
      field('marker', $.quote_marker),
      repeat($._inline),
    )),

    paragraph_line: ($) => prec.right(repeat1($._inline)),

    _inline: ($) => choice(
      $.escaped_dollar,
      $.code_span,
      $.math_span,
      $.footnote,
      $.strong,
      $.emphasis,
      $.link,
      $.autolink,
      $.reference,
      $.label,
      $.keyword_form,
      $.splice,
      $.cell_bar,
      $.word,
      $.punct,
    ),

    // ^[…] footnote sugar (notes-design.md §1); body approximated as opaque
    footnote: () => token(prec(1, re(R.note))),
    link: () => token(re(R.linkText + R.linkUrl)),
    autolink: () => token(prec(1, re(R.url))),
    reference: () => token(re(R.referenceTs)),
    // #name.head(...)  #(expr)  #toc  #$ — the head, then its JS arguments
    splice: ($) => prec.right(seq($.splice_head, optional($.splice_args))),
    splice_head: () => token(re(R.spliceTs)),
    splice_args: () => token.immediate(re(R.spliceArgs)),
    keyword_form: ($) => prec.right(seq($.keyword_head, optional($.splice_args))),
    keyword_head: () => token(prec(1, re(R.keywordHeadTs))),
    cell_bar: () => token('|'),

    // PrevIdent + Intraword word rule: keeps user@host, word#todo, snake_case, 2*3*4 intact
    word: () => token(prec(-1, /[A-Za-z0-9_]+(?:(?:[@#][A-Za-z0-9_.-]*)|(?:\*[A-Za-z0-9_]+))*/)),
    punct: () => token(prec(-2, /\\[^\n]|[^\sA-Za-z0-9_]|[ \t]+/)),
  },
});
