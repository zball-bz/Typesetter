// Pagination (pages-design.md §2; plan P1-18 moved the cutter here from the
// paged serializer; plan P3-12, design T6 "PageBuilder"): a post-pass over
// the finished layout — no re-break, no new layout mode, no kind tests. The
// layouters declared a page-break tier before every fragment (layout.h
// PenTier); fragments joined by Structural tiers form BOXES (a line, a code
// line, a table row, a float box), cut greedily into sheets of the page's
// content height. When no clean cut exists the keeps relax in a declared
// order (D-Y04: keep-together, then widows/orphans, then keep-with-next),
// each relaxation reported; an atom taller than a sheet is set alone and
// overflows it, visibly. Page floats lift to the top of their sheet (or the
// next), footnote inserts go to the bottom of their reference's sheet, a
// table's header rows repeat atop its continuation sheets. The paged
// backend writes each band rebased into its sheet, statelessly.
#pragma once
#include <string>
#include <string_view>

#include "layout.h"

namespace tsr {

struct DiagSink;
struct PaginateSettings;
class MetricStore;

// Running header or footer slot template (Spec 04 §5.3.2).
struct RunningSlotSpec {
  std::string left, center, right;
  bool skipFirst = false;
  bool skipChapterStart = false;
  bool active() const { return !left.empty() || !center.empty() || !right.empty(); }
};
RunningSlotSpec parseRunningSpec(std::string_view json);

// Unified Page Box Geometry Equation (Spec 04 §5.3.1): single source of truth
// shared across engine config, pagination, worker fork width, and @page CSS.
struct PageBoxGeom {
  double sheetW = 0, sheetH = 0;
  double marginTop = 0, marginBottom = 0, marginLeft = 0, marginRight = 0;
  double marginInner = 0, marginOuter = 0;
  bool mirrored = false;
  double printableW = 0, printableH = 0;
  double headerH = 0, headerGap = 0, footerH = 0, footerGap = 0;
  double bodyAvailH = 0;
};

PageBoxGeom resolvePageBox(const PaginateSettings& cfg, double baseSizePx, double overrideHeightPx = 0.0,
                           double headerLinePx = 0.0, double footerLinePx = 0.0);

// the page's geometry (design T6 PageSpec; the shell's print derives the
// sheet from the same settings)
struct PageSpec {
  Su h = 0;             // body available height per sheet
  Su footnoteSkip = 0;  // above a sheet's inserts
  Su headerH = 0, headerGap = 0, footerH = 0, footerGap = 0;
  Su printableW = 0, printableH = 0;
  RunningSlotSpec header, footer;
  StyleId runningStyle = 0;
  double baseSizePx = 16.0;
  const MetricStore* metrics = nullptr;
  const Interner* strs = nullptr;
};

struct PageBand {
  u32 para = 0;        // the frame (LayoutResult::paras)
  u32 lo = 0, hi = 0;  // its fragments [lo, hi)
  i64 yShift = 0;      // moved on its sheet: a lifted page float, an insert, flow below them
  bool repeat = false; // a repeated table header: written without ids
  Su clipHeight = 0;   // clipped kPagedFrame height on this sheet (when clipped == true)
  bool clipped = false;
};
struct Page {
  i64 top = 0;  // absolute su: the sheet's origin
  std::vector<PageBand> bands;
  i64 overflow = 0;  // > 0: content past the sheet's bottom (an atom taller than a sheet)
  std::string headerLeft, headerCenter, headerRight;
  std::string footerLeft, footerCenter, footerRight;
  bool showHeader = false, showFooter = false;
};
struct PageResult {
  Su height = 0;  // the body height (printableH when no running headers)
  std::vector<Page> pages;
};

PageResult paginate(const LayoutResult& lr, const PageSpec& spec, DiagSink* diags = nullptr);

}  // namespace tsr
