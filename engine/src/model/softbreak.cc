// The soft-break pass (plan P4-02; model/softbreak.h): the tree's inline
// streams in reading order — a block's inline content through its
// containers (styled, seq, link, ref, an inline group) — each one's soft
// breaks resolved with the paragraph context of shape/context.h.
#include "softbreak.h"

#include <algorithm>

#include "../shape/context.h"
#include "../shape/objects.h"
#include "model.h"

namespace tsr {

namespace {

// A stream's pieces in reading order; its character entries are built only
// when one of its texts has a soft break (most streams have none)
struct Stream {
  struct Piece {
    ContentNode* text;  // null: an evidence entry of kind k
    CtxEntry::K k;
  };
  std::vector<Piece> pieces;
  bool soft = false;
  std::vector<CtxEntry> v;
  std::vector<u8> isNl;  // 1 when Blank is a non-pre soft-break newline
  bool ambiguous = false;
  struct Text {
    ContentNode* node;
    std::vector<u32> breaks;  // its soft breaks' entries
  };
  std::vector<Text> texts;
  void evidence(CtxEntry::K k) { pieces.push_back({nullptr, k}); }
  void pushCtx(CtxEntry c, u8 nl = 0) {
    v.push_back(c);
    isNl.push_back(nl);
  }
};

struct Pass {
  Arena& arena;
  Interner& strs;
  const StyleTable& styles;

  // a code or verbatim body: its newlines are its lines
  static bool verbatim(Kind k) {
    const Body b = kKinds[(u16)k].body;
    return b == Body::Code || b == Body::Text;
  }

  void flush(Stream& s) {
    if (!s.soft) {
      s.pieces.clear();
      return;
    }
    for (const Stream::Piece& p : s.pieces) {
      if (p.text) text(p.text, s);
      else s.pushCtx({p.k}, 0);
    }
    s.pieces.clear();
    s.soft = false;
    resolveContext(s.v, s.ambiguous);
    // Classify each Blank entry once in O(N): drop newlines if any non-newline
    // blank exists in the run, if surrounding characters join without space, or
    // past the first soft break of a blank run.
    std::vector<u8> dropNl(s.v.size(), 0);
    for (u32 lo = 0; lo < s.v.size();) {
      if (s.v[lo].k != CtxEntry::Blank) {
        lo++;
        continue;
      }
      u32 hi = lo + 1;
      bool hasNonNl = !s.isNl[lo];
      while (hi < s.v.size() && s.v[hi].k == CtxEntry::Blank) {
        hasNonNl = hasNonNl || !s.isNl[hi];
        hi++;
      }
      bool dropAll = hasNonNl;
      if (!dropAll && lo > 0 && hi < s.v.size()) {
        u32 li = lo;
        while (li > 0 && s.v[li - 1].k == CtxEntry::Transparent) li--;
        u32 ri = hi;
        while (ri < s.v.size() && s.v[ri].k == CtxEntry::Transparent) ri++;
        if (li > 0 && ri < s.v.size()) {
          const CtxEntry& a = s.v[li - 1];
          const CtxEntry& b = s.v[ri];
          dropAll = a.k == CtxEntry::Char && b.k == CtxEntry::Char && joinsWithoutSpace(a.cp, a.wide, b.cp, b.wide);
        }
      }
      for (u32 j = lo; j < hi; j++)
        if (s.isNl[j]) dropNl[j] = (dropAll || j != lo) ? 1 : 0;
      lo = hi;
    }
    for (Stream::Text& t : s.texts) {
      ContentNode* n = t.node;
      auto join = [&](u32 k) {
        return k < t.breaks.size() && t.breaks[k] < dropNl.size() && dropNl[t.breaks[k]] != 0;
      };
      std::string str(strs.get(n->str));
      std::vector<u32> map(n->rawmap, n->rawmap + n->nrawmap);
      const bool mapped = n->srcExact;  // (instantiation gave a mapped text an explicit map)
      rewriteSoftBreaks(str, map, n->span.end - n->span.start, mapped, join);
      n->str = strs.intern(str);
      if (mapped && !map.empty()) {
        u32* m = arena.allocArray<u32>(map.size());
        std::copy(map.begin(), map.end(), m);
        n->rawmap = m;
        n->nrawmap = (u32)map.size();
      } else {
        n->rawmap = nullptr;
        n->nrawmap = 0;
      }
    }
    s.v.clear();
    s.isNl.clear();
    s.texts.clear();
    s.ambiguous = false;
  }

  // kids that are a flow of their own (a note's body, an error's content,
  // a block's), each inline run of them a stream
  void apart(const ContentNode* n) {
    Stream inner;
    for (ContentNode* k : n->kids) walk(k, inner);
    flush(inner);
  }

  void text(ContentNode* n, Stream& s) {
    const std::string_view str = strs.get(n->str);
    const Styling& st = styles.get(n->style);
    const bool pre = st.space == SPACE_PRE;
    const MarkClass marks = markClassOf(st.lang ? strs.get(st.lang) : std::string_view{});
    Stream::Text t{n, {}};
    for (u32 i = 0; i < str.size();) {
      const u32 start = i;
      i = clusterEnd(str, i);
      u32 j = start;
      const u32 cp = utf8Next(str, j);
      // (plan P5-02, fuzz finding) every newline byte is a soft break, as the
      // rewrite counts them — also one inside a cluster ("\r\n" is one)
      const u32 nls = (u32)std::count(str.begin() + start, str.begin() + i, '\n');
      if (nls > 0) {
        for (u32 k = 0; k < nls; k++) {
          if (!pre) t.breaks.push_back((u32)s.v.size());
          s.pushCtx({CtxEntry::Blank}, pre ? 0 : 1);
        }
      } else if (cp == ' ' || cp == '\t') {
        s.pushCtx({CtxEntry::Blank}, 0);
      } else {
        s.pushCtx(ctxChar(cp, marks, s.ambiguous), 0);
      }
    }
    if (!t.breaks.empty()) s.texts.push_back(std::move(t));
  }

  void walk(ContentNode* n, Stream& s) {
    if (verbatim(n->kind)) {  // inline code is Latin-class evidence; walk margin/tag slots apart
      if (kKinds[(u16)n->kind].inl == InlineShape::Code) s.evidence(CtxEntry::Narrow);
      for (ContentNode* k : n->kids) {
        const SlotId sl = slotOf(k, strs);
        if (sl == SlotId::Margin && slotOn(sl, n->kind)) {
          for (ContentNode* mk : k->kids) {
            Stream inner;
            walk(mk, inner);
            flush(inner);
          }
        } else if (sl == SlotId::Tag && slotOn(sl, n->kind)) {
          Stream inner;
          walk(k, inner);
          flush(inner);
        }
      }
      return;
    }
    if (n->kind == Kind::graphic) {
      flush(s);
      for (ContentNode* k : n->kids) {
        Stream inner;
        walk(k, inner);
        flush(inner);
      }
      return;
    }
    if (levelOf(n->kind) == Level::Block) {  // a block ends the stream; its inline content is one
      flush(s);
      apart(n);
      return;
    }
    switch (kKinds[(u16)n->kind].inl) {
      case InlineShape::Text:
        s.pieces.push_back({n, CtxEntry::Char});
        if (styles.get(n->style).space != SPACE_PRE)
          s.soft = s.soft || strs.get(n->str).find('\n') != std::string_view::npos;
        return;
      case InlineShape::Container:
        for (ContentNode* k : n->kids) walk(k, s);
        return;
      case InlineShape::Code:
        s.evidence(CtxEntry::Narrow);
        return;
      case InlineShape::Object:
        s.evidence(objectKind(objectKindOf(n->kind)).lastCC == CC::Alpha ? CtxEntry::Narrow : CtxEntry::Opaque);
        return;
      case InlineShape::Break:
      case InlineShape::Fill:
        s.evidence(CtxEntry::Opaque);
        return;
      case InlineShape::Error:  // its box (⚠ message) in the stream, what it wraps apart
        s.evidence(CtxEntry::Narrow);
        apart(n);
        return;
      case InlineShape::Skip:  // nothing in the line; an index entry's text is apart
        apart(n);
        return;
      case InlineShape::Unsupported:  // a footnote: its marker in the line, its body apart
        s.evidence(CtxEntry::Narrow);
        apart(n);
        return;
    }
  }
};

}  // namespace

void resolveSoftBreaks(ContentNode* root, Arena& arena, Interner& strs, const StyleTable& styles) {
  Pass p{arena, strs, styles};
  Stream s;
  p.walk(root, s);
  p.flush(s);
}

}  // namespace tsr
