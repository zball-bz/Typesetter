#include "grid.h"

#include <algorithm>

#include "../shape/textrules.h"

namespace tsr {

namespace {
// Code grids treat spaces as fixed cells rather than word glues, so combining
// Extend / SpacingMark / ZWJ codepoints attach to a preceding space (UAX #29 GB9).
u32 gridClusterEnd(std::string_view s, u32 pos) {
  u32 nx = clusterEnd(s, pos);
  while (pos < s.size() && s[pos] == ' ' && nx < s.size()) {
    u32 probe = nx;
    const GCB gcb = cpInfo(utf8Next(s, probe)).gcb;
    if (gcb != GCB::Extend && gcb != GCB::SpacingMark && gcb != GCB::ZWJ) break;
    nx = clusterEnd(s, nx);
  }
  return nx;
}
}  // namespace

std::vector<GridRow> wrapGridLine(std::string_view joined, const std::vector<std::pair<u32, u32>>& hang, i32 cols,
                                  i32 latinAtoms, i32 cjkCols, const GridParams& gp) {
  std::vector<GridRow> rows;
  if (cols <= 0 || joined.empty()) {
    rows.push_back({0, (u32)joined.size(), 0});
    return rows;
  }
  const i32 minCols = gp.minCols;
  // (plan P5-02) its break characters, by code point (any script's)
  std::vector<u32> breakCps;
  for (u32 i = 0; i < gp.breakAfter.size();) breakCps.push_back(utf8Next(gp.breakAfter, i));
  auto breakAfter = [&](u32 cp) { return std::find(breakCps.begin(), breakCps.end(), cp) != breakCps.end(); };
  // hanging base: the logical line's own leading whitespace columns
  i32 leadChars = 0;
  while ((size_t)leadChars < joined.size() && (joined[leadChars] == ' ' || joined[leadChars] == '\t')) leadChars++;
  const i32 leadCols = leadChars * latinAtoms;  // in atom units
  auto contColsAt = [&](u32 breakByte) -> u16 {
    i32 cc = leadCols / latinAtoms + gp.contIndent;
    // comment-aware (verbatim-design §4): a break inside a comment run
    // aligns the continuation to the comment's CONTENT column
    for (auto [cs, ce] : hang) {
      if (!gp.commentAware) break;
      if (breakByte <= cs || breakByte > ce) continue;
      i32 col = 0;  // the column of the comment start
      u32 pb = 0;
      while (pb < cs) {
        const u32 npb = gridClusterEnd(joined, pb);
        col += isClusterGridWide(joined.substr(pb, npb - pb)) ? cjkCols : latinAtoms;
        pb = npb;
      }
      // lead-in: its opening marks (// # -- ；…: neither a word's characters
      // nor a space, any script's) and one space, in columns
      u32 q2 = cs;
      i32 lead = 0;
      while (q2 < ce) {
        u32 cpIter = q2;
        const u32 cp2 = utf8Next(joined, cpIter);
        if (cp2 == ' ' || isWordChar(cp2) || isIdeo(cp2)) break;
        const u32 nx = gridClusterEnd(joined, q2);
        lead += isClusterGridWide(joined.substr(q2, nx - q2)) ? cjkCols / latinAtoms : 1;
        q2 = nx;
      }
      if (q2 < ce && joined[q2] == ' ') lead++;
      cc = col / latinAtoms + lead;
      break;
    }
    const i32 colCap = cols / latinAtoms;
    if (cc > colCap - minCols) cc = colCap > minCols ? colCap - minCols : 0;
    if (cc < 0) cc = 0;
    return (u16)cc;
  };
  u32 lo = 0;
  u16 nextCont = 0;
  while (lo < joined.size()) {
    i32 avail = rows.empty() ? cols : cols - (i32)nextCont * latinAtoms;
    if (avail < minCols * latinAtoms) avail = minCols * latinAtoms;
    u32 p = lo;
    i32 col = 0;
    u32 lastBrk = 0;
    while (p < joined.size()) {
      const u32 q = gridClusterEnd(joined, p);
      u32 cpIter = p;
      const u32 cp = utf8Next(joined, cpIter);
      const i32 w = isClusterGridWide(joined.substr(p, q - p)) ? cjkCols : latinAtoms;
      if (col + w > avail) break;
      col += w;
      p = q;
      if (breakAfter(cp)) {
        lastBrk = p;  // break AFTER the boundary
      } else if ((isWide(cp) && !isOpenPunct(cp)) || ccOf(cp) == CC::Emoji) {
        // CJK & Emoji wrap between clusters (clreq/kinsoku).
        u32 r = q;
        const u32 nx = q < joined.size() ? utf8Next(joined, r) : 0;
        if (!(nx && (isClosePunct(nx) || noStart(nx)))) lastBrk = p;
      }
    }
    if (p >= joined.size()) {
      rows.push_back({lo, (u32)joined.size(), nextCont});
      break;
    }
    u32 cut = lastBrk > lo ? lastBrk : p;
    if (cut <= lo) cut = gridClusterEnd(joined, lo);  // guarantee full-cluster progress on pathological input
    // trailing spaces stay in the ROW (not swallowed between slices): the
    // copy rebuild must be byte-lossless, and pre whitespace at a ragged
    // row's end is invisible anyway
    u32 ext = cut;
    while (ext < joined.size() && joined[ext] == ' ') {
      const u32 nx = gridClusterEnd(joined, ext);
      if (nx != ext + 1) break;
      ext = nx;
    }
    rows.push_back({lo, ext, nextCont});
    nextCont = contColsAt(cut);  // the NEXT row's indent
    lo = ext;
  }
  if (rows.empty()) rows.push_back({0, 0, 0});
  return rows;
}

i32 gridLineCols(std::string_view text, i32 cjkCols) {
  i32 cols = 0;
  for (u32 p = 0; p < (u32)text.size();) {
    const u32 q = gridClusterEnd(text, p);
    cols += isClusterGridWide(text.substr(p, q - p)) ? cjkCols : 1;
    p = q;
  }
  return cols;
}

}  // namespace tsr
