// Normal form of the content tree (plans P0-07, P2-11; design T2 S3/S8). It
// runs once, right after instantiation, driven by the schema's level classes
// and body models. A node's kids sit at a position its body model gives:
// Blocks (doc, item, quote; a block-level group), Inline (para, heading,
// link, term, entry; an inline group; an inline note or cell body — plan
// P2-16 made a cell's body blocks, mixed like a note's), or Opaque (code and
// verbatim text, data, none) — a `position` body (group, styled, seq,
// when, each) takes the node's own position. Effective levels: Transparent
// kinds (styled, seq) take their kids' (block when one of them is), Adaptive
// kinds (group, term, error, raw, image) fit either position, Trivia never
// counts.
//   (N1, the display-math fallback to inline, is gone: plan P3-17 — display
//                  math splits a paragraph as any block does, D-I02)
//   N2 unwrap:     a paragraph whose only child is block/adaptive-level IS
//                  that block (a #toc / #codeblock(…) splice, a display
//                  formula alone)
//   N3 blocks:     a seq holding a block (a multi-block content body, plan
//                  P1-08) takes its place among its siblings; a paragraph
//                  that is only such a seq is those blocks; at a Blocks
//                  position a paragraph of only empty text vanishes
//   N4 anon para:  at a Blocks position a maximal run of inline-level kids
//                  is one paragraph (an inline group at block level, a
//                  splice of text among blocks)
//   N5 split:      (plan P3-17, D-I02) a paragraph at a Blocks position
//                  holding a block splits around it: [para, block,
//                  para{cont}] — (plan P3-29, D-S11: display lines one
//                  after the other, two or more, are one equations block)
//                  the continuation without a first-line
//                  indent or the space before a paragraph; a block in any
//                  other Inline position (a heading, a link, an inline
//                  group) is an error{block-in-inline} around it
//   N6 models:     a list's kids are items, a table's rows, a row's cells,
//                  an equations block's display formulas (plan P2-16): any
//                  other child is an error{content-model} around it
// A child in a slot its parent takes (plan P2-16; schema "slots": a code
// block's margin, a reference's extra, a block's tag) is a part, not
// content: no rule moves, wraps or checks it, and its own kids sit at the
// slot's model.
#include "model.h"

#include "../elements/registry.h"

#include <unordered_map>

namespace tsr {

namespace {
enum class Pos : u8 { Blocks, Inline, Opaque };

// nothing in it: empty text, or a sequence of nothing (a splice that
// rendered nothing — #use(…), plan P3-31)
bool emptyContent(const ContentNode* k, const Interner& strs) {
  if (k->kind == Kind::text) return strs.get(k->str).empty();
  if (k->kind != Kind::seq) return false;
  for (const ContentNode* c : k->kids)
    if (!emptyContent(c, strs)) return false;
  return true;
}

// blanks only (spaces, tabs, soft breaks)
bool blankText(std::string_view s) {
  return s.find_first_not_of(" \t\n") == std::string_view::npos;
}
bool emptyPara(const ContentNode* p, const Interner& strs) {
  if (p->kind != Kind::para) return false;
  for (const ContentNode* k : p->kids)
    if (!emptyContent(k, strs)) return false;
  return true;
}

// the position a node's kids sit at. A note's body and a table cell's
// (plan P2-16: blocks) are mixed (design T2: Mixed): inline content — the
// flow that places it makes its paragraph, a cell is its line — or blocks
// the position a body model gives (Position: the node's own)
Pos posOf(Body b, Pos own) {
  switch (b) {
    case Body::Blocks:
    case Body::Items:
    case Body::Rows:
    case Body::Cells: return Pos::Blocks;
    case Body::Inline: return Pos::Inline;
    case Body::Position: return own;
    case Body::None:
    case Body::Code:
    case Body::Data:
    case Body::Text: return Pos::Opaque;
  }
  return Pos::Opaque;
}

struct Norm {
  Arena& arena;
  Interner& strs;
  DiagSink& diags;
  const Registry* reg = nullptr;
  AmbientMap* topAmbient = nullptr;
  std::unordered_map<const ContentNode*, Level> effCache = {};

  // cached effective level: Transparent kinds take their kids' (block if any,
  // or adaptive if holding only adaptive/whitespace kids)
  Level effLevel(const ContentNode* n, int depth = 0) {
    const Level l = levelOf(n->kind);
    if (l != Level::Transparent) return l;
    if (depth >= 256) return Level::Inline;
    auto it = effCache.find(n);
    if (it != effCache.end()) return it->second;
    Level res = Level::Inline;
    bool hasAdaptive = false;
    bool hasInl = false;
    for (const ContentNode* k : n->kids) {
      const Level lk = effLevel(k, depth + 1);
      if (lk == Level::Block) {
        res = Level::Block;
        break;
      }
      if (lk == Level::Adaptive) {
        hasAdaptive = true;
      } else if (lk == Level::Inline && !emptyContent(k, strs) &&
                 (k->kind != Kind::text || !blankText(strs.get(k->str)))) {
        hasInl = true;
      }
    }
    if (res != Level::Block && hasAdaptive && !hasInl) res = Level::Adaptive;
    return effCache[n] = res;
  }

  // a seq holding a block or adaptive content: a sequence of blocks
  bool blockSeq(const ContentNode* n) {
    if (n->kind != Kind::seq) return false;
    for (const ContentNode* k : n->kids) {
      const Level l = effLevel(k);
      if (l == Level::Block || l == Level::Adaptive) return true;
    }
    return false;
  }

  Pos kidsPos(const ContentNode* n, Pos own) {
    if (n->kind == Kind::note || n->kind == Kind::tcell) {
      for (const ContentNode* k : n->kids)
        if (effLevel(k) == Level::Block) return Pos::Blocks;
      return Pos::Inline;
    }
    return posOf((u16)n->kind < KIND_COUNT ? kKinds[(u16)n->kind].body : Body::None, own);
  }

  size_t made = 0;
  // a wrapper it makes takes the cascade at its place (settleMade, plan P3-01)
  ContentNode* mk(Kind k, Span sp) {
    ContentNode* n = arena.make<ContentNode>();
    n->kind = k;
    n->span = sp;
    n->props = ~0u;  // kPropsUnset (model/cascade.h)
    n->env = ~0u;    // kEnvUnset: its parent's
    made++;
    return n;
  }
  static bool checked(Kind k) {
    return k == Kind::list || k == Kind::terms || k == Kind::table || k == Kind::trow || k == Kind::equations;
  }
  // N6: what a checked model admits
  static bool admits(Kind parent, Kind kid) {
    switch (parent) {
      case Kind::list:
      case Kind::terms: return kid == Kind::item;  // (plan P3-34)
      case Kind::table: return kid == Kind::trow;
      case Kind::trow: return kid == Kind::tcell;
      case Kind::equations: return kid == Kind::mathblock;
      case Kind::doc: case Kind::para: case Kind::heading: case Kind::item: case Kind::quote:
      case Kind::codeblock: case Kind::rule: case Kind::group: case Kind::tcell: case Kind::term:
      case Kind::collect: case Kind::mathblock: case Kind::error: case Kind::comment: case Kind::text:
      case Kind::styled: case Kind::link: case Kind::code: case Kind::ref: case Kind::mathinline:
      case Kind::raw: case Kind::hardbreak: case Kind::seq: case Kind::image: case Kind::note:
      case Kind::field: case Kind::event: case Kind::entry: case Kind::slot: case Kind::when:
      case Kind::each: case Kind::math: case Kind::mathsrc: case Kind::fill: case Kind::decl_mark:
      case Kind::graphic:
        return true;
    }
  }

  Span spanOf(const std::vector<ContentNode*>& list, Span fallback) const {
    Span sp{};
    bool any = false;
    for (const ContentNode* x : list) {
      if (x->span.empty()) continue;
      if (!any) {
        sp = x->span;
        any = true;
      } else {
        sp.start = std::min(sp.start, x->span.start);
        sp.end = std::max(sp.end, x->span.end);
      }
    }
    return any ? sp : fallback;
  }

  void propagateAmbient(const ContentNode* from, ContentNode* to) {
    if (!topAmbient || topAmbient->empty() || from == to) return;
    if (auto it = topAmbient->find(from); it != topAmbient->end() && !topAmbient->count(to))
      topAmbient->emplace(to, it->second);
  }

  bool hasInlineContent(const ContentNode* s, int depth = 0) {
    if (depth >= 256) return false;
    if (s->kind == Kind::seq) {
      for (const ContentNode* c : s->kids)
        if (hasInlineContent(c, depth + 1)) return true;
      return false;
    }
    const Level l = effLevel(s);
    return l == Level::Inline && !emptyContent(s, strs) &&
           (s->kind != Kind::text || !blankText(strs.get(s->str)));
  }

  void transferFirstAttrs(const ContentNode* p, ContentNode* blk, ClassId insideCls) {
    bool dirtyClass = false;
    for (const ArgVal& a : p->args) {
      if (a.key == ArgK::label) {
        if (!attr(blk, ArgK::label)) blk->args.push_back(a);
      } else if (a.key == ArgK::role) {
        if (!attr(blk, ArgK::role)) {
          blk->args.push_back(a);
          dirtyClass = true;
        }
      } else if (a.key == ArgK::class_ && a.tag == ArgTag::Str) {
        ArgVal* curCls = nullptr;
        for (ArgVal& b : blk->args)
          if (b.key == ArgK::class_) { curCls = &b; break; }
        if (!curCls) {
          blk->args.push_back(a);
          dirtyClass = true;
        } else if (curCls->tag == ArgTag::Str) {
          StrRef next = mergeClasses(strs, curCls->ref, strs.get(a.ref));
          if (next != curCls->ref) {
            curCls->ref = next;
            dirtyClass = true;
          }
        }
      } else if (a.key == ArgK::ext) {
        if (!extAttr(blk, a.name)) {
          blk->args.push_back(a);
          dirtyClass = true;
        }
      }
    }
    propagateAmbient(p, blk);
    if (dirtyClass) {
      if (reg) blk->cls = reg->classify(blk, insideCls, strs);
      blk->props = ~0u;  // kPropsUnset: settleMade re-folds style & props with transferred role/class
      made++;
    }
  }

  // expand blockSeqs within a paragraph before splitting around blocks
  void expandSeqs(const ContentNode* p, ContentNode* k, std::vector<ContentNode*>& flat, int depth = 0) {
    if (depth < 256 && !part(k, p) && blockSeq(k)) {
      for (ContentNode* c : k->kids) expandSeqs(p, c, flat, depth + 1);
      return;
    }
    flat.push_back(k);
  }

  // N5 (plan P3-17, D-I02): a paragraph holding blocks among its inline
  // kids, as its runs and the blocks in order: the first run is the
  // paragraph itself (its label, its props), the runs after a block its
  // continuations (cont: no indent, no space before); a run of only empty
  // text is no paragraph. false: no block in it
  bool splitPara(ContentNode* p, std::vector<ContentNode*>& out, ClassId insideCls) {
    bool any = false;
    for (const ContentNode* k : p->kids) any = any || (effLevel(k) == Level::Block && !part(k, p));
    if (!any) return false;
    std::vector<ContentNode*> flat;
    flat.reserve(p->kids.size());
    for (ContentNode* k : p->kids) expandSeqs(p, k, flat);
    std::vector<ContentNode*> run;
    bool first = true;
    bool firstSent = false;
    auto flush = [&] {
      bool content = false;
      for (const ContentNode* k : run)
        content = content || (levelOf(k->kind) != Level::Trivia &&
                              (k->kind != Kind::text || strs.get(k->str).find_first_not_of(" \t\n") != std::string_view::npos));
      if (content) {
        ContentNode* q = p;
        if (!first) {  // the same paragraph, continued: its style, rules (settleMade resolves props)
          q = mk(Kind::para, spanOf(run, p->span));
          q->style = p->style;
          q->scope = p->scope;
          q->env = p->env;
          q->props = ~0u;
          q->declEpoch = p->declEpoch;
          q->args.push_back({ArgK::cont, ArgTag::Bool, 1, 0});
          for (const ArgVal& a : p->args)
            if (a.key == ArgK::role || a.key == ArgK::class_) q->args.push_back(a);
          if (reg) q->cls = reg->classify(q, insideCls, strs);
          propagateAmbient(p, q);
        }
        q->kids = run;
        out.push_back(q);
        first = false;
        firstSent = true;
      } else {
        for (ContentNode* k : run)  // (trivia keep their place)
          if (levelOf(k->kind) == Level::Trivia) out.push_back(k);
      }
      run.clear();
    };
    const size_t from = out.size();
    for (ContentNode* k : flat) {
      if (effLevel(k) == Level::Block && !part(k, p)) {
        flush();
        if (!firstSent && levelOf(k->kind) != Level::Trivia) {
          transferFirstAttrs(p, k, insideCls);
          firstSent = true;
        }
        out.push_back(k);
        first = false;  // (what follows continues the paragraph)
      } else {
        run.push_back(k);
      }
    }
    flush();
    equations(p, out, from);
    return true;
  }
  // (plan P3-29, D-S11) display lines one after the other in a paragraph —
  // two or more, nothing but blanks between them — are one equations
  // block: its rows share their alignment, each its own equation (its label,
  // its number)
  void equations(const ContentNode* p, std::vector<ContentNode*>& out, size_t from) {
    for (size_t i = from; i < out.size(); i++) {
      size_t j = i;
      while (j < out.size() && out[j]->kind == Kind::mathblock) j++;
      if (j - i >= 2) {
        Span sp = p->span;
        if (out[j - 1]->span.end >= out[i]->span.start && !out[i]->span.empty())
          sp = {out[i]->span.start, out[j - 1]->span.end};
        ContentNode* e = mk(Kind::equations, sp);
        e->style = p->style;
        e->scope = p->scope;
        e->env = p->env;
        e->declEpoch = p->declEpoch;
        propagateAmbient(p, e);
        e->kids.assign(out.begin() + (long)i, out.begin() + (long)j);
        out.erase(out.begin() + (long)i, out.begin() + (long)j);
        out.insert(out.begin() + (long)i, e);
      }
    }
  }

  // a part of its parent: a child in a slot the parent takes
  bool part(const ContentNode* k, const ContentNode* parent) const { return slotOn(slotOf(k, strs), parent->kind); }

  void processChild(ContentNode* cur, Pos kp, ClassId insideCls, ContentNode* k, std::vector<ContentNode*>& out,
                    int depth = 0) {
    if (part(k, cur)) {
      out.push_back(k);
      return;
    }
    if (kp == Pos::Blocks && emptyPara(k, strs)) return;  // N3
    if (depth < 256) {
      // N3: a sequence of blocks takes its place among its siblings; a
      // paragraph that is only such a sequence (or multiple block/blank kids)
      // is those blocks
      if (blockSeq(k)) {
        const bool skipBlank = (kp == Pos::Blocks && !hasInlineContent(k));
        for (ContentNode* c : k->kids) {
          if (skipBlank && (emptyContent(c, strs) || (c->kind == Kind::text && blankText(strs.get(c->str))))) continue;
          processChild(cur, kp, insideCls, c, out, depth + 1);
        }
        return;
      }
      if (k->kind == Kind::para && k->kids.size() == 1 && blockSeq(k->kids[0]) &&
          (kp != Pos::Blocks || !hasInlineContent(k->kids[0]))) {
        const size_t before = out.size();
        for (ContentNode* c : k->kids[0]->kids) processChild(cur, kp, insideCls, c, out, depth + 1);
        for (size_t i = before; i < out.size(); i++) {
          if (levelOf(out[i]->kind) != Level::Trivia) {
            transferFirstAttrs(k, out[i], insideCls);
            break;
          }
        }
        return;
      }
      if (kp == Pos::Blocks && k->kind == Kind::para && !k->kids.empty()) {
        bool hasBlockSeq = false;
        bool allBlockOrBlank = true;
        for (const ContentNode* c : k->kids) {
          if (hasInlineContent(c)) {
            allBlockOrBlank = false;
            break;
          }
          if (blockSeq(c)) hasBlockSeq = true;
        }
        if (hasBlockSeq && allBlockOrBlank) {
          const size_t before = out.size();
          for (ContentNode* c : k->kids) {
            if (emptyContent(c, strs) || (c->kind == Kind::text && blankText(strs.get(c->str)))) continue;
            processChild(cur, kp, insideCls, c, out, depth + 1);
          }
          for (size_t i = before; i < out.size(); i++) {
            if (levelOf(out[i]->kind) != Level::Trivia) {
              transferFirstAttrs(k, out[i], insideCls);
              break;
            }
          }
          return;
        }
      }
    }
    if (k->kind == Kind::para && k->kids.size() == 1 && !isInlineLevel(k->kids[0]->kind) &&
        k->kids[0]->kind != Kind::para) {
      transferFirstAttrs(k, k->kids[0], insideCls);
      k = k->kids[0];  // N2
    }
    if (kp == Pos::Blocks && k->kind == Kind::para && splitPara(k, out, insideCls)) return;  // N5
    out.push_back(k);
  }

  struct Work {
    ContentNode* node;
    Pos pos;
    ClassId inside;
  };

  void kids(ContentNode* cur, Pos pos, ClassId insideCls, std::vector<Work>& work) {
    const Pos kp = kidsPos(cur, pos);
    const ClassId childInside = cur->cls ? cur->cls : insideCls;
    if (kp == Pos::Opaque) {
      for (ContentNode* k : cur->kids) {
        if (!part(k, cur)) continue;
        const SlotId sl = slotOf(k, strs);
        if (sl == SlotId::Margin) {
          for (ContentNode* mk : k->kids) work.push_back({mk, Pos::Inline, childInside});
        } else {
          const Pos sp = posOf(kKinds[(u16)k->kind].body == Body::Position ? kSlots[(u8)sl].model
                                                                           : kKinds[(u16)k->kind].body,
                               kp);
          if (sp != Pos::Opaque) work.push_back({k, sp == Pos::Blocks ? Pos::Blocks : Pos::Inline, childInside});
        }
      }
      return;
    }
    std::vector<ContentNode*> kids;
    kids.reserve(cur->kids.size());
    for (ContentNode* k : cur->kids) processChild(cur, kp, childInside, k, kids);
    // (plan P3-34) between a checked model's parts, blanks are no text:
    // #list[#item[a] #item[b]]
    if (checked(cur->kind))
      std::erase_if(kids, [&](const ContentNode* k) { return k->kind == Kind::text && blankText(strs.get(k->str)); });
    if (kp == Pos::Inline) {
      for (ContentNode*& k : kids) {
        if (part(k, cur) || effLevel(k) != Level::Block) continue;
        // N5: no paragraph to split here — an error around the block
        const std::string msg = std::string("a ") + kindName(k->kind) + " cannot stand inside a " +
                                kindName(cur->kind) + " (only a paragraph splits around a block)";
        diags.add(Sev::Warning, "block-in-inline", k->span, msg);
        ContentNode* e = mk(Kind::error, k->span);
        e->style = k->style;
        e->scope = cur->scope;
        e->args.push_back({ArgK::message, ArgTag::Str, 0, strs.intern(msg)});
        e->args.push_back({ArgK::code, ArgTag::Str, 0, strs.intern("block-in-inline")});
        e->kids.push_back(k);
        k = e;
      }
    } else if (!checked(cur->kind)) {
      // N4: a run of inline-level kids at a Blocks position is a paragraph
      std::vector<ContentNode*> out;
      out.reserve(kids.size());
      for (size_t i = 0; i < kids.size();) {
        const Level l = effLevel(kids[i]);
        if ((l != Level::Inline && l != Level::Trivia) || part(kids[i], cur)) {
          out.push_back(kids[i++]);
          continue;
        }
        size_t j = i;
        bool inl = false;
        while (j < kids.size()) {
          const Level lj = effLevel(kids[j]);
          if ((lj != Level::Inline && lj != Level::Trivia) || part(kids[j], cur)) break;
          inl = inl || lj == Level::Inline;
          j++;
        }
        if (!inl) {  // trivia only (comments, events, entries): left as they are
          for (; i < j; i++) out.push_back(kids[i]);
          continue;
        }
        ContentNode* p = mk(Kind::para, cur->span);
        p->style = cur->style;
        p->scope = cur->scope;
        if (topAmbient) {
          if (auto it = topAmbient->find(kids[i]); it != topAmbient->end()) {
            p->style = p->scope = it->second.first;
            topAmbient->emplace(p, it->second);
          }
        }
        p->env = cur->env;
        p->declEpoch = cur->declEpoch;
        p->kids.assign(kids.begin() + (long)i, kids.begin() + (long)j);
        p->span = spanOf(p->kids, cur->span);
        out.push_back(p);
        i = j;
      }
      kids = std::move(out);
    }
    if (checked(cur->kind)) {  // N6
      for (ContentNode*& k : kids)
        if (levelOf(k->kind) != Level::Trivia && !admits(cur->kind, k->kind) && !part(k, cur)) {
          const std::string msg = std::string("a ") + kindName(cur->kind) + " holds no " + kindName(k->kind);
          diags.add(Sev::Warning, "content-model", k->span, msg);
          ContentNode* e = mk(Kind::error, k->span);
          e->style = k->style;
          e->scope = cur->scope;
          e->args.push_back({ArgK::message, ArgTag::Str, 0, strs.intern(msg)});
          e->args.push_back({ArgK::code, ArgTag::Str, 0, strs.intern("content-model")});
          e->kids.push_back(k);
          k = e;
        }
    }
    cur->kids = std::move(kids);
    for (ContentNode* k : cur->kids) {
      if (part(k, cur)) {  // a part's kids sit at its slot's model
        const Pos sp = posOf(kKinds[(u16)k->kind].body == Body::Position ? kSlots[(u8)slotOf(k, strs)].model
                                                                         : kKinds[(u16)k->kind].body, kp);
        if (sp != Pos::Opaque) work.push_back({k, sp == Pos::Blocks ? Pos::Blocks : Pos::Inline, childInside});
        continue;
      }
      work.push_back({k, kp, childInside});
    }
  }
};
}  // namespace

size_t normalize(ContentNode* n, Arena& arena, Interner& strs, DiagSink& diags,
                 const Registry* reg, AmbientMap* topAmbient) {
  Norm N{arena, strs, diags, reg, topAmbient};
  std::vector<Norm::Work> work{{n, Pos::Blocks, 0}};
  while (!work.empty()) {
    auto [cur, pos, inside] = work.back();
    work.pop_back();
    N.kids(cur, pos, inside, work);
  }
  return N.made;
}

}  // namespace tsr
