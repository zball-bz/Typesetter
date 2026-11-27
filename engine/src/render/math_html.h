// One formula as HTML (math-design.md §8; plans P3-26, P3-27): the box both
// pages write — the typeset page for its laid-out formulas, the plain page
// for its estimated ones (render.math boxes). Stateless, like the writers.
#pragma once
#include <string>
#include <string_view>
#include <vector>

#include "../math/math.h"
#include "../shape/hlist.h"

namespace tsr {

class PaintStyleSheet;

struct MathSpanOpts {
  bool display = false;    // a display formula (its copy is "$ src $")
  bool placed = false;     // absolutely placed in its row at displayTop (the typeset page)
  double displayTop = 0;   // its top, px
  Span span{};             // its source span (data-s/e, relative to srcBase); data-copy-group
  u32 srcBase = 0;
  StrRef color = 0;        // its paint style's colour
  bool label = false;      // (plan P3-27, D-R04) role=math, its source as aria-label
  u32 group = 0;           // (plan P3-29) its copy group's source position when its span is not written (a display row)
  bool hasGroup = false;   // true when group is a valid byte offset (even at srcBase, where rel == 0)
  bool hidden = false;     // (plan P3-29) a formula's later row: aria-hidden (its first row carries the name)
  bool bare = false;       // (plan P3-29) a row inside its formula's span: its box only
  StrRef id = 0;           // inline anchor id on the math span
  CopyMode copy = CopyMode::Text;
  StrRef synName = 0, copyText = 0;
  u32 copyGroup = 0;
  PaintStyleSheet* css = nullptr;  // page profile stylesheet (Layer 1/2); nullptr keeps inline styles
};

// <span class="tsr-math" data-syn="math" data-copy="$src$" …> with its
// glyph runs and rules absolutely placed inside (srcAsWritten: the source as
// the author wrote it, without the dollars)
void writeMathSpan(std::string& out, const MathBox* mb, std::string_view srcAsWritten, const Interner& strs,
                   const MathSpanOpts& o);
// (plan P3-29) a display formula of several rows on a flowing page: one
// span — the formula (its copy, its name, its source span) — holding its
// rows, one under the other
void writeMathRows(std::string& out, const std::vector<const MathBox*>& rows, std::string_view srcAsWritten,
                   const Interner& strs, const MathSpanOpts& o);

}  // namespace tsr
