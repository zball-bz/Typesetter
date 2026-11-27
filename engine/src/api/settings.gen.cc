// GENERATED from engine/schema/schema.json by tools/gen-schema.mjs — do not edit.
#include "settings.gen.h"

#include <algorithm>
#include <cmath>
#include <cstdio>

#include "../ops/domains.gen.h"
#include "../support/json.h"
#include "config.h"

namespace tsr {

// the stages' views of a Config (settings_views.gen.h)
IngestSettings::IngestSettings(const Config& c)
    : paraIndentEm(c.paraIndentEm),
      listIndentEm(c.listIndentEm),
      quoteIndentEm(c.quoteIndentEm),
      codeScale(c.codeScale),
      verbatimContIndent(c.verbatimContIndent),
      sidebarFrac(c.sidebarFrac),
      verbatimSnapKerning(c.verbatimSnapKerning),
      codeFontFeatures(c.codeFontFeatures),
      codeFontFeaturesByLang(c.codeFontFeaturesByLang),
      semElements(c.semElements),
      semCounters(c.semCounters),
      semCollectors(c.semCollectors),
      semHtml(c.semHtml),
      semSystems(c.semSystems),
      allowRawHtml(c.allowRawHtml),
      styleRules(c.styleRules) {}
ResolveSettings::ResolveSettings(const Config& c)
    : lang(c.lang),
      autoNotes(c.autoNotes),
      mathFonts(c.mathFonts),
      supHeading(c.supHeading),
      supTable(c.supTable),
      supFigure(c.supFigure),
      supEquation(c.supEquation),
      capSep(c.capSep),
      projectDoc(c.projectDoc),
      projectStarts(c.projectStarts) {}
BoxTreeSettings::BoxTreeSettings(const Config& c)
    : lang(c.lang),
      baseSizePx(c.baseSizePx) {}
EmitSettings::EmitSettings(const Config& c)
    : epsilonPerWordSu(c.epsilonPerWordSu),
      lang(c.lang),
      baseSizePx(c.baseSizePx),
      lineHeight(c.lineHeight),
      cjkJustifyK(c.cjkJustifyK),
      punctCompress(c.punctCompress),
      hyphenPenalty(c.hyphenPenalty),
      exHyphenPenalty(c.exHyphenPenalty),
      urlBreakPenalty(c.urlBreakPenalty),
      urlBreakMinLen(c.urlBreakMinLen),
      mathReferenceInk(c.mathReferenceInk),
      mathBreakAfter(c.mathBreakAfter),
      mathBreakBefore(c.mathBreakBefore) {}
MeasureSettings::MeasureSettings(const Config& c)
    : dppx(c.dppx),
      loadedFaces(c.loadedFaces),
      epsilonPerWordSu(c.epsilonPerWordSu),
      lang(c.lang),
      baseSizePx(c.baseSizePx),
      bodyFont(c.bodyFont),
      cjkFont(c.cjkFont),
      monoFont(c.monoFont),
      monoCjkFont(c.monoCjkFont),
      pageHeader(c.pageHeader),
      pageFooter(c.pageFooter) {}
LayoutSettings::LayoutSettings(const Config& c)
    : widthPx(c.widthPx),
      baseSizePx(c.baseSizePx),
      lineHeight(c.lineHeight),
      paraSpacingEm(c.paraSpacingEm),
      codeScale(c.codeScale),
      verbatimBreakAfter(c.verbatimBreakAfter),
      verbatimCommentAware(c.verbatimCommentAware),
      verbatimMinCols(c.verbatimMinCols),
      verbatimSnapTolerance(c.verbatimSnapTolerance),
      verbatimSnapMaxQ(c.verbatimSnapMaxQ),
      minWrapWidthEm(c.minWrapWidthEm),
      tableCellPadEm(c.tableCellPadEm),
      tableRowPadEm(c.tableRowPadEm),
      cost(c.cost) {}
PaginateSettings::PaginateSettings(const Config& c)
    : pageHeightPx(c.pageHeightPx),
      pageWidthPx(c.pageWidthPx),
      pageMarginPx(c.pageMarginPx),
      pageMargins(c.pageMargins),
      pageSize(c.pageSize),
      pageHeader(c.pageHeader),
      pageFooter(c.pageFooter) {}
PaintSettings::PaintSettings(const Config& c)
    : widthPx(c.widthPx),
      lang(c.lang),
      baseSizePx(c.baseSizePx),
      lineHeight(c.lineHeight),
      paraSpacingEm(c.paraSpacingEm),
      bodyFont(c.bodyFont),
      cjkFont(c.cjkFont),
      monoFont(c.monoFont),
      monoCjkFont(c.monoCjkFont),
      projectUrls(c.projectUrls),
      idPrefix(c.idPrefix),
      runWidths(c.runWidths),
      renderMath(c.renderMath),
      renderProfile(c.renderProfile),
      a11yMathLabel(c.a11yMathLabel),
      a11yTextLayer(c.a11yTextLayer) {}

namespace {

struct Row {
  const char* path;
  u32 affects;  // stageBit set
  bool group;   // the value is an object (map rows)
  bool hostOnly;
};
const Row kRows[] = {
    {"host.width", stageBit(Stage::Layout) | stageBit(Stage::Paint), false, true},
    {"host.dppx", stageBit(Stage::Measure), false, true},
    {"host.loadedFaces", stageBit(Stage::Measure), false, true},
    {"host.epsilonSu", stageBit(Stage::Emit) | stageBit(Stage::Measure), false, true},
    {"doc.lang", stageBit(Stage::Resolve) | stageBit(Stage::BoxTree) | stageBit(Stage::Emit) | stageBit(Stage::Measure) | stageBit(Stage::Paint), false, false},
    {"doc.baseSize", stageBit(Stage::BoxTree) | stageBit(Stage::Emit) | stageBit(Stage::Measure) | stageBit(Stage::Layout) | stageBit(Stage::Paint), false, false},
    {"doc.leading", stageBit(Stage::Emit) | stageBit(Stage::Layout) | stageBit(Stage::Paint), false, false},
    {"doc.parGap", stageBit(Stage::Layout) | stageBit(Stage::Paint), false, false},
    {"doc.cjkJustify", stageBit(Stage::Emit), false, false},
    {"doc.autoNotes", stageBit(Stage::Resolve), false, false},
    {"fonts.body", stageBit(Stage::Measure) | stageBit(Stage::Paint), false, false},
    {"fonts.cjk", stageBit(Stage::Measure) | stageBit(Stage::Paint), false, false},
    {"fonts.mono", stageBit(Stage::Measure) | stageBit(Stage::Paint), false, false},
    {"fonts.monoCjk", stageBit(Stage::Measure) | stageBit(Stage::Paint), false, false},
    {"par.indent", stageBit(Stage::Ingest), false, false},
    {"list.indent", stageBit(Stage::Ingest), false, false},
    {"quote.indent", stageBit(Stage::Ingest), false, false},
    {"cjk.punctCompress", stageBit(Stage::Emit), false, false},
    {"break.hyphenPenalty", stageBit(Stage::Emit), false, false},
    {"break.exHyphenPenalty", stageBit(Stage::Emit), false, false},
    {"break.urlPenalty", stageBit(Stage::Emit), false, false},
    {"break.urlMinLen", stageBit(Stage::Emit), false, false},
    {"math.fonts", stageBit(Stage::Resolve), true, false},
    {"math.referenceInk", stageBit(Stage::Emit), false, false},
    {"math.breakAfter", stageBit(Stage::Emit), false, false},
    {"math.breakBefore", stageBit(Stage::Emit), false, false},
    {"cost.exponent", stageBit(Stage::Layout), false, false},
    {"cost.shrinkThreshold", stageBit(Stage::Layout), false, false},
    {"cost.shrinkCoeff", stageBit(Stage::Layout), false, false},
    {"cost.cap", stageBit(Stage::Layout), false, false},
    {"code.scale", stageBit(Stage::Ingest) | stageBit(Stage::Layout), false, false},
    {"code.contIndent", stageBit(Stage::Ingest), false, false},
    {"code.sidecarFrac", stageBit(Stage::Ingest), false, false},
    {"code.snapKerning", stageBit(Stage::Ingest), false, false},
    {"code.breakAfter", stageBit(Stage::Layout), false, false},
    {"code.commentAware", stageBit(Stage::Layout), false, false},
    {"code.minCols", stageBit(Stage::Layout), false, false},
    {"code.snapTolerance", stageBit(Stage::Layout), false, false},
    {"code.snapMaxQ", stageBit(Stage::Layout), false, false},
    {"code.fontFeatures", stageBit(Stage::Ingest), false, false},
    {"code.fontFeaturesByLang", stageBit(Stage::Ingest), true, false},
    {"layout.minWrapWidth", stageBit(Stage::Layout), false, false},
    {"table.cellPad", stageBit(Stage::Layout), false, false},
    {"table.rowPad", stageBit(Stage::Layout), false, false},
    {"terms.heading", stageBit(Stage::Resolve), false, false},
    {"terms.table", stageBit(Stage::Resolve), false, false},
    {"terms.figure", stageBit(Stage::Resolve), false, false},
    {"terms.equation", stageBit(Stage::Resolve), false, false},
    {"terms.captionSep", stageBit(Stage::Resolve), false, false},
    {"page.height", stageBit(Stage::Paginate), false, false},
    {"page.width", stageBit(Stage::Paginate), false, false},
    {"page.margin", stageBit(Stage::Paginate), false, false},
    {"page.margins", stageBit(Stage::Paginate), true, false},
    {"page.size", stageBit(Stage::Paginate), false, false},
    {"page.header", stageBit(Stage::Measure) | stageBit(Stage::Paginate), true, false},
    {"page.footer", stageBit(Stage::Measure) | stageBit(Stage::Paginate), true, false},
    {"semantics.elements", stageBit(Stage::Ingest), true, false},
    {"semantics.counters", stageBit(Stage::Ingest), true, false},
    {"semantics.collectors", stageBit(Stage::Ingest), true, false},
    {"semantics.html", stageBit(Stage::Ingest), true, false},
    {"semantics.systems", stageBit(Stage::Ingest), true, false},
    {"project.doc", stageBit(Stage::Resolve), false, true},
    {"project.starts", stageBit(Stage::Resolve), true, true},
    {"project.urls", stageBit(Stage::Paint), true, true},
    {"render.idPrefix", stageBit(Stage::Paint), false, true},
    {"source.frontMatter", stageBit(Stage::Compile), false, true},
    {"render.runWidths", stageBit(Stage::Paint), false, false},
    {"render.math", stageBit(Stage::Paint), false, false},
    {"render.profile", stageBit(Stage::Paint), false, false},
    {"a11y.mathLabel", stageBit(Stage::Paint), false, true},
    {"a11y.textLayer", stageBit(Stage::Paint), false, true},
    {"exec.trust", stageBit(Stage::Compile), false, true},
    {"render.allowRawHtml", stageBit(Stage::Ingest), false, true},
    {"style.rules", stageBit(Stage::Ingest), true, false},
};
constexpr u32 kRowCount = sizeof kRows / sizeof kRows[0];

bool type(std::string& why, const char* want) {
  why = std::string("expected ") + want;
  return false;
}
bool num(const JsonValue& v, double lo, double hi, bool integral, double& x, std::string& why) {
  if (v.t != JsonValue::T::Num || !std::isfinite(v.num)) return type(why, integral ? "an integer" : "a number");
  if (integral && v.num != std::floor(v.num)) return type(why, "an integer");
  if (v.num < lo || v.num > hi) {
    char b[96];
    std::snprintf(b, sizeof b, "a value in [%g, %g]", lo, hi);
    why = std::string("expected ") + b;
    return false;
  }
  x = v.num;
  return true;
}
int member(const JsonValue& v, const char* const* ms, int n, std::string& why) {
  if (v.t == JsonValue::T::Str)
    for (int k = 0; k < n; k++)
      if (v.str == ms[k]) return k;
  why = "expected one of";
  for (int k = 0; k < n; k++) why += std::string(k ? "|" : " ") + ms[k];
  return -1;
}

bool applyRow(Config& c, u32 row, const JsonValue& v, std::string& why) {
  switch (row) {
    case 0: {  // host.width
      double x;
      if (!num(v, 1, 100000, false, x, why)) return false;
      c.widthPx = x;
      return true;
    }
    case 1: {  // host.dppx
      double x;
      if (!num(v, 0.25, 16, false, x, why)) return false;
      c.dppx = x;
      return true;
    }
    case 2: {  // host.loadedFaces
      if (v.t != JsonValue::T::Str || v.str.size() > 4096) return type(why, "a string");
      c.loadedFaces = v.str;
      return true;
    }
    case 3: {  // host.epsilonSu
      double x;
      if (!num(v, 0, 64, false, x, why)) return false;
      c.epsilonPerWordSu = x;
      return true;
    }
    case 4: {  // doc.lang
      if (v.t != JsonValue::T::Str || (!matchDomain(TextDomain::Lang, v.str))) return type(why, "lang");
      c.lang = v.str;
      return true;
    }
    case 5: {  // doc.baseSize
      double x;
      if (!num(v, 4, 96, false, x, why)) return false;
      c.baseSizePx = x;
      return true;
    }
    case 6: {  // doc.leading
      double x;
      if (!num(v, 0.5, 4, false, x, why)) return false;
      c.lineHeight = x;
      return true;
    }
    case 7: {  // doc.parGap
      double x;
      if (!num(v, 0, 10, false, x, why)) return false;
      c.paraSpacingEm = x;
      return true;
    }
    case 8: {  // doc.cjkJustify
      double x;
      if (!num(v, 0, 4, false, x, why)) return false;
      c.cjkJustifyK = x;
      return true;
    }
    case 9: {  // doc.autoNotes
      if (v.t != JsonValue::T::Bool) return type(why, "true or false");
      c.autoNotes = v.b;
      return true;
    }
    case 10: {  // fonts.body
      if (v.t != JsonValue::T::Str || (!matchDomain(TextDomain::Font, v.str))) return type(why, "font");
      c.bodyFont = v.str;
      return true;
    }
    case 11: {  // fonts.cjk
      if (v.t != JsonValue::T::Str || (!matchDomain(TextDomain::Font, v.str))) return type(why, "font");
      c.cjkFont = v.str;
      return true;
    }
    case 12: {  // fonts.mono
      if (v.t != JsonValue::T::Str || (!matchDomain(TextDomain::Font, v.str))) return type(why, "font");
      c.monoFont = v.str;
      return true;
    }
    case 13: {  // fonts.monoCjk
      if (v.t != JsonValue::T::Str || (!v.str.empty() && !matchDomain(TextDomain::Font, v.str))) return type(why, "font or empty");
      c.monoCjkFont = v.str;
      return true;
    }
    case 14: {  // par.indent
      double x;
      if (!num(v, 0, 20, false, x, why)) return false;
      c.paraIndentEm = x;
      return true;
    }
    case 15: {  // list.indent
      double x;
      if (!num(v, 0, 20, false, x, why)) return false;
      c.listIndentEm = x;
      return true;
    }
    case 16: {  // quote.indent
      double x;
      if (!num(v, 0, 20, false, x, why)) return false;
      c.quoteIndentEm = x;
      return true;
    }
    case 17: {  // cjk.punctCompress
      static const char* const kM[] = {"full", "book", "none"};
      int m = member(v, kM, 3, why);
      if (m < 0) return false;
      c.punctCompress = (PunctCompress)m;
      return true;
    }
    case 18: {  // break.hyphenPenalty
      double x;
      if (!num(v, 0, 1e18, false, x, why)) return false;
      c.hyphenPenalty = x;
      return true;
    }
    case 19: {  // break.exHyphenPenalty
      double x;
      if (!num(v, 0, 1e18, false, x, why)) return false;
      c.exHyphenPenalty = x;
      return true;
    }
    case 20: {  // break.urlPenalty
      double x;
      if (!num(v, 0, 1e18, false, x, why)) return false;
      c.urlBreakPenalty = x;
      return true;
    }
    case 21: {  // break.urlMinLen
      double x;
      if (!num(v, 1, 100000, true, x, why)) return false;
      c.urlBreakMinLen = (u32)x;
      return true;
    }
    case 22: {  // math.fonts
      if (v.t != JsonValue::T::Arr) return type(why, "an array");
      c.mathFonts.clear();
      if (!v.arr.empty()) jsonDump(c.mathFonts, v);
      return true;
    }
    case 23: {  // math.referenceInk
      if (v.t != JsonValue::T::Bool) return type(why, "true or false");
      c.mathReferenceInk = v.b;
      return true;
    }
    case 24: {  // math.breakAfter
      if (v.t != JsonValue::T::Obj) return type(why, "an object of atom classes");
      static const char* const kC[] = {"ord", "op", "bin", "rel", "open", "close", "punct", "inner"};
      ClassMap cm;
      cm.fill(-1);
      for (size_t mi = 0; mi < v.keys.size(); mi++) {
        int c = -1;
        for (int k = 0; k < 8; k++)
          if (v.keys[mi] == kC[k]) c = k;
        if (c < 0) return type(why, "keys ord, op, bin, rel, open, close, punct, inner");
        double x;
        if (!num(v.vals[mi], 0, 1e18, false, x, why)) return false;
        cm[(size_t)c] = x;
      }
      c.mathBreakAfter = cm;
      return true;
    }
    case 25: {  // math.breakBefore
      if (v.t != JsonValue::T::Obj) return type(why, "an object of atom classes");
      static const char* const kC[] = {"ord", "op", "bin", "rel", "open", "close", "punct", "inner"};
      ClassMap cm;
      cm.fill(-1);
      for (size_t mi = 0; mi < v.keys.size(); mi++) {
        int c = -1;
        for (int k = 0; k < 8; k++)
          if (v.keys[mi] == kC[k]) c = k;
        if (c < 0) return type(why, "keys ord, op, bin, rel, open, close, punct, inner");
        double x;
        if (!num(v.vals[mi], 0, 1e18, false, x, why)) return false;
        cm[(size_t)c] = x;
      }
      c.mathBreakBefore = cm;
      return true;
    }
    case 26: {  // cost.exponent
      double x;
      if (!num(v, 1, 4, true, x, why)) return false;
      c.cost.exponent = (u8)x;
      return true;
    }
    case 27: {  // cost.shrinkThreshold
      double x;
      if (!num(v, 0, 1, false, x, why)) return false;
      c.cost.shrinkThreshold = x;
      return true;
    }
    case 28: {  // cost.shrinkCoeff
      double x;
      if (!num(v, 0, 100, false, x, why)) return false;
      c.cost.shrinkCoeff = x;
      return true;
    }
    case 29: {  // cost.cap
      double x;
      if (!num(v, 1, 1e12, false, x, why)) return false;
      c.cost.cap = x;
      return true;
    }
    case 30: {  // code.scale
      double x;
      if (!num(v, 0.1, 4, false, x, why)) return false;
      c.codeScale = x;
      return true;
    }
    case 31: {  // code.contIndent
      double x;
      if (!num(v, 0, 40, true, x, why)) return false;
      c.verbatimContIndent = (int)x;
      return true;
    }
    case 32: {  // code.sidecarFrac
      double x;
      if (!num(v, 0.1, 0.9, false, x, why)) return false;
      c.sidebarFrac = x;
      return true;
    }
    case 33: {  // code.snapKerning
      if (v.t != JsonValue::T::Bool) return type(why, "true or false");
      c.verbatimSnapKerning = v.b;
      return true;
    }
    case 34: {  // code.breakAfter
      if (v.t != JsonValue::T::Str || v.str.size() > 4096) return type(why, "a string");
      c.verbatimBreakAfter = v.str;
      return true;
    }
    case 35: {  // code.commentAware
      if (v.t != JsonValue::T::Bool) return type(why, "true or false");
      c.verbatimCommentAware = v.b;
      return true;
    }
    case 36: {  // code.minCols
      double x;
      if (!num(v, 1, 1000, true, x, why)) return false;
      c.verbatimMinCols = (int)x;
      return true;
    }
    case 37: {  // code.snapTolerance
      double x;
      if (!num(v, 0, 1, false, x, why)) return false;
      c.verbatimSnapTolerance = x;
      return true;
    }
    case 38: {  // code.snapMaxQ
      double x;
      if (!num(v, 1, 64, true, x, why)) return false;
      c.verbatimSnapMaxQ = (int)x;
      return true;
    }
    case 39: {  // code.fontFeatures
      if (v.t != JsonValue::T::Str || (!matchDomain(TextDomain::Features, v.str))) return type(why, "features");
      c.codeFontFeatures = v.str;
      return true;
    }
    case 40: {  // code.fontFeaturesByLang
      if (v.t != JsonValue::T::Obj) return type(why, "an object of strings");
      std::map<std::string, std::string> mm;
      for (size_t mi = 0; mi < v.keys.size(); mi++) {
        const JsonValue& mv = v.vals[mi];
        if (mv.t != JsonValue::T::Str || !matchDomain(TextDomain::Features, mv.str)) return type(why, "features values");
        mm[v.keys[mi]] = mv.str;
      }
      c.codeFontFeaturesByLang = std::move(mm);
      return true;
    }
    case 41: {  // layout.minWrapWidth
      double x;
      if (!num(v, 0, 100, false, x, why)) return false;
      c.minWrapWidthEm = x;
      return true;
    }
    case 42: {  // table.cellPad
      double x;
      if (!num(v, 0, 10, false, x, why)) return false;
      c.tableCellPadEm = x;
      return true;
    }
    case 43: {  // table.rowPad
      double x;
      if (!num(v, 0, 10, false, x, why)) return false;
      c.tableRowPadEm = x;
      return true;
    }
    case 44: {  // terms.heading
      if (v.t != JsonValue::T::Str || v.str.size() > 4096) return type(why, "a string");
      c.supHeading = v.str;
      return true;
    }
    case 45: {  // terms.table
      if (v.t != JsonValue::T::Str || v.str.size() > 4096) return type(why, "a string");
      c.supTable = v.str;
      return true;
    }
    case 46: {  // terms.figure
      if (v.t != JsonValue::T::Str || v.str.size() > 4096) return type(why, "a string");
      c.supFigure = v.str;
      return true;
    }
    case 47: {  // terms.equation
      if (v.t != JsonValue::T::Str || v.str.size() > 4096) return type(why, "a string");
      c.supEquation = v.str;
      return true;
    }
    case 48: {  // terms.captionSep
      if (v.t != JsonValue::T::Str || v.str.size() > 4096) return type(why, "a string");
      c.capSep = v.str;
      return true;
    }
    case 49: {  // page.height
      double x;
      if (!num(v, 16, 100000, false, x, why)) return false;
      c.pageHeightPx = x;
      return true;
    }
    case 50: {  // page.width
      double x;
      if (!num(v, 16, 100000, false, x, why)) return false;
      c.pageWidthPx = x;
      return true;
    }
    case 51: {  // page.margin
      double x;
      if (!num(v, 0, 10000, false, x, why)) return false;
      c.pageMarginPx = x;
      return true;
    }
    case 52: {  // page.margins
      if (v.t != JsonValue::T::Obj) return type(why, "an object");
      c.pageMargins.clear();
      if (!v.keys.empty()) jsonDump(c.pageMargins, v);
      return true;
    }
    case 53: {  // page.size
      if (v.t != JsonValue::T::Str || v.str.size() > 4096) return type(why, "a string");
      c.pageSize = v.str;
      return true;
    }
    case 54: {  // page.header
      if (v.t != JsonValue::T::Obj) return type(why, "an object");
      c.pageHeader.clear();
      if (!v.keys.empty()) jsonDump(c.pageHeader, v);
      return true;
    }
    case 55: {  // page.footer
      if (v.t != JsonValue::T::Obj) return type(why, "an object");
      c.pageFooter.clear();
      if (!v.keys.empty()) jsonDump(c.pageFooter, v);
      return true;
    }
    case 56: {  // semantics.elements
      if (v.t != JsonValue::T::Obj) return type(why, "an object");
      c.semElements.clear();
      if (!v.keys.empty()) jsonDump(c.semElements, v);
      return true;
    }
    case 57: {  // semantics.counters
      if (v.t != JsonValue::T::Obj) return type(why, "an object");
      c.semCounters.clear();
      if (!v.keys.empty()) jsonDump(c.semCounters, v);
      return true;
    }
    case 58: {  // semantics.collectors
      if (v.t != JsonValue::T::Obj) return type(why, "an object");
      c.semCollectors.clear();
      if (!v.keys.empty()) jsonDump(c.semCollectors, v);
      return true;
    }
    case 59: {  // semantics.html
      if (v.t != JsonValue::T::Obj) return type(why, "an object");
      c.semHtml.clear();
      if (!v.keys.empty()) jsonDump(c.semHtml, v);
      return true;
    }
    case 60: {  // semantics.systems
      if (v.t != JsonValue::T::Obj) return type(why, "an object");
      c.semSystems.clear();
      if (!v.keys.empty()) jsonDump(c.semSystems, v);
      return true;
    }
    case 61: {  // project.doc
      if (v.t != JsonValue::T::Str || v.str.size() > 4096) return type(why, "a string");
      c.projectDoc = v.str;
      return true;
    }
    case 62: {  // project.starts
      if (v.t != JsonValue::T::Obj) return type(why, "an object");
      c.projectStarts.clear();
      if (!v.keys.empty()) jsonDump(c.projectStarts, v);
      return true;
    }
    case 63: {  // project.urls
      if (v.t != JsonValue::T::Obj) return type(why, "an object");
      c.projectUrls.clear();
      if (!v.keys.empty()) jsonDump(c.projectUrls, v);
      return true;
    }
    case 64: {  // render.idPrefix
      if (v.t != JsonValue::T::Str || (!matchDomain(TextDomain::Ident, v.str))) return type(why, "ident");
      c.idPrefix = v.str;
      return true;
    }
    case 65: {  // source.frontMatter
      if (v.t != JsonValue::T::Bool) return type(why, "true or false");
      c.frontMatter = v.b;
      return true;
    }
    case 66: {  // render.runWidths
      if (v.t != JsonValue::T::Bool) return type(why, "true or false");
      c.runWidths = v.b;
      return true;
    }
    case 67: {  // render.math
      static const char* const kM[] = {"boxes", "source"};
      int m = member(v, kM, 2, why);
      if (m < 0) return false;
      c.renderMath = (u8)m;
      return true;
    }
    case 68: {  // render.profile
      static const char* const kM[] = {"page", "feed"};
      int m = member(v, kM, 2, why);
      if (m < 0) return false;
      c.renderProfile = (u8)m;
      return true;
    }
    case 69: {  // a11y.mathLabel
      if (v.t != JsonValue::T::Bool) return type(why, "true or false");
      c.a11yMathLabel = v.b;
      return true;
    }
    case 70: {  // a11y.textLayer
      if (v.t != JsonValue::T::Bool) return type(why, "true or false");
      c.a11yTextLayer = v.b;
      return true;
    }
    case 71: {  // exec.trust
      static const char* const kM[] = {"trusted", "safe"};
      int m = member(v, kM, 2, why);
      if (m < 0) return false;
      c.trust = (u8)m;
      return true;
    }
    case 72: {  // render.allowRawHtml
      if (v.t != JsonValue::T::Bool) return type(why, "true or false");
      c.allowRawHtml = v.b;
      return true;
    }
    case 73: {  // style.rules
      if (v.t != JsonValue::T::Arr) return type(why, "an array");
      c.styleRules.clear();
      if (!v.arr.empty()) jsonDump(c.styleRules, v);
      return true;
    }
    default:
      return false;
  }
}

int rowOf(std::string_view path) {
  for (u32 k = 0; k < kRowCount; k++)
    if (path == kRows[k].path) return (int)k;
  return -1;
}
bool isPrefix(std::string_view path) {
  for (u32 k = 0; k < kRowCount; k++) {
    std::string_view p = kRows[k].path;
    if (p.size() > path.size() && p.substr(0, path.size()) == path && p[path.size()] == '.') return true;
  }
  return false;
}

struct Hit {
  u32 row;
  const JsonValue* v;
};
void collect(const JsonValue& o, const std::string& prefix, std::vector<Hit>& hits, DiagSink& diags, Span span) {
  for (size_t i = 0; i < o.keys.size(); i++) {
    const std::string& k = o.keys[i];
    const JsonValue& v = o.vals[i];
    if (!k.empty() && k[0] == '$') continue;  // $comment, $vocab: annotations
    std::string path = prefix.empty() ? k : prefix + "." + k;
    int r = rowOf(path);
    if (r >= 0) hits.push_back({(u32)r, &v});
    else if (v.t == JsonValue::T::Obj && isPrefix(path)) collect(v, path, hits, diags, span);
    else diags.add(Sev::Warning, "setting-unknown", span, "unknown setting '" + path + "'");
  }
}

void num(std::string& out, double v) {
  char b[40];
  std::snprintf(b, sizeof b, "%.15g", v);
  out += b;
}

}  // namespace

SettingsPatch applySettings(Config& c, std::string_view json, DiagSink& diags, SettingTier tier, Span span) {
  SettingsPatch p;
  JsonValue doc;
  JsonReader rd;
  if (!rd.parse(json, doc)) {
    diags.add(Sev::Error, "setting-json", span, std::string("settings: ") + rd.error() + " at byte " + std::to_string(rd.offset()));
    p.ok = false;
    return p;
  }
  if (doc.t != JsonValue::T::Obj) {
    diags.add(Sev::Error, "setting-json", span, "settings: expected an object");
    p.ok = false;
    return p;
  }
  std::vector<Hit> hits;
  collect(doc, "", hits, diags, span);
  std::stable_sort(hits.begin(), hits.end(), [](const Hit& a, const Hit& b) { return a.row < b.row; });  // row order
  for (const Hit& h : hits) {
    if (tier != SettingTier::Host && (kRows[h.row].hostOnly || (kRows[h.row].affects & (stageBit(Stage::Compile) | stageBit(Stage::Execute))) != 0)) {
      diags.add(Sev::Warning, "setting-ignored", span, std::string("setting '") + kRows[h.row].path + "' is host-only and ignored");
      continue;
    }
    std::string why;
    if (applyRow(c, h.row, *h.v, why)) {
      p.applied++;
      p.affects |= kRows[h.row].affects;
      p.touched.set(h.row);
    } else {
      diags.add(Sev::Warning, "setting-type", span, std::string(kRows[h.row].path) + ": " + why);
    }
  }
  return p;
}

void mergeConfig(Config& dst, const Config& src, const SettingMask& mask) {
  if (mask.get(0)) dst.widthPx = src.widthPx;
  if (mask.get(1)) dst.dppx = src.dppx;
  if (mask.get(2)) dst.loadedFaces = src.loadedFaces;
  if (mask.get(3)) dst.epsilonPerWordSu = src.epsilonPerWordSu;
  if (mask.get(4)) dst.lang = src.lang;
  if (mask.get(5)) dst.baseSizePx = src.baseSizePx;
  if (mask.get(6)) dst.lineHeight = src.lineHeight;
  if (mask.get(7)) dst.paraSpacingEm = src.paraSpacingEm;
  if (mask.get(8)) dst.cjkJustifyK = src.cjkJustifyK;
  if (mask.get(9)) dst.autoNotes = src.autoNotes;
  if (mask.get(10)) dst.bodyFont = src.bodyFont;
  if (mask.get(11)) dst.cjkFont = src.cjkFont;
  if (mask.get(12)) dst.monoFont = src.monoFont;
  if (mask.get(13)) dst.monoCjkFont = src.monoCjkFont;
  if (mask.get(14)) dst.paraIndentEm = src.paraIndentEm;
  if (mask.get(15)) dst.listIndentEm = src.listIndentEm;
  if (mask.get(16)) dst.quoteIndentEm = src.quoteIndentEm;
  if (mask.get(17)) dst.punctCompress = src.punctCompress;
  if (mask.get(18)) dst.hyphenPenalty = src.hyphenPenalty;
  if (mask.get(19)) dst.exHyphenPenalty = src.exHyphenPenalty;
  if (mask.get(20)) dst.urlBreakPenalty = src.urlBreakPenalty;
  if (mask.get(21)) dst.urlBreakMinLen = src.urlBreakMinLen;
  if (mask.get(22)) dst.mathFonts = src.mathFonts;
  if (mask.get(23)) dst.mathReferenceInk = src.mathReferenceInk;
  if (mask.get(24)) dst.mathBreakAfter = src.mathBreakAfter;
  if (mask.get(25)) dst.mathBreakBefore = src.mathBreakBefore;
  if (mask.get(26)) dst.cost.exponent = src.cost.exponent;
  if (mask.get(27)) dst.cost.shrinkThreshold = src.cost.shrinkThreshold;
  if (mask.get(28)) dst.cost.shrinkCoeff = src.cost.shrinkCoeff;
  if (mask.get(29)) dst.cost.cap = src.cost.cap;
  if (mask.get(30)) dst.codeScale = src.codeScale;
  if (mask.get(31)) dst.verbatimContIndent = src.verbatimContIndent;
  if (mask.get(32)) dst.sidebarFrac = src.sidebarFrac;
  if (mask.get(33)) dst.verbatimSnapKerning = src.verbatimSnapKerning;
  if (mask.get(34)) dst.verbatimBreakAfter = src.verbatimBreakAfter;
  if (mask.get(35)) dst.verbatimCommentAware = src.verbatimCommentAware;
  if (mask.get(36)) dst.verbatimMinCols = src.verbatimMinCols;
  if (mask.get(37)) dst.verbatimSnapTolerance = src.verbatimSnapTolerance;
  if (mask.get(38)) dst.verbatimSnapMaxQ = src.verbatimSnapMaxQ;
  if (mask.get(39)) dst.codeFontFeatures = src.codeFontFeatures;
  if (mask.get(40)) dst.codeFontFeaturesByLang = src.codeFontFeaturesByLang;
  if (mask.get(41)) dst.minWrapWidthEm = src.minWrapWidthEm;
  if (mask.get(42)) dst.tableCellPadEm = src.tableCellPadEm;
  if (mask.get(43)) dst.tableRowPadEm = src.tableRowPadEm;
  if (mask.get(44)) dst.supHeading = src.supHeading;
  if (mask.get(45)) dst.supTable = src.supTable;
  if (mask.get(46)) dst.supFigure = src.supFigure;
  if (mask.get(47)) dst.supEquation = src.supEquation;
  if (mask.get(48)) dst.capSep = src.capSep;
  if (mask.get(49)) dst.pageHeightPx = src.pageHeightPx;
  if (mask.get(50)) dst.pageWidthPx = src.pageWidthPx;
  if (mask.get(51)) dst.pageMarginPx = src.pageMarginPx;
  if (mask.get(52)) dst.pageMargins = src.pageMargins;
  if (mask.get(53)) dst.pageSize = src.pageSize;
  if (mask.get(54)) dst.pageHeader = src.pageHeader;
  if (mask.get(55)) dst.pageFooter = src.pageFooter;
  if (mask.get(56)) dst.semElements = src.semElements;
  if (mask.get(57)) dst.semCounters = src.semCounters;
  if (mask.get(58)) dst.semCollectors = src.semCollectors;
  if (mask.get(59)) dst.semHtml = src.semHtml;
  if (mask.get(60)) dst.semSystems = src.semSystems;
  if (mask.get(61)) dst.projectDoc = src.projectDoc;
  if (mask.get(62)) dst.projectStarts = src.projectStarts;
  if (mask.get(63)) dst.projectUrls = src.projectUrls;
  if (mask.get(64)) dst.idPrefix = src.idPrefix;
  if (mask.get(65)) dst.frontMatter = src.frontMatter;
  if (mask.get(66)) dst.runWidths = src.runWidths;
  if (mask.get(67)) dst.renderMath = src.renderMath;
  if (mask.get(68)) dst.renderProfile = src.renderProfile;
  if (mask.get(69)) dst.a11yMathLabel = src.a11yMathLabel;
  if (mask.get(70)) dst.a11yTextLayer = src.a11yTextLayer;
  if (mask.get(71)) dst.trust = src.trust;
  if (mask.get(72)) dst.allowRawHtml = src.allowRawHtml;
  if (mask.get(73)) dst.styleRules = src.styleRules;
}

std::string settingsJson(const Config& c) {
  std::string out = "{";
  out += "\"host\": {\"width\": ";
  num(out, (double)c.widthPx);
  out += ", \"dppx\": ";
  num(out, (double)c.dppx);
  out += ", \"loadedFaces\": ";
  jsonString(out, c.loadedFaces);
  out += ", \"epsilonSu\": ";
  num(out, (double)c.epsilonPerWordSu);
  out += "}, \"doc\": {\"lang\": ";
  jsonString(out, c.lang);
  out += ", \"baseSize\": ";
  num(out, (double)c.baseSizePx);
  out += ", \"leading\": ";
  num(out, (double)c.lineHeight);
  out += ", \"parGap\": ";
  num(out, (double)c.paraSpacingEm);
  out += ", \"cjkJustify\": ";
  num(out, (double)c.cjkJustifyK);
  out += ", \"autoNotes\": ";
  out += c.autoNotes ? "true" : "false";
  out += "}, \"fonts\": {\"body\": ";
  jsonString(out, c.bodyFont);
  out += ", \"cjk\": ";
  jsonString(out, c.cjkFont);
  out += ", \"mono\": ";
  jsonString(out, c.monoFont);
  out += ", \"monoCjk\": ";
  jsonString(out, c.monoCjkFont);
  out += "}, \"par\": {\"indent\": ";
  num(out, (double)c.paraIndentEm);
  out += "}, \"list\": {\"indent\": ";
  num(out, (double)c.listIndentEm);
  out += "}, \"quote\": {\"indent\": ";
  num(out, (double)c.quoteIndentEm);
  out += "}, \"cjk\": {\"punctCompress\": ";
  { static const char* const kM[] = {"full", "book", "none"}; jsonString(out, kM[(int)c.punctCompress]); }
  out += "}, \"break\": {\"hyphenPenalty\": ";
  num(out, (double)c.hyphenPenalty);
  out += ", \"exHyphenPenalty\": ";
  num(out, (double)c.exHyphenPenalty);
  out += ", \"urlPenalty\": ";
  num(out, (double)c.urlBreakPenalty);
  out += ", \"urlMinLen\": ";
  num(out, (double)c.urlBreakMinLen);
  out += "}, \"math\": {\"fonts\": ";
  out += c.mathFonts.empty() ? "[]" : c.mathFonts;
  out += ", \"referenceInk\": ";
  out += c.mathReferenceInk ? "true" : "false";
  out += ", \"breakAfter\": ";
  out += '{';
  { static const char* const kC[] = {"ord", "op", "bin", "rel", "open", "close", "punct", "inner"}; bool first = true;
    for (int k = 0; k < 8; k++) if (c.mathBreakAfter[(size_t)k] >= 0) { if (!first) out += ", "; first = false; jsonString(out, kC[k]); out += ": "; num(out, c.mathBreakAfter[(size_t)k]); } }
  out += '}';
  out += ", \"breakBefore\": ";
  out += '{';
  { static const char* const kC[] = {"ord", "op", "bin", "rel", "open", "close", "punct", "inner"}; bool first = true;
    for (int k = 0; k < 8; k++) if (c.mathBreakBefore[(size_t)k] >= 0) { if (!first) out += ", "; first = false; jsonString(out, kC[k]); out += ": "; num(out, c.mathBreakBefore[(size_t)k]); } }
  out += '}';
  out += "}, \"cost\": {\"exponent\": ";
  num(out, (double)c.cost.exponent);
  out += ", \"shrinkThreshold\": ";
  num(out, (double)c.cost.shrinkThreshold);
  out += ", \"shrinkCoeff\": ";
  num(out, (double)c.cost.shrinkCoeff);
  out += ", \"cap\": ";
  num(out, (double)c.cost.cap);
  out += "}, \"code\": {\"scale\": ";
  num(out, (double)c.codeScale);
  out += ", \"contIndent\": ";
  num(out, (double)c.verbatimContIndent);
  out += ", \"sidecarFrac\": ";
  num(out, (double)c.sidebarFrac);
  out += ", \"snapKerning\": ";
  out += c.verbatimSnapKerning ? "true" : "false";
  out += ", \"breakAfter\": ";
  jsonString(out, c.verbatimBreakAfter);
  out += ", \"commentAware\": ";
  out += c.verbatimCommentAware ? "true" : "false";
  out += ", \"minCols\": ";
  num(out, (double)c.verbatimMinCols);
  out += ", \"snapTolerance\": ";
  num(out, (double)c.verbatimSnapTolerance);
  out += ", \"snapMaxQ\": ";
  num(out, (double)c.verbatimSnapMaxQ);
  out += ", \"fontFeatures\": ";
  jsonString(out, c.codeFontFeatures);
  out += ", \"fontFeaturesByLang\": ";
  out += '{';
  { bool first = true; for (const auto& [mk, mv] : c.codeFontFeaturesByLang) { if (!first) out += ", "; first = false; jsonString(out, mk); out += ": "; jsonString(out, mv); } }
  out += '}';
  out += "}, \"layout\": {\"minWrapWidth\": ";
  num(out, (double)c.minWrapWidthEm);
  out += "}, \"table\": {\"cellPad\": ";
  num(out, (double)c.tableCellPadEm);
  out += ", \"rowPad\": ";
  num(out, (double)c.tableRowPadEm);
  out += "}, \"terms\": {\"heading\": ";
  jsonString(out, c.supHeading);
  out += ", \"table\": ";
  jsonString(out, c.supTable);
  out += ", \"figure\": ";
  jsonString(out, c.supFigure);
  out += ", \"equation\": ";
  jsonString(out, c.supEquation);
  out += ", \"captionSep\": ";
  jsonString(out, c.capSep);
  out += "}, \"page\": {\"height\": ";
  num(out, (double)c.pageHeightPx);
  out += ", \"width\": ";
  num(out, (double)c.pageWidthPx);
  out += ", \"margin\": ";
  num(out, (double)c.pageMarginPx);
  out += ", \"margins\": ";
  out += c.pageMargins.empty() ? "{}" : c.pageMargins;
  out += ", \"size\": ";
  jsonString(out, c.pageSize);
  out += ", \"header\": ";
  out += c.pageHeader.empty() ? "{}" : c.pageHeader;
  out += ", \"footer\": ";
  out += c.pageFooter.empty() ? "{}" : c.pageFooter;
  out += "}, \"semantics\": {\"elements\": ";
  out += c.semElements.empty() ? "{}" : c.semElements;
  out += ", \"counters\": ";
  out += c.semCounters.empty() ? "{}" : c.semCounters;
  out += ", \"collectors\": ";
  out += c.semCollectors.empty() ? "{}" : c.semCollectors;
  out += ", \"html\": ";
  out += c.semHtml.empty() ? "{}" : c.semHtml;
  out += ", \"systems\": ";
  out += c.semSystems.empty() ? "{}" : c.semSystems;
  out += "}, \"project\": {\"doc\": ";
  jsonString(out, c.projectDoc);
  out += ", \"starts\": ";
  out += c.projectStarts.empty() ? "{}" : c.projectStarts;
  out += ", \"urls\": ";
  out += c.projectUrls.empty() ? "{}" : c.projectUrls;
  out += "}, \"render\": {\"idPrefix\": ";
  jsonString(out, c.idPrefix);
  out += ", \"runWidths\": ";
  out += c.runWidths ? "true" : "false";
  out += ", \"math\": ";
  { static const char* const kM[] = {"boxes", "source"}; jsonString(out, kM[(int)c.renderMath]); }
  out += ", \"profile\": ";
  { static const char* const kM[] = {"page", "feed"}; jsonString(out, kM[(int)c.renderProfile]); }
  out += ", \"allowRawHtml\": ";
  out += c.allowRawHtml ? "true" : "false";
  out += "}, \"source\": {\"frontMatter\": ";
  out += c.frontMatter ? "true" : "false";
  out += "}, \"a11y\": {\"mathLabel\": ";
  out += c.a11yMathLabel ? "true" : "false";
  out += ", \"textLayer\": ";
  out += c.a11yTextLayer ? "true" : "false";
  out += "}, \"exec\": {\"trust\": ";
  { static const char* const kM[] = {"trusted", "safe"}; jsonString(out, kM[(int)c.trust]); }
  out += "}, \"style\": {\"rules\": ";
  out += c.styleRules.empty() ? "[]" : c.styleRules;
  out += "}}";
  return out;
}

}  // namespace tsr
