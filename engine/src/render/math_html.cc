#include "math_html.h"

#include "../math/font.h"
#include "html_writer.h"
#include "paint_css.h"

namespace tsr {

namespace {
// Positioned glyph runs inside one formula (math-design.md §8): flatten the
// MathBox tree to absolute (x, baseline) leaves. A glyph span pins its text
// baseline by explicit line-height == the font's hhea height: the baseline
// then sits exactly kAscender·px/upem below the span top.
void mathLeaves(std::string& out, const MathBox* b, const Interner& strs,
                Su x, Su base, PaintStyleSheet* css) {
  switch (b->kind) {
    case MathKind::Glyph: {
      const double px = (double)b->px;
      // text-font run (names/operators): the box carries the body font's
      // ascent/descent from the host measurer; the span's line box equals
      // the content area so the baseline lands exactly at `base` — its line
      // metrics, also when its extents are its reference ink (plan P5-01).
      // A math font's glyph is pinned by its hhea line box (the registry's)
      const bool text = b->font == kTextFont;
      const MathFont* mf = text ? nullptr : (b->fontPtr ? b->fontPtr : MathFontRegistry::get().byId(b->font));
      if (!text && !mf) mf = &embeddedMathFont();
      const bool ink = text && (b->lineAsc || b->lineDesc);
      const Su tA = ink ? b->lineAsc : b->asc, tD = ink ? b->lineDesc : b->desc;
      const double fA = text ? suToPx(tA) : (double)mf->hheaAsc * px / mf->upem;
      const double fH = text ? suToPx(tA + tD) : (double)(mf->hheaAsc + mf->hheaDesc) * px / mf->upem;
      std::string cls = text ? "tsr-mg tsr-mt" : "tsr-mg";
      if (css && mf && mf->id != 0) css->internFontFamily(mf->family, cls);
      Tag t(out, "span");
      t.attrSafe("class", cls);
      t.px("left", suToPx(x)).px("top", suToPx(base) - fA).px("font-size", px).px("line-height", fH);
      // (plan P5-01) a host's math font names its family (the contract's
      // .tsr-mg is the embedded one's); the registry vetted the name
      if (!css && mf && mf->id != 0) {
        std::string fam = "\"";
        fam += mf->family;
        fam += '"';
        t.declEsc("font-family", fam);
      }
      t.open();
      escapeHtml(out, strs.get(b->text));
      out += "</span>";
      return;
    }
    case MathKind::Rule: {
      Tag t(out, "span");
      t.attrSafe("class", "tsr-mr");
      t.px("left", suToPx(x)).px("top", suToPx(base - b->asc));
      t.px("width", suToPx(b->w)).px("height", suToPx(b->asc + b->desc));
      t.open();
      out += "</span>";
      return;
    }
    case MathKind::Spacer:
      return;
    case MathKind::HBox:
      for (const MathKid& k : b->kids)
        mathLeaves(out, k.box, strs, x + k.dx, base - k.dy, css);
      return;
  }
}

}  // namespace

// One formula as an inline box (§8): width/height from the box, the baseline
// pinned with vertical-align (inline) or an explicit top offset (display).
// (plan P3-26) the copy contract as any replaced run's: data-syn="math", its
// source as data-copy, every part of one formula in one data-copy-group
// (its source start relative to srcBase, high bit set — never a replaced
// node's small number), so copy takes the source once whichever parts the
// selection holds. (plan P3-27, D-R04) its accessible name: role=math,
// the source as aria-label.
static u32 copyGroupHash(std::string_view s) {
  u32 h = 2166136261u;
  for (unsigned char c : s) h = (h ^ c) * 16777619u;
  return 0x80000000u | (h ? h : 1u);
}

static void formulaAttrs(Tag& t, std::string_view srcAsWritten, const Interner& strs, const MathSpanOpts& o) {
  const std::string_view syn = o.synName ? strs.get(o.synName) : std::string_view("math");
  t.attr("data-syn", syn);
  if (o.copy == CopyMode::Replace) {
    t.attr("data-copy", strs.get(o.copyText));
    if (o.copyGroup) t.num("data-copy-group", o.copyGroup);
  } else if (o.copy == CopyMode::Text) {
    std::string src = o.display ? "$ " : "$";
    src += srcAsWritten;
    src += o.display ? " $" : "$";
    t.attr("data-copy", src);
    u32 group = 0;
    if (!o.span.empty()) {
      const u32 rel = o.span.start >= o.srcBase ? o.span.start - o.srcBase : 0;
      group = 0x80000000u | rel;
    } else if (o.hasGroup || o.group) {
      const u32 rel = o.group >= o.srcBase ? o.group - o.srcBase : 0;
      group = 0x80000000u | rel;
    } else {
      group = copyGroupHash(srcAsWritten);
    }
    t.num("data-copy-group", group);
  }
  if (o.id) t.id(strs.get(o.id));
  if (o.label) {
    t.attrSafe("role", "math");
    t.attr("aria-label", srcAsWritten);
  }
  if (o.hidden) t.attrSafe("aria-hidden", "true");
  if (!o.span.empty()) {
    const u32 s = o.span.start >= o.srcBase ? o.span.start - o.srcBase : 0;
    const u32 e = o.span.end >= o.srcBase ? o.span.end - o.srcBase : s;
    t.num("data-s", s);
    t.num("data-e", e);
  }
}

void writeMathRows(std::string& out, const std::vector<const MathBox*>& rows, std::string_view srcAsWritten,
                   const Interner& strs, const MathSpanOpts& o) {
  Tag t(out, "span");
  t.attrSafe("class", "tsr-math tsr-mathrows");
  formulaAttrs(t, srcAsWritten, strs, o);
  t.open();
  MathSpanOpts row = o;
  row.bare = true;
  for (size_t i = 0; i < rows.size(); i++) {
    if (i) out += "<br>";
    writeMathSpan(out, rows[i], srcAsWritten, strs, row);
  }
  out += "</span>";
}

void writeMathSpan(std::string& out, const MathBox* mb, std::string_view srcAsWritten, const Interner& strs,
                   const MathSpanOpts& o) {
  std::string cls = "tsr-math";
  if (o.color && o.css) o.css->internColor(strs.get(o.color), cls);
  Tag t(out, "span");
  t.attrSafe("class", cls);
  if (!o.bare) formulaAttrs(t, srcAsWritten, strs, o);
  const Su mw = mb ? mb->w : 0;
  const Su mh = mb ? mb->asc + mb->desc : 0;
  t.px("width", suToPx(mw)).px("height", suToPx(mh));
  if (o.placed) t.decl("position", "absolute").decl("left", "0").px("top", o.displayTop);
  else t.px("vertical-align", -suToPx(mb ? mb->desc : 0));
  if (o.color && !o.css) t.declEsc("color", strs.get(o.color));  // the formula's paint style (plan P1-25)
  t.open();
  if (mb) mathLeaves(out, mb, strs, 0, mb->asc, o.css);
  out += "</span>";
}

}  // namespace tsr
