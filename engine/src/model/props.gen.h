// GENERATED from engine/schema/schema.json by tools/gen-schema.mjs — do not edit.
// Run style properties (schema "props"; plans P1-02, P2-08; design T4 M2/M5).
#pragma once
#include <cmath>
#include <cstring>

#include "../ops/ops.h"

namespace tsr {

// The effective run style: one field per property row, in row order. 0 /
// false / StrRef 0 = not set.
struct Styling {
  u16 weight = 0;  // text.weight
  bool italic = false;  // text.italic
  u8 decoration = 0;  // text.decoration
  u8 fontRole = 0;  // text.fontRole
  u8 baseline = 0;  // text.baseline
  u8 hang = 0;  // code.hang
  float sizeMul = 1.0f;  // text.sizeMul
  StrRef fontFamily = 0;  // text.font
  StrRef lang = 0;  // text.lang
  StrRef color = 0;  // text.color
  float sizePx = 0;  // text.size
  StrRef features = 0;  // text.features
  u8 punct = 0;  // text.punct
  u8 space = 0;  // text.space
  u8 wrap = 0;  // text.wrap
  u8 autospace = 0;  // text.autospace
  u8 hyphens = 0;  // text.hyphens
  u8 overflowWrap = 0;  // text.overflowWrap
  u8 dir = 0;  // text.dir
  StrRef classes = 0;  // text.classes
  u8 script = 0;  // engine.script
  bool operator==(const Styling& o) const {
    return weight == o.weight &&
           italic == o.italic &&
           decoration == o.decoration &&
           fontRole == o.fontRole &&
           baseline == o.baseline &&
           hang == o.hang &&
           sizeMul == o.sizeMul &&
           fontFamily == o.fontFamily &&
           lang == o.lang &&
           color == o.color &&
           sizePx == o.sizePx &&
           features == o.features &&
           punct == o.punct &&
           space == o.space &&
           wrap == o.wrap &&
           autospace == o.autospace &&
           hyphens == o.hyphens &&
           overflowWrap == o.overflowWrap &&
           dir == o.dir &&
           classes == o.classes &&
           script == o.script;
  }
};

constexpr u8 DECORATION_UNDER = 1;
constexpr u8 DECORATION_OVER = 2;
constexpr u8 DECORATION_STRIKE = 4;
constexpr u8 FONTROLE_BODY = 1;
constexpr u8 FONTROLE_MONO = 2;
constexpr u8 BASELINE_SUPER = 1;
constexpr u8 BASELINE_SUB = 2;
constexpr u8 HANG_INDENT = 1;
constexpr u8 HANG_CONTENT = 2;
constexpr u8 PUNCT_FULL = 1;
constexpr u8 PUNCT_BOOK = 2;
constexpr u8 PUNCT_NONE = 3;
constexpr u8 SPACE_NORMAL = 1;
constexpr u8 SPACE_PRE = 2;
constexpr u8 WRAP_WRAP = 1;
constexpr u8 WRAP_NOWRAP = 2;
constexpr u8 AUTOSPACE_NONE = 1;
constexpr u8 AUTOSPACE_NORMAL = 2;
constexpr u8 HYPHENS_NONE = 1;
constexpr u8 HYPHENS_MANUAL = 2;
constexpr u8 HYPHENS_AUTO = 3;
constexpr u8 OVERFLOWWRAP_NORMAL = 1;
constexpr u8 OVERFLOWWRAP_SEPARATORS = 2;
constexpr u8 OVERFLOWWRAP_ANYWHERE = 3;
constexpr u8 DIR_LTR = 1;
constexpr u8 DIR_RTL = 2;
constexpr u8 DIR_AUTO = 3;

// a hash over the canonical bits of every field
struct StylingHash {
  size_t operator()(const Styling& s) const {
    u64 h = 1469598103934665603ull;
    auto mix = [&](u64 v) { h = (h ^ v) * 1099511628211ull; };
    mix((u64)s.weight);
    mix((u64)s.italic);
    mix((u64)s.decoration);
    mix((u64)s.fontRole);
    mix((u64)s.baseline);
    mix((u64)s.hang);
    {
      u32 b;
      std::memcpy(&b, &s.sizeMul, 4);
      mix(b);
    }
    mix((u64)s.fontFamily);
    mix((u64)s.lang);
    mix((u64)s.color);
    {
      u32 b;
      std::memcpy(&b, &s.sizePx, 4);
      mix(b);
    }
    mix((u64)s.features);
    mix((u64)s.punct);
    mix((u64)s.space);
    mix((u64)s.wrap);
    mix((u64)s.autospace);
    mix((u64)s.hyphens);
    mix((u64)s.overflowWrap);
    mix((u64)s.dir);
    mix((u64)s.classes);
    mix((u64)s.script);
    return (size_t)h;
  }
};

// canonical floats (plan P0-08): -0 → +0, NaN/Inf/out-of-range → clamped initial/bound
inline void canonicalize(Styling& s) {
  if (!std::isfinite(s.sizeMul) || s.sizeMul < 0.0f) s.sizeMul = 1.0f;
  else if (s.sizeMul > 1000.0f) s.sizeMul = 1000.0f;
  if (s.sizeMul == 0) s.sizeMul = 0.0f;
  if (!std::isfinite(s.sizePx) || s.sizePx < 0.0f) s.sizePx = 0.0f;
  else if (s.sizePx > 10000.0f) s.sizePx = 10000.0f;
  if (s.sizePx == 0) s.sizePx = 0.0f;
}

// folds one styled attribute — a delta node's: a styled node's own, a node's
// `style`, a STYLE_PUSH's (plan P2-08) — onto a style (values were validated
// at decode); intern(ref) maps a buffer string to a StrRef, view(ref) reads
// it. Sizes (D-T01): px is absolute and replaces (the multiplier resets), em
// and % multiply
template <class Intern, class View>
inline void applyStyleArg(Styling& st, const ArgVal& a, Intern intern, View view) {
  if (a.key == ArgK::weight && a.tag == ArgTag::Num) st.weight = (u16)a.num;
  if (a.key == ArgK::italic && a.tag == ArgTag::Bool) st.italic = a.num != 0;
  if (a.key == ArgK::decoration && a.tag == ArgTag::Num) st.decoration |= (u8)(u64)a.num;  // ORed in
  if (a.key == ArgK::fontRole && a.tag == ArgTag::Str) {
    const std::string_view v = view(a.ref);
    if (v == "body") st.fontRole = 1;
    if (v == "mono") st.fontRole = 2;
  }
  if (a.key == ArgK::baseline && a.tag == ArgTag::Str) {
    const std::string_view v = view(a.ref);
    if (v == "super") st.baseline = 1;
    if (v == "sub") st.baseline = 2;
  }
  if (a.key == ArgK::hang && a.tag == ArgTag::Str) {
    const std::string_view v = view(a.ref);
    if (v == "indent") st.hang = 1;
    if (v == "content") st.hang = 2;
  }
  if (a.key == ArgK::size && a.tag == ArgTag::Str) {  // "0.7em" | "70%" | "22px"
    const std::string_view v = view(a.ref);
    double x = 0;
    size_t i = 0;
    for (; i < v.size() && v[i] >= '0' && v[i] <= '9'; i++) x = x * 10 + (v[i] - '0');
    if (i < v.size() && v[i] == '.')
      for (double f = 0.1; ++i < v.size() && v[i] >= '0' && v[i] <= '9'; f /= 10) x += (v[i] - '0') * f;
    const std::string_view unit = v.substr(i);
    if (unit == "px") {
      if (x > 0) st.sizePx = (float)x;
      st.sizeMul = 1.0f;
    } else {
      st.sizeMul *= (float)(unit == "%" ? x / 100 : x);
    }
  }
  if (a.key == ArgK::font && a.tag == ArgTag::Str) st.fontFamily = intern(a.ref);
  if (a.key == ArgK::lang && a.tag == ArgTag::Str) st.lang = intern(a.ref);
  if (a.key == ArgK::color && a.tag == ArgTag::Str) st.color = intern(a.ref);
  if (a.key == ArgK::sizePx && a.tag == ArgTag::Num) {
    st.sizePx = (float)a.num;
    st.sizeMul = 1.0f;
  }
  if (a.key == ArgK::features && a.tag == ArgTag::Str) st.features = intern(a.ref);
  if (a.key == ArgK::punct && a.tag == ArgTag::Str) {
    const std::string_view v = view(a.ref);
    if (v == "full") st.punct = 1;
    if (v == "book") st.punct = 2;
    if (v == "none") st.punct = 3;
  }
  if (a.key == ArgK::textSpace && a.tag == ArgTag::Str) {
    const std::string_view v = view(a.ref);
    if (v == "normal") st.space = 1;
    if (v == "pre") st.space = 2;
  }
  if (a.key == ArgK::textWrap && a.tag == ArgTag::Str) {
    const std::string_view v = view(a.ref);
    if (v == "wrap") st.wrap = 1;
    if (v == "nowrap") st.wrap = 2;
  }
  if (a.key == ArgK::autospace && a.tag == ArgTag::Str) {
    const std::string_view v = view(a.ref);
    if (v == "none") st.autospace = 1;
    if (v == "normal") st.autospace = 2;
  }
  if (a.key == ArgK::hyphens && a.tag == ArgTag::Str) {
    const std::string_view v = view(a.ref);
    if (v == "none") st.hyphens = 1;
    if (v == "manual") st.hyphens = 2;
    if (v == "auto") st.hyphens = 3;
  }
  if (a.key == ArgK::overflowWrap && a.tag == ArgTag::Str) {
    const std::string_view v = view(a.ref);
    if (v == "normal") st.overflowWrap = 1;
    if (v == "separators") st.overflowWrap = 2;
    if (v == "anywhere") st.overflowWrap = 3;
  }
  if (a.key == ArgK::dir && a.tag == ArgTag::Str) {
    const std::string_view v = view(a.ref);
    if (v == "ltr") st.dir = 1;
    if (v == "rtl") st.dir = 2;
    if (v == "auto") st.dir = 3;
  }
}

// the value part of the tree and block dumps, in row order (each dump keeps
// its own flag tokens and size-multiplier spelling)
inline void appendStyleFields(std::string& out, const Styling& s, const Interner& strs) {
  if (s.hang) {
    static const char* const kV[] = {"indent", "content"};
    out += " hang=";
    out += kV[s.hang - 1];
  }
  if (s.fontFamily) {
    out += " font=\"";
    appendEscaped(out, strs.get(s.fontFamily));
    out += "\"";
  }
  if (s.lang) {
    out += " lang=";
    out += strs.get(s.lang);
  }
  if (s.color) {
    out += " color=";
    out += strs.get(s.color);
  }
  if (s.sizePx > 0) appendf(out, " size=%gpx", (double)s.sizePx);
  if (s.features) {
    out += " features=\"";
    appendEscaped(out, strs.get(s.features));
    out += "\"";
  }
  if (s.punct) {
    static const char* const kV[] = {"full", "book", "none"};
    out += " punct=";
    out += kV[s.punct - 1];
  }
  if (s.dir) {
    static const char* const kV[] = {"ltr", "rtl", "auto"};
    out += " dir=";
    out += kV[s.dir - 1];
  }
}

// A length (plan P3-01): em of the document's base size (rem-like) or px;
// unit 0 = unset
struct Len {
  float v = 0;
  u8 unit = 0;  // 1 em, 2 px
  bool operator==(const Len& o) const { return v == o.v && unit == o.unit; }
};
// a gap: a fraction of the paragraph gap (num/den, integer division) or a length
struct Gap {
  u8 num = 0, den = 0;
  Len len;
  bool operator==(const Gap& o) const { return num == o.num && den == o.den && len == o.len; }
};
// "1.5em" | "12px" | "0" (the len domain)
inline Len parseLen(std::string_view v) {
  Len l;
  double x = 0;
  size_t i = 0;
  for (; i < v.size() && v[i] >= '0' && v[i] <= '9'; i++) x = x * 10 + (v[i] - '0');
  if (i < v.size() && v[i] == '.')
    for (double f = 0.1; ++i < v.size() && v[i] >= '0' && v[i] <= '9'; f /= 10) x += (v[i] - '0') * f;
  l.v = (float)x;
  l.unit = v.substr(i) == "px" ? 2 : 1;
  return l;
}
// "1/3" or a length (the gap domain)
inline Gap parseGap(std::string_view v) {
  Gap g;
  const size_t slash = v.find('/');
  if (slash == std::string_view::npos) {
    g.len = parseLen(v);
    return g;
  }
  u32 a = 0, b = 0;
  for (char c : v.substr(0, slash)) a = a * 10 + (u32)(c - '0');
  for (char c : v.substr(slash + 1)) b = b * 10 + (u32)(c - '0');
  g.num = (u8)a;
  g.den = (u8)(b ? b : 1);
  return g;
}

// A node's block properties (schema "props", gran block): one field per row.
// 0 / false / unset = the initial value (the consumer's default)
struct NodeProps {
  Len parIndent = {};  // par.indent (inherits)
  u8 parAlign = 0;  // par.align (inherits)
  u8 parHyphenate = 0;  // par.hyphenate (inherits)
  u8 parSingleLine = 0;  // par.singleLine (inherits)
  Gap blockGap = {};  // block.gap
  Len blockIndent = {};  // block.indent
  bool keepWithNext = false;  // block.keepWithNext
  StrRef listMarker = 0;  // list.marker (inherits)
  bool snapKerning = false;  // codeblock.snapKerning (inherits)
  float sidecarFrac = 0;  // codeblock.sidecarFrac (inherits)
  float contIndent = 0;  // codeblock.contIndent (inherits)
  StrRef codeOverlays = 0;  // codeblock.overlays (inherits)
  u8 keep = 0;  // keep
  Len spaceBefore = {};  // space.before
  Len spaceAfter = {};  // space.after
  u8 breakBefore = 0;  // break.before
  u8 breakAfter = 0;  // break.after
  Len parHang = {};  // par.hang (inherits)
  float parHangAfter = 0;  // par.hangAfter (inherits)
  StrRef boxPadding = 0;  // box.padding
  StrRef boxBorder = 0;  // box.border
  StrRef boxBorderColor = 0;  // box.borderColor
  StrRef boxBackground = 0;  // box.background
  u8 media = 0;  // media
  u8 beside = 0;  // beside
  float breakerTolerance = 0;  // breaker.tolerance (inherits)
  Len breakerStretch = {};  // breaker.emergencyStretch (inherits)
  u8 placeFloat = 0;  // place.float
  StrRef placeWidth = 0;  // place.width
  Len placeGap = {};  // place.gap
  bool operator==(const NodeProps& o) const {
    return parIndent == o.parIndent &&
           parAlign == o.parAlign &&
           parHyphenate == o.parHyphenate &&
           parSingleLine == o.parSingleLine &&
           blockGap == o.blockGap &&
           blockIndent == o.blockIndent &&
           keepWithNext == o.keepWithNext &&
           listMarker == o.listMarker &&
           snapKerning == o.snapKerning &&
           sidecarFrac == o.sidecarFrac &&
           contIndent == o.contIndent &&
           codeOverlays == o.codeOverlays &&
           keep == o.keep &&
           spaceBefore == o.spaceBefore &&
           spaceAfter == o.spaceAfter &&
           breakBefore == o.breakBefore &&
           breakAfter == o.breakAfter &&
           parHang == o.parHang &&
           parHangAfter == o.parHangAfter &&
           boxPadding == o.boxPadding &&
           boxBorder == o.boxBorder &&
           boxBorderColor == o.boxBorderColor &&
           boxBackground == o.boxBackground &&
           media == o.media &&
           beside == o.beside &&
           breakerTolerance == o.breakerTolerance &&
           breakerStretch == o.breakerStretch &&
           placeFloat == o.placeFloat &&
           placeWidth == o.placeWidth &&
           placeGap == o.placeGap;
  }
};
constexpr u8 PARALIGN_JUSTIFY = 1;
constexpr u8 PARALIGN_START = 2;
constexpr u8 PARALIGN_CENTER = 3;
constexpr u8 PARALIGN_END = 4;
constexpr u8 PARHYPHENATE_AUTO = 1;
constexpr u8 PARHYPHENATE_TRUE = 2;
constexpr u8 PARHYPHENATE_FALSE = 3;
constexpr u8 PARSINGLELINE_ALIGN = 1;
constexpr u8 PARSINGLELINE_CENTER = 2;
constexpr u8 KEEP_TOGETHER = 1;
constexpr u8 KEEP_WITH_NEXT = 2;
constexpr u8 KEEP_BOTH = 3;
constexpr u8 BREAKBEFORE_AUTO = 1;
constexpr u8 BREAKBEFORE_PAGE = 2;
constexpr u8 BREAKAFTER_AUTO = 1;
constexpr u8 BREAKAFTER_PAGE = 2;
constexpr u8 MEDIA_ALL = 1;
constexpr u8 MEDIA_SCREEN = 2;
constexpr u8 MEDIA_PAGED = 3;
constexpr u8 BESIDE_CLEAR = 1;
constexpr u8 BESIDE_SHRINK = 2;
constexpr u8 PLACEFLOAT_NONE = 1;
constexpr u8 PLACEFLOAT_LEFT = 2;
constexpr u8 PLACEFLOAT_RIGHT = 3;
constexpr u8 PLACEFLOAT_TOP = 4;
constexpr u8 PLACEFLOAT_BOTTOM = 5;
constexpr u8 PLACEFLOAT_PAGE = 6;
constexpr u8 PLACEFLOAT_INLINE = 7;
struct NodePropsHash {
  size_t operator()(const NodeProps& p) const {
    u64 h = 1469598103934665603ull;
    auto mix = [&](u64 v) { h = (h ^ v) * 1099511628211ull; };
    auto len = [&](const Len& l) {
      u32 b;
      std::memcpy(&b, &l.v, 4);
      mix(b);
      mix(l.unit);
    };
    len(p.parIndent);
    mix((u64)p.parAlign);
    mix((u64)p.parHyphenate);
    mix((u64)p.parSingleLine);
    mix(p.blockGap.num);
    mix(p.blockGap.den);
    len(p.blockGap.len);
    len(p.blockIndent);
    mix((u64)p.keepWithNext);
    mix((u64)p.listMarker);
    mix((u64)p.snapKerning);
    {
      u32 b;
      std::memcpy(&b, &p.sidecarFrac, 4);
      mix(b);
    }
    {
      u32 b;
      std::memcpy(&b, &p.contIndent, 4);
      mix(b);
    }
    mix((u64)p.codeOverlays);
    mix((u64)p.keep);
    len(p.spaceBefore);
    len(p.spaceAfter);
    mix((u64)p.breakBefore);
    mix((u64)p.breakAfter);
    len(p.parHang);
    {
      u32 b;
      std::memcpy(&b, &p.parHangAfter, 4);
      mix(b);
    }
    mix((u64)p.boxPadding);
    mix((u64)p.boxBorder);
    mix((u64)p.boxBorderColor);
    mix((u64)p.boxBackground);
    mix((u64)p.media);
    mix((u64)p.beside);
    {
      u32 b;
      std::memcpy(&b, &p.breakerTolerance, 4);
      mix(b);
    }
    len(p.breakerStretch);
    mix((u64)p.placeFloat);
    mix((u64)p.placeWidth);
    len(p.placeGap);
    return (size_t)h;
  }
};
// a child's starting props: the inheriting rows of its parent's, the rest initial
inline NodeProps inheritProps(const NodeProps& parent) {
  NodeProps p;
  p.parIndent = parent.parIndent;
  p.parAlign = parent.parAlign;
  p.parHyphenate = parent.parHyphenate;
  p.parSingleLine = parent.parSingleLine;
  p.listMarker = parent.listMarker;
  p.snapKerning = parent.snapKerning;
  p.sidecarFrac = parent.sidecarFrac;
  p.contIndent = parent.contIndent;
  p.codeOverlays = parent.codeOverlays;
  p.parHang = parent.parHang;
  p.parHangAfter = parent.parHangAfter;
  p.breakerTolerance = parent.breakerTolerance;
  p.breakerStretch = parent.breakerStretch;
  return p;
}
// folds one styled attribute onto block properties (values validated at decode)
template <class Intern, class View>
inline void applyNodeArg(NodeProps& p, const ArgVal& a, Intern intern, View view) {
  if (a.key == ArgK::parIndent && a.tag == ArgTag::Str) p.parIndent = parseLen(view(a.ref));
  if (a.key == ArgK::parAlign && a.tag == ArgTag::Str) {
    const std::string_view v = view(a.ref);
    if (v == "justify") p.parAlign = 1;
    if (v == "start") p.parAlign = 2;
    if (v == "center") p.parAlign = 3;
    if (v == "end") p.parAlign = 4;
  }
  if (a.key == ArgK::parHyphenate && a.tag == ArgTag::Str) {
    const std::string_view v = view(a.ref);
    if (v == "auto") p.parHyphenate = 1;
    if (v == "true") p.parHyphenate = 2;
    if (v == "false") p.parHyphenate = 3;
  }
  if (a.key == ArgK::parSingleLine && a.tag == ArgTag::Str) {
    const std::string_view v = view(a.ref);
    if (v == "align") p.parSingleLine = 1;
    if (v == "center") p.parSingleLine = 2;
  }
  if (a.key == ArgK::blockGap && a.tag == ArgTag::Str) p.blockGap = parseGap(view(a.ref));
  if (a.key == ArgK::blockIndent && a.tag == ArgTag::Str) p.blockIndent = parseLen(view(a.ref));
  if (a.key == ArgK::keepWithNext && a.tag == ArgTag::Bool) p.keepWithNext = a.num != 0;
  if (a.key == ArgK::listMarker && a.tag == ArgTag::Str) p.listMarker = intern(a.ref);
  if (a.key == ArgK::snapKerning && a.tag == ArgTag::Bool) p.snapKerning = a.num != 0;
  if (a.key == ArgK::sidecarFrac && a.tag == ArgTag::Num) p.sidecarFrac = (float)a.num;
  if (a.key == ArgK::contIndent && a.tag == ArgTag::Num) p.contIndent = (float)a.num;
  if (a.key == ArgK::overlays && a.tag == ArgTag::Str) p.codeOverlays = intern(a.ref);
  if (a.key == ArgK::keep && a.tag == ArgTag::Str) {
    const std::string_view v = view(a.ref);
    if (v == "together") p.keep = 1;
    if (v == "with-next") p.keep = 2;
    if (v == "both") p.keep = 3;
  }
  if (a.key == ArgK::spaceBefore && a.tag == ArgTag::Str) p.spaceBefore = parseLen(view(a.ref));
  if (a.key == ArgK::spaceAfter && a.tag == ArgTag::Str) p.spaceAfter = parseLen(view(a.ref));
  if (a.key == ArgK::breakBefore && a.tag == ArgTag::Str) {
    const std::string_view v = view(a.ref);
    if (v == "auto") p.breakBefore = 1;
    if (v == "page") p.breakBefore = 2;
  }
  if (a.key == ArgK::breakAfter && a.tag == ArgTag::Str) {
    const std::string_view v = view(a.ref);
    if (v == "auto") p.breakAfter = 1;
    if (v == "page") p.breakAfter = 2;
  }
  if (a.key == ArgK::parHang && a.tag == ArgTag::Str) p.parHang = parseLen(view(a.ref));
  if (a.key == ArgK::parHangAfter && a.tag == ArgTag::Num) p.parHangAfter = (float)a.num;
  if (a.key == ArgK::boxPadding && a.tag == ArgTag::Str) p.boxPadding = intern(a.ref);
  if (a.key == ArgK::boxBorder && a.tag == ArgTag::Str) p.boxBorder = intern(a.ref);
  if (a.key == ArgK::boxBorderColor && a.tag == ArgTag::Str) p.boxBorderColor = intern(a.ref);
  if (a.key == ArgK::boxBackground && a.tag == ArgTag::Str) p.boxBackground = intern(a.ref);
  if (a.key == ArgK::media && a.tag == ArgTag::Str) {
    const std::string_view v = view(a.ref);
    if (v == "all") p.media = 1;
    if (v == "screen") p.media = 2;
    if (v == "paged") p.media = 3;
  }
  if (a.key == ArgK::beside && a.tag == ArgTag::Str) {
    const std::string_view v = view(a.ref);
    if (v == "clear") p.beside = 1;
    if (v == "shrink") p.beside = 2;
  }
  if (a.key == ArgK::breakerTolerance && a.tag == ArgTag::Num) p.breakerTolerance = (float)a.num;
  if (a.key == ArgK::breakerStretch && a.tag == ArgTag::Str) p.breakerStretch = parseLen(view(a.ref));
  if (a.key == ArgK::placeFloat && a.tag == ArgTag::Str) {
    const std::string_view v = view(a.ref);
    if (v == "none") p.placeFloat = 1;
    if (v == "left") p.placeFloat = 2;
    if (v == "right") p.placeFloat = 3;
    if (v == "top") p.placeFloat = 4;
    if (v == "bottom") p.placeFloat = 5;
    if (v == "page") p.placeFloat = 6;
    if (v == "inline") p.placeFloat = 7;
  }
  if (a.key == ArgK::placeWidth && a.tag == ArgTag::Str) p.placeWidth = intern(a.ref);
  if (a.key == ArgK::placeGap && a.tag == ArgTag::Str) p.placeGap = parseLen(view(a.ref));
}
// the style keys by name (plan P3-01: rules in JSON read them as
// $.style.push does): each row's attribute name and its key path
struct StyleKeyRow {
  const char* key;
  ArgK attr;
};
inline constexpr StyleKeyRow kStyleKeys[] = {
    {"weight", ArgK::weight},
    {"italic", ArgK::italic},
    {"decoration", ArgK::decoration},
    {"fontRole", ArgK::fontRole},
    {"baseline", ArgK::baseline},
    {"hang", ArgK::hang},
    {"code.hang", ArgK::hang},
    {"size", ArgK::size},
    {"font", ArgK::font},
    {"lang", ArgK::lang},
    {"color", ArgK::color},
    {"sizePx", ArgK::sizePx},
    {"parIndent", ArgK::parIndent},
    {"par.indent", ArgK::parIndent},
    {"parAlign", ArgK::parAlign},
    {"par.align", ArgK::parAlign},
    {"parHyphenate", ArgK::parHyphenate},
    {"par.hyphenate", ArgK::parHyphenate},
    {"parSingleLine", ArgK::parSingleLine},
    {"par.singleLine", ArgK::parSingleLine},
    {"blockGap", ArgK::blockGap},
    {"block.gap", ArgK::blockGap},
    {"blockIndent", ArgK::blockIndent},
    {"block.indent", ArgK::blockIndent},
    {"keepWithNext", ArgK::keepWithNext},
    {"block.keepWithNext", ArgK::keepWithNext},
    {"listMarker", ArgK::listMarker},
    {"list.marker", ArgK::listMarker},
    {"snapKerning", ArgK::snapKerning},
    {"codeblock.snapKerning", ArgK::snapKerning},
    {"sidecarFrac", ArgK::sidecarFrac},
    {"codeblock.sidecarFrac", ArgK::sidecarFrac},
    {"contIndent", ArgK::contIndent},
    {"codeblock.contIndent", ArgK::contIndent},
    {"overlays", ArgK::overlays},
    {"codeblock.overlays", ArgK::overlays},
    {"keep", ArgK::keep},
    {"spaceBefore", ArgK::spaceBefore},
    {"space.before", ArgK::spaceBefore},
    {"spaceAfter", ArgK::spaceAfter},
    {"space.after", ArgK::spaceAfter},
    {"breakBefore", ArgK::breakBefore},
    {"break.before", ArgK::breakBefore},
    {"breakAfter", ArgK::breakAfter},
    {"break.after", ArgK::breakAfter},
    {"parHang", ArgK::parHang},
    {"par.hang", ArgK::parHang},
    {"parHangAfter", ArgK::parHangAfter},
    {"par.hangAfter", ArgK::parHangAfter},
    {"boxPadding", ArgK::boxPadding},
    {"box.padding", ArgK::boxPadding},
    {"boxBorder", ArgK::boxBorder},
    {"box.border", ArgK::boxBorder},
    {"boxBorderColor", ArgK::boxBorderColor},
    {"box.borderColor", ArgK::boxBorderColor},
    {"boxBackground", ArgK::boxBackground},
    {"box.background", ArgK::boxBackground},
    {"media", ArgK::media},
    {"beside", ArgK::beside},
    {"breakerTolerance", ArgK::breakerTolerance},
    {"breaker.tolerance", ArgK::breakerTolerance},
    {"breakerStretch", ArgK::breakerStretch},
    {"breaker.emergencyStretch", ArgK::breakerStretch},
    {"placeFloat", ArgK::placeFloat},
    {"place.float", ArgK::placeFloat},
    {"placeWidth", ArgK::placeWidth},
    {"place.width", ArgK::placeWidth},
    {"placeGap", ArgK::placeGap},
    {"place.gap", ArgK::placeGap},
    {"features", ArgK::features},
    {"text.features", ArgK::features},
    {"punct", ArgK::punct},
    {"text.punct", ArgK::punct},
    {"textSpace", ArgK::textSpace},
    {"text.space", ArgK::textSpace},
    {"textWrap", ArgK::textWrap},
    {"text.wrap", ArgK::textWrap},
    {"autospace", ArgK::autospace},
    {"text.autospace", ArgK::autospace},
    {"hyphens", ArgK::hyphens},
    {"text.hyphens", ArgK::hyphens},
    {"overflowWrap", ArgK::overflowWrap},
    {"text.overflowWrap", ArgK::overflowWrap},
    {"dir", ArgK::dir},
    {"text.dir", ArgK::dir},
};
// whether an attribute patches a block property
inline bool isNodeArg(ArgK k) {
  return k == ArgK::parIndent || k == ArgK::parAlign || k == ArgK::parHyphenate || k == ArgK::parSingleLine || k == ArgK::blockGap || k == ArgK::blockIndent || k == ArgK::keepWithNext || k == ArgK::listMarker || k == ArgK::snapKerning || k == ArgK::sidecarFrac || k == ArgK::contIndent || k == ArgK::overlays || k == ArgK::keep || k == ArgK::spaceBefore || k == ArgK::spaceAfter || k == ArgK::breakBefore || k == ArgK::breakAfter || k == ArgK::parHang || k == ArgK::parHangAfter || k == ArgK::boxPadding || k == ArgK::boxBorder || k == ArgK::boxBorderColor || k == ArgK::boxBackground || k == ArgK::media || k == ArgK::beside || k == ArgK::breakerTolerance || k == ArgK::breakerStretch || k == ArgK::placeFloat || k == ArgK::placeWidth || k == ArgK::placeGap;
}
// (plan P3-02; design T4: settable element arguments alias property rows;
// plan P3-14: declared aliases) whether a kind's attribute is its own style:
// the attribute of the row it patches — itself (the kind row's `prop`
// attrs) or the one it is declared an alias of (`aliasOf`: an image's side
// is its place.float)
inline bool propAlias(Kind k, ArgK a, ArgK& to) {
  if (k == Kind::para && a == ArgK::dir) {
    to = ArgK::dir;
    return true;
  }
  if (k == Kind::heading && a == ArgK::dir) {
    to = ArgK::dir;
    return true;
  }
  if (k == Kind::list && a == ArgK::dir) {
    to = ArgK::dir;
    return true;
  }
  if (k == Kind::quote && a == ArgK::dir) {
    to = ArgK::dir;
    return true;
  }
  if (k == Kind::codeblock && a == ArgK::snapKerning) {
    to = ArgK::snapKerning;
    return true;
  }
  if (k == Kind::codeblock && a == ArgK::sidecarFrac) {
    to = ArgK::sidecarFrac;
    return true;
  }
  if (k == Kind::codeblock && a == ArgK::contIndent) {
    to = ArgK::contIndent;
    return true;
  }
  if (k == Kind::codeblock && a == ArgK::features) {
    to = ArgK::features;
    return true;
  }
  if (k == Kind::codeblock && a == ArgK::overlays) {
    to = ArgK::overlays;
    return true;
  }
  if (k == Kind::group && a == ArgK::dir) {
    to = ArgK::dir;
    return true;
  }
  if (k == Kind::table && a == ArgK::dir) {
    to = ArgK::dir;
    return true;
  }
  if (k == Kind::image && a == ArgK::side) {
    to = ArgK::placeFloat;
    return true;
  }
  return false;
}
// (plan P5-02; P2: dispatch on generated ids) the property rows, in schema
// order; propOf: the row an attribute patches (PropId::None: none)
enum class PropId : u8 {
  textWeight,
  textItalic,
  textDecoration,
  textFontRole,
  textBaseline,
  codeHang,
  textSizeMul,
  textFont,
  textLang,
  textColor,
  textSize,
  parIndent,
  parAlign,
  parHyphenate,
  parSingleLine,
  blockGap,
  blockIndent,
  blockKeepWithNext,
  listMarker,
  codeblockSnapKerning,
  codeblockSidecarFrac,
  codeblockContIndent,
  codeblockOverlays,
  keep,
  spaceBefore,
  spaceAfter,
  breakBefore,
  breakAfter,
  parHang,
  parHangAfter,
  boxPadding,
  boxBorder,
  boxBorderColor,
  boxBackground,
  media,
  beside,
  breakerTolerance,
  breakerEmergencyStretch,
  placeFloat,
  placeWidth,
  placeGap,
  textFeatures,
  textPunct,
  textSpace,
  textWrap,
  textAutospace,
  textHyphens,
  textOverflowWrap,
  textDir,
  textClasses,
  engineScript,
  None
};
inline constexpr PropId kPropOfArg[] = {  // by ArgK id
    PropId::None,  // label
    PropId::None,  // level
    PropId::None,  // ordered
    PropId::None,  // start
    PropId::textLang,  // lang
    PropId::None,  // body
    PropId::None,  // role
    PropId::None,  // cols
    PropId::None,  // align
    PropId::None,  // name
    PropId::None,  // what
    PropId::None,  // src
    PropId::None,  // message
    PropId::None,  // code
    PropId::None,  // url
    PropId::None,  // target
    PropId::None,  // form
    PropId::None,  // html
    PropId::None,  // w
    PropId::None,  // h
    PropId::None,  // bits
    PropId::textFont,  // font
    PropId::textColor,  // color
    PropId::textSize,  // sizePx
    PropId::None,  // wrap
    PropId::None,  // lineNo
    PropId::None,  // hl
    PropId::None,  // sidecar
    PropId::None,  // scale
    PropId::None,  // alt
    PropId::None,  // side
    PropId::None,  // slot
    PropId::None,  // syn
    PropId::None,  // copy
    PropId::None,  // class
    PropId::None,  // ext
    PropId::None,  // of
    PropId::None,  // counter
    PropId::None,  // set
    PropId::None,  // step
    PropId::None,  // add
    PropId::None,  // numbering
    PropId::None,  // supplement
    PropId::None,  // key
    PropId::None,  // sep
    PropId::None,  // or
    PropId::None,  // cited
    PropId::textWeight,  // weight
    PropId::textItalic,  // italic
    PropId::textDecoration,  // decoration
    PropId::textFontRole,  // fontRole
    PropId::textBaseline,  // baseline
    PropId::textSizeMul,  // size
    PropId::codeHang,  // hang
    PropId::None,  // style
    PropId::None,  // attach
    PropId::None,  // display
    PropId::parIndent,  // parIndent
    PropId::parAlign,  // parAlign
    PropId::parHyphenate,  // parHyphenate
    PropId::blockGap,  // blockGap
    PropId::blockIndent,  // blockIndent
    PropId::blockKeepWithNext,  // keepWithNext
    PropId::listMarker,  // listMarker
    PropId::None,  // matchKind
    PropId::None,  // matchRole
    PropId::None,  // matchClass
    PropId::None,  // matchLang
    PropId::None,  // matchDepth
    PropId::None,  // matchWhere
    PropId::codeblockSnapKerning,  // snapKerning
    PropId::codeblockSidecarFrac,  // sidecarFrac
    PropId::codeblockContIndent,  // contIndent
    PropId::textFeatures,  // features
    PropId::textPunct,  // punct
    PropId::None,  // kind
    PropId::parSingleLine,  // parSingleLine
    PropId::None,  // to
    PropId::None,  // sortKey
    PropId::keep,  // keep
    PropId::spaceBefore,  // spaceBefore
    PropId::spaceAfter,  // spaceAfter
    PropId::breakBefore,  // breakBefore
    PropId::breakAfter,  // breakAfter
    PropId::parHang,  // parHang
    PropId::parHangAfter,  // parHangAfter
    PropId::boxPadding,  // boxPadding
    PropId::boxBorder,  // boxBorder
    PropId::boxBorderColor,  // boxBorderColor
    PropId::boxBackground,  // boxBackground
    PropId::media,  // media
    PropId::beside,  // beside
    PropId::breakerTolerance,  // breakerTolerance
    PropId::breakerEmergencyStretch,  // breakerStretch
    PropId::placeFloat,  // placeFloat
    PropId::None,  // tracks
    PropId::None,  // rules
    PropId::None,  // header
    PropId::None,  // colspan
    PropId::None,  // rowspan
    PropId::None,  // valign
    PropId::None,  // measure
    PropId::None,  // minWidth
    PropId::placeWidth,  // placeWidth
    PropId::placeGap,  // placeGap
    PropId::None,  // cont
    PropId::textSpace,  // textSpace
    PropId::codeblockOverlays,  // overlays
    PropId::textWrap,  // textWrap
    PropId::textAutospace,  // autospace
    PropId::textHyphens,  // hyphens
    PropId::textOverflowWrap,  // overflowWrap
    PropId::None,  // epoch
    PropId::textDir,  // dir
    PropId::None,  // spec
};
inline PropId propOf(ArgK k) { return (size_t)k < sizeof kPropOfArg / sizeof kPropOfArg[0] ? kPropOfArg[(size_t)k] : PropId::None; }

}  // namespace tsr
