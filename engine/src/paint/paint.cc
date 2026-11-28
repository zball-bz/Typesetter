#include "displaylist.h"

#include "../emit/emit.h"  // the leaves' payloads it paints (code runs, formulas, images)
#include "../math/font.h"
#include "../measure/face.h"
#include "../render/paint_css.h"
#include "../shape/objects.h"

namespace tsr {

namespace {

// CSS Text 3 §8.1 word-separator characters: what word-spacing widens
bool hasWordSeparator(std::string_view t) {
  for (u32 i = 0; i < t.size();) {
    const u32 cp = utf8Next(t, i);
    if (cp == 0x20 || cp == 0xA0 || cp == 0x1361 || cp == 0x10100 || cp == 0x10101 || cp == 0x1039F ||
        cp == 0x1091F)
      return true;
  }
  return false;
}

// A line's runs (plan P1-12 run instances): a DOM run opens where the run
// changes; a punctuation glyph, a pinned box and an inline object are runs
// of their own; spacer glue and the indent paint as spacers; blanks fold
// into their glyph's squeeze and InterChar gaps into letter-spacing.
void lineRuns(const Fragment& l, const HList& h, const Interner& strs, std::vector<DLRun>& out, bool widths) {
  const std::vector<HItem>& v = h.items;
  // (plan P4-04, render.runWidths) a run's width as the engine set it — what
  // the line's justification assumed it renders at: its items' raw advances,
  // the line's word-spacing on its spaces, its letter-spacing and margin, a
  // glyph's own blank when it stands
  auto predict = [&](const DLRun& d) {
    double w = 0;
    switch (d.k) {
      case DLRun::K::Words:
        for (u32 k = d.i; k < d.j; k++) {
          const HItem& x = v[k];
          const double raw = h.cold[x.cold].rawPx;
          if (x.k == IK::Box || x.k == IK::Disc) w += raw;  // (a mid-line hyphen point: its junction kern)
          else if (x.k == IK::Glue) w += raw + (d.rigid ? 0.0 : l.wordDeltaPx * (double)x.x);
        }
        return w;
      case DLRun::K::Chars: {
        u32 boxes = 0;
        for (u32 k = d.i; k < d.j; k++)
          if (v[k].k == IK::Box) {
            w += h.cold[v[k].cold].rawPx;
            boxes++;
          }
        if (d.fit == DLRun::Fit::LetterSpacing) w += d.letterPx * boxes + (d.marginRight ? d.marginRightPx : 0.0);
        return w;
      }
      case DLRun::K::Glyph:
      case DLRun::K::Hyphen:
        return -1.0;  // (set where the run is made)
      case DLRun::K::Spacer:
        return d.widthPx;
      case DLRun::K::Math:
      case DLRun::K::Image:
      case DLRun::K::Raw:
      case DLRun::K::CodeText:
      case DLRun::K::CodeCont:
        return -1.0;
    }
    return -1.0;
  };
  auto emit = [&](DLRun& d) {
    if (widths && d.predictPx < 0) d.predictPx = predict(d);
    out.push_back(d);
  };
  auto nextOnLine = [&](u32 i) -> i64 {
    for (u32 k = i + 1; k < l.itemEnd; k++)
      if (v[k].k != IK::Penalty) return k;
    return -1;
  };
  auto prevOnLine = [&](u32 i) -> i64 {
    for (u32 k = i; k-- > l.itemBegin;)
      if (v[k].k != IK::Penalty) return k;
    return -1;
  };
  auto isGap = [&](i64 k) { return k >= 0 && v[k].k == IK::Glue && v[k].cls == (u8)GC::InterChar; };
  // a run opened at its first carrier: style, link, inline anchor, source
  // (plan P4-03: its first item that has one — a space the parser inserted
  // has none)
  auto run = [&](const HItem& first, DLRun::K k, u32 to = 0) {
    const RunRec& r = h.runs[first.run];
    const ColdRec& c = h.cold[first.cold];
    DLRun d;
    d.k = k;
    d.face = r.face;
    d.link = r.link;
    if (first.attrs & IA_Anchor) d.id = c.anchor;  // inline anchor (footnote marker)
    d.synRef = r.syn == SynKind::Ref;
    d.copy = r.copy;  // (plan P3-07) its copy policy, decided at emit
    d.synName = r.synName;
    d.copyText = r.copyText;
    d.copyGroup = r.copyGroup;
    d.error = r.error;
    if (c.srcEnd > c.srcStart) {
      d.dataS = c.srcStart;
    } else {
      for (u32 k = (u32)(&first - v.data()) + 1; k < to; k++)
        if (const ColdRec& o = h.cold[v[k].cold]; o.srcEnd > o.srcStart) {
          d.dataS = o.srcStart;
          break;
        }
    }
    return d;
  };
  u32 i = l.itemBegin;
  while (i < l.itemEnd) {
    const HItem& it = v[i];
    if (it.k == IK::Penalty) {
      i++;
      continue;
    }
    const RunRec& r = h.runs[it.run];
    if (it.k == IK::Box && r.rc == RealizeClass::Object) {  // an inline object part: its painter
      const AdvanceSpec& sp = h.specs[it.aux];
      const ObjPart& pt = h.parts[sp.obj];
      const InlineObject& ob = h.objs[pt.obj];
      const ColdRec& c = h.cold[it.cold];
      DLRun::K dk = DLRun::K::Glyph;
      switch (ob.kind) {
        case ObjKind::Math: dk = DLRun::K::Math; break;
        case ObjKind::Image: dk = DLRun::K::Image; break;
        case ObjKind::Raw: dk = DLRun::K::Raw; break;
        case ObjKind::Error: dk = DLRun::K::Glyph; break;
      }
      DLRun d = run(it, dk, l.itemEnd);
      d.span = Span{c.srcStart, c.srcEnd};
      switch (ob.kind) {
        case ObjKind::Math:  // one box, baseline via vertical-align
          d.math = pt.math;
          d.src = ob.src;  // (plan P3-26) every part: its formula's source, copied once per group
          break;
        case ObjKind::Image:  // on the baseline; a dashed placeholder when unsized
          d.src = ob.src;
          d.alt = ob.alt;
          d.w = pt.w;
          d.h = pt.asc;
          break;
        case ObjKind::Raw:  // handler-declared markup in a box of its size
          d.src = ob.src;
          d.w = pt.w;
          d.h = pt.asc + pt.desc;
          d.desc = pt.desc;  // (plan P3-28) a host box's measured baseline
          break;
        case ObjKind::Error:  // its text, in its run's style
          d.text = sp.str;
          break;
      }
      if (widths) d.predictPx = suToPx(pt.w);
      emit(d);
      i++;
      continue;
    }
    // final hyphen glyph — its Disc's pre, the dictionary's hyphen (plan
    // P4-06; none after an explicit hyphen or at an emergency break):
    // inside its word's link
    if (it.k == IK::Disc) {
      const DiscRec& dr = h.discs[it.aux];
      if (i == l.itemEnd - 1 && l.endsWithHyphen && dr.preN) {
        const HItem& pre = h.side[dr.pre];
        DLRun d = run(it, DLRun::K::Hyphen);
        d.syn = "hyphen";
        d.text = h.specs[pre.aux].str;
        if (widths) d.predictPx = h.cold[pre.cold].rawPx;
        emit(d);
      }
      i++;
      continue;
    }
    const bool indentBox = it.k == IK::Box && r.syn == SynKind::Indent;
    const bool fill = it.k == IK::Glue && it.cls == (u8)GC::Fill;  // (plan P2-16)
    // (plan P4-07) a blank an attach displaced after its mark stands alone
    const bool displaced = it.k == IK::Glue && it.cls == (u8)GC::Blank && (it.attrs & IA_Displaced);
    const bool spacer = it.k == IK::Glue && (it.cls == (u8)GC::Autospace || it.cls == (u8)GC::ObjectSpace || fill ||
                                             displaced);
    if (indentBox || spacer) {
      DLRun d;
      d.k = DLRun::K::Spacer;
      // (its glue class: plan P4-08 — an object's glue is no CJK–Latin boundary)
      d.syn = indentBox                         ? "indent"
              : fill                            ? "fill"
              : displaced                       ? "blank"
              : it.cls == (u8)GC::ObjectSpace   ? "objspace"
                                                : "boundary";
      d.widthPx = h.cold[it.cold].rawPx;
      if (fill) d.widthPx += l.fillPx;
      else if (spacer) d.widthPx += l.wordDeltaPx * (double)it.x;
      emit(d);
      i++;
      continue;
    }
    if (it.k == IK::Glue && (it.cls == (u8)GC::Blank || it.cls == (u8)GC::InterChar)) {
      i++;  // a blank: absorbed by its glyph's advance; a gap: the run's letter-spacing
      continue;
    }
    if (it.k == IK::Box && r.rc == RealizeClass::BlankBearing) {
      // (plan P4-04) the glyph's advance holds its blanks; a side whose own
      // blank does not stand on this line (compressed away, or at the line's
      // edge) is squeezed by an explicit px margin — the engine's px, never
      // a CSS em
      const ColdRec& c = h.cold[it.cold];
      const i64 pk = prevOnLine(i), nk = nextOnLine(i);
      const bool lead = pk >= 0 && v[pk].k == IK::Glue && v[pk].cls == (u8)GC::Blank && (v[pk].attrs & IA_OwnedByNext);
      const bool trail = nk >= 0 && v[nk].k == IK::Glue && v[nk].cls == (u8)GC::Blank && !(v[nk].attrs & IA_OwnedByNext);
      DLRun d = run(it, DLRun::K::Glyph);
      if (c.blankLpx > 0 && !lead) d.marginLeftPx = -c.blankLpx;
      if (c.blankRpx > 0 && !trail) {
        d.marginRight = true;
        d.marginRightPx = -c.blankRpx;
      }
      d.text = h.specs[it.aux].str;
      if (widths) d.predictPx = c.rawPx + (lead ? c.blankLpx : 0.0) + (trail ? c.blankRpx : 0.0);
      emit(d);
      i++;
      continue;
    }
    // —/…… defined-width box (1em single, 2em pair — App C): the engine
    // ASSUMES the defined advance instead of measuring, ENFORCED as an
    // inline-block width (Gecko does not full-width-ize CJK dashes); its
    // stretch gap becomes a margin
    if (it.k == IK::Box && r.rc == RealizeClass::Pinned) {
      DLRun d = run(it, DLRun::K::Glyph);
      d.fit = DLRun::Fit::Pinned;
      d.widthPx = h.cold[it.cold].rawPx;
      d.marginRight = l.cjkDeltaPx != 0 && isGap(nextOnLine(i));
      d.marginRightPx = l.cjkDeltaPx;
      d.text = h.specs[it.aux].str;
      if (widths) d.predictPx = d.widthPx + (d.marginRight ? d.marginRightPx : 0.0);
      emit(d);
      i++;
      continue;
    }
    // the rest of this run on this line (a line-final hyphen point ends it:
    // the hyphen glyph is a run of its own)
    u32 j = i;
    while (j < l.itemEnd && v[j].run == it.run && !(v[j].k == IK::Disc && j + 1 == l.itemEnd)) j++;
    if (r.rc == RealizeClass::LetterSpaced) {
      // a CJK run: letter-spacing realizes its InterChar gaps; the last one
      // is real only when the run's last char has a gap after it on this
      // line (the next char, or a closing glyph)
      i64 last = -1;
      for (u32 k = i; k < j; k++)
        if (v[k].k != IK::Penalty) last = k;
      DLRun d = run(it, DLRun::K::Chars, j);
      d.i = i;
      d.j = j;
      if (l.cjkDeltaPx != 0) {
        d.fit = DLRun::Fit::LetterSpacing;
        d.letterPx = l.cjkDeltaPx;
        // negate via the value, never by prepending '-'
        d.marginRight = !isGap(last);
        d.marginRightPx = -l.cjkDeltaPx;
      }
      emit(d);
      i = j;
      continue;
    }
    // a Latin run: words and spaces. Mid-line hyphen points paint nothing,
    // so the pieces sit in ONE text node and the browser kerns across the
    // junction — the Disc's unbroken width modelled it. A Rigid run's
    // spaces are inside its boxes, measured as written: the line's
    // word-spacing stays off them (plan P4-01)
    DLRun d = run(it, DLRun::K::Words, j);
    d.i = i;
    d.j = j;
    if (r.rc == RealizeClass::Rigid && l.wordDeltaPx != 0)
      for (u32 k = i; k < j && !d.rigid; k++)
        d.rigid = v[k].k == IK::Box && hasWordSeparator(strs.get(h.specs[v[k].aux].str));
    emit(d);
    i = j;
  }
}

// a code row's segments: each run's slice of the joined line, split by
// script for snap-kerning (verbatim §3) with its letter-spacing
void codeRuns(const Fragment& l, const GridData& g, const Interner& strs, std::vector<DLRun>& out) {
  if (l.codeCont && l.contCols > 0) {
    // grid-exact continuation indent: REAL spaces in the same mono flow
    // (exact ch in ANY font), synthetic for both copy paths; apply snapLatinPx
    // when snap-kerning is active so continuation columns stay aligned.
    DLRun d;
    d.k = DLRun::K::CodeCont;
    d.face = g.codeStyle;
    d.syn = "cont";
    d.n = l.contCols;
    if (l.snapLatinPx > 0) {
      d.fit = DLRun::Fit::LetterSpacing;
      d.letterPx = l.snapLatinPx;
    }
    out.push_back(d);
  }
  const bool snap = l.snapLatinPx > 0 || l.snapCjkPx > 0;
  u32 off = 0;
  // (a two-track table's row holds its slice of the block's lines: P3-11)
  if (l.codeLine < g.firstLine || l.codeLine - g.firstLine >= g.lines.size()) return;
  const u32 li = l.codeLine - g.firstLine;
  // (plan P5-02) snapped: segments at the line's wide/narrow flips (emit's)
  const std::vector<u32>* flips = snap && li < g.wideFlips.size() ? &g.wideFlips[li] : nullptr;
  for (const CodeRun& r : g.lines[li]) {
    std::string_view t0 = strs.get(r.text);
    u32 rLo = off, rHi = off + (u32)t0.size();
    off = rHi;
    u32 lo = l.cbLo > rLo ? l.cbLo : rLo;
    u32 hi = l.cbHi < rHi ? l.cbHi : rHi;
    if (lo >= hi) continue;
    std::string_view seg = t0.substr(lo - rLo, hi - lo);
    u32 s0 = 0;
    while (s0 < seg.size()) {
      u32 s1 = (u32)seg.size();
      bool cjk = false;
      if (flips) {  // the flips at or before it: odd = wide; it ends at the next
        auto nx = std::upper_bound(flips->begin(), flips->end(), lo + s0);
        cjk = (nx - flips->begin()) & 1;
        if (nx != flips->end() && *nx < hi) s1 = *nx - lo;
      }
      DLRun d;
      d.k = DLRun::K::CodeText;
      d.face = r.style;
      d.seg = seg.substr(s0, s1 - s0);
      const double px = snap ? (cjk ? l.snapCjkPx : l.snapLatinPx) : 0;
      if (px > 0) {
        d.fit = DLRun::Fit::LetterSpacing;
        d.letterPx = px;
      }
      out.push_back(d);
      s0 = s1;
    }
  }
}

float runLineHeight(const Styling& st, StyleId face, const PaintSettings& cfg, const MetricStore& metrics) {
  if (!st.fontFamily || !metrics.hasVmet(face)) return 0.0f;
  const VMet& v = metrics.vmet(face);
  const double em = emPx(cfg.baseSizePx, st);
  return em > 0 ? (float)(suToPx(v.ascent + v.descent) / em) : 0.0f;
}

void internMathBoxCss(const MathBox* b, PaintStyleSheet& css) {
  if (!b) return;
  if (b->kind == MathKind::Glyph) {
    if (b->font != kTextFont) {
      const MathFont* mf = b->fontPtr ? b->fontPtr : MathFontRegistry::get().byId(b->font);
      if (!mf) mf = &embeddedMathFont();
      if (mf && mf->id != 0) {
        std::string dummy;
        css.internFontFamily(mf->family, dummy);
      }
    }
    return;
  }
  if (b->kind == MathKind::HBox) {
    for (const MathKid& k : b->kids) internMathBoxCss(k.box, css);
  }
}

u32 srcBaseOf(const ParaFrame& fr) {
  u32 srcBase = 0xFFFFFFFFu;
  for (const Fragment& l : fr.lines)
    if ((!l.srcSpan.empty() || l.spanned) && l.srcSpan.start < srcBase) srcBase = l.srcSpan.start;
  return srcBase == 0xFFFFFFFFu ? 0 : srcBase;
}

u32 trackCodeOf(const Fragment& l, const TopTree& tree, const LayoutBlock& b) {
  if (l.gridCell < 0) return 0;
  if (l.table != ~0u) {
    const TableSpec& ts = tree.tables[tree.blocks[l.table].spec];
    return !ts.cols.empty() && ts.cols[(size_t)l.gridCell % ts.cols.size()].sidecar ? 2u : 1u;
  }
  return b.painter == Painter::MathRow ? 3u : 4u;
}

}  // namespace

DLRoot paintRoot(const PaintSettings& cfg, const LayoutResult* lr,
               const std::vector<std::pair<std::string, std::string>>* tokens,
               std::string_view docDir) {
  DLRoot r;
  // (plan P3-16) the document's extent past its last block (a trailing
  // float): its min-height
  if (lr && !lr->paras.empty()) {
    const ParaFrame& last = lr->paras.back();
    if (lr->docHeightSu > (i64)last.y + last.h) r.minHeightPx = (double)lr->docHeightSu / 64.0;
  }
  r.lang = cfg.lang;
  r.dir = docDir;
  r.fontBody = familyFor(cfg, false, Script::Latin);
  r.fontCjk = familyFor(cfg, false, Script::Cjk);
  r.fontMono = familyFor(cfg, true, Script::Latin);
  r.fontMonoCjk = familyFor(cfg, true, Script::Cjk);
  r.basePx = cfg.baseSizePx;
  r.tokens = tokens;
  return r;
}

// (plan P3-07) a line's track when it stands in a table cell: the cell's,
// or a code block's notes' (plan P3-11: the sidecar column); null else
static const char* cellTrackOf(const Fragment& l, const TopTree& tree) {
  if (l.gridCell < 0 || l.table == ~0u) return nullptr;
  const TableSpec& ts = tree.tables[tree.blocks[l.table].spec];
  const bool side = !ts.cols.empty() && ts.cols[(size_t)l.gridCell % ts.cols.size()].sidecar;
  return side ? "sidecar" : "cell";
}

void paintBlock(const LayoutResult& lr, size_t p, const std::vector<TopBlock>& tops, const Interner& strs,
                const PaintSettings& cfg, DLBlock& out, const StyleTable* styles, const MetricStore* metrics) {
  const ParaFrame& fr = lr.paras[p];
  const TopBlock& tb = tops[p];
  const TopTree& tree = *tb.tree;
  auto cellTrack = [&](const Fragment& l) { return cellTrackOf(l, tree); };
  out.pid = fr.pid;
  out.h = fr.h;
  // (plan P3-16; D-Y08) the gap to the next block: layout's, in su — the one
  // vertical authority (a float's block takes none)
  out.gapAfterPx = p + 1 < lr.paras.size() ? (double)((i64)lr.paras[p + 1].y - ((i64)fr.y + fr.h)) / 64.0 : -1;
  out.nodes.clear();
  out.runs.clear();
  out.graphics.clear();
  // Source anchors are PARA-RELATIVE (base in data-s0 on the container): an
  // edit then leaves every untouched paragraph byte-identical in serialized
  // form, so the editing loop patches exactly the damaged paragraphs
  // (shell.mjs patchIn). Paged output keeps absolute offsets.
  u32 srcBase = 0xFFFFFFFFu;
  for (const Fragment& l : fr.lines)
    if ((!l.srcSpan.empty() || l.spanned) && l.srcSpan.start < srcBase) srcBase = l.srcSpan.start;
  out.srcBase = srcBase == 0xFFFFFFFFu ? 0 : srcBase;
  out.scrollX = fr.overflowR > fr.w;
  out.dir = tb.tree ? tb.tree->dir : 0;
  out.role = tb.tree && tb.tree->role ? strs.get(tb.tree->role) : std::string_view{};
  for (size_t li = 0; li < fr.lines.size(); li++) {
    const Fragment& l = fr.lines[li];
    const LayoutBlock& b = tree.blocks[tree.leaves[l.unitIdx]];
    const FlowUnit& u = tb.units[l.unitIdx];
    DLNode n;
    n.kind = l.kind;
    n.y = l.y;
    n.left = l.left;
    n.width = l.width;
    n.anchor = l.anchor;
    n.anchor2 = l.anchor2;
    n.baseline = l.baseline;
    n.span = l.srcSpan;
    n.spanned = l.spanned;
    n.runBegin = n.runEnd = (u32)out.runs.size();
    switch (l.kind) {
      case FragKind::Rule:
        n.y = l.y + l.height / 2;  // the rule at its band's middle
        break;
      case FragKind::Frame:  // (plan P3-14) its block's box, under its content
        n.heightPx = suToPx(l.height);
        n.box = l.boxBlock < tree.blocks.size() ? &tree.blocks[l.boxBlock].box : nullptr;
        break;
      case FragKind::Raw: {
        const RawData& r = std::get<RawData>(u.data);
        n.heightPx = l.hostBox ? suToPx(l.height) : r.size.h;  // (plan P3-28) measured: layout's
        n.src = r.html;
        break;
      }
      case FragKind::Math: {
        // display math (§8): the row's advance; the formula on the row's
        // baseline, which layout set (plan P3-26: its number is a line of
        // the leaf's tag track, measured and placed by layout)
        const MathData& m = std::get<MathData>(u.data);
        n.math = l.mathRow < m.rows.size() ? m.rows[l.mathRow] : m.box;  // (plan P3-29) its row
        n.mathSrc = m.src;
        n.markerStyle = m.style;  // its paint style (colour)
        n.heightPx = suToPx(l.height);
        n.mathTopPx = n.math ? suToPx(l.baseline - n.math->asc) : 0.0;
        // (plan P3-27, D-R04) role=math, aria-label — on its first row; its
        // later rows (plan P3-29) hidden, so it is read once
        n.mathLabel = cfg.a11yMathLabel && l.mathRow == 0;
        n.mathHidden = cfg.a11yMathLabel && l.mathRow > 0;
        n.ragged = true;
        // (plan P5-02) copied like a paragraph (layout's separator, §9.3), in
        // a cell's track when it stands in one
        n.join = sepName(l.sep);
        n.track = cellTrack(l);
        break;
      }
      case FragKind::Image: {
        const ImageData& im = std::get<ImageData>(u.data);
        n.src = l.placeholder ? 0 : im.src;  // (plan P3-32) layout's: a failed image is its alt box
        n.alt = im.alt;
        n.heightPx = suToPx(l.height);
        break;
      }
      case FragKind::Graphic: {
        const GraphicData& gd = std::get<GraphicData>(u.data);
        n.alt = gd.alt;
        n.heightPx = suToPx(l.height);
        if (gd.spec && l.graphicIdx < lr.graphics.size()) {
          const LaidGraphic& lg = lr.graphics[l.graphicIdx];
          DLGraphic dg;
          dg.spec = gd.spec.get();
          dg.unitIdx = l.unitIdx;
          dg.logicalW = lg.logicalW;
          dg.logicalH = lg.logicalH;
          dg.scale = lg.scale;
          dg.alt = gd.alt;
          dg.resolved = lg.resolved;
          dg.labels.resize(gd.spec->labels.size());
          for (size_t li = 0; li < gd.spec->labels.size(); li++) {
            DLGraphicLabel& gl = dg.labels[li];
            if (li < lg.resolved.size()) gl.matrix = lg.resolved[li].overlayMatrix;
            gl.color = gd.spec->labels[li].color;
            if (li >= lg.labelLines.size() || li >= u.cells.size()) continue;
            const HList& hl = u.cells[li].hl;
            for (const Fragment& lf : lg.labelLines[li]) {
              DLNode ln;
              ln.kind = FragKind::Line;
              ln.y = lf.y;
              ln.left = lf.left;
              ln.width = lf.width;
              ln.baseline = lf.baseline;
              ln.span = lf.srcSpan;
              ln.ragged = true;
              ln.h = &hl;
              ln.runBegin = (u32)out.runs.size();
              lineRuns(lf, hl, strs, out.runs, cfg.runWidths);
              if (cfg.a11yMathLabel)
                for (size_t k = ln.runBegin; k < out.runs.size(); k++)
                  if (out.runs[k].k == DLRun::K::Math) out.runs[k].mathLabel = true;
              if (styles && metrics)
                for (size_t r = ln.runBegin; r < out.runs.size(); r++)
                  out.runs[r].lh = runLineHeight(styles->get(out.runs[r].face), out.runs[r].face, cfg, *metrics);
              ln.runEnd = (u32)out.runs.size();
              gl.lines.push_back(ln);
            }
          }
          n.graphicIdx = (u32)out.graphics.size();
          out.graphics.push_back(std::move(dg));
        }
        break;
      }
      case FragKind::CodeRow: {
        const GridData& g = std::get<GridData>(u.data);
        n.hl = l.codeHl;
        // code rows are ragged by nature; a wrapped row rejoins its
        // continuation (layout's separator, §9.3)
        n.ragged = true;
        n.join = sepName(l.sep);
        // its text.features (plan P3-02: code.fontFeatures and the per-language
        // map are rules on code blocks)
        n.features = g.features ? strs.get(g.features) : std::string_view{};  // interned: lives with the doc
        if (l.height > 0) {
          // the baseline centred in the row; hl rows also paint height
          n.lineHeightPx = suToPx(l.height);
          if (l.codeHl) n.heightPx = suToPx(l.height);
        }
        n.rowStyle = g.codeStyle;  // (plan P3-19) its strut: the code face
        n.marker = l.marker;
        n.markerRole = l.markerRole;
        n.markerStyle = l.markerStyle;
        n.marker2 = l.marker2;
        n.marker2Style = l.marker2Style;
        n.marker2GapPx = l.marker2GapPx;
        codeRuns(l, g, strs, out.runs);
        break;
      }
      case FragKind::Line: {
        n.join = sepName(l.sep);
        n.ragged = l.ragged || l.noGlue;
        // (plan P3-07) a second track's line: a table cell, a code block's
        // sidecar row, a float's caption row (data-cell retired)
        if (const char* tr = cellTrack(l)) {  // a table cell — a code block's notes say so (plan P3-11)
          n.track = tr;
        } else if (l.cellIdx >= 0) {
          // a float's caption row; (plan P3-26) a display formula's number
          n.track = b.painter == Painter::MathRow ? "tag" : "caption";
        }
        n.overfull = l.overfull;
        n.wordSpacingPx = l.wordDeltaPx;
        n.marker = l.marker;
        n.markerRole = l.markerRole;
        n.markerStyle = l.markerStyle;
        n.h = l.cellIdx >= 0 ? &u.cells[(size_t)l.cellIdx].hl : &u.hl;
        lineRuns(l, *n.h, strs, out.runs, cfg.runWidths);
        // (plan P3-27, D-R04) its formulas' accessible names
        if (cfg.a11yMathLabel)
          for (size_t k = n.runBegin; k < out.runs.size(); k++)
            if (out.runs[k].k == DLRun::K::Math) out.runs[k].mathLabel = true;
        // (plan P3-19; design T7 S11) a run in a user font family: its
        // face's content height as its line-height (the contract gives the
        // roles theirs), so its line box is its content area
        if (styles && metrics)
          for (size_t r = n.runBegin; r < out.runs.size(); r++) {
            DLRun& d = out.runs[r];
            d.lh = runLineHeight(styles->get(d.face), d.face, cfg, *metrics);
          }
        break;
      }
    }
    (void)b;
    n.runEnd = (u32)out.runs.size();
    out.nodes.push_back(n);
  }
}

Key128 blockSignature(const LayoutResult& lr, size_t p, const std::vector<TopBlock>& tops, const Interner& strs,
                      const StyleTable& styles, const MetricStore& metrics, const PaintSettings& cfg,
                      const std::unordered_map<std::string, std::string>* urls, PaintStyleSheet* css,
                      u32* s1Out, std::vector<StrRef>* anchorsOut) {
  const ParaFrame& fr = lr.paras[p];
  const TopBlock& tb = tops[p];
  const TopTree& tree = *tb.tree;
  const u32 srcBase = srcBaseOf(fr);
  u32 s1 = srcBase;
  std::vector<StrRef> runAnchors;
  std::string dummy;

  Hasher h;
  auto u32Val = [&](u32 v) { h.word((u64)v); };
  auto i64Val = [&](i64 v) {
    u64 x;
    std::memcpy(&x, &v, 8);
    h.word(x);
  };
  auto str = [&](std::string_view v) {
    u32Val((u32)v.size());
    h.bytes(v.data(), v.size());
  };
  auto ref = [&](StrRef r) {
    if (!r) {
      u32Val(0);
    } else {
      u32Val(1);
      str(strs.get(r));
    }
  };
  auto relPos = [&](u32 pos) { u32Val(pos >= srcBase ? pos - srcBase : 0u); };
  auto styling = [&](StyleId sid) {
    const Styling& st = styles.get(sid);
    u32Val(st.weight);
    u32Val(st.italic ? 1u : 0u);
    u32Val(st.decoration);
    u32Val((u32)st.fontRole);
    u32Val((u32)st.baseline);
    u32Val((u32)st.script);
    u32Val((u32)st.space);
    u32Val((u32)st.dir);
    h.dbl((double)st.sizePx);
    h.dbl((double)st.sizeMul);
    ref(st.lang);
    ref(st.fontFamily);
    ref(st.color);
    ref(st.classes);
  };
  auto linkTarget = [&](const LinkTarget& lk) {
    u32Val(lk ? 1u : 0u);
    if (!lk) return;
    u32Val(lk.anchor ? 1u : 0u);
    ref(lk.ref);
    ref(lk.doc);
    if (lk.anchor && lk.doc) {
      auto it = urls ? urls->find(std::string(strs.get(lk.doc))) : std::unordered_map<std::string, std::string>::const_iterator{};
      if (urls && it != urls->end()) {
        u32Val(1);
        str(it->second);
      } else {
        u32Val(0);
      }
    }
  };
  auto hashMathBox = [&](auto&& self, const MathBox* mb) -> void {
    if (!mb) {
      u32Val(0);
      return;
    }
    u32Val(1);
    u32Val((u32)mb->kind);
    i64Val(mb->w);
    i64Val(mb->asc);
    i64Val(mb->desc);
    h.dbl((double)mb->px);
    const bool text = mb->font == kTextFont;
    u32Val(text ? 1u : 0u);
    i64Val(mb->lineAsc);
    i64Val(mb->lineDesc);
    ref(mb->text);
    if (mb->kind == MathKind::Glyph && !text) {
      const MathFont* mf = mb->fontPtr ? mb->fontPtr : MathFontRegistry::get().byId(mb->font);
      if (!mf) mf = &embeddedMathFont();
      i64Val(mf->hheaAsc);
      i64Val(mf->hheaDesc);
      i64Val(mf->upem);
      u32Val(mf->id != 0 ? 1u : 0u);
      if (mf->id != 0) str(mf->family);
    }
    u32Val((u32)mb->kids.size());
    for (const MathKid& k : mb->kids) {
      i64Val(k.dx);
      i64Val(k.dy);
      self(self, k.box);
    }
  };

  h.word(0x50434B32ull);  // domain tag
  h.dbl(cfg.baseSizePx);
  u32Val(cfg.a11yMathLabel ? 1u : 0u);
  u32Val(cfg.runWidths ? 1u : 0u);
  u32Val((u32)cfg.renderProfile);
  str(cfg.idPrefix);

  i64Val(fr.h);
  u32Val(fr.overflowR > fr.w ? 1u : 0u);
  ref(tb.tree ? tb.tree->role : 0);
  u32Val(tb.tree ? tb.tree->dir : 0u);
  u32Val((u32)fr.lines.size());

  std::vector<DLRun> runsBuf;
  for (const Fragment& l : fr.lines) {
    if (l.srcSpan.end > s1) s1 = l.srcSpan.end;
    if (anchorsOut) {
      if (l.anchor) anchorsOut->push_back(l.anchor);
      if (l.anchor2) anchorsOut->push_back(l.anchor2);
    }
    const LayoutBlock& b = tree.blocks[tree.leaves[l.unitIdx]];
    const FlowUnit& u = tb.units[l.unitIdx];
    u32Val((u32)l.kind);
    i64Val(l.kind == FragKind::Rule ? (l.y + l.height / 2) : l.y);
    i64Val(l.left);
    i64Val(l.width);
    i64Val(l.baseline);
    ref(l.anchor);
    ref(l.anchor2);
    const bool writeSpan = !l.srcSpan.empty() || l.spanned;
    u32Val(writeSpan ? 1u : 0u);
    if (writeSpan) {
      relPos(l.srcSpan.start);
      relPos(l.srcSpan.end);
    } else {
      u32Val(l.srcSpan.end > srcBase ? l.srcSpan.end - srcBase : 0u);
    }

    switch (l.kind) {
      case FragKind::Rule:
        break;
      case FragKind::Frame: {
        h.dbl(suToPx(l.height));
        const BoxModel* bm = l.boxBlock < tree.blocks.size() ? &tree.blocks[l.boxBlock].box : nullptr;
        u32Val(bm ? 1u : 0u);
        if (bm) {
          for (int side = 0; side < 4; side++) i64Val(bm->border[side]);
          ref(bm->borderColor);
          ref(bm->background);
          u32Val(bm->themed ? 1u : 0u);
          ref(bm->role);
          if (css) {
            dummy.clear();
            css->internFrame(*bm, strs, dummy);
          }
        }
        break;
      }
      case FragKind::Raw: {
        const RawData& r = std::get<RawData>(u.data);
        h.dbl(l.hostBox ? suToPx(l.height) : r.size.h);
        ref(r.html);
        break;
      }
      case FragKind::Math: {
        const MathData& m = std::get<MathData>(u.data);
        const MathBox* mb = l.mathRow < m.rows.size() ? m.rows[l.mathRow] : m.box;
        u32Val((u32)l.sep);
        u32Val(trackCodeOf(l, tree, b));
        h.dbl(suToPx(l.height));
        h.dbl(mb ? suToPx(l.baseline - mb->asc) : 0.0);
        ref(m.src);
        ref(m.style ? styles.get(m.style).color : 0);
        u32Val(cfg.a11yMathLabel && l.mathRow == 0 ? 1u : 0u);
        u32Val(cfg.a11yMathLabel && l.mathRow > 0 ? 1u : 0u);
        relPos(l.srcSpan.start);
        hashMathBox(hashMathBox, mb);
        if (css) {
          if (m.style) {
            if (StrRef c = styles.get(m.style).color) {
              dummy.clear();
              css->internColor(strs.get(c), dummy);
            }
          }
          internMathBoxCss(mb, *css);
        }
        break;
      }
      case FragKind::Image: {
        const ImageData& im = std::get<ImageData>(u.data);
        h.dbl(suToPx(l.height));
        ref(l.placeholder ? 0 : im.src);
        ref(im.alt);
        break;
      }
      case FragKind::Graphic: {
        const GraphicData& gd = std::get<GraphicData>(u.data);
        h.dbl(suToPx(l.height));
        ref(gd.specStr);
        ref(gd.alt);
        if (gd.spec && l.graphicIdx < lr.graphics.size()) {
          const LaidGraphic& lg = lr.graphics[l.graphicIdx];
          h.dbl(lg.logicalW);
          h.dbl(lg.logicalH);
          h.dbl(lg.scale);
          u32Val((u32)lg.labelLines.size());
          for (size_t li = 0; li < lg.labelLines.size() && li < u.cells.size(); li++) {
            if (li < lg.resolved.size()) {
              const Affine2D& xf = lg.resolved[li].overlayMatrix;
              h.dbl(xf.a); h.dbl(xf.b); h.dbl(xf.c); h.dbl(xf.d); h.dbl(xf.e); h.dbl(xf.f);
            }
            const HList& hl = u.cells[li].hl;
            for (const Fragment& lf : lg.labelLines[li]) {
              runsBuf.clear();
              lineRuns(lf, hl, strs, runsBuf, cfg.runWidths);
              u32Val((u32)runsBuf.size());
              for (const DLRun& d : runsBuf) {
                u32Val((u32)d.k);
                styling(d.face);
                linkTarget(d.link);
                const float lh = runLineHeight(styles.get(d.face), d.face, cfg, metrics);
                h.dbl((double)lh);
                if (d.k == DLRun::K::Math) {
                  hashMathBox(hashMathBox, d.math);
                  if (css) internMathBoxCss(d.math, *css);
                } else if (css) {
                  dummy.clear();
                  css->internRun(styles.get(d.face), cfg.baseSizePx, lh, false, false, strs, dummy);
                }
              }
            }
          }
        }
        break;
      }
      case FragKind::CodeRow: {
        const GridData& g = std::get<GridData>(u.data);
        u32Val(l.codeHl ? 1u : 0u);
        u32Val((u32)l.sep);
        ref(g.features);
        h.dbl(l.height > 0 ? suToPx(l.height) : 0.0);
        styling(g.codeStyle);
        ref(l.marker);
        styling(l.markerStyle);
        ref(l.marker2);
        styling(l.marker2Style);
        h.dbl(l.marker2GapPx);
        if (css) {
          dummy.clear();
          css->internCodeRow(styles.get(g.codeStyle), cfg.baseSizePx,
                             g.features ? strs.get(g.features) : std::string_view{}, dummy);
          if (l.marker) {
            dummy.clear();
            css->internRun(styles.get(l.markerStyle), cfg.baseSizePx, 0.0f, false, false, strs, dummy);
          }
          if (l.marker2) {
            dummy.clear();
            css->internRun(styles.get(l.marker2Style), cfg.baseSizePx, 0.0f, false, false, strs, dummy);
          }
        }
        runsBuf.clear();
        codeRuns(l, g, strs, runsBuf);
        u32Val((u32)runsBuf.size());
        for (const DLRun& d : runsBuf) {
          u32Val((u32)d.k);
          styling(d.face);
          if (css) {
            dummy.clear();
            css->internRun(styles.get(d.face), cfg.baseSizePx, 0.0f, false, false, strs, dummy);
          }
          u32Val(d.syn ? 1u : 0u);
          if (d.syn) str(d.syn);
          u32Val((u32)d.fit);
          if (d.fit == DLRun::Fit::LetterSpacing) h.dbl(d.letterPx);
          if (d.k == DLRun::K::CodeCont) u32Val(d.n);
          else str(d.seg);
        }
        break;
      }
      case FragKind::Line: {
        u32Val((u32)l.sep);
        u32Val(l.ragged || l.noGlue ? 1u : 0u);
        u32Val(trackCodeOf(l, tree, b));
        u32Val(l.overfull ? 1u : 0u);
        h.dbl(l.wordDeltaPx);
        ref(l.marker);
        styling(l.markerStyle);
        if (css && l.marker) {
          dummy.clear();
          css->internRun(styles.get(l.markerStyle), cfg.baseSizePx, 0.0f, false, false, strs, dummy);
        }
        const HList& hl = l.cellIdx >= 0 ? u.cells[(size_t)l.cellIdx].hl : u.hl;
        runsBuf.clear();
        lineRuns(l, hl, strs, runsBuf, cfg.runWidths);
        u32Val((u32)runsBuf.size());
        for (const DLRun& d : runsBuf) {
          if (anchorsOut && d.id) runAnchors.push_back(d.id);
          u32Val((u32)d.k);
          const Styling& st = styles.get(d.face);
          styling(d.face);
          linkTarget(d.link);
          ref(d.id);
          u32Val((u32)d.copy);
          if (d.syn) {
            u32Val(2);
            str(d.syn);
          } else {
            u32Val(1);
            ref(d.synName);
          }
          if (d.copy == CopyMode::Replace) {
            ref(d.copyText);
            u32Val(d.copyGroup);
          } else if (d.copy == CopyMode::Text && d.dataS != ~0u) {
            u32Val(1);
            relPos(d.dataS);
          } else {
            u32Val(0);
          }
          ref(d.error);
          if (d.cls) {
            u32Val(1);
            str(d.cls);
          } else {
            u32Val(0);
          }
          const float lh = runLineHeight(st, d.face, cfg, metrics);
          h.dbl((double)lh);
          u32Val((u32)d.fit);
          if (d.fit == DLRun::Fit::Pinned) h.dbl(d.widthPx);
          else if (d.fit == DLRun::Fit::LetterSpacing) h.dbl(d.letterPx);
          h.dbl(d.marginLeftPx);
          u32Val(d.marginRight ? 1u : 0u);
          if (d.marginRight) h.dbl(d.marginRightPx);
          u32Val(d.rigid ? 1u : 0u);
          h.dbl(d.predictPx);
          if (css) {
            if (d.k == DLRun::K::Math) {
              if (StrRef c = st.color) {
                dummy.clear();
                css->internColor(strs.get(c), dummy);
              }
              internMathBoxCss(d.math, *css);
            } else if (d.k == DLRun::K::Words || d.k == DLRun::K::Chars || d.k == DLRun::K::Glyph ||
                       d.k == DLRun::K::Hyphen) {
              dummy.clear();
              css->internRun(st, cfg.baseSizePx, lh, false, false, strs, dummy);
            }
          }
          switch (d.k) {
            case DLRun::K::Math:
              hashMathBox(hashMathBox, d.math);
              ref(d.src);
              u32Val(d.span.empty() ? 0u : 1u);
              if (!d.span.empty()) {
                relPos(d.span.start);
                relPos(d.span.end);
              }
              u32Val(cfg.a11yMathLabel ? 1u : 0u);
              break;
            case DLRun::K::Image:
              u32Val(d.span.empty() ? 0u : 1u);
              if (!d.span.empty()) relPos(d.span.start);
              ref(d.src);
              ref(d.alt);
              i64Val(d.w);
              i64Val(d.h);
              break;
            case DLRun::K::Raw:
              u32Val(d.span.empty() ? 0u : 1u);
              if (!d.span.empty()) relPos(d.span.start);
              ref(d.src);
              i64Val(d.w);
              i64Val(d.h);
              i64Val(d.desc);
              break;
            case DLRun::K::Spacer:
              h.dbl(d.widthPx);
              break;
            case DLRun::K::Glyph:
            case DLRun::K::Hyphen:
              ref(d.text);
              break;
            case DLRun::K::Words:
            case DLRun::K::Chars:
              u32Val(d.j - d.i);
              for (u32 k = d.i; k < d.j; k++) {
                const HItem& it = hl.items[k];
                u32Val((u32)it.k);
                if (it.k == IK::Box) ref(hl.specs[it.aux].str);
              }
              break;
            case DLRun::K::CodeText:
            case DLRun::K::CodeCont:
              break;
          }
        }
        break;
      }
    }
  }
  if (s1Out) *s1Out = s1;
  if (anchorsOut && !runAnchors.empty())
    anchorsOut->insert(anchorsOut->end(), runAnchors.begin(), runAnchors.end());
  return h.done();
}

std::string dumpDisplayList(const LayoutResult& lr, const std::vector<TopBlock>& tops, const StyleTable& styles,
                            const Interner& strs, const PaintSettings& cfg) {
  static const char* const kKind[] = {"line", "rule", "code", "raw", "math", "image", "frame", "graphic"};
  static_assert(std::size(kKind) == kFragKindCount, "kKind must match FragKind");
  static const char* const kRun[] = {"words", "chars", "glyph", "hyphen", "spacer",
                                     "math",  "image", "raw",   "code",   "cont"};
  (void)styles;
  std::string out;
  DLBlock b;
  for (size_t p = 0; p < lr.paras.size(); p++) {
    paintBlock(lr, p, tops, strs, cfg, b);
    appendf(out, "block pid=%u s0=%u h=%dsu\n", b.pid, b.srcBase, b.h);
    for (const DLNode& n : b.nodes) {
      appendf(out, "  %s y=%dsu left=%dsu w=%dsu base=%dsu", kKind[(size_t)n.kind], n.y, n.left, n.width, n.baseline);
      if (n.anchor) {
        out += " id=\"";
        appendEscaped(out, strs.get(n.anchor));
        out += "\"";
      }
      if (n.join) appendf(out, " join=%s", n.join);
      if (n.ragged) out += " ragged";
      if (n.track) appendf(out, " track=%s", n.track);
      if (n.marker) {
        out += " marker=\"";
        appendEscaped(out, strs.get(n.marker));
        out += "\"";
      }
      out += "\n";
      for (u32 r = n.runBegin; r < n.runEnd; r++) {
        const DLRun& d = b.runs[r];
        appendf(out, "    %s", kRun[(size_t)d.k]);
        std::string text;
        if (d.k == DLRun::K::Words || d.k == DLRun::K::Chars)
          for (u32 k = d.i; k < d.j; k++) {
            const HItem& it = n.h->items[k];
            if (it.k == IK::Box) text += strs.get(n.h->specs[it.aux].str);
            else if (it.k == IK::Glue && d.k == DLRun::K::Words) text += ' ';
          }
        else if (d.k == DLRun::K::Glyph) text = strs.get(d.text);
        else if (d.k == DLRun::K::CodeText) text = d.seg;
        if (!text.empty()) {
          out += " \"";
          appendEscaped(out, text);
          out += "\"";
        }
        if (d.link) out += " link";
        if (d.id) out += " id";
        if (d.synRef) out += " ref";
        if (d.syn) appendf(out, " syn=%s", d.syn);
        if (d.fit == DLRun::Fit::LetterSpacing) out += " letter-spaced";
        if (d.fit == DLRun::Fit::Pinned) out += " pinned";
        if (d.rigid) out += " rigid";
        out += "\n";
      }
    }
  }
  return out;
}

}  // namespace tsr
