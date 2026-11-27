// TextRules (plan P1-11; design T5 TextRules, D-X04): the one character
// classifier. Every script-, punctuation- or width-dependent decision of the
// engine asks it — emit's CJK/Latin/punctuation split, the line join, the
// grid columns, the snap runs, the kern cutoff — instead of carrying its own
// ranges. The table is generated (tools/ucdc.mjs → engine/gen/textrules.h)
// from the rules (plan P4-05: engine/rules/locale/default.def, RULES_VERSION
// 1 — und's UCD-derived classes, the en and zh-Hans sections; compat.def,
// RULES_VERSION 0, stays as rules-diff's reference) and the pinned UCD 17.0.0
// columns (UAX #29 grapheme break, Extended_Pictographic, UAX #11).
#pragma once
#include <algorithm>
#include <iterator>
#include "../../gen/textrules.h"
#include "../support/support.h"

namespace tsr {

struct CpInfo {
  CC cc;
  GCB gcb;
  EAW eaw;
  bool extPict;
  bool kern;  // may kern across a space with its neighbour
};

namespace textrules_detail {
template <class R, size_t N>
inline const R& rangeOf(const R (&t)[N], u32 cp) {
  size_t lo = 0, hi = N;  // the last range starting at or before cp
  while (hi - lo > 1) {
    size_t mid = (lo + hi) / 2;
    if (t[mid].start <= cp) lo = mid;
    else hi = mid;
  }
  return t[lo];
}
// (plan P4-05) the class table: two loads (RULES_VERSION 1's classes are
// thousands of ranges — a search per character would cost the shaper)
inline u8 packed(u32 cp) {
  if (cp >= 0x110000) cp = 0xFFFD;
  return kCCBlocks[kCCIndex[cp >> 7]][cp & 127];
}
}  // namespace textrules_detail

inline CC ccOf(u32 cp) { return (CC)(textrules_detail::packed(cp) >> 1); }
inline CpInfo cpInfo(u32 cp) {
  u8 c = textrules_detail::packed(cp);
  u8 u = textrules_detail::rangeOf(kUcdRanges, cp).v;
  return {(CC)(c >> 1), (GCB)(u & 15), (EAW)((u >> 4) & 7), (u & 128) != 0, (c & 1) != 0};
}
inline u8 ccFlags(u32 cp) { return kCCFlags[(u8)ccOf(cp)]; }

// the class columns (RULES_VERSION 1: engine/rules/locale/default.def)
inline bool isWide(u32 cp) { return ccFlags(cp) & kCC_wide; }               // set solid as CJK
inline bool isPunctGlyph(u32 cp) { return ccFlags(cp) & kCC_punct; }        // a glyph with blanks
inline bool isOpenPunct(u32 cp) { return ccFlags(cp) & kCC_open; }          // clreq opening punctuation
inline bool isClosePunct(u32 cp) { return ccFlags(cp) & kCC_close; }        // clreq closing punctuation
inline bool noStart(u32 cp) { return ccFlags(cp) & kCC_nostart; }           // never at a line start (禁则)
inline bool takesAutospace(u32 cp) { return ccFlags(cp) & kCC_autospace; }  // CJK–Latin glue beside it
inline bool ambWide(u32 cp) { return ccFlags(cp) & kCC_ambwide; }           // sets an ambiguous neighbour CJK
inline bool isIdeo(u32 cp) { return isWide(cp) && !isPunctGlyph(cp); }      // a CJK letter (a box)
inline bool joinsWide(u32 cp) { return ccFlags(cp) & kCC_joins; }           // a line join between two is seamless
inline bool kernEligible(u32 cp) { return textrules_detail::packed(cp) & 1; }
// (plan P4-05) a code grid's column width: UAX #11 wide or fullwidth
inline bool eawWide(u32 cp) {
  const EAW w = cpInfo(cp).eaw;
  return w == EAW::W || w == EAW::F;
}
inline bool isAmbQuote(u32 cp) {
  CC c = ccOf(cp);
  return c == CC::AmbOpenQuote || c == CC::AmbCloseQuote;
}
inline bool isAmbDashOrEllipsis(u32 cp) {
  CC c = ccOf(cp);
  return c == CC::AmbDash || c == CC::AmbEllipsis;
}

// (plan P4-04; Spec 04 §2.1) regional punctuation blanks (em, its class's)
inline PunctLocale punctLocaleOf(std::string_view tag) {
  if (tag.empty()) return PunctLocale::ZhHans;
  auto eqi = [](std::string_view a, std::string_view b) {
    if (a.size() != b.size()) return false;
    for (size_t i = 0; i < a.size(); i++)
      if ((unsigned char)(a[i] >= 'A' && a[i] <= 'Z' ? a[i] + 32 : a[i]) !=
          (unsigned char)(b[i] >= 'A' && b[i] <= 'Z' ? b[i] + 32 : b[i]))
        return false;
    return true;
  };
  const size_t sep = tag.find_first_of("-_");
  const std::string_view primary = tag.substr(0, sep);
  if (eqi(primary, "ja")) return PunctLocale::Ja;
  if (eqi(primary, "ko")) return PunctLocale::Ko;
  if (eqi(primary, "zh") && sep != std::string_view::npos) {
    std::string_view rest = tag.substr(sep + 1);
    while (!rest.empty()) {
      const size_t nx = rest.find_first_of("-_");
      const std::string_view sub = rest.substr(0, nx);
      if (eqi(sub, "Hant") || eqi(sub, "TW") || eqi(sub, "HK") || eqi(sub, "MO"))
        return PunctLocale::ZhHant;
      if (eqi(sub, "Hans") || eqi(sub, "CN") || eqi(sub, "SG"))
        return PunctLocale::ZhHans;
      if (nx == std::string_view::npos) break;
      rest.remove_prefix(nx + 1);
    }
  }
  return PunctLocale::ZhHans;
}
inline Blank blankOfCC(u8 cc, PunctLocale loc = PunctLocale::ZhHans) {
  return kLocaleBlanks[(size_t)loc < (size_t)PunctLocale::N ? (size_t)loc : 0][cc < (u8)CC::N ? cc : (u8)CC::Other];
}
inline Blank blankOf(u32 cp, PunctLocale loc = PunctLocale::ZhHans) {
  return blankOfCC((u8)ccOf(cp), loc);
}

inline bool isBidiControl(u32 cp) { return ccOf(cp) == CC::BidiControl; }

// Single source of truth for code-grid wide-column classification (Spec 04 §2.2/2.3)
inline bool isGridWide(u32 cp) { return eawWide(cp); }
inline bool isClusterGridWide(std::string_view cluster) {
  if (cluster.empty()) return false;
  u32 i = 0;
  const u32 cp = utf8Next(cluster, i);
  return isGridWide(cp) || ccOf(cp) == CC::Emoji;
}

// Canonical combining class & NFC primary composition for NFD words before hyphenation
inline u8 cccOf(u32 cp) {
  if (cp < 0x0300) return 0;
  const CccEntry* m = std::lower_bound(std::begin(kCcc), std::end(kCcc), cp,
                                       [](const CccEntry& e, u32 c) { return e.cp < c; });
  return m != std::end(kCcc) && m->cp == cp ? m->ccc : 0;
}
inline u32 nfcComposePair(u32 a, u32 b) {
  const NfcPair* m = std::lower_bound(std::begin(kNfcPairs), std::end(kNfcPairs), NfcPair{a, b, 0},
                                      [](const NfcPair& p, const NfcPair& k) {
                                        return p.a != k.a ? p.a < k.a : p.b < k.b;
                                      });
  return m != std::end(kNfcPairs) && m->a == a && m->b == b ? m->out : 0;
}
inline u32 nfcComposeCluster(std::string_view cluster) {
  u32 cps[16];
  size_t n = 0;
  for (u32 i = 0; i < cluster.size();) {
    if (n >= 16) return 0;
    cps[n++] = utf8Next(cluster, i);
  }
  if (n == 0) return 0;
  if (n == 1) return cps[0];
  if (cccOf(cps[0]) != 0) return 0;
  for (size_t i = 2; i < n; i++) {
    const u32 key = cps[i];
    const u8 kc = cccOf(key);
    size_t j = i;
    while (j > 1 && cccOf(cps[j - 1]) > kc) {
      cps[j] = cps[j - 1];
      j--;
    }
    cps[j] = key;
  }
  u32 base = cps[0];
  u8 lastCcc = 0;
  for (size_t i = 1; i < n; i++) {
    const u8 c = cccOf(cps[i]);
    if (c == 0) return 0;
    const u32 comp = (lastCcc == 0 || lastCcc < c) ? nfcComposePair(base, cps[i]) : 0;
    if (!comp) return 0;
    base = comp;
  }
  return base;
}

// (plan P4-04) the defined advance (the rules' ADVANCE rows) that starts at
// byte i of s (whose first codepoint is `first`), the longest: its entry
// and, in end, the byte after it; null when none does
inline const DefinedAdvance* definedAdvanceAt(std::string_view s, u32 i, u32 first, u32& end) {
  for (const DefinedAdvance& d : kDefinedAdvances) {
    if (d.seq[0] != first) continue;  // (the common case: no row starts with it)
    u32 j = i, k = 0;
    while (k < d.len && j < s.size() && utf8Next(s, j) == d.seq[k]) k++;
    if (k == d.len) {
      end = j;
      return &d;
    }
  }
  return nullptr;
}

// (plan P4-02) a letter or digit — what an apostrophe sits between (UAX
// #29 MidLetter): the Alpha and Digit classes (plan P4-05)
inline bool isWordChar(u32 cp) {
  const CC c = ccOf(cp);
  return c == CC::Alpha || c == CC::Digit;
}

// (plan P4-06) a letter (UCD General_Category L*) — what a word's core is
// made of, between which an explicit hyphen is a break (ExHyphen)
inline bool isLetter(u32 cp) {
  if (cp < 0x80) return ((cp | 0x20) - 'a') < 26;
  const u32* e = std::upper_bound(std::begin(kLetterEdges), std::end(kLetterEdges), cp);
  return (e - std::begin(kLetterEdges)) & 1;
}
// its simple lowercase mapping (UnicodeData.txt; itself when it has none)
inline u32 lowerOf(u32 cp) {
  if (cp < 0x80) return cp - 'A' < 26 ? cp + 32 : cp;
  const CaseMap* m = std::lower_bound(std::begin(kLower), std::end(kLower), cp,
                                      [](const CaseMap& a, u32 c) { return a.from < c; });
  return m != std::end(kLower) && m->from == cp ? m->to : cp;
}
// (plan P4-06) an explicit hyphen: U+002D (the HyphenMinus class) or U+2010
inline bool isHyphenChar(u32 cp) { return cp == 0x2010 || ccOf(cp) == CC::HyphenMinus; }
// the emergency table's separator starting at byte i of s (whose first
// codepoint is `first`): its sides (1 before, 2 after; 0: none) and, in
// end, the byte after it
inline u8 emergencySepAt(std::string_view s, u32 i, u32 first, u32& end) {
  for (const EmergencySep& e : kEmergencySeps) {
    if (e.seq[0] != first) continue;
    u32 j = i, k = 0;
    while (k < e.len && j < s.size() && utf8Next(s, j) == e.seq[k]) k++;
    if (k == e.len) {
      end = j;
      return e.side;
    }
  }
  return 0;
}

// (plan P4-02; design T5) a soft break between two characters reads as
// nothing iff both join seamlessly: the joining classes (ideographs, wide
// punctuation, the em dash and the ellipsis — D-L03), and an ambiguous quote
// its context sets wide; else as a space
inline bool joinsWithoutSpace(u32 prev, bool prevWide, u32 next, bool nextWide) {
  auto joins = [](u32 cp, bool wide) { return joinsWide(cp) || (wide && isAmbQuote(cp)); };
  return joins(prev, prevWide) && joins(next, nextWide);
}

// (plan P4-02) the end of the extended grapheme cluster starting at byte i
// (UAX #29 GB3–GB13; the Indic conjunct rule GB9c is not applied). A space
// or a tab is a cluster of its own whatever follows it: it is a glue, not a
// glyph.
namespace textrules_detail {
// a codepoint no grapheme rule joins to its neighbour: below U+0300 (no
// marks, no Prepend, no ZWJ, no regional indicator) other than CR, and the
// CJK Unified Ideographs (GCB Other, not pictographic) — the common case,
// decided without the tables
inline bool clusterSimple(u32 cp) { return (cp < 0x300 && cp != '\r') || (cp >= 0x4E00 && cp < 0xA000); }
[[gnu::noinline]] inline u32 clusterEndSlow(std::string_view s, u32 i) {
  u32 j = i;
  const u32 first = utf8Next(s, j);
  if (first == ' ' || first == '\t' || j >= s.size()) return j;
  if (clusterSimple(first)) {
    u32 k = j;
    if (clusterSimple(utf8Next(s, k))) return j;
  }
  CpInfo a = cpInfo(first);
  bool pict = a.extPict;  // ExtPict Extend* so far (GB11)
  bool zwj = false;       // … followed by a ZWJ
  u32 ri = a.gcb == GCB::Regional_Indicator ? 1 : 0;
  while (j < s.size()) {
    u32 k = j;
    const u32 cp = utf8Next(s, k);
    const CpInfo b = cpInfo(cp);
    const GCB x = a.gcb, y = b.gcb;
    bool join;
    if (x == GCB::CR && y == GCB::LF) join = true;                                            // GB3
    else if (x == GCB::Control || x == GCB::CR || x == GCB::LF) join = false;                 // GB4
    else if (y == GCB::Control || y == GCB::CR || y == GCB::LF) join = false;                 // GB5
    else if (x == GCB::L && (y == GCB::L || y == GCB::V || y == GCB::LV || y == GCB::LVT)) join = true;  // GB6
    else if ((x == GCB::LV || x == GCB::V) && (y == GCB::V || y == GCB::T)) join = true;      // GB7
    else if ((x == GCB::LVT || x == GCB::T) && y == GCB::T) join = true;                      // GB8
    else if (y == GCB::Extend || y == GCB::ZWJ || y == GCB::SpacingMark) join = true;          // GB9, GB9a
    else if (x == GCB::Prepend) join = true;                                                  // GB9b
    else if (zwj && b.extPict) join = true;                                                   // GB11
    else if (x == GCB::Regional_Indicator && y == GCB::Regional_Indicator) join = ri % 2 == 1;  // GB12, GB13
    else join = false;
    if (!join) break;
    zwj = y == GCB::ZWJ && pict;
    pict = b.extPict || (pict && y == GCB::Extend);
    ri = y == GCB::Regional_Indicator ? ri + 1 : 0;
    a = b;
    j = k;
  }
  return j;
}
}  // namespace textrules_detail
inline u32 clusterEnd(std::string_view s, u32 i) {
  const u8 b = (u8)s[i];
  // ASCII followed by ASCII (not CR LF): one byte, decided inline
  if (b < 0x80 && (i + 1 >= s.size() || ((u8)s[i + 1] < 0x80 && b != '\r'))) return i + 1;
  // a character of U+4000–U+9FFF (lead bytes E4–E9: GCB Other, never
  // pictographic) followed by ASCII or another of them: three bytes
  if (b >= 0xE4 && b <= 0xE9 && i + 3 <= s.size() && ((u8)s[i + 1] & 0xC0) == 0x80 && ((u8)s[i + 2] & 0xC0) == 0x80) {
    if (i + 3 == s.size()) return i + 3;
    const u8 n = (u8)s[i + 3];
    if (n < 0x80 || (n >= 0xE4 && n <= 0xE9)) return i + 3;
  }
  return textrules_detail::clusterEndSlow(s, i);
}

}  // namespace tsr
