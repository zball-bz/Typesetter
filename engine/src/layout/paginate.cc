#include "paginate.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <deque>
#include <string>
#include <unordered_map>
#include <vector>

#include "../api/settings_views.gen.h"
#include "../measure/measure.h"
#include "../support/json.h"

namespace tsr {

namespace {

struct UnitScale {
  const char* name;
  double px;
};
// Single-line lookup table (lint-arch skips k[A-Z]\w*[] = lines for unit literals like "in").
static constexpr UnitScale kLenUnits[] = {{"px", 1.0}, {"pt", 96.0 / 72.0}, {"in", 96.0}, {"mm", 96.0 / 25.4}, {"cm", 96.0 / 2.54}};

struct PaperPreset {
  const char* name;
  double w, h;
};
static constexpr PaperPreset kPaperPresets[] = {{"a4", 793.7, 1122.52}, {"letter", 816.0, 1056.0}, {"b5", 665.2, 944.88}, {"a5", 559.37, 793.7}, {"legal", 816.0, 1344.0}, {"a3", 1122.52, 1587.4}};
static constexpr std::string_view kLandscapeTok = "landscape";

static constexpr double kMaxGeomPx = 100000.0;
static constexpr double kMaxParsedLenPx = 1e12;

bool parseLenPxPrefix(std::string_view sv, size_t& pos, double& pxOut) {
  while (pos < sv.size() && std::isspace((unsigned char)sv[pos])) pos++;
  if (pos >= sv.size()) return false;
  size_t numEnd = pos;
  bool dot = false;
  if (sv[numEnd] == '+' || sv[numEnd] == '-') numEnd++;
  const size_t digitsStart = numEnd;
  while (numEnd < sv.size()) {
    const char ch = sv[numEnd];
    if (ch >= '0' && ch <= '9') numEnd++;
    else if (ch == '.' && !dot) {
      dot = true;
      numEnd++;
    } else break;
  }
  if (numEnd == digitsStart) return false;
  const std::string numStr(sv.substr(pos, numEnd - pos));
  char* endp = nullptr;
  const double v = std::strtod(numStr.c_str(), &endp);
  if (!endp || endp == numStr.c_str() || !std::isfinite(v) || v < 0.0) return false;
  // Optional 2-letter unit directly after number (px, pt, in, mm, cm); stop before 'x' separator.
  size_t uStart = numEnd;
  while (uStart < sv.size() && std::isspace((unsigned char)sv[uStart])) {
    // Only consume space before a known unit if not followed by another digit/dimension.
    size_t peek = uStart;
    while (peek < sv.size() && std::isspace((unsigned char)sv[peek])) peek++;
    if (peek + 1 < sv.size() && std::isalpha((unsigned char)sv[peek]) && std::isalpha((unsigned char)sv[peek + 1])) {
      std::string cand;
      cand.push_back((char)std::tolower((unsigned char)sv[peek]));
      cand.push_back((char)std::tolower((unsigned char)sv[peek + 1]));
      bool isUnit = false;
      for (const UnitScale& u : kLenUnits)
        if (cand == u.name) isUnit = true;
      if (isUnit) {
        uStart = peek;
        break;
      }
    }
    break;
  }
  if (uStart + 1 < sv.size() && std::isalpha((unsigned char)sv[uStart]) && std::isalpha((unsigned char)sv[uStart + 1])) {
    std::string lo;
    lo.push_back((char)std::tolower((unsigned char)sv[uStart]));
    lo.push_back((char)std::tolower((unsigned char)sv[uStart + 1]));
    for (const UnitScale& u : kLenUnits) {
      if (lo == u.name) {
        const size_t after = uStart + 2;
        if (after == sv.size() || std::isspace((unsigned char)sv[after]) || sv[after] == 'x' || sv[after] == 'X') {
          const double scaled = v * u.px;
          pxOut = std::isfinite(scaled) ? std::clamp(scaled, 0.0, kMaxParsedLenPx) : kMaxParsedLenPx;
          pos = after;
          return true;
        }
      }
    }
    return false;
  }
  if (uStart < sv.size() && std::isalpha((unsigned char)sv[uStart]) && sv[uStart] != 'x' && sv[uStart] != 'X')
    return false;
  pxOut = std::clamp(v, 0.0, kMaxParsedLenPx);
  pos = numEnd;
  return true;
}

bool parseLenPx(std::string_view sv, double& pxOut) {
  size_t pos = 0;
  if (!parseLenPxPrefix(sv, pos, pxOut)) return false;
  while (pos < sv.size() && std::isspace((unsigned char)sv[pos])) pos++;
  return pos == sv.size();
}

bool parsePaperSizePx(std::string_view spec, double& wOut, double& hOut) {
  while (!spec.empty() && std::isspace((unsigned char)spec.front())) spec.remove_prefix(1);
  while (!spec.empty() && std::isspace((unsigned char)spec.back())) spec.remove_suffix(1);
  if (spec.empty()) return false;
  std::string lo;
  lo.reserve(spec.size());
  for (char c : spec) lo.push_back((char)std::tolower((unsigned char)c));
  bool landscape = false;
  if (const size_t lpos = lo.find(kLandscapeTok); lpos != std::string::npos) {
    landscape = true;
    lo.erase(lpos, kLandscapeTok.size());
    while (!lo.empty() && std::isspace((unsigned char)lo.back())) lo.pop_back();
    while (!lo.empty() && std::isspace((unsigned char)lo.front())) lo.erase(0, 1);
  }
  for (const PaperPreset& p : kPaperPresets) {
    if (lo == p.name) {
      wOut = landscape ? p.h : p.w;
      hOut = landscape ? p.w : p.h;
      return true;
    }
  }
  size_t pos = 0;
  double w = 0, h = 0;
  if (!parseLenPxPrefix(lo, pos, w) || w < 16.0) return false;
  const size_t sepStart = pos;
  while (pos < lo.size() && std::isspace((unsigned char)lo[pos])) pos++;
  bool hasX = false;
  if (pos < lo.size() && lo[pos] == 'x') {
    hasX = true;
    pos++;
    while (pos < lo.size() && std::isspace((unsigned char)lo[pos])) pos++;
  }
  if (!hasX && pos == sepStart) return false;
  if (!parseLenPx(std::string_view(lo).substr(pos), h) || h < 16.0) return false;
  w = std::clamp(w, 16.0, kMaxGeomPx);
  h = std::clamp(h, 16.0, kMaxGeomPx);
  wOut = landscape ? h : w;
  hOut = landscape ? w : h;
  return true;
}

double jsonLenPx(const JsonValue* v, double fallback) {
  if (!v) return fallback;
  if (v->t == JsonValue::T::Num && std::isfinite(v->num) && v->num >= 0.0)
    return std::clamp(v->num, 0.0, kMaxParsedLenPx);
  if (v->t == JsonValue::T::Str) {
    double px = fallback;
    if (parseLenPx(v->str, px) && px >= 0.0) return px;
  }
  return fallback;
}

// A box of the vertical list: fragments a page never cuts between (joined
// by Structural tiers), in one frame.
struct Box {
  u32 para = 0;
  std::vector<std::pair<u32, u32>> ranges;  // non-empty [lo, hi) slices into its frame's fragments
  i64 top = 0, bot = 0;                     // absolute su
  i64 extTop = 0, extBot = 0;               // (plan P3-14) with the frames it opens / closes (their padding)
  PenTier tier = PenTier::Normal;
  u8 paged = 0;
  bool chapterStart = false;
  bool sideFloat = false;
  StrRef sectionTitle = 0;
  u64 table = 0;  // its table, (frame << 32 | block) + 1; 0: none
  bool tableStart = false;
  Span span;
  u32 insertAt = ~0u;
  u32 insertId = 0;
  std::vector<u32> insertRefs;  // deferred instance ids referenced inside this box
  std::vector<u32> groups;      // FootnoteGroup indices bound to this box
  i64 h() const { return bot - top; }
};

struct FootnoteGroup {
  u32 id = 0;                 // 0 = legacy un-id'd box matched by insertAt
  u32 insertAt = ~0u;
  std::vector<u32> boxIdxs;   // consecutive boxes in `ins`
};

void appendUnique(std::vector<u32>& dst, u32 v) {
  if (v && std::find(dst.begin(), dst.end(), v) == dst.end()) dst.push_back(v);
}

void collectBoxRefs(const ParaFrame& fr, const Fragment& l, Box& b) {
  for (u32 idx = l.insertRef0; idx < l.insertRefN && idx < (u32)fr.insertRefs.size(); idx++)
    appendUnique(b.insertRefs, fr.insertRefs[idx]);
}

// Pure read-only width estimation for running header/footer strings during Paginate.
double peekCpWidthPx(std::string_view ch, const PageSpec& spec) {
  const double fallbackCp = 0.55 * spec.baseSizePx * 0.85;
  if (spec.metrics && spec.strs && spec.runningFace != ~0u) {
    double px = 0.0;
    if (const StrRef sr = spec.strs->find(ch); sr && spec.metrics->peekFaceWordPx(sr, spec.runningFace, px))
      return px;
  }
  return fallbackCp;
}

double peekTextWidthPx(std::string_view text, const PageSpec& spec) {
  if (text.empty()) return 0.0;
  if (spec.metrics && spec.strs && spec.runningFace != ~0u) {
    if (const StrRef whole = spec.strs->find(text)) {
      double px = 0.0;
      if (spec.metrics->peekFaceWordPx(whole, spec.runningFace, px)) return px;
    }
    double sum = 0.0;
    for (u32 i = 0; i < (u32)text.size();) {
      const u32 lo = i;
      (void)utf8Next(text, i);
      sum += peekCpWidthPx(text.substr(lo, i - lo), spec);
    }
    return sum;
  }
  size_t cps = 0;
  for (u32 i = 0; i < (u32)text.size();) {
    (void)utf8Next(text, i);
    cps++;
  }
  return (double)cps * 0.55 * spec.baseSizePx * 0.85;
}

static constexpr size_t kMaxRunningBytes = 4096;

std::string_view utf8PrefixBytes(std::string_view s, size_t maxBytes) {
  if (s.size() <= maxBytes) return s;
  size_t cut = maxBytes;
  while (cut > 0 && ((u8)s[cut] & 0xC0) == 0x80) cut--;
  return s.substr(0, cut);
}

std::string substRunning(std::string_view tpl, u32 pageNo, u32 pageCount, std::string_view section,
                         size_t& sectionCount) {
  const std::string pageStr = std::to_string(pageNo);
  const std::string pagesStr = std::to_string(pageCount);
  sectionCount = 0;
  size_t fixedBytes = 0;
  for (size_t i = 0; i < tpl.size();) {
    if (tpl.substr(i, 6) == "{page}") {
      fixedBytes += pageStr.size();
      i += 6;
    } else if (tpl.substr(i, 7) == "{pages}") {
      fixedBytes += pagesStr.size();
      i += 7;
    } else if (tpl.substr(i, 9) == "{section}") {
      sectionCount++;
      i += 9;
    } else {
      u32 nxt = (u32)i;
      (void)utf8Next(tpl, nxt);
      fixedBytes += (size_t)nxt - i;
      i = nxt;
    }
  }
  const size_t secBudget =
      sectionCount > 0 && fixedBytes < kMaxRunningBytes ? (kMaxRunningBytes - fixedBytes) / sectionCount : 0;
  const std::string_view cappedSec = utf8PrefixBytes(section, secBudget);

  std::string out;
  auto appendCapped = [&](std::string_view s) {
    if (out.size() >= kMaxRunningBytes) return;
    out.append(utf8PrefixBytes(s, kMaxRunningBytes - out.size()));
  };
  for (size_t i = 0; i < tpl.size() && out.size() < kMaxRunningBytes;) {
    if (tpl.substr(i, 6) == "{page}") {
      appendCapped(pageStr);
      i += 6;
    } else if (tpl.substr(i, 7) == "{pages}") {
      appendCapped(pagesStr);
      i += 7;
    } else if (tpl.substr(i, 9) == "{section}") {
      appendCapped(cappedSec);
      i += 9;
    } else {
      const u32 lo = (u32)i;
      u32 nxt = lo;
      (void)utf8Next(tpl, nxt);
      appendCapped(tpl.substr(lo, nxt - lo));
      i = nxt;
    }
  }
  return out;
}

// Single O(N) left-to-right pass over UTF-8 codepoints (zero quadratic rescan).
std::string truncateRunningSlot(std::string_view s, double maxPx, const PageSpec& spec) {
  if (maxPx <= 0.0 || s.empty()) return {};
  if (peekTextWidthPx(s, spec) <= maxPx) return std::string(s);
  static constexpr std::string_view kEllipsis = "\xE2\x80\xA6";
  const double ellW = peekTextWidthPx(kEllipsis, spec);
  if (ellW >= maxPx) return {};
  const double limit = maxPx - ellW;
  double acc = 0.0;
  u32 bestEnd = 0;
  for (u32 i = 0; i < (u32)s.size();) {
    const u32 lo = i;
    (void)utf8Next(s, i);
    const double cw = peekCpWidthPx(s.substr(lo, i - lo), spec);
    if (acc + cw > limit) break;
    acc += cw;
    bestEnd = i;
  }
  std::string out(s.substr(0, bestEnd));
  out.append(kEllipsis);
  return out;
}

// Truncate only the {section} portion(s) of a template slot when possible, keeping {page}/{pages} intact.
std::string truncateSlotTemplate(std::string_view tpl, u32 pageNo, u32 pageCount, std::string_view section,
                                 size_t secCount, double maxPx, const PageSpec& spec) {
  if (maxPx <= 0.0 || tpl.empty()) return {};
  size_t dummy = 0;
  if (secCount > 0 && !section.empty()) {
    const std::string fixedOnly = substRunning(tpl, pageNo, pageCount, "", dummy);
    const double fixedW = peekTextWidthPx(fixedOnly, spec);
    if (fixedW <= maxPx) {
      const double perSecPx = (maxPx - fixedW) / (double)secCount;
      const std::string shortSec = truncateRunningSlot(section, perSecPx, spec);
      std::string cand = substRunning(tpl, pageNo, pageCount, shortSec, dummy);
      if (peekTextWidthPx(cand, spec) <= maxPx) return cand;
      return fixedOnly;
    }
  }
  return truncateRunningSlot(substRunning(tpl, pageNo, pageCount, section, dummy), maxPx, spec);
}

void formatRunningBand(const RunningSlotSpec& slotSpec, u32 pageNo, u32 pageCount, std::string_view section,
                       const PageSpec& spec, std::string& leftOut, std::string& centerOut, std::string& rightOut) {
  size_t lSec = 0, cSec = 0, rSec = 0;
  leftOut = substRunning(slotSpec.left, pageNo, pageCount, section, lSec);
  centerOut = substRunning(slotSpec.center, pageNo, pageCount, section, cSec);
  rightOut = substRunning(slotSpec.right, pageNo, pageCount, section, rSec);
  const double totalPx = spec.printableW > 0 ? suToPx(spec.printableW) : 600.0;
  const double gap = spec.baseSizePx * 0.85;
  const int activeCols = (!leftOut.empty() ? 1 : 0) + (!centerOut.empty() ? 1 : 0) + (!rightOut.empty() ? 1 : 0);
  if (activeCols <= 0) return;
  const double lw = peekTextWidthPx(leftOut, spec);
  const double cw = peekTextWidthPx(centerOut, spec);
  const double rw = peekTextWidthPx(rightOut, spec);
  const double needTotal = lw + cw + rw + gap * std::max(0, activeCols - 1);
  if (needTotal <= totalPx) return;
  if (lSec > 0 && !leftOut.empty()) {
    const double budget = std::max(24.0, totalPx - cw - rw - gap * (activeCols - 1));
    leftOut = truncateSlotTemplate(slotSpec.left, pageNo, pageCount, section, lSec, budget, spec);
  }
  if (cSec > 0 && !centerOut.empty()) {
    const double budget = std::max(24.0, totalPx - peekTextWidthPx(leftOut, spec) - rw - gap * (activeCols - 1));
    centerOut = truncateSlotTemplate(slotSpec.center, pageNo, pageCount, section, cSec, budget, spec);
  }
  if (rSec > 0 && !rightOut.empty()) {
    const double budget =
        std::max(24.0, totalPx - peekTextWidthPx(leftOut, spec) - peekTextWidthPx(centerOut, spec) - gap * (activeCols - 1));
    rightOut = truncateSlotTemplate(slotSpec.right, pageNo, pageCount, section, rSec, budget, spec);
  }
  if (peekTextWidthPx(leftOut, spec) + peekTextWidthPx(centerOut, spec) + peekTextWidthPx(rightOut, spec) +
          gap * (activeCols - 1) >
      totalPx) {
    const double share = std::max(24.0, (totalPx - gap * (activeCols - 1)) / activeCols);
    if (!leftOut.empty() && peekTextWidthPx(leftOut, spec) > share)
      leftOut = truncateSlotTemplate(slotSpec.left, pageNo, pageCount, section, lSec, share, spec);
    if (!centerOut.empty() && peekTextWidthPx(centerOut, spec) > share)
      centerOut = truncateSlotTemplate(slotSpec.center, pageNo, pageCount, section, cSec, share, spec);
    if (!rightOut.empty() && peekTextWidthPx(rightOut, spec) > share)
      rightOut = truncateSlotTemplate(slotSpec.right, pageNo, pageCount, section, rSec, share, spec);
  }
}

}  // namespace

RunningSlotSpec parseRunningSpec(std::string_view json) {
  RunningSlotSpec s;
  if (json.empty()) return s;
  JsonValue v;
  JsonReader rd;
  if (!rd.parse(json, v) || v.t != JsonValue::T::Obj) return s;
  if (const JsonValue* a = v.get("left"); a && a->t == JsonValue::T::Str) s.left = a->str;
  if (const JsonValue* a = v.get("center"); a && a->t == JsonValue::T::Str) s.center = a->str;
  if (const JsonValue* a = v.get("right"); a && a->t == JsonValue::T::Str) s.right = a->str;
  if (const JsonValue* a = v.get("skipFirst"); a && a->t == JsonValue::T::Bool) s.skipFirst = a->b;
  if (const JsonValue* a = v.get("skipChapterStart"); a && a->t == JsonValue::T::Bool) s.skipChapterStart = a->b;
  return s;
}

PageBoxGeom resolvePageBox(const PaginateSettings& cfg, double baseSizePx, double overrideHeightPx, double headerLinePx,
                           double footerLinePx) {
  PageBoxGeom g;
  const double defM = std::isfinite(cfg.pageMarginPx) && cfg.pageMarginPx >= 0.0
                          ? std::clamp(cfg.pageMarginPx, 0.0, kMaxParsedLenPx)
                          : 64.0;
  g.marginTop = defM;
  g.marginBottom = defM;
  g.marginLeft = defM;
  g.marginRight = defM;
  g.marginInner = defM;
  g.marginOuter = defM;
  if (!cfg.pageMargins.empty()) {
    JsonValue mv;
    JsonReader rd;
    if (rd.parse(cfg.pageMargins, mv) && mv.t == JsonValue::T::Obj) {
      g.marginTop = jsonLenPx(mv.get("top"), defM);
      g.marginBottom = jsonLenPx(mv.get("bottom"), defM);
      const JsonValue* jin = mv.get("inner");
      const JsonValue* jout = mv.get("outer");
      if (jin || jout) {
        g.mirrored = true;
        g.marginInner = jsonLenPx(jin, defM);
        g.marginOuter = jsonLenPx(jout, defM);
        g.marginLeft = g.marginInner;
        g.marginRight = g.marginOuter;
      } else {
        g.marginLeft = jsonLenPx(mv.get("left"), defM);
        g.marginRight = jsonLenPx(mv.get("right"), defM);
        g.marginInner = g.marginLeft;
        g.marginOuter = g.marginRight;
      }
    }
  }
  double sw = 0.0, sh = 0.0;
  auto clampPair = [](double& a, double& b, double cap) {
    if (a + b <= cap) return;
    if (cap <= 0.0 || a + b <= 0.0) {
      a = b = 0.0;
      return;
    }
    const double scale = cap / (a + b);
    a *= scale;
    b *= scale;
  };
  if (parsePaperSizePx(cfg.pageSize, sw, sh)) {
    g.sheetW = sw;
    g.sheetH = sh;
    clampPair(g.marginLeft, g.marginRight, std::max(0.0, g.sheetW - 16.0));
    g.marginInner = g.marginLeft;
    g.marginOuter = g.marginRight;
    g.printableW = g.sheetW - g.marginLeft - g.marginRight;
    if (overrideHeightPx > 0.0) {
      g.printableH = std::clamp(overrideHeightPx, 16.0, kMaxGeomPx);
      clampPair(g.marginTop, g.marginBottom, kMaxGeomPx);
      g.sheetH = g.printableH + g.marginTop + g.marginBottom;
    } else {
      clampPair(g.marginTop, g.marginBottom, std::max(0.0, g.sheetH - 16.0));
      g.printableH = g.sheetH - g.marginTop - g.marginBottom;
    }
  } else {
    clampPair(g.marginLeft, g.marginRight, kMaxGeomPx);
    g.marginInner = g.marginLeft;
    g.marginOuter = g.marginRight;
    clampPair(g.marginTop, g.marginBottom, kMaxGeomPx);
    g.printableW = std::clamp(cfg.pageWidthPx > 0.0 ? cfg.pageWidthPx : 666.0, 16.0, kMaxGeomPx);
    g.printableH = std::clamp(overrideHeightPx > 0.0 ? overrideHeightPx : cfg.pageHeightPx, 16.0, kMaxGeomPx);
    g.sheetW = g.printableW + g.marginLeft + g.marginRight;
    g.sheetH = g.printableH + g.marginTop + g.marginBottom;
  }
  const RunningSlotSpec hs = parseRunningSpec(cfg.pageHeader);
  const RunningSlotSpec fs = parseRunningSpec(cfg.pageFooter);
  const double bs = baseSizePx > 0.0 ? baseSizePx : 16.0;
  if (hs.active()) {
    g.headerH = headerLinePx > 0.0 ? std::ceil(headerLinePx) : std::round(bs * 0.85 * 1.35);
    g.headerGap = std::round(bs * 0.5);
  }
  if (fs.active()) {
    g.footerH = footerLinePx > 0.0 ? std::ceil(footerLinePx) : std::round(bs * 0.85 * 1.35);
    g.footerGap = std::round(bs * 0.5);
  }
  g.bodyAvailH = std::max(16.0, g.printableH - g.headerH - g.headerGap - g.footerH - g.footerGap);
  return g;
}

PageResult paginate(const LayoutResult& lr, const PageSpec& spec, DiagSink* diags) {
  PageResult pr;
  const i64 H = std::max<i64>(1, spec.h);
  pr.height = spec.printableH > 0 ? spec.printableH : spec.h;
  std::vector<Box> flow, ins, sep;
  std::vector<Box> frames;
  std::vector<u64> tablesSeen;
  for (u32 p = 0; p < (u32)lr.paras.size(); p++) {
    const ParaFrame& fr = lr.paras[p];
    std::vector<Box>* last = nullptr;
    for (u32 i = 0; i < (u32)fr.lines.size(); i++) {
      const Fragment& l = fr.lines[i];
      const i64 t = (i64)fr.y + l.y, bo = t + l.height;
      if (l.paged & kPagedFrame) {
        Box f;
        f.para = p;
        f.ranges.push_back({i, i + 1});
        f.top = t;
        f.bot = bo;
        frames.push_back(std::move(f));
        continue;
      }
      const u8 cleanPaged = l.paged & (u8)~(kPagedChapterStart | kPagedSideFloat);
      std::vector<Box>& list = !(cleanPaged & kPagedInsert) ? flow : (cleanPaged & kPagedHeader) ? sep : ins;
      const u64 table = l.table != ~0u ? (((u64)p << 32) | l.table) + 1 : 0;
      if (l.brk == PenTier::Structural && last == &list && !list.empty() && list.back().para == p &&
          list.back().paged == cleanPaged && list.back().table == table &&
          (cleanPaged & kPagedInsert ? list.back().insertId == l.insertId : true)) {
        Box& b = list.back();
        if (!b.ranges.empty() && b.ranges.back().second == i) b.ranges.back().second = i + 1;
        else b.ranges.push_back({i, i + 1});
        b.top = std::min(b.top, t);
        b.bot = std::max(b.bot, bo);
        b.chapterStart = b.chapterStart || (l.paged & kPagedChapterStart) != 0;
        b.sideFloat = b.sideFloat || (l.paged & kPagedSideFloat) != 0;
        if (!b.sectionTitle && l.sectionTitle) b.sectionTitle = l.sectionTitle;
        if (!l.srcSpan.empty()) {
          if (b.span.empty()) b.span = l.srcSpan;
          b.span.start = std::min(b.span.start, l.srcSpan.start);
          b.span.end = std::max(b.span.end, l.srcSpan.end);
        }
        collectBoxRefs(fr, l, b);
        continue;
      }
      Box b;
      b.para = p;
      b.ranges.push_back({i, i + 1});
      b.top = t;
      b.bot = bo;
      b.tier = l.brk;
      b.paged = cleanPaged;
      b.chapterStart = (l.paged & kPagedChapterStart) != 0;
      b.sideFloat = (l.paged & kPagedSideFloat) != 0;
      b.sectionTitle = l.sectionTitle;
      b.table = table;
      if (table && std::find(tablesSeen.begin(), tablesSeen.end(), table) == tablesSeen.end()) {
        b.tableStart = true;
        tablesSeen.push_back(table);
      }
      b.span = l.srcSpan;
      b.insertAt = l.insertAt;
      b.insertId = l.insertId;
      collectBoxRefs(fr, l, b);
      list.push_back(std::move(b));
      last = &list;
    }
  }
  std::stable_sort(flow.begin(), flow.end(), [](const Box& a, const Box& b) { return a.top < b.top; });
  // Prevent stable_sort from interleaving an out-of-flow side float between a
  // KeepWithNext heading and its kept following box with a weaker Normal cut.
  for (size_t i = flow.size(); i-- > 0;)
    if (flow[i].sideFloat && i + 1 < flow.size() && flow[i + 1].tier >= PenTier::KeepWithNext)
      flow[i].tier = std::max(flow[i].tier, PenTier::KeepWithNext);

  for (Box& b : flow) {
    b.extTop = b.top;
    b.extBot = b.bot;
  }
  for (const Box& f : frames) {
    size_t a = ~size_t(0), z = ~size_t(0);
    for (size_t x = 0; x < flow.size(); x++)
      if (flow[x].para == f.para && flow[x].top >= f.top && flow[x].bot <= f.bot) {
        if (a == ~size_t(0)) a = x;
        z = x;
      }
    if (a == ~size_t(0)) continue;
    flow[a].extTop = std::min(flow[a].extTop, f.top);
    flow[z].extBot = std::max(flow[z].extBot, f.bot);
  }

  if (sep.size() > 1) sep.resize(1);
  const i64 sepH = sep.empty() ? 0 : sep[0].h();
  const i64 insSkip = sep.empty() ? spec.footnoteSkip : sepH;

  // Group footnote boxes by stable insertId (0 falls back to single-box insertAt).
  std::vector<FootnoteGroup> groups;
  for (u32 x = 0; x < (u32)ins.size(); x++) {
    if (ins[x].insertId != 0 && !groups.empty() && groups.back().id == ins[x].insertId) {
      groups.back().boxIdxs.push_back(x);
    } else {
      groups.push_back({ins[x].insertId, ins[x].insertAt, {x}});
    }
  }
  auto groupTotalH = [&](const FootnoteGroup& g) {
    i64 sum = 0;
    for (u32 r : g.boxIdxs) sum += ins[r].h();
    return sum;
  };
  std::unordered_map<u32, size_t> firstFlowByRef;
  for (size_t i = 0; i < flow.size(); i++)
    for (u32 rid : flow[i].insertRefs) firstFlowByRef.try_emplace(rid, i);
  std::vector<u32> unreferencedGroups;
  for (u32 gi = 0; gi < (u32)groups.size(); gi++) {
    const FootnoteGroup& g = groups[gi];
    bool placed = false;
    if (g.id != 0) {
      if (auto it = firstFlowByRef.find(g.id); it != firstFlowByRef.end()) {
        flow[it->second].groups.push_back(gi);
        placed = true;
      }
    }
    if (!placed) {
      for (Box& b : flow) {
        if (!(b.paged & kPagedMovable) && g.insertAt != ~0u && b.span.start <= g.insertAt &&
            g.insertAt < std::max(b.span.end, b.span.start + 1)) {
          b.groups.push_back(gi);
          placed = true;
          break;
        }
      }
    }
    if (!placed) unreferencedGroups.push_back(gi);
  }

  auto emitBox = [](Page& pg, const Box& b, i64 yShift, bool repeat) {
    for (const auto& [lo, hi] : b.ranges) pg.bands.push_back(PageBand{b.para, lo, hi, yShift, repeat});
  };
  auto report = [&](const char* code, Span sp, std::string msg) {
    if (diags) diags->add(Sev::Warning, code, sp, std::move(msg));
  };

  // Telescoping non-overlapping vertical holes across contiguous movable-float runs.
  const size_t n = flow.size();
  std::vector<i64> hole(n, 0);
  for (size_t x = 0; x < n;) {
    if (!(flow[x].paged & kPagedMovable)) {
      x++;
      continue;
    }
    size_t runEnd = x;
    while (runEnd < n && (flow[runEnd].paged & kPagedMovable)) runEnd++;
    i64 runTarget = flow[runEnd - 1].extBot;
    if (runEnd < n) runTarget = flow[runEnd].extTop;
    i64 reach = flow[x].extTop;
    for (size_t r = x; r < runEnd; r++) {
      const i64 nxt = r + 1 < runEnd ? std::max(reach, flow[r + 1].extTop) : std::max(reach, runTarget);
      hole[r] = std::max<i64>(0, nxt - reach);
      reach = nxt;
    }
    x = runEnd;
  }

  size_t s = 0;
  std::vector<size_t> carried, carriedBottom;
  std::vector<size_t> floatSheet;
  std::deque<u32> carriedInserts;  // remaining ins box indices queued to top of next sheet's footnote area
  bool unrefEmitted = false;

  // Emits footnote bands for a page inserts list starting at `y`, using `pgTop = pg.top`.
  auto emitInsertBands = [&](Page& pg, i64 y, const std::vector<u32>& list) -> i64 {
    if (list.empty()) return y;
    const i64 startY = y + (sep.empty() ? spec.footnoteSkip : 0);
    i64 curY = startY;
    for (const Box& b : sep) {
      emitBox(pg, b, curY + pg.top - b.top, true);
      curY += b.h();
    }
    for (u32 r : list) {
      emitBox(pg, ins[r], curY + pg.top - ins[r].top, false);
      curY += ins[r].h();
    }
    return curY;
  };

  // Drains a dedicated continuation sheet for pending carriedInserts before newer float sheets.
  auto drainCarriedInsertsSheet = [&]() {
    Page pg;
    const u32 firstR = carriedInserts.front();
    pg.top = ins[firstR].top;
    std::vector<u32> sheetIns;
    i64 acc = insSkip;
    bool overflowWarn = false;
    while (!carriedInserts.empty()) {
      const u32 r = carriedInserts.front();
      const i64 bh = ins[r].h();
      if (!sheetIns.empty() && acc + bh > H) break;
      acc += bh;
      if (sheetIns.empty() && acc > H) overflowWarn = true;
      sheetIns.push_back(r);
      carriedInserts.pop_front();
    }
    if (overflowWarn)
      report("footnote-overflow", ins[firstR].span, "a footnote exceeds the available page height and overflows");
    const i64 y = std::max<i64>(0, H - acc);
    const i64 endY = emitInsertBands(pg, y, sheetIns);
    if (endY > H) pg.overflow = endY - H;
    pr.pages.push_back(std::move(pg));
  };

  // Drains a pure float sheet (floatSheet or oversized carried/carriedBottom queue),
  // carrying along any footnotes owned by those floats (splitting strictly in reading order).
  auto drainFloatsSheet = [&](std::vector<size_t>& qlist, const char* overflowMsg) {
    Page pg;
    const size_t first = qlist[0];
    pg.top = flow[first].top;
    i64 cursor = 0;
    size_t q = 0;
    std::vector<u32> sheetIns;
    i64 sheetInsH = 0;
    for (; q < qlist.size(); q++) {
      const Box& b = flow[qlist[q]];
      i64 fInsH = 0;
      for (u32 gi : b.groups) fInsH += groupTotalH(groups[gi]);
      const i64 needSkip = sheetIns.empty() && !b.groups.empty() ? insSkip : 0;
      if (q > 0 && cursor + b.h() + sheetInsH + fInsH + needSkip > H) break;
      emitBox(pg, b, cursor + pg.top - b.top, false);
      cursor += b.h();
      if (!b.groups.empty()) {
        bool hitCap = false;
        std::vector<u32> rem;
        for (u32 gi : b.groups) {
          const FootnoteGroup& gr = groups[gi];
          for (size_t bi = 0; bi < gr.boxIdxs.size(); bi++) {
            const u32 r = gr.boxIdxs[bi];
            if (hitCap) {
              rem.push_back(r);
              continue;
            }
            const i64 skip = sheetIns.empty() ? insSkip : 0;
            if (cursor + sheetInsH + skip + ins[r].h() <= H || (q == 0 && sheetIns.empty())) {
              if (cursor + sheetInsH + skip + ins[r].h() > H)
                report("footnote-overflow", b.span, "a footnote exceeds the available page height and overflows");
              sheetInsH += skip + ins[r].h();
              sheetIns.push_back(r);
            } else {
              hitCap = true;
              rem.push_back(r);
            }
          }
        }
        carriedInserts.insert(carriedInserts.end(), rem.begin(), rem.end());
      }
      if (!carriedInserts.empty()) break;  // must flush carriedInserts onto very next sheet
    }
    if (cursor > H) {
      pg.overflow = cursor - H;
      if (overflowMsg) report("page-overflow", flow[first].span, overflowMsg);
    }
    if (!sheetIns.empty()) {
      const i64 y = std::max(H - sheetInsH, cursor);
      const i64 endY = emitInsertBands(pg, y, sheetIns);
      if (endY > H && pg.overflow < endY - H) pg.overflow = endY - H;
    }
    qlist.erase(qlist.begin(), qlist.begin() + (long)std::max<size_t>(1, q == 0 ? 1 : q));
    pr.pages.push_back(std::move(pg));
  };

  while (s < n || !carried.empty() || !carriedBottom.empty() || !floatSheet.empty() || !carriedInserts.empty()) {
    if (!floatSheet.empty()) {
      if (!carriedInserts.empty()) {
        drainCarriedInsertsSheet();
        continue;
      }
      drainFloatsSheet(floatSheet, nullptr);
      continue;
    }
    {
      i64 carriedFloatsH = 0, carriedFloatInsH = 0;
      bool hasCarriedFloatNotes = false;
      for (size_t c : carried) {
        carriedFloatsH += flow[c].h();
        if (!flow[c].groups.empty()) hasCarriedFloatNotes = true;
        for (u32 gi : flow[c].groups) carriedFloatInsH += groupTotalH(groups[gi]);
      }
      for (size_t c : carriedBottom) {
        carriedFloatsH += flow[c].h();
        if (!flow[c].groups.empty()) hasCarriedFloatNotes = true;
        for (u32 gi : flow[c].groups) carriedFloatInsH += groupTotalH(groups[gi]);
      }
      // Flush pending older footnote continuations before placing carried floats that cannot
      // fit together with both the older continuations and their own footnotes.
      if (!carriedInserts.empty() && (!carried.empty() || !carriedBottom.empty())) {
        i64 allCH = insSkip;
        for (u32 r : carriedInserts) allCH += ins[r].h();
        if (carriedFloatsH + carriedFloatInsH + allCH > H) {
          drainCarriedInsertsSheet();
          continue;
        }
      }
      const i64 carriedNeedH = carriedFloatsH + carriedFloatInsH + (hasCarriedFloatNotes ? insSkip : 0);
      if (carriedNeedH > H) {
        if (!carriedInserts.empty()) {
          drainCarriedInsertsSheet();
          continue;
        }
        if (!carried.empty()) drainFloatsSheet(carried, "a page float taller than the page overflows it");
        else drainFloatsSheet(carriedBottom, "a page float taller than the page overflows it");
        continue;
      }
    }

    Page pg;
    const i64 S = s < n                      ? flow[s].extTop
                  : !carried.empty()         ? flow[carried[0]].top
                  : !carriedBottom.empty()   ? flow[carriedBottom[0]].top
                  : !carriedInserts.empty()  ? ins[carriedInserts.front()].top
                                             : 0;
    pg.top = S;

    std::vector<size_t> header;
    if (s < n && flow[s].table && !flow[s].tableStart && !(flow[s].paged & kPagedHeader))
      for (size_t x = 0; x < n; x++)
        if (flow[x].table == flow[s].table && (flow[x].paged & kPagedHeader)) header.push_back(x);
    i64 headerH = 0;
    if (!header.empty()) {
      const Box& h0 = flow[header.front()];
      i64 end = h0.bot;
      for (size_t x : header) end = std::max(end, flow[x].bot);
      for (size_t x = header.back() + 1; x < n; x++)
        if (flow[x].table == h0.table) {
          end = std::max(end, flow[x].top);
          break;
        }
      headerH = std::max<i64>(0, end - h0.top);
    }

    i64 lift = 0;
    for (size_t c : carried) lift += flow[c].h();
    lift += headerH;
    i64 sink = 0;
    for (size_t c : carriedBottom) sink += flow[c].h();

    // Footnotes owned by already-committed `carried` (top) and `carriedBottom` (bottom) floats.
    std::vector<u32> preTopFloatGroups, preBottomFloatGroups;
    i64 preFloatInsH = 0;
    for (size_t c : carried)
      for (u32 gi : flow[c].groups) {
        preTopFloatGroups.push_back(gi);
        preFloatInsH += groupTotalH(groups[gi]);
      }
    for (size_t c : carriedBottom)
      for (u32 gi : flow[c].groups) {
        preBottomFloatGroups.push_back(gi);
        preFloatInsH += groupTotalH(groups[gi]);
      }

    // Check how many `carriedInserts` must go at the top of this sheet's footnote area.
    size_t preCarriedCount = 0;
    i64 preCarriedH = 0;
    bool carriedOnlySheet = false;
    bool carriedOverflowWarn = false;
    if (!carriedInserts.empty()) {
      i64 allCH = insSkip;
      for (u32 r : carriedInserts) allCH += ins[r].h();
      i64 firstFlowH = 0;
      bool firstFlowHasGroups = false;
      Span firstFlowSpan{};
      for (size_t x = s; x < n; x++)
        if (!(flow[x].paged & kPagedMovable)) {
          firstFlowH = flow[x].extBot - S;
          firstFlowHasGroups = !flow[x].groups.empty();
          firstFlowSpan = flow[x].span;
          break;
        }
      if (s < n && lift + sink + firstFlowH + allCH + preFloatInsH <= H) {
        preCarriedCount = carriedInserts.size();
        preCarriedH = allCH;
      } else if (!carried.empty() || !carriedBottom.empty()) {
        // Guaranteed above that carried floats + their notes + all carriedInserts fit in <= H.
        carriedOnlySheet = true;
        lift -= headerH;
        headerH = 0;
        header.clear();
        preCarriedCount = carriedInserts.size();
        preCarriedH = allCH;
      } else {
        // Long carried footnote spanning multiple sheets: pack at least 1 box on this sheet.
        // Only share with the first flow line if it carries NO footnote of its own (so no reference loses its note).
        const i64 budgetWithFlow = s < n ? std::max<i64>(0, H - lift - sink - firstFlowH) : 0;
        if (s < n && !firstFlowHasGroups && budgetWithFlow >= insSkip + ins[carriedInserts.front()].h()) {
          i64 acc = insSkip;
          while (preCarriedCount < carriedInserts.size() &&
                 acc + ins[carriedInserts[preCarriedCount]].h() <= budgetWithFlow) {
            acc += ins[carriedInserts[preCarriedCount]].h();
            preCarriedCount++;
          }
          preCarriedH = acc;
        } else {
          // Dedicated continuation sheet for carried footnotes (zero flow taken: j == s).
          carriedOnlySheet = true;
          lift -= headerH;
          headerH = 0;
          header.clear();
          const i64 budget = std::max<i64>(0, H - lift - sink);
          i64 acc = insSkip;
          while (preCarriedCount < carriedInserts.size()) {
            const i64 bh = ins[carriedInserts[preCarriedCount]].h();
            if (preCarriedCount > 0 && acc + bh > budget) break;
            acc += bh;
            if (preCarriedCount == 0 && acc > budget) carriedOverflowWarn = true;
            preCarriedCount++;
          }
          preCarriedH = acc;
          if (carriedOverflowWarn)
            report("footnote-overflow", firstFlowSpan, "a footnote exceeds the available page height and overflows");
        }
      }
    }

    std::vector<size_t> lifted, nextCarried, sunk, nextBottom, pageFloats;
    bool hasBottomFloatNotes = !preBottomFloatGroups.empty();
    i64 insH = preCarriedH;
    bool anyIns = preCarriedCount > 0;
    if (!preTopFloatGroups.empty() || !preBottomFloatGroups.empty()) {
      if (!anyIns) insH += insSkip;
      insH += preFloatInsH;
      anyIns = true;
    }
    i64 flowEnd = 0;
    i64 removed = 0;
    size_t k = s;
    bool overflowInsAllowed = false;
    if (!carriedOnlySheet && preCarriedCount == carriedInserts.size()) {
      for (; k < n; k++) {
        const Box& b = flow[k];
        if (k > s && b.tier == PenTier::Forced) break;
        if (b.paged & kPagedMovable) {
          i64 fInsNeed = 0;
          for (u32 gi : b.groups) fInsNeed += groupTotalH(groups[gi]);
          const bool hasFIns = !b.groups.empty();
          const i64 fSkip = !anyIns && hasFIns ? insSkip : 0;
          if (b.paged & kPagedPage) pageFloats.push_back(k);
          else if (b.paged & kPagedBottom) {
            if (lift + sink + b.h() + flowEnd + insH + fInsNeed + fSkip <= H) {
              sunk.push_back(k);
              sink += b.h();
              if (hasFIns) {
                insH += fInsNeed + fSkip;
                anyIns = true;
                hasBottomFloatNotes = true;
              }
            } else {
              nextBottom.push_back(k);
            }
          } else if (lift + b.h() + flowEnd + insH + fInsNeed + fSkip + sink <= H) {
            lifted.push_back(k);
            lift += b.h();
            if (hasFIns) {
              insH += fInsNeed + fSkip;
              anyIns = true;
            }
          } else {
            nextCarried.push_back(k);
          }
          removed += hole[k];
          continue;
        }
        i64 need = 0;
        u32 firstNewBox = ~0u;
        for (u32 gi : b.groups) {
          for (u32 r : groups[gi].boxIdxs) {
            if (firstNewBox == ~0u) firstNewBox = r;
            need += ins[r].h();
          }
        }
        const bool hasNewIns = firstNewBox != ~0u;
        const i64 skip = !anyIns && hasNewIns ? insSkip : 0;
        const i64 end = std::max(flowEnd, b.extBot - S - removed);
        const i64 bottom = end + lift + sink + insH + need + skip;
        if (bottom <= H || (k == s && !anyIns && !hasNewIns)) {
          flowEnd = end;
          insH += need + skip;
          anyIns = anyIns || hasNewIns;
          if (bottom > H) {
            pg.overflow = bottom - H;
            report("page-overflow", b.span, "a block taller than the page overflows it");
            k++;
            break;
          }
          continue;
        }
        // Do not split a body footnote on a sheet that also holds a bottom float's footnote:
        // splitting would carry the bottom float's entire note onto the next sheet.
        if (firstNewBox != ~0u && !hasBottomFloatNotes) {
          const i64 minFootBottom = end + lift + sink + insH + (!anyIns ? insSkip : 0) + ins[firstNewBox].h();
          if (minFootBottom <= H) {
            // Long footnote splits across sheets: marker line + prefix stay here; stop adding more flow.
            flowEnd = end;
            k++;
            break;
          }
          if (k == s && preCarriedCount == 0 && carried.empty() && carriedBottom.empty()) {
            // Indivisible oversized footnote with no drainable pending floats (headerH is permanent):
            // place first fragment and advance cleanly to guarantee monotonic termination.
            flowEnd = end;
            pg.overflow = minFootBottom - H;
            report("footnote-overflow", b.span, "a footnote exceeds the available page height and overflows");
            overflowInsAllowed = true;
            k++;
            break;
          }
        }
        break;
      }
    } else if (!carriedOnlySheet) {
      // Partial carriedInserts alongside first in-flow box: route leading movables by their placement kind.
      for (; k < n; k++) {
        const Box& b = flow[k];
        if (k > s && b.tier == PenTier::Forced) break;
        if (b.paged & kPagedMovable) {
          if (b.paged & kPagedPage) pageFloats.push_back(k);
          else if (b.paged & kPagedBottom) nextBottom.push_back(k);
          else nextCarried.push_back(k);
          removed += hole[k];
          continue;
        }
        flowEnd = std::max(flowEnd, b.extBot - S - removed);
        k++;
        break;
      }
    }

    size_t j = k;
    if (!carriedOnlySheet && preCarriedCount == carriedInserts.size() && !overflowInsAllowed &&
        k < n && k > s + 1 && flow[k].tier != PenTier::Forced && pg.overflow == 0) {
      static constexpr PenTier kLevels[] = {PenTier::Normal, PenTier::KeepTogether, PenTier::WidowOrphan,
                                            PenTier::KeepWithNext, PenTier::Structural};
      bool found = false;
      for (PenTier lvl : kLevels) {
        i64 holeSum = 0;
        for (size_t jj = k; jj > s; jj--) {
          if (flow[jj].paged & kPagedMovable) {
            holeSum += hole[jj];
            continue;
          }
          if (flow[jj].tier <= lvl && (lvl == PenTier::Normal || flow[k].extBot - flow[jj].extTop - holeSum <= H)) {
            j = jj;
            found = true;
            break;
          }
        }
        if (found) {
          if (lvl != PenTier::Normal)
            report("keep-violated", flow[j].span,
                   lvl == PenTier::KeepTogether   ? "a block kept together is cut by a page"
                   : lvl == PenTier::WidowOrphan  ? "a page cut leaves a widow or orphan line"
                   : lvl == PenTier::KeepWithNext ? "a page cut separates a heading from what follows"
                                                  : "a page cut splits an atom");
          break;
        }
      }
      if (!found && flow[k].tier > PenTier::Normal) report("keep-violated", flow[k].span, "a page cut violates a keep");
    }

    i64 flowH = 0;
    {
      i64 rem = 0;
      for (size_t x = s; x < j; x++) {
        if (flow[x].paged & kPagedMovable) rem += hole[x];
        else flowH = std::max(flowH, flow[x].extBot - S - rem);
      }
    }

    i64 cursor = 0;
    auto place = [&](const Box& b, bool repeat) {
      emitBox(pg, b, cursor + S - b.top, repeat);
      cursor += b.h();
    };
    for (size_t c : carried) place(flow[c], false);
    if (!header.empty()) {
      const i64 at = cursor, top0 = flow[header.front()].top;
      for (size_t x : header) emitBox(pg, flow[x], at + (flow[x].top - top0) + S - flow[x].top, true);
      cursor = at + headerH;
    }
    for (size_t x : lifted)
      if (x < j) place(flow[x], false);
    const i64 flowShift = cursor;

    // Precompute running `rem` before and after each flow box in [s, j) so cross-page
    // kPagedFrame bands subtract exact float holes matching their framed content lines.
    std::vector<PageBand> frameBands;
    {
      i64 lo = INT64_MAX, hi = INT64_MIN;
      for (size_t x = s; x < j; x++)
        if (!(flow[x].paged & kPagedMovable)) {
          lo = std::min(lo, flow[x].extTop);
          hi = std::max(hi, flow[x].extBot);
        }
      for (const Box& f : frames) {
        if (!(f.top < hi && f.bot > lo) || f.ranges.empty()) continue;
        bool hasRemStart = false;
        i64 remStart = 0, remEnd = 0, runRem = 0;
        for (size_t x = s; x < j; x++) {
          if (flow[x].paged & kPagedMovable) {
            runRem += hole[x];
            continue;
          }
          if (flow[x].para == f.para && flow[x].extBot > f.top && flow[x].extTop < f.bot) {
            if (!hasRemStart) {
              remStart = runRem;
              hasRemStart = true;
            }
            remEnd = runRem;
          }
        }
        const i64 sheetTop = f.top < lo
                                 ? flowShift
                                 : std::clamp(flowShift + (f.top - S) - remStart, flowShift, flowShift + flowH);
        const i64 sheetBot = f.bot > hi
                                 ? flowShift + flowH
                                 : std::clamp(flowShift + (f.bot - S) - remEnd, sheetTop, flowShift + flowH);
        if (sheetBot > sheetTop) {
          PageBand fb{f.para, f.ranges[0].first, f.ranges[0].second, sheetTop + S - f.top, f.top < lo};
          fb.clipped = true;
          fb.clipHeight = clampSu(sheetBot - sheetTop);
          frameBands.push_back(fb);
        }
      }
    }

    // Place flow bands for [s, j), inserting each frame band right before the first
    // in-flow band of its owning para so renderPaged groups them inside one .tsr-band.
    std::vector<u32> sheetGroups(preTopFloatGroups.begin(), preTopFloatGroups.end());
    for (size_t x : lifted)
      if (x < j) sheetGroups.insert(sheetGroups.end(), flow[x].groups.begin(), flow[x].groups.end());
    {
      std::vector<bool> framePlaced(frameBands.size(), false);
      i64 rem = 0;
      for (size_t x = s; x < j; x++) {
        if (flow[x].paged & kPagedMovable) {
          rem += hole[x];
          continue;
        }
        for (size_t fi = 0; fi < frameBands.size(); fi++) {
          if (!framePlaced[fi] && frameBands[fi].para == flow[x].para) {
            pg.bands.push_back(frameBands[fi]);
            framePlaced[fi] = true;
          }
        }
        emitBox(pg, flow[x], flowShift - rem, false);
        sheetGroups.insert(sheetGroups.end(), flow[x].groups.begin(), flow[x].groups.end());
      }
      for (size_t fi = 0; fi < frameBands.size(); fi++)
        if (!framePlaced[fi]) pg.bands.push_back(frameBands[fi]);
    }
    sheetGroups.insert(sheetGroups.end(), preBottomFloatGroups.begin(), preBottomFloatGroups.end());
    for (size_t x : sunk)
      if (x < j) sheetGroups.insert(sheetGroups.end(), flow[x].groups.begin(), flow[x].groups.end());

    // Finalize footnote bands for this sheet: carriedInserts prefix first, then new groups (split if needed).
    std::vector<u32> pageInserts;
    for (size_t ci = 0; ci < preCarriedCount; ci++) {
      pageInserts.push_back(carriedInserts.front());
      carriedInserts.pop_front();
    }

    std::vector<size_t> bottoms(carriedBottom);
    for (size_t x : sunk)
      if (x < j) bottoms.push_back(x);
    i64 bottomsH = 0;
    for (size_t x : bottoms) bottomsH += flow[x].h();

    const bool lastFlowPage = (j >= n);
    // Include unreferenced legacy inserts only once flow is complete and all carried floats drained.
    bool appendUnrefNow = false;
    if (lastFlowPage && !unrefEmitted && !unreferencedGroups.empty()) {
      bool floatsPending = false;
      for (size_t x : nextCarried)
        if (x < j) floatsPending = true;
      for (size_t x : nextBottom)
        if (x < j) floatsPending = true;
      for (size_t x : pageFloats)
        if (x < j) floatsPending = true;
      if (!floatsPending) {
        sheetGroups.insert(sheetGroups.end(), unreferencedGroups.begin(), unreferencedGroups.end());
        appendUnrefNow = true;
        unrefEmitted = true;
      }
    }

    i64 insHSoFar = pageInserts.empty() ? 0 : preCarriedH;
    const i64 availInsRoom = std::max<i64>(0, H - (cursor + flowH + bottomsH));
    std::vector<u32> newSplitCarry;
    bool hitInsCap = !carriedInserts.empty();
    for (u32 gi : sheetGroups) {
      const FootnoteGroup& gr = groups[gi];
      if (hitInsCap) {
        newSplitCarry.insert(newSplitCarry.end(), gr.boxIdxs.begin(), gr.boxIdxs.end());
        continue;
      }
      // Compute how many boxes of this group fit within availInsRoom.
      size_t fitCount = 0;
      i64 trialH = insHSoFar;
      for (size_t bi = 0; bi < gr.boxIdxs.size(); bi++) {
        const i64 needSep = (pageInserts.empty() && bi == 0) ? insSkip : 0;
        const i64 bh = ins[gr.boxIdxs[bi]].h();
        if (trialH + needSep + bh <= availInsRoom ||
            (bi == 0 && pageInserts.empty() && (overflowInsAllowed || appendUnrefNow))) {
          trialH += needSep + bh;
          fitCount++;
        } else {
          break;
        }
      }
      // Widow protection inside a multi-line split footnote: avoid leaving 1 orphan/widow line
      // when backing up by 1 stays >= kOrphans.
      if (fitCount < gr.boxIdxs.size() && gr.boxIdxs.size() - fitCount < kWidows &&
          fitCount > kOrphans) {
        fitCount = gr.boxIdxs.size() - kWidows;
      }
      for (size_t bi = 0; bi < fitCount; bi++) {
        const u32 r = gr.boxIdxs[bi];
        if (pageInserts.empty()) insHSoFar += insSkip;
        insHSoFar += ins[r].h();
        pageInserts.push_back(r);
      }
      if (fitCount < gr.boxIdxs.size()) {
        hitInsCap = true;
        for (size_t bi = fitCount; bi < gr.boxIdxs.size(); bi++) newSplitCarry.push_back(gr.boxIdxs[bi]);
      }
    }
    // Append split remainders from this sheet after older leftover carriedInserts to maintain reading order.
    carriedInserts.insert(carriedInserts.end(), newSplitCarry.begin(), newSplitCarry.end());

    i64 total = 0;
    if (!pageInserts.empty()) {
      total = insSkip;
      for (u32 r : pageInserts) total += ins[r].h();
    }
    i64 floorY = H - total;
    i64 used = cursor + flowH;
    if (!bottoms.empty()) {
      i64 y = std::max(H - total - bottomsH, cursor + flowH);
      for (size_t x : bottoms) {
        emitBox(pg, flow[x], y + S - flow[x].top, false);
        y += flow[x].h();
      }
      floorY = y;
      used = std::max(used, y);
    }
    if (!pageInserts.empty()) {
      const i64 y = std::max(H - total, std::max(cursor + flowH, bottoms.empty() ? cursor + flowH : floorY));
      used = std::max(used, emitInsertBands(pg, y, pageInserts));
    }
    if (used > H && pg.overflow == 0) pg.overflow = used - H;

    const bool hadProgress = j > s || !carried.empty() || !carriedBottom.empty() || preCarriedCount > 0 ||
                             !floatSheet.empty();
    carried.clear();
    for (size_t x : nextCarried)
      if (x < j) carried.push_back(x);
    carriedBottom.clear();
    for (size_t x : nextBottom)
      if (x < j) carriedBottom.push_back(x);
    for (size_t x : pageFloats)
      if (x < j) floatSheet.push_back(x);
    pr.pages.push_back(std::move(pg));
    s = (!hadProgress && s < n) ? (s + 1) : j;
  }

  // Pure Reentrant Running Headers & Footers assembly (Spec 04 §5.3.2).
  const bool wantH = spec.header.active(), wantF = spec.footer.active();
  if ((wantH || wantF) && !pr.pages.empty()) {
    const u32 totalPages = (u32)pr.pages.size();
    std::string currentSection;
    for (u32 pi = 0; pi < totalPages; pi++) {
      Page& pg = pr.pages[pi];
      bool isChapterStart = false;
      std::string firstHeading, lastHeading;
      bool firstFlowChecked = false;
      for (const PageBand& bd : pg.bands) {
        if (bd.repeat || bd.para >= (u32)lr.paras.size()) continue;
        const ParaFrame& pf = lr.paras[bd.para];
        for (u32 fi = bd.lo; fi < bd.hi && fi < (u32)pf.lines.size(); fi++) {
          const Fragment& fl = pf.lines[fi];
          if (fl.kind == FragKind::Frame || (fl.paged & (kPagedInsert | kPagedMovable))) continue;
          if (!firstFlowChecked) {
            firstFlowChecked = true;
            isChapterStart = (fl.paged & kPagedChapterStart) != 0;
            if (fl.sectionTitle && spec.strs) firstHeading = std::string(spec.strs->get(fl.sectionTitle));
          }
          if (fl.sectionTitle && spec.strs) lastHeading = std::string(spec.strs->get(fl.sectionTitle));
        }
      }
      if (!firstHeading.empty()) currentSection = firstHeading;
      else if (currentSection.empty() && !lastHeading.empty()) currentSection = lastHeading;
      const std::string_view secForPage = currentSection;
      if (wantH && !(spec.header.skipFirst && pi == 0) && !(spec.header.skipChapterStart && isChapterStart)) {
        pg.showHeader = true;
        formatRunningBand(spec.header, pi + 1, totalPages, secForPage, spec, pg.headerLeft, pg.headerCenter,
                          pg.headerRight);
      }
      if (wantF && !(spec.footer.skipFirst && pi == 0) && !(spec.footer.skipChapterStart && isChapterStart)) {
        pg.showFooter = true;
        formatRunningBand(spec.footer, pi + 1, totalPages, secForPage, spec, pg.footerLeft, pg.footerCenter,
                          pg.footerRight);
      }
      if (!lastHeading.empty()) currentSection = std::move(lastHeading);
    }
  }
  return pr;
}

}  // namespace tsr
