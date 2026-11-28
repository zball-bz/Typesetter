#include "emit.h"

#include "../code/grid.h"

#include "../support/rails.h"
#include "emit_internal.h"
#include "../shape/objects.h"
#include "../shape/textrules.h"
#include "../boxtree/build.h"
#include "../math/ir.h"
#include "../math/env.h"

#include <functional>
#include <type_traits>

#include "../hyphen/hyphen.h"

namespace tsr {


void reportFormula(const ContentNode* n, StrRef formula, const MathScope& scope, const Interner& strs,
                   DiagSink& diags, Arena& arena);

namespace {

// ---- the leaves --------------------------------------------------------------
// The box tree (boxtree/build.cc) decided the structure, the anchors, the
// markers and the indents; emit shapes each leaf's content: its inline
// stream, cells and rows, and its typed payload (plan P1-18).
struct Emitter {
  EmitEnv& E;
  InlineSink& sink;
  Arena& arena;
  DiagSink& diags;
  Interner& strs;
  StyleTable& styles;
  EmitSettings cfg;
  const MeasureNeeds* mathText;
  Emitter(EmitEnv& e, InlineSink& s)
      : E(e), sink(s), arena(e.arena), diags(e.diags), strs(e.strs), styles(e.styles), cfg(e.cfg),
        mathText(e.mathText) {}
  StyleId compose(StyleId base, const StyleDelta& d, float mul) { return E.compose(base, d, mul); }
  double fontPx(StyleId st) { return E.fontPx(st); }

  // an inline stream of `kids` into its own flow (a cell, a caption row, a
  // sidecar line)
  Flow cellOf(const ContentNode* row, ICtx ctx) {
    Flow tmp, tc;
    sink.base(row->style);
    for (const ContentNode* k : row->kids) sink.walk(k, tmp, ctx);
    sink.finish(tmp);
    sink.toCell(tmp, tc);
    return tc;
  }

  // a code block's grid (verbatim-design): its lines of styled runs, their
  // source, its numbering and highlight; its sidecar notes are a second
  // track of their own (plan P3-11: a two-track table)
  std::unordered_map<const ContentNode*, GridData> gridCache;  // per block, for its table rows
  void buildGrid(const ContentNode* n, const LeafSource& ls, const BlockTraits& tr, GridData& g) {
    g.codeStyle = n->style;  // mono at its size: the cascade's (plan P3-01)
    g.codeEmPx = fontPx(n->style);
    g.features = styles.get(n->style).features;
    g.chRef = strs.intern(kGridProbeLatin);  // the grid's probes (code/grid.h)
    g.cjkChRef = strs.intern(kGridProbeCjk);
    g.wrap = attrBool(n, ArgK::wrap, g.wrap);
    g.lineNo = attrInt(n, ArgK::lineNo, g.lineNo);
    if (StrRef hl = attrStr(n, ArgK::hl))  // "3,5-7": validated by the reader
      parseRangeSet(strs.get(hl), g.hlLines, kRailRangeLines, kRailRangeNumber);
    g.snap = tr.snapKerning;
    std::vector<const ContentNode*> bodyKids;
    for (const ContentNode* k : n->kids)
      if (k != ls.sidecar) bodyKids.push_back(k);
    // Two body forms (CH1): a single text child = plain lines split on
    // \n, styled by its code tokens when they were answered (plan P1-19:
    // the answer is folded here, the tree is never rewritten); otherwise
    // each child is one line (seq of styled runs — the leaves' styles
    // were already folded at instantiation).
    const StrRef lang = attrStr(n, ArgK::lang);
    const TokenNeed* tok = bodyKids.size() == 1 && bodyKids[0]->kind == Kind::text && lang && E.rt
                               ? E.rt->tokens(lang, bodyKids[0]->str, tr.codeOverlays)
                               : nullptr;
    if (tok && tok->st == ResState::Ready) {
      std::vector<std::vector<TokenRun>> lines;
      tokenLines(strs.get(bodyKids[0]->str), bodyKids[0]->style, E.cascade, bodyKids[0]->env, tok->runs().data(),
                 tok->runs().size(), strs, styles, lines);
      for (const std::vector<TokenRun>& line : lines) {
        std::vector<CodeRun>& runs = g.lines.emplace_back();
        for (const TokenRun& r : line)
          runs.push_back({strs.intern(r.text), r.style,
                          styles.get(r.style).hang == HANG_CONTENT,
                          r.tag >= 0 ? strs.intern(std::string("tok-") + kTokenTags[r.tag]) : 0});
      }
    } else if (bodyKids.size() == 1 && bodyKids[0]->kind == Kind::text) {
      std::string_view body = strs.get(bodyKids[0]->str);
      size_t pos = 0;
      while (pos <= body.size()) {
        size_t eol = body.find('\n', pos);
        if (eol == std::string_view::npos) eol = body.size();
        g.lines.push_back({{strs.intern(body.substr(pos, eol - pos)), g.codeStyle}});
        if (eol == body.size()) break;
        pos = eol + 1;
      }
    } else {
      // authored structured lines: a run hangs at its content when its
      // style says code.hang content (plan P2-08; it was the comment colour)
      std::function<void(const ContentNode*, std::vector<CodeRun>&)> collect =
          [&](const ContentNode* k, std::vector<CodeRun>& out) {
            if (k->kind == Kind::text) {
              out.push_back({k->str, k->style,
                             styles.get(k->style).hang == HANG_CONTENT});
              return;
            }
            if (k->kind == Kind::comment) return;
            for (const ContentNode* c : k->kids) collect(c, out);
          };
      for (const ContentNode* lineNode : bodyKids) {
        std::vector<CodeRun> runs;
        collect(lineNode, runs);
        g.lines.push_back(std::move(runs));
        g.lineSpans.push_back(lineNode->span.empty() ? n->span : lineNode->span);
      }
      if (n->span.empty()) g.lineSpans.clear();  // generated code: no source
    }
    // (plan P5-02) snap-kerning spaces Latin and CJK text apart: where each
    // line turns wide or back, classified once here for the painter
    if (g.snap)
      for (const std::vector<CodeRun>& line : g.lines) {
        std::vector<u32>& flips = g.wideFlips.emplace_back();
        bool wide = false;
        u32 at = 0;
        for (const CodeRun& r : line) {
          const std::string_view t = strs.get(r.text);
          for (u32 i = 0; i < t.size();) {
            const u32 nx = clusterEnd(t, i);
            if (isClusterGridWide(t.substr(i, nx - i)) != wide) {
              wide = !wide;
              flips.push_back(at + i);
            }
            i = nx;
          }
          at += (u32)t.size();
        }
      }
    // (plan P3-07) a body's lines: its slices when it is the source as
    // written (its length is its span's), else the body as a whole
    if (g.lineSpans.empty() && bodyKids.size() == 1 && bodyKids[0]->kind == Kind::text && !n->span.empty()) {
      const ContentNode* t = bodyKids[0];
      const std::string_view body = strs.get(t->str);
      // the source as written, or with every line ending CRLF (the reader
      // keeps LF only): a line's start moves by one per line before it
      const size_t nl = (size_t)std::count(body.begin(), body.end(), '\n');
      const u32 len = t->span.end - t->span.start;
      const bool verbatim = len == body.size() && (!t->span.empty() || body.empty());
      const bool crlf = !verbatim && nl > 0 && len == body.size() + nl;
      const Span whole = t->span.empty() ? n->span : t->span;
      size_t pos = 0;
      u32 line = 0;
      while (pos <= body.size()) {
        size_t eol = body.find('\n', pos);
        if (eol == std::string_view::npos) eol = body.size();
        const u32 at = t->span.start + (u32)pos + (crlf ? line : 0);
        g.lineSpans.push_back(verbatim || crlf ? Span{at, at + (u32)(eol - pos)} : whole);
        line++;
        if (eol == body.size()) break;
        pos = eol + 1;
      }
      if (g.lineSpans.size() != g.lines.size()) g.lineSpans.assign(g.lines.size(), whole);
    }
  }

  void leaf(const LayoutBlock& b, const LeafSource& ls, FlowUnit& u) {
    const ContentNode* n = ls.node;
    E.leafFlow = &u;  // a generated node without a span reports at its leaf
    E.leafSpan = n->span;
    const BlockTraits& tr = b.tr;
    switch (b.layouter) {
      case LayouterId::Paragraph: {
        if (ls.role == LeafSource::Role::MarkerOnly) return;  // its marker alone
        ICtx ctx;
        ctx.hyphens = tr.hyphenate ? HYPHENS_AUTO : HYPHENS_MANUAL;  // (plan P4-06) its par.hyphenate
        sink.base(n->style);  // (plan P4-08) its justification unit's
        sink.copyPolicy(n, u, ctx);
        if (n->kind == Kind::error) {
          sink.walk(n, u, ctx);  // error case renders ⚠ + message
        } else {
          // (a heading's weight and size, its paragraphs' indent: the
          // cascade's, plan P3-01)
          if (ls.paraIndent.unit) {
            const double em = fontPx(n->style);
            const double px = ls.paraIndent.unit == 2 ? (double)ls.paraIndent.v : ls.paraIndent.v * em;
            sink.indent(u, n->style, n->span, px, ls.paraIndent.unit == 2 ? px / em : (double)ls.paraIndent.v);
          }
          if (ls.runIn) {  // (plan P3-34) a description item's term, then a space
            sink.walk(ls.runIn, u, ctx);
            ContentNode* sp = arena.make<ContentNode>();  // (the sink records it until finish)
            sp->kind = Kind::text;
            sp->span = {ls.runIn->span.end, ls.runIn->span.end};
            sp->style = n->style;
            sp->str = E.spaceRef;
            sink.walk(sp, u, ctx);
          }
          for (const ContentNode* k : n->kids) sink.walk(k, u, ctx);  // the block's content
        }
        sink.finish(u);
        return;
      }
      case LayouterId::Grid: {
        GridData& g = u.data.emplace<GridData>();
        if (ls.lineHi == ~0u) {
          buildGrid(n, ls, tr, g);
          return;
        }
        // (plan P3-11) a row of a code block's two-track table: its lines of
        // the block's grid, built once per block
        auto it = gridCache.find(n);
        if (it == gridCache.end()) {
          GridData full;
          buildGrid(n, ls, tr, full);
          it = gridCache.emplace(n, std::move(full)).first;
        }
        const GridData& full = it->second;
        const u32 lo = std::min(ls.lineLo, (u32)full.lines.size()), hi = std::min(ls.lineHi, (u32)full.lines.size());
        g.features = full.features;
        g.codeStyle = full.codeStyle;
        g.codeEmPx = full.codeEmPx;
        g.wrap = full.wrap;
        g.chRef = full.chRef;
        g.cjkChRef = full.cjkChRef;
        g.lineNo = full.lineNo;
        g.hlLines = full.hlLines;
        g.snap = full.snap;
        g.lines.assign(full.lines.begin() + lo, full.lines.begin() + hi);
        g.lineSpans.clear();
        if (full.lineSpans.size() == full.lines.size())
          g.lineSpans.assign(full.lineSpans.begin() + lo, full.lineSpans.begin() + hi);
        g.wideFlips.clear();
        if (full.wideFlips.size() == full.lines.size())
          g.wideFlips.assign(full.wideFlips.begin() + lo, full.wideFlips.begin() + hi);
        g.firstLine = lo;
        return;
      }
      case LayouterId::Table:  // a container (plan P3-10): its cells' leaves are units
        return;
      case LayouterId::Replaced:
        switch (b.painter) {
          case Painter::Rule:
            u.data.emplace<RuleData>();
            return;
          case Painter::Raw: {
            // pre-rendered passthrough (v2 §4.1); height declared by the
            // handler, defaulting to one leading
            RawData& r = u.data.emplace<RawData>();
            for (const ArgVal& a : n->args) {
              if (a.key == ArgK::html && a.tag == ArgTag::Str) r.html = a.ref;
              if (a.key == ArgK::h && a.tag == ArgTag::Num) r.size.h = a.num;
              if (a.key == ArgK::w && a.tag == ArgTag::Num) r.size.w = a.num;
              if (a.key == ArgK::minWidth && a.tag == ArgTag::Str) {  // (plan P3-14)
                const Len ml = parseLen(strs.get(a.ref));
                r.size.minW = ml.unit == 2 ? (double)ml.v : ml.v * fontPx(n->style);
              }
              // (plan P3-28) a box the host measures at layout's width (its
              // declared height: the fallback)
              if (a.key == ArgK::measure && attrEnum(n, ArgK::measure, strs) == 2)  // declared | host
                r.size.source = SizeSource::Host;
            }
            if (r.html) r.kind = boxKindOf(strs.get(r.html));
            if (r.size.h <= 0) r.size.h = cfg.lineHeight * cfg.baseSizePx;
            return;
          }
          case Painter::Image: {
            // figure-design.md §3: the size spec (the author's dims or, plan
            // P3-32, the host's intrinsic size — Provided, which Layout asks
            // for: emit reads no answer — and a scale); layout resolves the
            // display box. An unsafe scheme (reported by the Resolve scan,
            // plan P1-16) or a failed load paints a placeholder
            ImageData& im = u.data.emplace<ImageData>();
            double iw = 0, ih = 0, scale = 0;
            StrRef srcRef = 0;
            for (const ArgVal& a : n->args) {
              if (a.key == ArgK::src && a.tag == ArgTag::Str) srcRef = a.ref;
              if (a.key == ArgK::alt && a.tag == ArgTag::Str) im.alt = a.ref;
              if (a.key == ArgK::w && a.tag == ArgTag::Num) iw = a.num;
              if (a.key == ArgK::h && a.tag == ArgTag::Num) ih = a.num;
              if (a.key == ArgK::scale && a.tag == ArgTag::Num) scale = a.num;
            }
            const bool safe = srcRef && safeImageSrc(strs.get(srcRef));
            const bool declared = iw > 0 && ih > 0;
            if (safe) im.src = srcRef;
            im.size.w = iw;  // (Provided: the author's one dim, if any)
            im.size.h = ih;
            im.size.scale = scale;
            im.size.source = !safe ? SizeSource::Placeholder : declared ? SizeSource::Declared : SizeSource::Provided;
            // a float's caption rows break to its width (plan P4-06: as a
            // caption, by its role's style — hyphens manual)
            ICtx cctx;
            for (const ContentNode* k : ls.rows) u.cells.push_back(cellOf(k, cctx));
            return;
          }
          case Painter::MathRow: {
            // prepared here, laid out in Measure (plan P1-25): see math()
            MathData& m = u.data.emplace<MathData>();
            // (plan P3-26) its tag part: a track layout measures and places
            // (copied as the part says: an equation number is left out)
            for (const ContentNode* k : ls.rows) {
              ICtx cctx;
              if (const CopyAttr c = copyAttr(k, strs); c.marked && c.mode == CopyAttr::Mode::Omit) {
                cctx.copy = CopyMode::Omit;
                cctx.syn = strs.intern(c.syn);
              }
              u.cells.push_back(cellOf(k, cctx));
            }
            // (plan P2-15) its source; one clean fragment is its interned string
            const MathScope scope{E.math, n->declEpoch, n->style};
            m.src = m.formula = mathSourceRef(n, strs);
            if (!m.src) {
              const MathSource ms = mathSource(n, strs, &diags);
              m.src = strs.intern(ms.copy);
              m.formula = strs.intern(ms.text);
            }
            m.epoch = n->declEpoch;
            m.sizePx = fontPx(n->style);
            m.span = n->span;
            m.style = n->style;
            reportFormula(n, m.formula, scope, strs, diags, arena);
            if (mathText) {  // (plan P1-20) the metrics at hand: it lays out here — a block lacking its
                             // text runs is incomplete (EmitPass); without them resolveWidths finalizes it
              m.box = layoutMathFormula(strs.get(m.formula), /*display=*/true, m.sizePx, arena, strs, diags,
                                        n->span, mathText, true, &scope);
            }
            return;
          }
          case Painter::Graphic: {
            GraphicData& gd = u.data.emplace<GraphicData>();
            double gw = 0, gh = 0, scale = 0;
            StrRef specRef = 0;
            for (const ArgVal& a : n->args) {
              if (a.key == ArgK::spec && a.tag == ArgTag::Str) specRef = a.ref;
              if (a.key == ArgK::alt && a.tag == ArgTag::Str) gd.alt = a.ref;
              if (a.key == ArgK::w && a.tag == ArgTag::Num) gw = a.num;
              if (a.key == ArgK::h && a.tag == ArgTag::Num) gh = a.num;
              if (a.key == ArgK::scale && a.tag == ArgTag::Num) scale = a.num;
            }
            gd.specStr = specRef;
            auto sp = std::make_shared<GraphicSpec>();
            std::string gerr;
            const std::string_view specJson = specRef ? strs.get(specRef) : std::string_view("{}");
            if (!parseGraphicSpec(specJson, gw, gh, (u32)ls.rows.size(), *sp, gerr)) {
              diags.add(Sev::Warning, "graphic-spec", n->span, gerr);
              sp->w = gw > 0 ? gw : 320.0;
              sp->h = gh > 0 ? gh : 180.0;
            }
            gd.size.w = sp->w;
            gd.size.h = sp->h;
            gd.size.scale = scale;
            gd.size.source = SizeSource::Declared;
            gd.spec = std::move(sp);
            ICtx cctx;
            cctx.hyphens = HYPHENS_MANUAL;
            for (size_t i = 0; i < ls.rows.size() && i < gd.spec->labels.size(); i++)
              u.cells.push_back(cellOf(ls.rows[i], cctx));
            return;
          }
          case Painter::None:
            return;
        }
        return;
      case LayouterId::Stack:
        return;
    }
  }
};

}  // namespace

static void prepareEnv(EmitEnv& env) {
  env.mono.fontRole = FONTROLE_MONO;
  env.bold.weight = 700;
  env.cjk.script = SCRIPT_CJK;
  env.spaceRef = env.strs.intern(" ");
  env.hyphenRef = env.strs.intern("-");
  env.errorSyn = env.strs.intern("error");
  env.emptyRef = env.strs.intern("");
  env.bulletRef = env.strs.intern("\xE2\x80\xA2");
}
static void shapeTop(const BoxTree& bt, size_t t, Emitter& e, TopBlock& tb) {
  const TopTree& tt = bt.tops[t];
  tb.pid = tt.pid;
  tb.tree = &tt;
  tb.units.assign(tt.leaves.size(), {});
  for (size_t k = 0; k < tt.leaves.size(); k++) e.leaf(tt.blocks[tt.leaves[k]], bt.sources[t][k], tb.units[k]);
}

struct EmitPass::State {
  std::vector<MeasureItem> missing;
  MeasureNeeds needs;
  EmitEnv env;
  std::unique_ptr<InlineSink> sink;
  Emitter e;  // (reads env.mathText at construction)
  State(EmitEnv en, const MetricStore* metrics)
      : needs{metrics, &en.styles, &en.strs, en.cfg.baseSizePx, &missing, en.cfg.mathReferenceInk}, env(en),
        sink(makeHlInline(env)), e(prepared(), *sink) {}
  EmitEnv& prepared() {
    prepareEnv(env);
    if (needs.metrics) env.mathText = &needs;
    return env;
  }
};
EmitPass::EmitPass(const BoxTree& bt, Arena& arena, Interner& strs, StyleTable& styles, const EmitSettings& cfg,
                   DiagSink& diags, const MetricStore* metrics, const ResourceTable* rt, BoxAsker* boxes)
    : bt_(bt),
      st_(std::make_unique<State>(EmitEnv{arena, diags, strs, styles, cfg, nullptr, rt, bt.math, bt.cascade, boxes},
                                  metrics)) {}
EmitPass::~EmitPass() = default;
bool EmitPass::top(size_t t, TopBlock& out, std::vector<MeasureItem>& missing) {
  st_->missing.clear();
  shapeTop(bt_, t, st_->e, out);
  missing = st_->missing;
  return missing.empty();
}

// Resolve remaining object widths and measured run advances.

// A deferred formula (plan P1-13): lay it out now that the store may know
// its text-font runs. Still missing → those join `need`; complete → its parts
// replace the placeholder: Box, then [Penalty(p)] Glue(ObjectSpace) Box per
// part — exactly what emit writes for a formula it could lay out at once —
// each part and glue a run of its own; the placeholder's run, anchor and
// trailing penalty stay with the first / last part.
// a layout's own diagnostics (the parser's were reported at emit, plan
// P1-25): copied once, on the pass that succeeds
static void keepLayoutDiags(const DiagSink& scratch, ObjectEnv& env) {
  if (!env.diags) return;
  for (const Diag& d : scratch.items) env.diags->add(d.sev, d.code, d.span, d.msg);
}

// The formula finalizer (the object table's entry for ObjKind::Math): lay
// the formula out now that the store may know its text-font runs. Still
// missing → those join `need`; complete → its parts replace the
// placeholder: Box, then [Penalty(p)] Glue(ObjectSpace) Box per part —
// exactly what emit wrote for a formula before plan P1-25 — each part and
// glue a run of its own; the placeholder's run, anchor and trailing penalty
// stay with the first / last part.
static bool finalizeFormula(HList& h, size_t& at, MetricStore& store, const EmitSettings& cfg, ObjectEnv& env,
                            std::vector<MeasureItem>& need) {
  const HItem ph = h.items[at];
  const u32 objIdx = h.parts[h.specs[ph.aux].obj].obj;
  InlineObject& ob = h.objs[objIdx];
  {
    std::vector<MeasureItem> missing;
    MeasureNeeds mt{&store, &env.styles, &env.strs, env.docBasePx, &missing, cfg.mathReferenceInk};
    DiagSink scratch;
    const MathScope scope{env.math, ob.epoch, ob.style};
    Arena& ma = env.mathArena ? *env.mathArena : env.arena;
    std::vector<MathSeg> segs =
        layoutMathSegments(env.strs.get(ob.formula), /*display=*/false, emPx(cfg, env.styles.get(ob.style)),
                           ma, env.strs, scratch, Span{h.cold[ph.cold].srcStart, h.cold[ph.cold].srcEnd},
                           mathBreaks(cfg), &mt, /*parseDiags=*/false, &scope, env.mathCache);
    if (!missing.empty()) {
      need.insert(need.end(), missing.begin(), missing.end());
      return false;
    }
    keepLayoutDiags(scratch, env);
    ob.deferred = false;
    const u32 r = ph.run;
    RunRec boxKey = h.runs[r];
    boxKey.anchor = 0;
    RunRec glueKey = boxKey;
    glueKey.rc = RealizeClass::Plain;
    const StrRef spaceRef = env.strs.intern(" ");
    std::vector<HItem> ins;
    std::vector<RunRec> newRuns;  // after r
    ob.part0 = (u32)h.parts.size();
    ob.nParts = (u32)segs.size();
    for (size_t k = 0; k < segs.size(); k++) {
      ObjPart pt;
      pt.obj = objIdx;
      pt.math = segs[k].box;
      pt.w = segs[k].box->w;
      pt.asc = segs[k].box->asc;
      pt.desc = segs[k].box->desc;
      pt.glueBefore = k ? segs[k].glueBefore : 0;
      h.parts.push_back(pt);
      if (k) {
        newRuns.push_back(glueKey);
        const u32 gr = r + (u32)newRuns.size();
        AdvanceSpec gs;
        gs.k = AdvanceSpec::Object;
        gs.obj = (u32)h.parts.size() - 1;
        gs.str = spaceRef;
        ColdRec gc;
        gc.srcStart = h.cold[ph.cold].srcStart;
        gc.srcEnd = h.cold[ph.cold].srcEnd;
        gc.rawPx = suToPx(segs[k].glueBefore);
        HItem pen;
        pen.k = IK::Penalty;
        pen.st = IS_Resolved;
        pen.x = segs[k].penalty;
        pen.run = gr;
        pen.cold = (u32)h.cold.size();
        if (pen.x != 0) ins.push_back(pen);
        HItem g;
        g.k = IK::Glue;
        g.cls = (u8)GC::ObjectSpace;
        g.st = IS_Resolved;
        g.run = gr;
        g.aux = (u32)h.specs.size();
        h.specs.push_back(gs);
        g.cold = (u32)h.cold.size();
        h.cold.push_back(gc);
        g.w = segs[k].glueBefore;
        ins.push_back(g);
      }
      HItem b = ph;
      b.attrs = k == 0 ? ph.attrs : 0;
      b.st = IS_Resolved;
      b.w = segs[k].box->w;
      AdvanceSpec bs;
      bs.k = AdvanceSpec::Object;
      bs.obj = (u32)h.parts.size() - 1;
      bs.str = k == 0 ? ob.src : 0;
      b.aux = (u32)h.specs.size();
      h.specs.push_back(bs);
      ColdRec bc = h.cold[ph.cold];
      bc.rawPx = suToPx(segs[k].box->w);
      if (k == 0) {
        h.cold[ph.cold] = bc;
        b.cold = ph.cold;
      } else {
        bc.anchor = 0;
        b.cold = (u32)h.cold.size();
        h.cold.push_back(bc);
        newRuns.push_back(boxKey);
        b.run = r + (u32)newRuns.size();
      }
      ins.push_back(b);
    }
    // renumber: the runs after r shift; the placeholder's own trailing
    // penalties now follow the last part
    const u32 shift = (u32)newRuns.size();
    for (size_t j = at + 1; j < h.items.size(); j++) {
      HItem& it = h.items[j];
      if (it.run == r && it.k == IK::Penalty && shift) it.run = r + shift;
      else if (it.run > r) it.run += shift;
    }
    for (HItem& sd : h.side)
      if (sd.run > r) sd.run += shift;
    h.runs.insert(h.runs.begin() + r + 1, newRuns.begin(), newRuns.end());
    h.items.erase(h.items.begin() + (long)at);
    h.items.insert(h.items.begin() + (long)at, ins.begin(), ins.end());
    at += ins.size() - 1;
  }
  return true;
}

// The image finalizer (plan P3-32; design T9 M12): an inline image's box from
// its intrinsic size (boxInfo at width 0; the author's one dim keeps the
// aspect ratio) once the host answered; a failed one is a 1em placeholder
// (its src cleared: paint writes the alt box). Unanswered, it stays pending
// and Measure with it (the image was asked for at Resolve).
static bool finalizeImage(HList& h, size_t& at, MetricStore&, const EmitSettings& cfg, ObjectEnv& env,
                          std::vector<MeasureItem>&) {
  if (!env.boxes) return false;
  HItem& it = h.items[at];
  ObjPart& part = h.parts[h.specs[it.aux].obj];
  InlineObject& ob = h.objs[part.obj];
  ColdRec& c = h.cold[it.cold];
  const BoxAnswer a = env.boxes->ask(BoxKind::Image, ob.src, 0, Span{c.srcStart, c.srcEnd});
  if (a.pending) return false;
  double iw = attrNum(ob.node, ArgK::w, 0), ih = attrNum(ob.node, ArgK::h, 0);
  if (a.ready) {
    intrinsicDims(iw, ih, a.w, a.h);
  } else {
    iw = ih = emPx(cfg, env.styles.get(ob.style));
    ob.src = 0;
  }
  part.w = suRoundPx(iw);
  part.asc = suRoundPx(ih);
  it.w = part.w;
  it.st |= IS_Resolved;
  c.rawPx = suToPx(part.w);
  ob.deferred = false;
  return true;
}

// The pending-object hook (plan P1-25; design T8 S6, T5 owns it later): a
// pending object of a kind with a finalizer is finalized by it in Measure;
// resolveWidths never names a kind.
using ObjectFinalizer = bool (*)(HList& h, size_t& at, MetricStore& store, const EmitSettings& cfg, ObjectEnv& env,
                                 std::vector<MeasureItem>& need);
static constexpr ObjectFinalizer kFinalizers[] = {
    /*Math*/ finalizeFormula, /*Image*/ finalizeImage, /*Raw*/ nullptr, /*Error*/ nullptr};
static void finalizePending(HList& h, MetricStore& store, const EmitSettings& cfg, ObjectEnv& env,
                            std::vector<MeasureItem>& need) {
  bool still = false;
  for (size_t at = 0; at < h.items.size(); at++) {
    const HItem& ph = h.items[at];
    if (ph.k != IK::Box || h.runs[ph.run].rc != RealizeClass::Object) continue;
    const InlineObject& ob = h.objs[h.parts[h.specs[ph.aux].obj].obj];
    if (!ob.deferred) continue;
    const ObjectFinalizer f = kFinalizers[(size_t)ob.kind];
    if (!f || !f(h, at, store, cfg, env, need)) still = true;
  }
  h.hasDeferred = still;
}

// a display formula (a leaf's MathData) lays out the same way: prepared at
// emit, finalized once its text-font runs are measured
static void finalizeDisplay(MathData& m, MetricStore& store, const EmitSettings& cfg, ObjectEnv& env,
                            std::vector<MeasureItem>& need) {
  std::vector<MeasureItem> missing;
  MeasureNeeds mt{&store, &env.styles, &env.strs, env.docBasePx, &missing, cfg.mathReferenceInk};
  DiagSink scratch;
  const MathScope scope{env.math, m.epoch, m.style};
  // (plan P3-29) its rows of cells; one cell is the formula's box
  Arena& ma = env.mathArena ? *env.mathArena : env.arena;
  MathRows tmpRows = layoutMathRows(env.strs.get(m.formula), m.sizePx, ma, env.strs, scratch, m.span, &mt,
                                    /*parseDiags=*/false, &scope, env.mathCache);
  if (!missing.empty()) {
    need.insert(need.end(), missing.begin(), missing.end());
    return;
  }
  keepLayoutDiags(scratch, env);
  MathRows* rows = ma.make<MathRows>();
  *rows = std::move(tmpRows);
  m.cells = rows;
  m.box = rows->rows[0][0].box;  // (an aligned one: replaced when its group aligns)
}

// (plan P3-29; design T8 S9, D-S11) the display formulas aligned together:
// an equations block's rows share their columns when one of them has `&`
// or a row break; a formula of several rows or cells outside one is a group
// of its own. A group waits until each member is laid out.
static void alignDisplays(TopBlock& tb, Arena& arena) {
  if (!tb.tree) return;
  auto mathOf = [&](u32 block) -> MathData* {
    const LayoutBlock& b = tb.tree->blocks[block];
    return b.leaf() && b.unit < tb.units.size() ? std::get_if<MathData>(&tb.units[b.unit].data) : nullptr;
  };
  auto align = [&](const std::vector<MathData*>& members) {
    std::vector<const MathRows*> group;
    for (MathData* m : members) group.push_back(m->cells);
    std::vector<std::vector<MathBox*>> rows;
    alignMathRows(group, arena, rows);
    for (size_t i = 0; i < members.size(); i++) {
      members[i]->rows.assign(rows[i].begin(), rows[i].end());
      members[i]->box = rows[i].empty() ? members[i]->box : rows[i][0];
      members[i]->grouped = true;
    }
  };
  const std::vector<LayoutBlock>& blocks = tb.tree->blocks;
  std::vector<bool> inGroup(blocks.size(), false);
  for (u32 i = 0; i < blocks.size(); i++) {
    if (blocks[i].traits != TraitsId::Equations) continue;
    std::vector<MathData*> members;
    bool ready = true, aligned = false, done = true;
    for (u32 k = i + 1; k < blocks[i].end; k = blocks[k].end)
      if (MathData* m = mathOf(k)) {
        inGroup[k] = true;
        members.push_back(m);
        ready = ready && m->cells;
        aligned = aligned || (m->cells && m->cells->aligned());
        done = done && m->grouped;
      }
    if (ready && aligned && !done) align(members);
  }
  for (u32 k = 0; k < blocks.size(); k++)
    if (MathData* m = mathOf(k); m && !inGroup[k] && m->cells && m->cells->aligned() && !m->grouped) align({m});
}

MeasureRequest resolveWidths(std::vector<TopBlock>& tops, MetricStore& store,
                             const StyleTable& styles, const EmitSettings& cfg, ObjectEnv* objects) {
  MeasureRequest req;
  // requests are per measurement face (plan P1-04): paint-only variants of
  // a style share one face and are asked for once
  std::unordered_map<u64, bool> seenWord;
  std::vector<bool> seenStyle(styles.count(), false);
  std::vector<bool> seenFace;
  auto needStyle = [&](StyleId st) {
    if (st < seenStyle.size() && !seenStyle[st]) {
      seenStyle[st] = true;
      FaceId f = store.faceOf(st);
      if (seenFace.size() <= f) seenFace.resize(f + 1, false);
      if (!seenFace[f]) {
        seenFace[f] = true;
        if (!store.hasFaceVmet(f)) req.vmetFaces.push_back(f);
      }
    }
  };
  auto ask = [&](StrRef r, StyleId st) {
    FaceId f = store.faceOf(st);
    u64 k = MetricStore::key(r, f);
    if (!seenWord.count(k)) {
      seenWord[k] = true;
      req.words.push_back({r, f});
    }
  };
  // a KernCtx's three strings: asked for when missing; true when all known
  auto ctxReady = [&](const AdvanceSpec* ks, StyleId st) {
    bool ready = true;
    if (!ks) return ready;
    for (StrRef r : {ks->tri, ks->prev, ks->next})
      if (!store.hasWord(r, st)) {
        ready = false;
        ask(r, st);
      }
    return ready;
  };
  auto ctxPx = [&](const AdvanceSpec& ks, StyleId st) {
    return store.word(ks.tri, st).px - store.word(ks.prev, st).px - store.word(ks.next, st).px;
  };
  std::vector<MeasureItem> need;  // deferred formulas' text-font runs
  auto resolveItems = [&](HList& h) {
    if (h.hasDeferred && objects) finalizePending(h, store, cfg, *objects, need);
    // (plan P4-08; v2 §8) its justification unit: a space of its base style
    if (!h.juSu && h.juStr && !h.items.empty()) {
      if (store.hasWord(h.juStr, h.juStyle)) {  // (quantized as a word space is)
        h.juPx = store.word(h.juStr, h.juStyle).px;
        h.juSu = suCeilPx(h.juPx) + (Su)cfg.epsilonPerWordSu;
      } else {
        ask(h.juStr, h.juStyle);
      }
    }
    for (HItem& it : h.items) {
      if (it.k == IK::Penalty || (it.k == IK::Glue && it.cls == (u8)GC::InterChar)) continue;
      const StyleId st = h.runs[it.run].face;
      needStyle(st);
      if (it.st & IS_Resolved) continue;
      ColdRec& c = h.cold[it.cold];
      if (it.k == IK::Disc) {
        // the hyphen box measures (an explicit hyphen's or an emergency
        // break's Disc has none, plan P4-06); the junction kern applies when
        // NOT broken here: the pieces shape as one run
        const DiscRec& d = h.discs[it.aux];
        HItem* pre = d.preN ? &h.side[d.pre] : nullptr;
        const StrRef hy = pre ? h.specs[pre->aux].str : 0;
        const AdvanceSpec* ks = d.spec != ~0u ? &h.specs[d.spec] : nullptr;
        const bool ready = ctxReady(ks, st);
        if ((!pre || store.hasWord(hy, st)) && ready) {
          if (pre) {
            const WordMet& w = store.word(hy, st);
            pre->w = w.su;
            pre->st |= IS_Resolved;
            h.cold[pre->cold].rawPx = w.px;  // only added to a line when it ends here
          }
          if (ks) {
            double k = ctxPx(*ks, st);
            c.rawPx = (double)(float)k;
            it.w = suCeilPx(k);  // feeds KP's in-line width sum (ceil: never under the run, v2 §7)
          }
          it.st |= IS_Resolved;
        } else if (pre && !store.hasWord(hy, st)) {
          ask(hy, st);
        }
        continue;
      }
      const AdvanceSpec& sp = h.specs[it.aux];
      if (sp.k == AdvanceSpec::Object && h.objs[h.parts[sp.obj].obj].deferred) continue;  // the finalizer's
      const bool ready = ctxReady(sp.k == AdvanceSpec::KernCtx ? &sp : nullptr, st);
      if (store.hasWord(sp.str, st) && ready) {
        const WordMet& w = store.word(sp.str, st);
        if (sp.k == AdvanceSpec::MeasuredMinusBlanks) {
          // glyph advance less its blanks (the rules' BLANK rows, plan
          // P4-04): they are the adjacent Blank glue (or were compressed
          // away); the glyph budgets the word epsilon, as a space does
          const Blank bl = blankOfCC(it.cls, (PunctLocale)sp.punctLoc);
          const double em = emPx(cfg, styles.get(st));
          double gpx = w.px - (bl.l + bl.r) * em;
          if (gpx < 0) gpx = 0;
          it.w = suCeilPx(gpx) + (Su)cfg.epsilonPerWordSu;
          c.rawPx = gpx;
          c.blankLpx = (float)(bl.l * em);
          c.blankRpx = (float)(bl.r * em);
        } else if (it.k == IK::Glue) {
          double px = w.px;
          if (sp.k == AdvanceSpec::KernCtx) {
            // cross-space kerning correction: gap = m(tri) - m(prev) - m(next)
            px = ctxPx(sp, st);
            if (px < 0) px = 0;
          }
          Su su = suCeilPx(px) + (Su)cfg.epsilonPerWordSu;
          it.w = su;
          c.rawPx = px;
        } else {
          it.w = w.su;
          c.rawPx = w.px;
          if (sp.k == AdvanceSpec::Object) h.parts[sp.obj].w = w.su;  // an error box
        }
        it.st |= IS_Resolved;
      } else {
        ask(sp.str, st);
      }
    }
  };
  for (TopBlock& tb : tops) {
    if (objects && objects->diags) objects->diags->pid = tb.pid;  // a layout's diagnostics are its block's
    bool displays = false;
    for (FlowUnit& u : tb.units) {
      if (MathData* m = std::get_if<MathData>(&u.data); m && objects) {
        if (!m->box) finalizeDisplay(*m, store, cfg, *objects, need);
        displays = displays || !m->grouped;
      }
      if (const GridData* g = std::get_if<GridData>(&u.data)) {
        needStyle(g->codeStyle);
        // (plan P3-11: snap-kerning without wrap measures them too; plan
        // P5-02: so do line numbers — their gutter is ch columns wide)
        if (g->wrap || g->snap || g->lineNo) {
          for (StrRef probe : {g->chRef, g->cjkChRef}) {
            if (!probe || store.hasWord(probe, g->codeStyle)) continue;
            ask(probe, g->codeStyle);
          }
        }
      }
      resolveItems(u.hl);
      for (TableCell& c : u.cells) resolveItems(c.hl);
    }
    if (displays && objects) {
      Arena& ma = objects->mathArena ? *objects->mathArena : objects->arena;
      alignDisplays(tb, ma);  // (plan P3-29)
    }
  }
  // a formula's text-font runs (math.cc textFontBox): their words, their
  // faces' vmet and, under math.referenceInk (plan P5-01), reference ink
  std::vector<bool> seenInk;
  for (const MeasureItem& m : need) {
    u64 k = MetricStore::key(m.str, m.face);
    if (!seenWord.count(k) && !store.hasFaceWord(m.str, m.face)) {
      seenWord[k] = true;
      req.words.push_back(m);
    }
    if (m.face < seenFace.size() ? !seenFace[m.face] : true) {
      if (seenFace.size() <= m.face) seenFace.resize(m.face + 1, false);
      seenFace[m.face] = true;
      if (!store.hasFaceVmet(m.face)) req.vmetFaces.push_back(m.face);
    }
    if (cfg.mathReferenceInk && (m.face < seenInk.size() ? !seenInk[m.face] : true)) {
      if (seenInk.size() <= m.face) seenInk.resize(m.face + 1, false);
      seenInk[m.face] = true;
      if (!store.hasFaceInk(m.face)) req.inkFaces.push_back(m.face);
    }
  }
  return req;
}

// a formula's parse diagnostics (plan P2-15), against its scope: the map
// placing them in its fragments is assembled only when there are some
void reportFormula(const ContentNode* n, StrRef formula, const MathScope& scope, const Interner& strs,
                   DiagSink& diags, Arena& arena) {
  (void)arena;
  Arena scratch;
  const std::string_view text = strs.get(formula);
  const MathIR ir = parseMath(text, scratch, &scope);
  if (ir.diags.empty()) return;
  const MathSource ms = mathSource(n, strs);
  reportMathDiags(ir, text, n->span, diags, &ms.map);
}

static void unitHeader(std::string& out, const LayoutBlock& b, const FlowUnit& u, const Interner& strs,
                       BoxAsker* boxes) {
  const char* k = "text";
  if (b.layouter == LayouterId::Grid) k = "code";
  else if (b.layouter == LayouterId::Replaced)
    k = b.painter == Painter::Raw ? "raw" : b.painter == Painter::MathRow ? "math" : b.painter == Painter::Image ? "img" : b.painter == Painter::Graphic ? "graphic" : "rule";
  appendf(out, " unit %s indent=%dsu", k, b.x);
  if (StrRef a = b.carry ? b.carry : u.anchor) {
    out += " anchor=\"";
    appendEscaped(out, strs.get(a));
    out += "\"";
  }
  if (b.marker) {
    out += " marker=\"";
    appendEscaped(out, strs.get(b.marker));
    out += "\"";
  }
  if (const GridData* g = std::get_if<GridData>(&u.data)) {
    appendf(out, " lines=%zu", g->lines.size());
    if (g->wrap) out += " wrap";
    if (g->lineNo) appendf(out, " lineNo=%d", g->lineNo);
    if (!g->hlLines.empty()) appendf(out, " hl=%zu", g->hlLines.size());
  }
  if (const MathData* m = std::get_if<MathData>(&u.data); m && m->box)
    appendf(out, " w=%dsu asc=%dsu desc=%dsu", m->box->w, m->box->asc, m->box->desc);
  if (const ImageData* im = std::get_if<ImageData>(&u.data)) {
    // the size spec layout resolves (plan P1-16), with the host's intrinsic
    // size as layout takes it (plan P3-32: an answer, never emit's)
    IntrinsicSize s = im->size;
    if (s.source == SizeSource::Provided) {
      const BoxAnswer a = boxes && im->src ? boxes->ask(BoxKind::Image, im->src, 0, b.span) : BoxAnswer{};
      if (a.ready) intrinsicDims(s.w, s.h, a.w, a.h);
      else s.source = SizeSource::Placeholder;
    }
    if (s.w > 0 || s.h > 0) appendf(out, " intrinsic=%gx%gpx", s.w, s.h);
    if (s.scale > 0) appendf(out, " scale=%g", s.scale);
    if (s.placeholder()) out += " placeholder";
    if (b.floatSide) out += b.floatSide == 1 ? " float=left" : " float=right";
  }
  if (b.tr.align == BlockTraits::Align::Center) out += " centered";
  if (b.tr.singleCenter) out += " single-center";
  out += "\n";
}

static const LayoutBlock& leafOf(const TopBlock& tb, size_t k) { return tb.tree->blocks[tb.tree->leaves[k]]; }

std::string dumpHLists(const std::vector<TopBlock>& tops, const Interner& strs,
                       const StyleTable& styles, BoxAsker* boxes) {
  std::string out;
  for (const TopBlock& tb : tops) {
    appendf(out, "top pid=%u units=%zu\n", tb.pid, tb.units.size());
    for (size_t ui = 0; ui < tb.units.size(); ui++) {
      const FlowUnit& u = tb.units[ui];
      unitHeader(out, leafOf(tb, ui), u, strs, boxes);
      dumpHList(out, u.hl, strs, styles, "  ");
      for (size_t ci = 0; ci < u.cells.size(); ci++) {
        appendf(out, "  cell %zu\n", ci);
        dumpHList(out, u.cells[ci].hl, strs, styles, "   ");
      }
    }
  }
  return out;
}

// tsrc --stage=mathir (plan P1-24): each formula's IR and diagnostics, in
// document order
std::string dumpMathIRs(const std::vector<TopBlock>& tops, const Interner& strs, const MathEnv* math) {
  std::string out;
  Arena scratch;
  auto one = [&](const char* kind, u32 pid, std::string_view src, u32 epoch) {
    appendf(out, "%s pid=%u \"", kind, pid);
    appendEscaped(out, src);
    out += "\"\n";
    const MathScope scope{math, epoch};
    out += dumpMathIR(parseMath(src, scratch, &scope), src);
  };
  for (const TopBlock& tb : tops)
    for (const FlowUnit& u : tb.units) {
      if (const MathData* m = std::get_if<MathData>(&u.data); m && m->formula)
        one("display", tb.pid, strs.get(m->formula), m->epoch);
      for (const InlineObject& ob : u.hl.objs)
        if (ob.kind == ObjKind::Math && ob.formula) one("inline", tb.pid, strs.get(ob.formula), ob.epoch);
    }
  return out;
}

std::string dumpMathBoxes(const std::vector<TopBlock>& tops, const Interner& strs) {
  std::string out;
  for (const TopBlock& tb : tops) {
    for (const FlowUnit& u : tb.units) {
      if (const MathData* m = std::get_if<MathData>(&u.data); m && m->box) {
        appendf(out, "display pid=%u\n", tb.pid);
        if (m->rows.size() < 2) out += dumpMathBox(m->box, strs);
        for (size_t r = 0; m->rows.size() >= 2 && r < m->rows.size(); r++) {  // (plan P3-29) its rows
          appendf(out, "row %zu\n", r);
          out += dumpMathBox(m->rows[r], strs);
        }
      }
      for (const HItem& it : u.hl.items) {
        const ObjPart* pt = objectPart(u.hl, it);
        if (!pt || !pt->math) continue;
        appendf(out, "inline pid=%u \"", tb.pid);
        appendEscaped(out, strs.get(u.hl.specs[it.aux].str));
        out += "\"\n";
        out += dumpMathBox(pt->math, strs);
      }
    }
  }
  return out;
}


}  // namespace tsr
