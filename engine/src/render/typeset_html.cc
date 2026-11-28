#include "typeset_html.h"

#include <algorithm>
#include <cstring>

#include "../math/font.h"
#include "../math/math.h"
#include "html_writer.h"
#include "math_html.h"
#include "paint_css.h"
#include "style_css.gen.h"

namespace tsr {

// class list of a run ("tsr-r tsr-b …"), built without allocating
struct RunClasses {
  std::string buf;
  // the classes keep their names from the class bits (plan P2-08): bold for
  // weight 700, italic, the CJK script, the mono role, a superscript; (plan
  // P3-18) white space as written (text.space pre), and the style classes
  // in force (text.classes: a node's `class`, a code token's) as tsr-c-*
  RunClasses(const Styling& st, const Interner& strs, const char* before = nullptr, const char* after = nullptr) {
    if (before) add(before);
    add("tsr-r");
    contractClasses(st, [&](std::string_view c) { add(c); });  // (the schema's contract: plan P3-18)
    if (st.classes) {
      const std::string_view cl = strs.get(st.classes);
      for (size_t at = 0; at < cl.size();) {
        size_t sp = cl.find(' ', at);
        if (sp == std::string_view::npos) sp = cl.size();
        if (sp > at) {
          buf += buf.empty() ? "tsr-c-" : " tsr-c-";
          buf += cl.substr(at, sp - at);
        }
        at = sp + 1;
      }
    }
    if (after && *after) add(after);
  }
  void add(std::string_view s) {
    if (!buf.empty()) buf += ' ';
    buf += s;
  }
  std::string_view sv() const { return buf; }
};

// data-s/data-e of a source span, relative to the paragraph base
// a link run's href (plan P3-04): an anchor through the AnchorNamer, else
// the URL as written
static std::string hrefOf(const LinkTarget& l, const Interner& strs) {
  if (l.anchor && l.doc) return AnchorNamer::href(strs.get(l.doc), strs.get(l.ref));  // (plan P3-31) another document's
  return l.anchor ? AnchorNamer::href(strs.get(l.ref)) : std::string(strs.get(l.ref));
}

// (plan P4-04, render.runWidths) a run's width as the engine set it
static void runWidth(Tag& t, const DLRun& d) {
  if (d.predictPx < 0) return;
  char buf[32];
  const int n = std::snprintf(buf, sizeof buf, "%.3f", d.predictPx);
  if (n > 0) t.attrSafe("data-w", std::string_view(buf, std::min<size_t>((size_t)n, sizeof buf - 1)));
}

static void spanAttrs(Tag& t, Span sp, u32 base) {
  t.num("data-s", sp.start >= base ? sp.start - base : 0u);
  t.num("data-e", sp.end >= base ? sp.end - base : 0u);
}

// One formula as an inline box (render/math_html.h)
static void mathSpan(std::string& out, const MathBox* mb, StrRef srcRef, bool display, const Interner& strs,
                     Span span, double displayTop, u32 srcBase, bool label, StrRef color, u32 group = 0,
                     bool hasGroup = false, bool hidden = false, PaintStyleSheet* css = nullptr,
                     StrRef id = 0, CopyMode copy = CopyMode::Text, StrRef synName = 0, StrRef copyText = 0,
                     u32 copyGroup = 0) {
  MathSpanOpts o;
  o.group = group;
  o.hasGroup = hasGroup;
  o.hidden = hidden;
  o.display = display;
  o.placed = display;
  o.displayTop = displayTop;
  o.span = span;
  o.srcBase = srcBase;
  o.color = color;
  o.label = label;
  o.id = id;
  o.copy = copy;
  o.synName = synName;
  o.copyText = copyText;
  o.copyGroup = copyGroup;
  o.css = css;
  writeMathSpan(out, mb, strs.get(srcRef), strs, o);
}

// One painted node at an optional vertical rebase — shared by the flowing
// writer (yShift 0, nodes inside their block's container, sources relative
// to the block) and the paged writer (yShift rebases into the sheet,
// sources absolute). Stateless: every attribute is the node's.
static void writeNode(std::string& out, const DLBlock& blk, const DLNode& n, Su yShift, u32 srcBase,
                      const StyleTable& styles, const Interner& strs, double basePx, PaintStyleSheet* css,
                      double overrideFrameHeightPx = -1.0) {
  const Su ly = (Su)(n.y + yShift);
  auto pos3 = [&](Tag& t) -> Tag& {
    return t.px("top", suToPx(ly)).px("left", suToPx(n.left)).px("width", suToPx(n.width));
  };
  auto anchor = [&](Tag& t) {
    if (n.anchor) t.id(strs.get(n.anchor));
  };
  auto lineSpan = [&](Tag& t) {
    if (!n.span.empty() || n.spanned) spanAttrs(t, n.span, srcBase);
  };
  // an enclosing block's label that shares this node: an empty target
  auto anchor2 = [&] {
    if (!n.anchor2) return;
    Tag t(out, "span");
    t.id(strs.get(n.anchor2));
    t.attrSafe("data-syn", "anchor");
    t.open();
    out += "</span>";
  };
  switch (n.kind) {
    case FragKind::Raw: {  // raw passthrough (trusted, handler-declared)
      Tag t(out, "div");
      t.attrSafe("class", "tsr-raw");
      anchor(t);
      lineSpan(t);  // (plan P5-02) its source, as a line's
      pos3(t).px("height", n.heightPx);
      t.open();
      anchor2();
      out += strs.get(n.src);  // the ONE unescaped path (§9)
      out += "</div>\n";
      return;
    }
    case FragKind::Rule: {
      Tag t(out, "div");
      t.attrSafe("class", "tsr-rule");
      anchor(t);
      lineSpan(t);
      pos3(t);
      t.open();
      anchor2();
      out += "</div>\n";
      return;
    }
    case FragKind::Frame: {  // (plan P3-14) a framed block's border and background, under it
      std::string cls = "tsr-frame";
      if (css && n.box) css->internFrame(*n.box, strs, cls);
      Tag t(out, "div");
      t.attrSafe("class", cls);
      pos3(t).px("height", overrideFrameHeightPx >= 0.0 ? overrideFrameHeightPx : n.heightPx);
      if (n.box) {
        const BoxModel& b = *n.box;
        if (!css) {
          if (b.border[0] || b.border[1] || b.border[2] || b.border[3]) {
            std::string w;
            for (int side = 0; side < 4; side++) {
              char buf[48];
              if (side) w += ' ';
              w.append(buf, fmtPxBuf(buf, suToPx(b.border[side])));
            }
            t.decl("border-width", w);
            if (b.borderColor) t.decl("border-color", strs.get(b.borderColor));  // (a validated colour)
          }
          if (b.background) t.decl("background", strs.get(b.background));
        }
        if (b.themed && b.role) t.attr("data-role", strs.get(b.role));  // (plan P3-23; D-Y11) the theme's frame
      }
      t.attrSafe("data-syn", "frame");
      t.open();
      out += "</div>\n";
      return;
    }
    case FragKind::Math: {  // display math (§8): the formula placed in its row
      {
        Tag t(out, "div");
        t.attrSafe("class", "tsr-line");
        anchor(t);
        lineSpan(t);
        if (n.join) t.attrSafe("data-join", n.join);  // (plan P5-02) copied like a paragraph
        t.attrSafe("data-ragged", "1");
        if (n.track) t.attrSafe("data-track", n.track);
        pos3(t).px("height", n.heightPx);
        t.open();
      }
      anchor2();
      // (plan P3-29) its copy group: its own source position relative to
      // srcBase (a block may hold several formulas: an equations block's rows)
      mathSpan(out, n.math, n.mathSrc, /*display=*/true, strs, {}, n.mathTopPx, srcBase, n.mathLabel,
               n.markerStyle ? styles.get(n.markerStyle).color : 0, n.span.start,
               !n.span.empty() || n.spanned, n.mathHidden, css);
      out += "</div>\n";
      return;
    }
    case FragKind::Image: {  // figure image / placeholder (figure-design §5)
      if (n.src) {
        anchor2();  // (an img holds no children)
        Tag t(out, "img");
        t.attrSafe("class", "tsr-img");
        t.attrSafe("draggable", "false");
        t.attrSafe("data-syn", "image");
        anchor(t);
        lineSpan(t);
        t.attr("src", strs.get(n.src));
        t.attr("alt", n.alt ? strs.get(n.alt) : std::string_view{});
        pos3(t).px("height", n.heightPx);
        t.open();
        out += "\n";
      } else {
        Tag t(out, "div");
        t.attrSafe("class", "tsr-imgph");
        t.attrSafe("data-syn", "image");
        anchor(t);
        lineSpan(t);
        pos3(t).px("height", n.heightPx);
        t.open();
        anchor2();
        if (n.alt) escapeHtml(out, strs.get(n.alt));
        out += "</div>\n";
      }
      return;
    }
    case FragKind::Graphic: {  // declarative vector graphic + native inline label overlay
      {
        Tag t(out, "div");
        t.attrSafe("class", "tsr-graphic");
        t.attrSafe("data-syn", "graphic");
        anchor(t);
        lineSpan(t);
        pos3(t).px("height", n.heightPx);
        t.open();
      }
      anchor2();
      if (n.graphicIdx < blk.graphics.size()) {
        const DLGraphic& dg = blk.graphics[n.graphicIdx];
        if (dg.spec) {
          const std::string pfx =
              AnchorNamer::current().prefix + "g" + std::to_string(blk.pid) + "-" + std::to_string(dg.unitIdx);
          writeGraphicSvg(out, *dg.spec, &dg.resolved, pfx, dg.alt ? strs.get(dg.alt) : std::string_view{});
          if (!dg.labels.empty()) {
            {
              Tag ov(out, "div");
              ov.attrSafe("class", "tsr-glabels");
              ov.px("width", dg.logicalW).px("height", dg.logicalH);
              if (std::fabs(dg.scale - 1.0) > 1e-4) {
                char sbuf[48];
                std::snprintf(sbuf, sizeof sbuf, "scale(%.6f)", dg.scale);
                ov.decl("transform", sbuf);
              }
              ov.open();
            }
            for (const DLGraphicLabel& gl : dg.labels) {
              if (gl.lines.empty()) continue;
              {
                Tag lt(out, "div");
                lt.attrSafe("class", "tsr-glabel");
                if (gl.matrix.isPureTranslation()) {
                  lt.px("left", gl.matrix.e).px("top", gl.matrix.f);
                } else {
                  char mbuf[160];
                  std::snprintf(mbuf, sizeof mbuf, "matrix(%.6f,%.6f,%.6f,%.6f,%.4f,%.4f)", gl.matrix.a, gl.matrix.b,
                                gl.matrix.c, gl.matrix.d, gl.matrix.e, gl.matrix.f);
                  lt.decl("left", "0").decl("top", "0").decl("transform", mbuf);
                }
                if (!gl.color.empty()) lt.declEsc("color", gl.color);
                lt.open();
              }
              for (const DLNode& ln : gl.lines)
                writeNode(out, blk, ln, 0, srcBase, styles, strs, basePx, css);
              out += "</div>";
            }
            out += "</div>";
          }
        }
      }
      out += "</div>\n";
      return;
    }
    case FragKind::Line:
    case FragKind::CodeRow:
      break;
  }
  const bool code = n.kind == FragKind::CodeRow;
  {
    std::string rowCls = code ? (n.hl ? "tsr-line tsr-row tsr-hlline" : "tsr-line tsr-row") : "tsr-line";
    if (code && css) css->internCodeRow(styles.get(n.rowStyle), basePx, n.features, rowCls);
    Tag t(out, "div");
    // (plan P3-19) a code row: its strut is the code face (tsr-row), so its
    // centring line-height centres the code's own extents
    t.attrSafe("class", rowCls);
    anchor(t);
    lineSpan(t);
    if (n.join) t.attrSafe("data-join", n.join);
    if (n.ragged) t.attrSafe("data-ragged", "1");  // (code rows are ragged by nature)
    if (n.track) t.attrSafe("data-track", n.track);
    if (n.overfull) t.attrSafe("data-overfull", "1");  // deliberate overflow (audit)
    pos3(t);
    if (code) {
      if (!css) {
        if (!n.features.empty()) t.declEsc("font-feature-settings", n.features);
        t.px("font-size", emPx(basePx, styles.get(n.rowStyle)));
      }
      if (n.lineHeightPx > 0) t.px("line-height", n.lineHeightPx);
      if (n.heightPx > 0) t.px("height", n.heightPx);
    }
    if (!code && n.wordSpacingPx != 0) t.px("word-spacing", n.wordSpacingPx);
    t.open();
  }
  anchor2();
  auto emitMarker = [&](StrRef mRef, StyleId mStyle, double gapPx) {
    const Styling& mst = styles.get(mStyle);
    RunClasses rc(mst, strs, "tsr-marker");
    if (css) css->internRun(mst, basePx, 0.0f, false, false, strs, rc.buf);
    Tag t(out, "span");
    t.attrSafe("class", rc.sv());
    t.attrSafe("data-syn", "marker");
    if (css) {
      if (mst.lang) t.attr("lang", strs.get(mst.lang));
      if (const char* dr = dirName(mst.dir)) t.attrSafe("dir", dr);
    } else {
      runCss(t, mst, basePx, strs);
    }
    if (gapPx > 0) t.px("margin-right", gapPx);
    t.open();
    escapeHtml(out, strs.get(mRef));
    out += "</span>";
  };
  if (n.marker) emitMarker(n.marker, n.markerStyle, 0.0);
  if (n.marker2) emitMarker(n.marker2, n.marker2Style, n.marker2GapPx);
  for (u32 ri = n.runBegin; ri < n.runEnd; ri++) {
    const DLRun& d = blk.runs[ri];
    switch (d.k) {
      case DLRun::K::Math: {  // one box, baseline via vertical-align; in its run's link
        if (d.link) {
          Tag t(out, "a");
          t.attrSafe("class", "tsr-r");
          t.attr("href", hrefOf(d.link, strs));
          t.open();
        }
        mathSpan(out, d.math, d.src, /*display=*/false, strs, d.span, 0, srcBase, d.mathLabel,
                 styles.get(d.face).color, 0, false, false, css, d.id, d.copy, d.synName, d.copyText, d.copyGroup);
        if (d.link) out += "</a>";
        continue;
      }
      case DLRun::K::Image: {  // on the baseline; a dashed placeholder when unsized
        if (d.link) {
          Tag lt(out, "a");
          lt.attrSafe("class", "tsr-r");
          lt.attr("href", hrefOf(d.link, strs));
          lt.open();
        }
        Tag t(out, d.src ? "img" : "span");
        t.attrSafe("class", d.src ? "tsr-iimg" : "tsr-iimg tsr-iimgph");
        if (d.id) t.id(strs.get(d.id));
        const std::string_view syn = d.synName ? strs.get(d.synName) : std::string_view("image");
        t.attr("data-syn", syn);
        if (d.copy == CopyMode::Replace) {
          t.attr("data-copy", strs.get(d.copyText));
          t.num("data-copy-group", d.copyGroup);
        }
        if (!d.span.empty()) t.num("data-s", d.span.start >= srcBase ? d.span.start - srcBase : 0u);
        if (d.src) {
          t.attrSafe("draggable", "false");
          t.attr("src", strs.get(d.src));
          t.attr("alt", d.alt ? strs.get(d.alt) : std::string_view{});
        }
        t.px("width", suToPx(d.w)).px("height", suToPx(d.h));
        t.open();
        if (!d.src) out += "</span>";
        if (d.link) out += "</a>";
        continue;
      }
      case DLRun::K::Raw: {  // handler-declared markup in a box of its size
        if (d.link) {
          Tag lt(out, "a");
          lt.attrSafe("class", "tsr-r");
          lt.attr("href", hrefOf(d.link, strs));
          lt.open();
        }
        Tag t(out, "span");
        t.attrSafe("class", "tsr-iraw");
        if (d.id) t.id(strs.get(d.id));
        const std::string_view syn = d.synName ? strs.get(d.synName) : std::string_view("raw");
        t.attr("data-syn", syn);
        if (d.copy == CopyMode::Replace) {
          t.attr("data-copy", strs.get(d.copyText));
          t.num("data-copy-group", d.copyGroup);
        }
        if (!d.span.empty()) t.num("data-s", d.span.start >= srcBase ? d.span.start - srcBase : 0u);
        t.px("width", suToPx(d.w)).px("height", suToPx(d.h));
        if (d.desc) t.px("vertical-align", -suToPx(d.desc));  // (plan P3-28) on its measured baseline
        t.open();
        out += strs.get(d.src);  // trusted passthrough, as the block form (§9)
        out += "</span>";
        if (d.link) out += "</a>";
        continue;
      }
      case DLRun::K::Spacer: {
        Tag t(out, "span");
        t.attrSafe("class", "tsr-sp");
        t.attrSafe("data-syn", d.syn);
        runWidth(t, d);
        t.px("width", d.widthPx);
        t.open();
        out += "</span>";
        continue;
      }
      case DLRun::K::CodeCont:
      case DLRun::K::CodeText: {
        const Styling& cst = styles.get(d.face);
        RunClasses rc(cst, strs);
        if (css) css->internRun(cst, basePx, 0.0f, false, false, strs, rc.buf);
        Tag t(out, "span");
        t.attrSafe("class", rc.sv());
        if (d.syn) t.attrSafe("data-syn", d.syn);
        if (css) {
          if (cst.lang) t.attr("lang", strs.get(cst.lang));
          if (const char* dr = dirName(cst.dir)) t.attrSafe("dir", dr);
        } else {
          runCss(t, cst, basePx, strs);
        }
        if (d.fit == DLRun::Fit::LetterSpacing) {
          // ONE style attribute: the letter-spacing joins the run's own
          // declarations (defect #21: a second style="" was dropped)
          t.attrSafe("data-snap", "1");
          t.px("letter-spacing", d.letterPx);
        }
        t.open();
        if (d.k == DLRun::K::CodeCont) out.append(d.n, ' ');
        else escapeHtml(out, d.seg);
        out += "</span>";
        continue;
      }
      case DLRun::K::Words:
      case DLRun::K::Chars:
      case DLRun::K::Glyph:
      case DLRun::K::Hyphen:
        break;
    }
    // a text run: style, link, inline anchor, source, its own spacing
    const Styling& sty = styles.get(d.face);
    const bool isLink = (bool)d.link;
    {
      RunClasses rc(sty, strs, nullptr, d.error ? "tsr-err" : d.cls);
      if (css) css->internRun(sty, basePx, d.lh, false, false, strs, rc.buf);
      Tag t(out, isLink ? "a" : "span");
      t.attrSafe("class", rc.sv());
      if (isLink) t.attr("href", hrefOf(d.link, strs));
      if (d.error) t.attr("title", strs.get(d.error));  // (plan P3-16, document-model §9.1)

      if (d.id) t.id(strs.get(d.id));
      // (plan P3-07, §9.3) what copy takes: an omitted or replaced run says
      // its kind (a hyphen glyph says "hyphen" below), a replaced one its
      // text, once per group; a content run its source
      if (d.copy != CopyMode::Text) {
        if (!d.syn) t.attr("data-syn", strs.get(d.synName));
        if (d.copy == CopyMode::Replace) {
          t.attr("data-copy", strs.get(d.copyText));
          t.num("data-copy-group", d.copyGroup);
        }
      } else if (d.dataS != ~0u) {
        t.num("data-s", d.dataS >= srcBase ? d.dataS - srcBase : 0u);
      }
      if (css) {
        if (sty.lang) t.attr("lang", strs.get(sty.lang));
        if (const char* dr = dirName(sty.dir)) t.attrSafe("dir", dr);
      } else {
        runCss(t, sty, basePx, strs);
        if (d.lh > 0) {  // (plan P3-19) a user family's content height
          char buf[32];
          const int n = std::snprintf(buf, sizeof buf, "%.4f", (double)d.lh);
          const size_t len = n > 0 ? std::min<size_t>((size_t)n, sizeof buf - 1) : 0;
          if (len) t.decl("line-height", std::string_view(buf, len));
        }
      }
      if (d.fit == DLRun::Fit::Pinned) {
        t.decl("display", "inline-block").decl("text-align", "center").px("width", d.widthPx);
      } else if (d.fit == DLRun::Fit::LetterSpacing) {
        t.px("letter-spacing", d.letterPx);
      }
      if (d.marginLeftPx != 0) t.px("margin-left", d.marginLeftPx);  // (plan P4-04) a squeezed blank
      if (d.marginRight) t.px("margin-right", d.marginRightPx);
      // (plan P4-04) a superscript's raise: the engine's px (the rules' superRaiseEm)
      if (sty.baseline == BASELINE_SUPER) t.px("top", -kSuperRaiseEm * emPx(basePx, sty));
      if (d.rigid) t.decl("word-spacing", "0");  // (plan P4-01) its spaces are its boxes'
      if (d.syn) t.attrSafe("data-syn", d.syn);
      runWidth(t, d);
      t.open();
    }
    if (d.k == DLRun::K::Hyphen) {
      escapeHtml(out, strs.get(d.text));  // (plan P4-06) the dictionary's hyphen
    } else if (d.k == DLRun::K::Glyph) {
      escapeHtml(out, strs.get(d.text));
    } else {
      const HList& h = *n.h;
      for (u32 k = d.i; k < d.j; k++) {
        const HItem& x = h.items[k];
        if (x.k == IK::Box) escapeHtml(out, strs.get(h.specs[x.aux].str));
        else if (x.k == IK::Glue && d.k == DLRun::K::Words) out += ' ';
      }
    }
    out += isLink ? "</a>" : "</span>";
  }
  out += "</div>\n";
}

// The root render contract (plan P1-04): the document root carries its
// language, base size and every font role resolved engine-side — the same
// families the faces measured — so measurement and paint never diverge and
// the HTML needs no host CSS for its fonts.
void writeRoot(std::string& out, const char* cls, const DLRoot& r) {
  Tag t(out, "div");
  t.attrSafe("class", cls);
  t.attr("lang", r.lang);
  if (!r.dir.empty()) t.attrSafe("dir", r.dir);
  if (r.tokens)
    for (const auto& [k, v] : *r.tokens) t.declEsc(k, v);
  t.declEsc("--tsr-font-body", r.fontBody);
  t.declEsc("--tsr-font-cjk", r.fontCjk);
  t.declEsc("--tsr-font-mono", r.fontMono);
  t.declEsc("--tsr-font-mono-cjk", r.fontMonoCjk);
  t.px("font-size", r.basePx);
  if (r.minHeightPx > 0) t.px("min-height", r.minHeightPx);
  t.open();
  out += "\n";
}

// the flowing block, with or without its positional attributes
void writeBlockOpen(std::string& out, const DLBlock& b, bool positional) {
  Tag t(out, "div");
  t.attrSafe("class", "tsr-para");
  if (!b.role.empty()) t.attr("data-role", b.role);  // (plan P3-23; D-R02) the theme's hook
  if (const char* dr = dirName(b.dir)) t.attrSafe("dir", dr);
  if (positional) {
    t.num("data-pid", b.pid);
    t.num("data-s0", b.srcBase);
  }
  t.decl("position", "relative").px("height", suToPx(b.h));
  if (positional && b.gapAfterPx >= 0) t.px("margin-bottom", b.gapAfterPx);
  if (b.scrollX) t.decl("overflow-x", "auto");  // (D-Y09) a table wider than the measure
  t.open();
  out += "\n";
}
void writeBlockInnerNodes(std::string& out, const DLBlock& b, const StyleTable& styles, const Interner& strs,
                          double basePx, PaintStyleSheet* css) {
  for (const DLNode& n : b.nodes) writeNode(out, b, n, 0, b.srcBase, styles, strs, basePx, css);
}
void writeBlockNodes(std::string& out, const DLBlock& b, const StyleTable& styles, const Interner& strs, double basePx,
                     PaintStyleSheet* css) {
  writeBlockInnerNodes(out, b, styles, strs, basePx, css);
  out += "</div>\n";
}
static void writeFlowBlock(std::string& out, const DLBlock& b, const StyleTable& styles, const Interner& strs,
                           double basePx, bool positional, PaintStyleSheet* css) {
  writeBlockOpen(out, b, positional);
  writeBlockNodes(out, b, styles, strs, basePx, css);
}
void writeBlock(std::string& out, const DLBlock& b, const StyleTable& styles, const Interner& strs, double basePx,
                PaintStyleSheet* css) {
  writeFlowBlock(out, b, styles, strs, basePx, true, css);
}
void writeBlockBody(std::string& out, const DLBlock& b, const StyleTable& styles, const Interner& strs, double basePx,
                    PaintStyleSheet* css) {
  writeFlowBlock(out, b, styles, strs, basePx, false, css);
}

void writeNodes(std::string& out, const DLBlock& b, u32 lo, u32 hi, Su yShift, const StyleTable& styles,
                const Interner& strs, double basePx, PaintStyleSheet* css, double overrideFrameHeightPx) {
  for (u32 i = lo; i < hi; i++)
    writeNode(out, b, b.nodes[i], yShift, 0, styles, strs, basePx, css, overrideFrameHeightPx);
}

}  // namespace tsr
