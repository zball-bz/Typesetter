<!-- GENERATED from engine/schema/schema.json by tools/gen-schema.mjs — do not edit. -->
# Ops vocabulary (generated)

The kind table of document-model §2.1, generated from `engine/schema/schema.json`. Ops version 18, min compat 11.

| id | kind | level | body | inline | attributes (writer order: domain) | constructor |
|---|---|---|---|---|---|---|
| 0 | `doc` | block | blocks | unsupported | `dir`: enum:ltr\|rtl\|auto | — |
| 1 | `para` | block | inline | container | `cont`: bool; `dir`: enum:ltr\|rtl\|auto; `label`: label; `role`: ident; `slot`: ident; `syn`: ident; `copy`: copy; `class`: classlist; `ext`: ext; `style`: delta; `attach`: enum:prev\|next\|both | `para({options}, …)` |
| 2 | `heading` | block | inline | unsupported | `level`: int:1:6; `label`: label; `dir`: enum:ltr\|rtl\|auto; `role`: ident; `slot`: ident; `syn`: ident; `copy`: copy; `class`: classlist; `ext`: ext; `style`: delta; `attach`: enum:prev\|next\|both | `heading(level, label, {options}, …)` |
| 3 | `list` | block | items | unsupported | `ordered`: bool; `start`: int:-1073741824:1073741824; `numbering`: str; `dir`: enum:ltr\|rtl\|auto; `label`: label; `role`: ident; `slot`: ident; `syn`: ident; `copy`: copy; `class`: classlist; `ext`: ext; `style`: delta; `attach`: enum:prev\|next\|both | `list(ordered, start, {options}, …)` |
| 4 | `item` | block | blocks | unsupported | `label`: label; `role`: ident; `slot`: ident; `syn`: ident; `copy`: copy; `class`: classlist; `ext`: ext; `style`: delta; `attach`: enum:prev\|next\|both | `item({options}, …)` |
| 5 | `quote` | block | blocks | unsupported | `dir`: enum:ltr\|rtl\|auto; `label`: label; `role`: ident; `slot`: ident; `syn`: ident; `copy`: copy; `class`: classlist; `ext`: ext; `style`: delta; `attach`: enum:prev\|next\|both | `quote({options}, …)` |
| 6 | `codeblock` | block | code | unsupported | `lang`: token; `wrap`: bool; `lineNo`: int:0:1048576; `hl`: rangeset; `sidecar`: str; `snapKerning`: bool; `sidecarFrac`: num:0.1:0.9; `contIndent`: int:0:40; `features`: features; `overlays`: names; `label`: label; `role`: ident; `slot`: ident; `syn`: ident; `copy`: copy; `class`: classlist; `ext`: ext; `style`: delta; `attach`: enum:prev\|next\|both | `codeblock(lang, lines, {options}, …)` |
| 7 | `rule` | block | none | unsupported | `label`: label; `role`: ident; `slot`: ident; `syn`: ident; `copy`: copy; `class`: classlist; `ext`: ext; `style`: delta; `attach`: enum:prev\|next\|both | `rule({options}, …)` (nullary) |
| 8 | `group` | adaptive | position | container | `role`: ident; `label`: label; `name`: str; `kind`: ident; `dir`: enum:ltr\|rtl\|auto; `slot`: ident; `syn`: ident; `copy`: copy; `class`: classlist; `ext`: ext; `style`: delta; `attach`: enum:prev\|next\|both | `group({options}, …)` |
| 9 | `table` | block | rows | unsupported | `cols`: int:1:64; `align`: token; `label`: label; `tracks`: tracks; `rules`: enum:grid\|booktabs\|none; `header`: int:0:64; `dir`: enum:ltr\|rtl\|auto; `role`: ident; `slot`: ident; `syn`: ident; `copy`: copy; `class`: classlist; `ext`: ext; `style`: delta; `attach`: enum:prev\|next\|both | `table(body, {options}, …)` |
| 10 | `trow` | block | cells | unsupported | `label`: label; `role`: ident; `slot`: ident; `syn`: ident; `copy`: copy; `class`: classlist; `ext`: ext; `style`: delta; `attach`: enum:prev\|next\|both | `row({options}, …)` |
| 11 | `tcell` | block | blocks | unsupported | `colspan`: int:1:64; `rowspan`: int:1:1000; `align`: enum:l\|c\|r; `valign`: enum:top\|middle\|bottom; `label`: label; `role`: ident; `slot`: ident; `syn`: ident; `copy`: copy; `class`: classlist; `ext`: ext; `style`: delta; `attach`: enum:prev\|next\|both | `cell({options}, …)` |
| 12 | `term` | adaptive | inline | unsupported | `name`: str; `label`: label; `role`: ident; `slot`: ident; `syn`: ident; `copy`: copy; `class`: classlist; `ext`: ext; `style`: delta; `attach`: enum:prev\|next\|both | `term(name, {options}, …)` |
| 13 | `collect` | block | data | unsupported | `what`: ident; `form`: enum:all; `cited`: enum:cited\|cited-then-all; `label`: label; `role`: ident; `slot`: ident; `syn`: ident; `copy`: copy; `class`: classlist; `ext`: ext; `style`: delta; `attach`: enum:prev\|next\|both | `collect({options}, …)` |
| 14 | `mathblock` | block | none | unsupported | `src`: str; `label`: label; `name`: str; `role`: ident; `slot`: ident; `syn`: ident; `copy`: copy; `class`: classlist; `ext`: ext; `style`: delta; `attach`: enum:prev\|next\|both | `mathblock(src, label, {options}, …)` |
| 15 | `error` | adaptive | none | error | `message`: str; `code`: ident; `label`: label; `role`: ident; `slot`: ident; `syn`: ident; `copy`: copy; `class`: classlist; `ext`: ext; `style`: delta; `attach`: enum:prev\|next\|both | `error(code, message, {options}, …)` (sealed) |
| 16 | `comment` | trivia | text | skip | `label`: label; `role`: ident; `slot`: ident; `syn`: ident; `copy`: copy; `class`: classlist; `ext`: ext; `style`: delta; `attach`: enum:prev\|next\|both | `comment(text, {options}, …)` |
| 17 | `text` | inline | none | text | — | `text(text, …)` (sealed) |
| 18 | `styled` | transparent | position | container | `font`: font; `lang`: lang; `color`: color; `sizePx`: num:1:2000; `weight`: int:100:900; `italic`: bool; `decoration`: flags:UNDER=0,OVER=1,STRIKE=2; `fontRole`: enum:body\|mono; `baseline`: enum:super\|sub; `size`: size; `hang`: enum:indent\|content; `parIndent`: len; `parAlign`: enum:justify\|start\|center\|end; `parHyphenate`: enum:auto\|true\|false; `blockGap`: gap; `blockIndent`: len; `keepWithNext`: bool; `listMarker`: str; `matchKind`: ident; `matchRole`: ident; `matchClass`: ident; `matchLang`: lang; `matchDepth`: int:1:16; `matchWhere`: where; `snapKerning`: bool; `sidecarFrac`: num:0.1:0.9; `contIndent`: int:0:40; `features`: features; `overlays`: names; `punct`: enum:full\|book\|none; `parSingleLine`: enum:align\|center; `keep`: enum:together\|with-next\|both; `spaceBefore`: len; `spaceAfter`: len; `breakBefore`: enum:auto\|page; `breakAfter`: enum:auto\|page; `parHang`: len; `parHangAfter`: int:0:100; `boxPadding`: lens; `boxBorder`: lens; `boxBorderColor`: color; `boxBackground`: color; `media`: enum:all\|screen\|paged; `beside`: enum:clear\|shrink; `breakerTolerance`: num:0:100000; `breakerStretch`: len; `placeFloat`: enum:none\|left\|right\|top\|bottom\|page\|inline; `textSpace`: enum:normal\|pre; `textWrap`: enum:wrap\|nowrap; `autospace`: enum:none\|normal; `hyphens`: enum:none\|manual\|auto; `overflowWrap`: enum:normal\|separators\|anywhere; `dir`: enum:ltr\|rtl\|auto; `placeWidth`: size; `placeGap`: len; `label`: label; `role`: ident; `slot`: ident; `syn`: ident; `copy`: copy; `class`: classlist; `ext`: ext; `style`: delta; `attach`: enum:prev\|next\|both | `styled({options}, …)` |
| 19 | `link` | inline | inline | container | `url`: url; `target`: str; `to`: ident; `label`: label; `role`: ident; `slot`: ident; `syn`: ident; `copy`: copy; `class`: classlist; `ext`: ext; `style`: delta; `attach`: enum:prev\|next\|both | `link(url, {options}, …)` |
| 20 | `code` | inline | text | code | `label`: label; `role`: ident; `slot`: ident; `syn`: ident; `copy`: copy; `class`: classlist; `ext`: ext; `style`: delta; `attach`: enum:prev\|next\|both | `code(text, {options}, …)` |
| 21 | `ref` | inline | none | container | `target`: str; `url`: url; `form`: ident; `supplement`: str; `label`: label; `role`: ident; `slot`: ident; `syn`: ident; `copy`: copy; `class`: classlist; `ext`: ext; `style`: delta; `attach`: enum:prev\|next\|both | `ref(target, {options}, …)` |
| 22 | `mathinline` | inline | none | object | `src`: str; `label`: label; `role`: ident; `slot`: ident; `syn`: ident; `copy`: copy; `class`: classlist; `ext`: ext; `style`: delta; `attach`: enum:prev\|next\|both | `mathinline(src, {options}, …)` |
| 23 | `raw` | adaptive | none | object | `html`: html; `w`: num:0:100000; `h`: num:0:100000; `measure`: enum:declared\|host; `minWidth`: len; `label`: label; `role`: ident; `slot`: ident; `syn`: ident; `copy`: copy; `class`: classlist; `ext`: ext; `style`: delta; `attach`: enum:prev\|next\|both | `raw(html, {options}, …)` |
| 24 | `hardbreak` | inline | none | break | `label`: label; `role`: ident; `slot`: ident; `syn`: ident; `copy`: copy; `class`: classlist; `ext`: ext; `style`: delta; `attach`: enum:prev\|next\|both | — |
| 25 | `seq` | transparent | position | container | `label`: label; `role`: ident; `slot`: ident; `syn`: ident; `copy`: copy; `class`: classlist; `ext`: ext; `style`: delta; `attach`: enum:prev\|next\|both | `seq({options}, …)` (sealed) |
| 26 | `image` | adaptive | none | object | `src`: url; `alt`: str; `w`: num:0:100000; `h`: num:0:100000; `scale`: num:0:100; `side`: enum:left\|right; `label`: label; `role`: ident; `slot`: ident; `syn`: ident; `copy`: copy; `class`: classlist; `ext`: ext; `style`: delta; `attach`: enum:prev\|next\|both | `image(src, {options}, …)` |
| 27 | `note` | inline | blocks | unsupported | `label`: label; `role`: ident; `slot`: ident; `syn`: ident; `copy`: copy; `class`: classlist; `ext`: ext; `style`: delta; `attach`: enum:prev\|next\|both | `note({options}, …)` |
| 28 | `field` | inline | none | skip | `name`: str; `of`: str; `label`: label; `role`: ident; `slot`: ident; `syn`: ident; `copy`: copy; `class`: classlist; `ext`: ext; `style`: delta; `attach`: enum:prev\|next\|both | `field(name, {options}, …)` |
| 29 | `event` | trivia | none | skip | `counter`: ident; `set`: intlist; `step`: int:1:16; `add`: int:-1073741824:1073741824; `numbering`: str; `supplement`: str; `label`: label; `role`: ident; `slot`: ident; `syn`: ident; `copy`: copy; `class`: classlist; `ext`: ext; `style`: delta; `attach`: enum:prev\|next\|both | — |
| 30 | `entry` | trivia | inline | skip | `key`: str; `sortKey`: str; `label`: label; `role`: ident; `slot`: ident; `syn`: ident; `copy`: copy; `class`: classlist; `ext`: ext; `style`: delta; `attach`: enum:prev\|next\|both | `entry({options}, …)` |
| 31 | `slot` | inline | none | skip | `name`: str; `or`: str; `label`: label; `role`: ident; `slot`: ident; `syn`: ident; `copy`: copy; `class`: classlist; `ext`: ext; `style`: delta; `attach`: enum:prev\|next\|both | `slot(name, {options}, …)` |
| 32 | `when` | transparent | position | container | `of`: str; `label`: label; `role`: ident; `slot`: ident; `syn`: ident; `copy`: copy; `class`: classlist; `ext`: ext; `style`: delta; `attach`: enum:prev\|next\|both | `when(of, {options}, …)` |
| 33 | `each` | transparent | position | container | `of`: str; `sep`: str; `label`: label; `role`: ident; `slot`: ident; `syn`: ident; `copy`: copy; `class`: classlist; `ext`: ext; `style`: delta; `attach`: enum:prev\|next\|both | `each(of, {options}, …)` |
| 34 | `math` | inline | data | object | `display`: bool; `label`: label; `role`: ident; `slot`: ident; `syn`: ident; `copy`: copy; `class`: classlist; `ext`: ext; `style`: delta; `attach`: enum:prev\|next\|both | `math({options}, …)` |
| 35 | `mathsrc` | trivia | none | skip | `src`: str; `label`: label; `role`: ident; `slot`: ident; `syn`: ident; `copy`: copy; `class`: classlist; `ext`: ext; `style`: delta; `attach`: enum:prev\|next\|both | `mathsrc(src, {options}, …)` (sealed) |
| 36 | `equations` | block | blocks | unsupported | `label`: label; `role`: ident; `slot`: ident; `syn`: ident; `copy`: copy; `class`: classlist; `ext`: ext; `style`: delta; `attach`: enum:prev\|next\|both | `equations({options}, …)` |
| 37 | `fill` | inline | none | fill | `label`: label; `role`: ident; `slot`: ident; `syn`: ident; `copy`: copy; `class`: classlist; `ext`: ext; `style`: delta; `attach`: enum:prev\|next\|both | `fill({options}, …)` (nullary) |
| 38 | `terms` | block | items | unsupported | `label`: label; `role`: ident; `slot`: ident; `syn`: ident; `copy`: copy; `class`: classlist; `ext`: ext; `style`: delta; `attach`: enum:prev\|next\|both | `terms({options}, …)` |
| 39 | `decl_mark` | trivia | none | skip | `epoch`: int:0:1073741824; `label`: label; `role`: ident; `slot`: ident; `syn`: ident; `copy`: copy; `class`: classlist; `ext`: ext; `style`: delta; `attach`: enum:prev\|next\|both | — |
| 40 | `graphic` | block | data | unsupported | `w`: num:1:100000; `h`: num:1:100000; `scale`: num:0:100; `alt`: str; `spec`: str; `label`: label; `role`: ident; `slot`: ident; `syn`: ident; `copy`: copy; `class`: classlist; `ext`: ext; `style`: delta; `attach`: enum:prev\|next\|both | `graphic({options}, …)` (sealed) |

Derived constructors (`stdlib.ctors`): `strong({options}, …)`, `em({options}, …)`, `style({options}, …)`, `figure(body, {options}, …)`, `toc({options}, …)` (nullary), `glossary({options}, …)` (nullary), `lof({options}, …)` (nullary), `lot({options}, …)` (nullary), `index({options}, …)` (nullary), `notes({options}, …)` (nullary), `pagebreak({options}, …)` (nullary), `linebreak({options}, …)` (nullary), `attach(attach, {options}, …)`, `bibliography(src, {options}, …)`, `counterUpdate(counter, {options}, …)`, `node(kind, {options}, …)` (sealed). Std functions: `val`, `m`, `plain`, `use`, `template`.

| op | id |
|---|---|
| MAKE_TEXT | 1 |
| MAKE_NODE | 2 |
| EMIT | 3 |
| STYLE_PUSH | 4 |
| STYLE_POP_TO | 5 |
| SPAN | 6 |
| DIAG | 7 |
| AT | 8 |
| RAWMAP | 9 |
| DECL | 10 |
| SETTING | 11 |
| FONT | 12 |
| TOKEN | 13 |
| SOURCE | 14 |

Slots (the universal `slot` attribute's values a kind gives a meaning; plan P2-16):

| id | slot | on | model | |
|---|---|---|---|---|
| 1 | `margin` | codeblock | data | a code block's sidecar lines: one seq per logical line (P2-13) |
| 2 | `extra` | ref | inline | a reference's bracket: its supplement word or a citation's locator (P2-09) |
| 3 | `tag` | every block | inline | a block's tag in the margin: an equation's number, a site's mark (P3-03, T6) |
| 4 | `caption` | group | inline | a figure's caption paragraphs (P3-03): its caption site attaches there, the semantic page's figcaption holds them |
| 5 | `term` | item | inline | a description item's term (P3-34): its first paragraph runs it in (layout), the semantic page's dt |
