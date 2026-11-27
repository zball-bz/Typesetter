<!-- GENERATED from engine/schema/schema.json by tools/gen-schema.mjs — do not edit. -->
# Host settings (generated)

The settings document of document-model §11 / docs/host-protocol-design.md, generated from `engine/schema/schema.json`. `affects` lists the stages whose products a change invalidates; the first one decides whether a patch applies in place or rebuilds the document.

| setting | domain | default | precedence | affects | replaces |
|---|---|---|---|---|---|
| `host.width` | num:1:100000 | `300` | HostOnly | Layout, Paint | `widthPx` |
| `host.dppx` | num:0.25:16 | `1` | HostOnly | Measure |  |
| `host.loadedFaces` | str | `""` | HostOnly | Measure |  |
| `host.epsilonSu` | num:0:64 | `1` | HostOnly | Emit, Measure |  |
| `doc.lang` | lang | `"auto"` | HostDefault | Resolve, BoxTree, Emit, Measure, Paint | `lang` |
| `doc.baseSize` | num:4:96 | `18` | HostDefault | BoxTree, Emit, Measure, Layout, Paint | `baseSizePx` |
| `doc.leading` | num:0.5:4 | `1.5` | HostDefault | Emit, Layout, Paint | `lineHeight` |
| `doc.parGap` | num:0:10 | `1.2` | HostDefault | Layout, Paint |  |
| `doc.cjkJustify` | num:0:4 | `0.6` | HostDefault | Emit |  |
| `doc.autoNotes` | bool | `true` | HostDefault | Resolve |  |
| `fonts.body` | font | `"\"Crimson Text\", Georgia, serif"` | HostDefault | Measure, Paint | `fontFamily` |
| `fonts.cjk` | font | `"\"Noto Serif CJK SC\", \"Source Han Serif SC\", \"Songti SC\", SimSun, serif"` | HostDefault | Measure, Paint | `cjkFontFamily` |
| `fonts.mono` | font | `"monospace"` | HostDefault | Measure, Paint |  |
| `fonts.monoCjk` | font | `""` | HostDefault | Measure, Paint |  |
| `par.indent` | num:0:20 | `0` | HostDefault | Ingest | `paraIndentEm` |
| `list.indent` | num:0:20 | `1.5` | HostDefault | Ingest |  |
| `quote.indent` | num:0:20 | `1` | HostDefault | Ingest |  |
| `cjk.punctCompress` | enum:full\|book\|none | `"book"` | HostDefault | Emit | `punctCompress` |
| `break.hyphenPenalty` | num:0:1e18 | `0.7` | HostDefault | Emit |  |
| `break.exHyphenPenalty` | num:0:1e18 | `0.7` | HostDefault | Emit |  |
| `break.urlPenalty` | num:0:1e18 | `1.2` | HostDefault | Emit |  |
| `break.urlMinLen` | int:1:100000 | `20` | HostDefault | Emit |  |
| `math.fonts` | json:array | `[]` | HostDefault | Resolve |  |
| `math.referenceInk` | bool | `true` | HostDefault | Emit |  |
| `math.breakAfter` | classmap:0:1e18 | `{"rel":0.8,"bin":0.95}` | HostDefault | Emit |  |
| `math.breakBefore` | classmap:0:1e18 | `{"rel":0.85}` | HostDefault | Emit |  |
| `cost.exponent` | int:1:4 | `3` | HostDefault | Layout |  |
| `cost.shrinkThreshold` | num:0:1 | `0.37` | HostDefault | Layout |  |
| `cost.shrinkCoeff` | num:0:100 | `0.6` | HostDefault | Layout |  |
| `cost.cap` | num:1:1e12 | `10000` | HostDefault | Layout |  |
| `code.scale` | num:0.1:4 | `0.85` | HostDefault | Ingest, Layout |  |
| `code.contIndent` | int:0:40 | `2` | HostDefault | Ingest |  |
| `code.sidecarFrac` | num:0.1:0.9 | `0.4` | HostDefault | Ingest |  |
| `code.snapKerning` | bool | `false` | HostDefault | Ingest | `verbatimSnapKerning` |
| `code.breakAfter` | str | `" \t,;)}]>"` | HostDefault | Layout |  |
| `code.commentAware` | bool | `true` | HostDefault | Layout |  |
| `code.minCols` | int:1:1000 | `8` | HostDefault | Layout |  |
| `code.snapTolerance` | num:0:1 | `0.1` | HostDefault | Layout |  |
| `code.snapMaxQ` | int:1:64 | `7` | HostDefault | Layout |  |
| `code.fontFeatures` | features | `""` | HostDefault | Ingest | `codeFontFeatures` |
| `code.fontFeaturesByLang` | map:features | `{}` | HostDefault | Ingest | `codeFontFeaturesByLang` |
| `layout.minWrapWidth` | num:0:100 | `8` | HostDefault | Layout |  |
| `table.cellPad` | num:0:10 | `0.4` | HostDefault | Layout |  |
| `table.rowPad` | num:0:10 | `0.3` | HostDefault | Layout |  |
| `terms.heading` | str | `""` | HostDefault | Resolve |  |
| `terms.table` | str | `""` | HostDefault | Resolve |  |
| `terms.figure` | str | `""` | HostDefault | Resolve |  |
| `terms.equation` | str | `""` | HostDefault | Resolve |  |
| `terms.captionSep` | str | `""` | HostDefault | Resolve |  |
| `page.height` | num:16:100000 | `995` | HostDefault | Paginate |  |
| `page.width` | num:16:100000 | `666` | HostDefault | Paginate |  |
| `page.margin` | num:0:10000 | `64` | HostDefault | Paginate |  |
| `page.margins` | json | `{}` | HostDefault | Paginate |  |
| `page.size` | str | `""` | HostDefault | Paginate |  |
| `page.header` | json | `{}` | HostDefault | Measure, Paginate |  |
| `page.footer` | json | `{}` | HostDefault | Measure, Paginate |  |
| `semantics.elements` | json | `{}` | HostDefault | Ingest |  |
| `semantics.counters` | json | `{}` | HostDefault | Ingest |  |
| `semantics.collectors` | json | `{}` | HostDefault | Ingest |  |
| `semantics.html` | json | `{}` | HostDefault | Ingest |  |
| `semantics.systems` | json | `{}` | HostDefault | Ingest |  |
| `project.doc` | str | `""` | HostOnly | Resolve |  |
| `project.starts` | json | `{}` | HostOnly | Resolve |  |
| `project.urls` | json | `{}` | HostOnly | Paint |  |
| `render.idPrefix` | ident | `"tsr-"` | HostOnly | Paint |  |
| `source.frontMatter` | bool | `false` | HostOnly | Compile |  |
| `render.runWidths` | bool | `false` | HostDefault | Paint |  |
| `render.math` | enum:boxes\|source | `"boxes"` | HostDefault | Paint |  |
| `render.profile` | enum:page\|feed | `"page"` | HostDefault | Paint |  |
| `a11y.mathLabel` | bool | `true` | HostOnly | Paint |  |
| `a11y.textLayer` | bool | `false` | HostOnly | Paint |  |
| `exec.trust` | enum:trusted\|safe | `"trusted"` | HostOnly | Compile | `trust` |
| `render.allowRawHtml` | bool | `false` | HostOnly | Ingest | `allowRawHtml` |
| `style.rules` | json:array | `[]` | HostDefault | Ingest |  |

## Host policy

| policy | default | meaning |
|---|---|---|
| `maxRounds` | `64` | pull-loop rounds before a typeset is declared stalled |
| `fontDeadlineMs` | `4000` | declared fonts measure as their fallback after this |
| `fontRetryMs` | `30000` | a failed font load is retried after this |
| `grammarRetryMs` | `30000` | a failed highlight grammar load is retried after this |
| `imageTimeoutMs` | `15000` | main-thread image size fallback timeout |
| `sessionBudgetBytes` | `67108864` | the worker Session's answer cache and memo budget (content-keyed: widths, vertical metrics, code tokens, KP results) |
| `nativeImagePx` | `[512,384]` | the native/golden image provider's answer |
| `resourceCacheEntries` | `512` | the resource host's LRU cache of URL-keyed answers (image sizes, loads): entries kept |
| `resourceCacheBytes` | `33554432` | the resource host's LRU cache: bytes of loaded resources kept |
| `resourceTtlMs` | `300000` | a cached resource is revalidated (ETag, Last-Modified; a file's mtime and size) after this |
| `resourceFailureTtlMs` | `10000` | a failed resource (an image that did not load, a missing file) is retried after this |
| `checkExecution` | `false` | dev mode (plan P3-31, D-I08): each execution runs again with a fresh resource job; other ops (a #use module that kept state) are an exec-nondeterministic warning |
