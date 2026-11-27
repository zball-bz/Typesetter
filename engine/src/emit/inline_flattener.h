// Stage 1 of the decomposed paragraph inline shaper (Spec 04 §1.1):
// InlineFlattener collects reading-order inline records, scans paragraph-wide
// script & quote context (stepping over CtxEntry::Transparent BiDi controls),
// and computes cross-space / junction kerning contexts before line breaking.
#pragma once
#include <string>
#include <string_view>
#include <vector>

#include "emit_internal.h"
#include "../measure/face.h"
#include "../shape/objects.h"
#include "../shape/textrules.h"

namespace tsr {

// Populates AdvanceSpec::KernCtx on word spaces and hyphenation discs between
// words in matching font faces (plan P4-01).
inline void kernContexts(HList& h, Interner& strs, const StyleTable& styles) {
  const u32 n = (u32)h.items.size();
  auto text = [&](const HItem& it) { return strs.get(h.specs[it.aux].str); };
  auto isWord = [&](const HItem& it) {
    if (it.k != IK::Box) return false;
    const RunRec& r = h.runs[it.run];
    return (r.rc == RealizeClass::Plain || r.rc == RealizeClass::Rigid) && h.specs[it.aux].str != 0;
  };
  auto faceOf = [&](const HItem& it) { return faceStyleOf(styles.get(h.runs[it.run].face)); };
  auto lastCp = [&](std::string_view t) -> std::string {
    if (t.empty()) return {};
    u32 cp = utf8PrevCp(t, (u32)t.size());
    if (!kernEligible(cp)) return {};
    u32 i = (u32)t.size();
    while (i > 0 && ((u8)t[i - 1] & 0xC0) == 0x80) i--;
    if (i > 0) i--;
    return std::string(t.substr(i));
  };
  auto firstCp = [&](std::string_view t) -> std::string {
    if (t.empty()) return {};
    u32 i = 0;
    u32 cp = utf8Next(t, i);
    if (!kernEligible(cp)) return {};
    return std::string(t.substr(0, i));
  };
  for (u32 i = 1; i + 1 < n; i++) {
    const HItem& it = h.items[i];
    const bool hyph = it.k == IK::Disc;
    if (!hyph && !(it.k == IK::Glue && it.cls == (u8)GC::Word)) continue;
    const HItem& a = h.items[i - 1];
    const HItem& b = h.items[i + 1];
    if (!isWord(a) || !isWord(b)) continue;
    const FaceStyle fa = faceOf(a);
    if (!(fa == faceOf(b)) || !(fa == faceOf(it))) continue;
    std::string prev = lastCp(text(a));
    std::string next = firstCp(text(b));
    if (prev.empty() || next.empty()) continue;
    AdvanceSpec ks;
    ks.k = AdvanceSpec::KernCtx;
    ks.prev = strs.intern(prev);
    ks.next = strs.intern(next);
    ks.tri = strs.intern(hyph ? prev + next : prev + " " + next);
    if (hyph) {
      h.discs[it.aux].spec = (u32)h.specs.size();
      h.specs.push_back(ks);
    } else {
      ks.str = h.specs[it.aux].str;
      h.specs[it.aux] = ks;
    }
  }
}

enum class PrevClass : u8 { None, Latin, LatinPunct, Cjk, Wide, Punct };

struct InlineRecord {
  const ContentNode* n = nullptr;  // null: paragraph indent
  ICtx ctx;
  StyleId st = 0;
  Span span;
  double px = 0, em = 0;
};

struct InlineFlattener {
  struct Mark {
    const void* key = nullptr;
    u32 at = 0;
  };

  InlineFlattener(const Interner& s, const StyleTable& st) : strs(s), styles(st) {}

  const Interner& strs;
  const StyleTable& styles;
  Flow* recUnit = nullptr;
  std::vector<InlineRecord> recs;
  std::vector<CtxEntry> cx;
  std::vector<Mark> marks;
  size_t markAt = 0;
  bool ambiguous = false;

  static bool alnum(u32 cp) { return isLetter(cp) || ccOf(cp) == CC::Digit; }
  static bool narrowNoStart(u32 cp) {
    const CC c = ccOf(cp);
    return c == CC::CloseN || c == CC::Excl || c == CC::Infix || c == CC::Solidus || c == CC::QuoteN;
  }
  static bool narrowNoEnd(u32 cp) {
    const CC c = ccOf(cp);
    return c == CC::OpenN || c == CC::QuoteN;
  }
  static bool entryWide(const CtxEntry& e) {
    return isAmbQuote(e.cp) || isAmbDashOrEllipsis(e.cp) ? e.wide : isWide(e.cp);
  }
  MarkClass marksOf(StyleId st) const {
    const StrRef lang = styles.get(st).lang;
    return markClassOf(lang ? strs.get(lang) : std::string_view{});
  }
  static std::string errorTextOf(const ContentNode* n, const Interner& s) {
    std::string msg = "\xE2\x9A\xA0 ";  // ⚠
    for (const ArgVal& a : n->args)
      if (a.key == ArgK::message && a.tag == ArgTag::Str) msg += s.get(a.ref);
    return msg;
  }

  void scanText(const void* key, std::string_view s, StyleId st) {
    marks.push_back({key, (u32)cx.size()});
    const MarkClass m = marksOf(st);
    for (u32 i = 0; i < s.size();) {
      const u32 start = i;
      i = clusterEnd(s, i);
      u32 j = start;
      const u32 cp = (u8)s[start] < 0x80 ? (u8)s[start] : utf8Next(s, j);
      if (cp == ' ' || cp == '\t') cx.push_back({CtxEntry::Blank});
      else cx.push_back(ctxChar(cp, m, ambiguous));
    }
  }

  void scanEvidence(const void* key, CtxEntry::K k) {
    marks.push_back({key, (u32)cx.size()});
    cx.push_back({k});
  }

  void scan(const ContentNode* n) {
    switch (kKinds[(u16)n->kind].inl) {
      case InlineShape::Text:
        scanText(n, strs.get(n->str), n->style);
        return;
      case InlineShape::Container:
        for (const ContentNode* k : n->kids) scan(k);
        return;
      case InlineShape::Code:
        scanEvidence(n, CtxEntry::Narrow);
        return;
      case InlineShape::Object:
        scanEvidence(n, objectKind(objectKindOf(n->kind)).lastCC == CC::Alpha ? CtxEntry::Narrow : CtxEntry::Opaque);
        return;
      case InlineShape::Break:
      case InlineShape::Fill:
        cx.push_back({CtxEntry::Opaque});
        return;
      case InlineShape::Error:
        scanText(n, errorTextOf(n, strs), n->style);
        return;
      case InlineShape::Skip:
        return;
      case InlineShape::Unsupported:
        scanEvidence(n, CtxEntry::Narrow);
        return;
    }
  }

  void prepareUnit(std::vector<InlineRecord>& todoOut) {
    cx.clear();
    marks.clear();
    markAt = 0;
    ambiguous = false;
    for (const InlineRecord& r : recs)
      if (r.n) scan(r.n);
    resolveContext(cx, ambiguous);
    todoOut.clear();
    todoOut.swap(recs);
    recUnit = nullptr;
  }

  void clearContext() {
    cx.clear();
    marks.clear();
  }

  u32 contextOf(const void* key) {
    for (size_t k = markAt; k < marks.size(); k++)
      if (marks[k].key == key) {
        markAt = k + 1;
        return marks[k].at;
      }
    return ~0u;
  }

  PrevClass prevAt(u32 at) const {
    if (at == ~0u || at == 0 || at > cx.size()) return PrevClass::None;
    u32 idx = at;
    while (idx > 0 && cx[idx - 1].k == CtxEntry::Transparent) idx--;
    if (idx == 0) return PrevClass::None;
    const CtxEntry& e = cx[idx - 1];
    switch (e.k) {
      case CtxEntry::Blank:
      case CtxEntry::Opaque:
      case CtxEntry::Transparent:
        return PrevClass::None;
      case CtxEntry::Narrow:
        return PrevClass::Latin;
      case CtxEntry::Char:
        if (!entryWide(e)) {
          if (ccOf(e.cp) == CC::Emoji) return PrevClass::Wide;
          return alnum(e.cp) ? PrevClass::Latin : PrevClass::LatinPunct;
        }
        if (isPunctGlyph(e.cp)) return PrevClass::Punct;
        return isAmbDashOrEllipsis(e.cp) || takesAutospace(e.cp) ? PrevClass::Cjk : PrevClass::Wide;
    }
    return PrevClass::None;
  }

  float breakAfterObject(ObjKind k, u32 at) const {
    if (at == ~0u) return 0.0f;
    u32 idx = at + 1;
    while (idx < cx.size() && cx[idx].k == CtxEntry::Transparent) idx++;
    if (idx >= cx.size()) return 0.0f;
    const CtxEntry& e = cx[idx];
    const bool alpha = objectKind(k).lastCC == CC::Alpha;
    switch (e.k) {
      case CtxEntry::Blank:
      case CtxEntry::Opaque:
      case CtxEntry::Transparent:
        return 0.0f;
      case CtxEntry::Narrow:
        return alpha ? kPenInf : 0.0f;
      case CtxEntry::Char: {
        const u32 c = e.cp;
        const bool latinCloser = c == ',' || c == '.' || c == ';' || c == ':' || c == '!' || c == '?' || c == ')' ||
                                 c == ']' || c == '}' || c == '%' || c == '\'' || c == '"';
        if (isClosePunct(c) || noStart(c) || latinCloser) return kPenInf;
        return alpha && !entryWide(e) && ccOf(c) != CC::Emoji ? kPenInf : 0.0f;
      }
    }
    return 0.0f;
  }
};

}  // namespace tsr
