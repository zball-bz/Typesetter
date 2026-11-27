#include "inline_builder.h"

#include <algorithm>

#include "../boxtree/build.h"
#include "../math/ir.h"
#include "../shape/objects.h"

namespace tsr {
namespace {

struct NowrapGuard {
  bool& flag;
  bool saved;
  explicit NowrapGuard(bool& f) : flag(f), saved(f) {}
  ~NowrapGuard() { flag = saved; }
};

class HlInline final : public InlineSink {
 public:
  explicit HlInline(EmitEnv& e) : E(e), strs(e.strs), styles(e.styles), cfg(e.cfg), fl_(e.strs, e.styles) {}

  void walk(const ContentNode* n, Flow& u, ICtx ctx) override {
    record(u, {n, ctx, 0, {}, 0, 0});
  }

  void copyPolicy(const ContentNode* n, Flow& u, ICtx& ctx) override {
    const CopyAttr c = copyAttr(n, strs);
    if (!c.marked) return;
    if (c.mode == CopyAttr::Mode::Text) {
      ctx.copy = CopyMode::Text;
      ctx.syn = ctx.copyText = 0;
      ctx.copyGroup = 0;
      return;
    }
    ctx.syn = strs.intern(c.syn);
    if (c.mode == CopyAttr::Mode::Replace) {
      open(u);
      ctx.copy = CopyMode::Replace;
      ctx.copyText = strs.intern(c.replace);
      ctx.copyGroup = ++B_.replaceSeq;
    } else {
      ctx.copy = CopyMode::Omit;
      ctx.copyText = 0;
      ctx.copyGroup = 0;
    }
  }

  void indent(Flow& u, StyleId st, Span span, double px, double em) override {
    record(u, {nullptr, ICtx{}, st, span, px, em});
  }

  void base(StyleId st) override { B_.juBase = st; }

  void finish(Flow& u) override;

  void toCell(Flow& tmp, Flow& tc) override {
    tc.hl = std::move(tmp.hl);
    tc.anchor = tmp.anchor;
  }

 private:
  EmitEnv& E;
  Interner& strs;
  StyleTable& styles;
  EmitSettings cfg;
  InlineFlattener fl_;
  std::vector<InlineRecord> todo_;
  HListBuilderState B_;
  WordSegmenter seg_;
  struct TextSource {
    const ContentNode* n = nullptr;
    u32 raw(u32 k) const {
      if (!n->nrawmap) return k;
      u32 lo = 0, hi = n->nrawmap / 2;
      while (hi - lo > 1) {
        const u32 mid = (lo + hi) / 2;
        if (n->rawmap[2 * mid] <= k) lo = mid;
        else hi = mid;
      }
      return n->rawmap[2 * lo + 1] + (k - n->rawmap[2 * lo]);
    }
    Span of(u32 a, u32 b) const {
      if (!n->srcExact) return n->span;
      const u32 s0 = n->span.start, start = raw(a);
      if (a >= b) return Span{s0 + start, s0 + start};
      const u32 end = std::min(raw(b - 1) + 1, raw(b));
      return Span{s0 + start, s0 + std::max(start, end)};
    }
  } tsrc_;

  void record(Flow& u, InlineRecord r) {
    if (fl_.recUnit && fl_.recUnit != &u) replay(*fl_.recUnit);
    fl_.recUnit = &u;
    fl_.recs.push_back(r);
  }

  void replay(Flow& u) {
    fl_.prepareUnit(todo_);
    for (const InlineRecord& r : todo_) {
      if (r.n) doWalk(r.n, u, r.ctx);
      else doIndent(u, r.st, r.span, r.px, r.em);
    }
    fl_.clearContext();
  }

  void open(Flow& u) {
    if (B_.cur == &u) return;
    B_.cur = &u;
    B_.list.items.clear();
    B_.list.side.clear();
    B_.list.cold.clear();
    B_.list.specs.clear();
    B_.list.discs.clear();
    B_.list.runs.clear();
    B_.list.objs.clear();
    B_.list.parts.clear();
    B_.list.hasDeferred = false;
    B_.pend.clear();
    B_.gapKind.clear();
    B_.forbidGlue.clear();
    B_.single = false;
    B_.glueBan = ~(size_t)0;
    B_.noBreakNext = false;
    B_.collapsibleAt = ~(size_t)0;
  }

  static RunRec key(StyleId face, const ICtx& ctx, RealizeClass rc) {
    RunRec r;
    r.face = face;
    r.link = ctx.url;
    r.syn = ctx.synKind;
    r.copy = ctx.copy;
    r.synName = ctx.syn;
    r.copyText = ctx.copyText;
    r.copyGroup = ctx.copyGroup;
    r.rc = rc;
    r.error = ctx.error;
    r.insertRef = ctx.insertRef;
    return r;
  }

  static u8 firstCc(std::string_view s) {
    if (s.empty()) return 0;
    u32 i = 0;
    return (u8)ccOf(utf8Next(s, i));
  }

  u32 push(Flow& u, IK k, u8 cls, u8 attrs, const RunRec& rk, const AdvanceSpec& spec, Span span,
           float x, float pen, bool forbidNextGlue = false) {
    open(u);
    if (B_.nowrap && pen > -kPenInf) pen = kPenInf;
    if (B_.noBreakNext) {
      if (k == IK::Glue && pen > -kPenInf) {
        pen = kPenInf;
        forbidNextGlue = true;
      } else if (k != IK::Glue) {
        B_.noBreakNext = false;
      }
    }
    HList& h = B_.list;
    HItem it;
    it.k = k;
    it.cls = cls;
    it.attrs = attrs;
    it.x = x;
    it.aux = (u32)h.specs.size();
    h.specs.push_back(spec);
    it.cold = (u32)h.cold.size();
    ColdRec c;
    c.srcStart = span.start;
    c.srcEnd = span.end;
    if (B_.anchorNext && (k == IK::Box || k == IK::Disc)) {
      it.attrs |= IA_Anchor;
      c.anchor = B_.anchorNext;
      B_.anchorNext = 0;
    }
    h.cold.push_back(c);
    joinRun(it, rk);
    h.items.push_back(it);
    B_.pend.push_back(pen);
    B_.forbidGlue.push_back(forbidNextGlue ? 1 : 0);
    u8 gk = 0;
    if (k == IK::Box) {
      if (rk.rc == RealizeClass::LetterSpaced || (rk.rc == RealizeClass::Pinned && rk.syn != SynKind::Indent))
        gk = 1;
      else if (rk.rc == RealizeClass::BlankBearing && !(kCCFlags[cls] & kCC_open))
        gk = 2;
    }
    B_.gapKind.push_back(gk);
    return (u32)h.items.size() - 1;
  }

  void joinRun(HItem& it, const RunRec& rk) {
    HList& h = B_.list;
    const size_t i = h.items.size();
    const bool anchored = it.attrs & IA_Anchor;
    const bool isBlankGlue = it.k == IK::Glue && it.cls == (u8)GC::Blank && !(it.attrs & IA_Displaced);
    const bool leadingBlank = isBlankGlue && (it.attrs & IA_OwnedByNext);
    const bool joins = (isBlankGlue && !leadingBlank) ||
                       (it.k == IK::Box && rk.rc == RealizeClass::BlankBearing && i > 0 &&
                        isBlank(i - 1, /*ownedByNext=*/true));
    if (joins && !h.runs.empty()) {
      it.run = (u32)h.runs.size() - 1;
      if (anchored) h.runs.back().anchor = B_.list.cold[it.cold].anchor;
      return;
    }
    RunRec k = rk;
    if (leadingBlank) k.rc = RealizeClass::BlankBearing;
    k.anchor = anchored ? B_.list.cold[it.cold].anchor : 0;
    const bool alone = leadingBlank ||
                       (it.k == IK::Box && (k.rc == RealizeClass::BlankBearing || k.rc == RealizeClass::Pinned ||
                                            k.rc == RealizeClass::Object)) ||
                       (it.k == IK::Glue && (it.cls == (u8)GC::Autospace || it.cls == (u8)GC::ObjectSpace ||
                                              it.cls == (u8)GC::Fill || (it.attrs & IA_Displaced)));
    if (h.runs.empty() || alone || B_.single || anchored || !sameRunKey(h.runs.back(), k)) {
      h.runs.push_back(k);
      B_.single = alone;
    }
    it.run = (u32)h.runs.size() - 1;
  }

  static bool sameRunKey(const RunRec& a, const RunRec& b) {
    return a.face == b.face && a.link == b.link && a.syn == b.syn && a.copy == b.copy && a.synName == b.synName &&
           a.copyText == b.copyText && a.copyGroup == b.copyGroup && a.rc == b.rc && a.error == b.error &&
           a.insertRef == b.insertRef;
  }

  const RunRec& runOf(size_t i) const { return B_.list.runs[B_.list.items[i].run]; }

  void fixWidth(Flow&, u32 i, double px, Su w) {
    HItem& it = B_.list.items[i];
    it.w = w;
    it.st |= IS_Resolved;
    B_.list.cold[it.cold].rawPx = px;
  }

  void pop(Flow&) {
    HList& h = B_.list;
    const u32 r = h.items.back().run;
    h.items.pop_back();
    h.specs.pop_back();
    h.cold.pop_back();
    B_.pend.pop_back();
    B_.gapKind.pop_back();
    B_.forbidGlue.pop_back();
    if (h.items.empty() || h.items.back().run != r) {
      h.runs.pop_back();
      B_.single = true;
    }
  }

  void popCarrier(Flow& u) {
    pop(u);
    B_.collapsibleAt = ~(size_t)0;
  }

  size_t count(const Flow& u) const { return B_.cur == &u ? B_.list.items.size() : 0; }
  bool isCjkChar(size_t i) const { return B_.gapKind[i] == 1; }
  bool isObject(size_t i) const { return B_.list.items[i].k == IK::Box && runOf(i).rc == RealizeClass::Object; }
  bool isBlank(size_t i, bool ownedByNext) const {
    const HItem& it = B_.list.items[i];
    return it.k == IK::Glue && it.cls == (u8)GC::Blank &&
           ((it.attrs & IA_OwnedByNext) != 0) == ownedByNext;
  }

  void autospace(Flow& u, StyleId st, const ICtx& ctx, Span span) {
    if (count(u) == B_.glueBan || styles.get(st).autospace == AUTOSPACE_NONE ||
        (count(u) > 0 && (styles.get(runOf(count(u) - 1).face).autospace == AUTOSPACE_NONE ||
                          isBlank(count(u) - 1, /*ownedByNext=*/false))))
      return;
    const double px = kCjkBoundaryEm * E.fontPx(st);
    AdvanceSpec sp;
    sp.k = AdvanceSpec::Fixed;
    sp.em = kCjkBoundaryEm;
    sp.str = E.spaceRef;
    const u32 i = push(u, IK::Glue, (u8)GC::Autospace, 0, key(st, ctx, RealizeClass::Plain),
                       sp, span, 1.0f, 0.0f);
    fixWidth(u, i, px, suRoundPx(px));
  }

  void blank(Flow& u, StyleId st, const ICtx& ctx, Span span, double em, bool ownedByNext, float pen) {
    const double px = em * E.fontPx(st);
    AdvanceSpec sp;
    sp.k = AdvanceSpec::Fixed;
    sp.em = em;
    sp.str = E.spaceRef;
    const u32 i = push(u, IK::Glue, (u8)GC::Blank, ownedByNext ? IA_OwnedByNext : 0,
                       key(st, ctx, RealizeClass::Plain), sp, span, 0.0f, pen);
    fixWidth(u, i, px, suRoundPx(px));
  }

  void word(std::string_view w, Flow& u, StyleId st, float pen, const ICtx& ctx, Span span,
            bool forbidNextGlue = false) {
    AdvanceSpec sp;
    sp.str = strs.intern(w);
    const RealizeClass rc = styles.get(st).space == SPACE_PRE ? RealizeClass::Rigid : RealizeClass::Plain;
    push(u, IK::Box, firstCc(w), 0, key(st, ctx, rc), sp, span, 0.0f, pen, forbidNextGlue);
  }

  void disc(Flow& u, StyleId st, const ICtx& ctx, Span span, StrRef glyph, float pen) {
    open(u);
    HList& h = B_.list;
    DiscRec d;
    d.pre = (u32)h.side.size();
    if (glyph) {
      AdvanceSpec hs;
      hs.str = glyph;
      HItem pre;
      pre.cls = firstCc(strs.get(glyph));
      pre.aux = (u32)h.specs.size();
      h.specs.push_back(hs);
      pre.cold = (u32)h.cold.size();
      ColdRec pc;
      pc.srcStart = span.start;
      pc.srcEnd = span.end;
      h.cold.push_back(pc);
      d.preN = 1;
      h.side.push_back(pre);
    }
    const u32 i = push(u, IK::Disc, 0, 0, key(st, ctx, RealizeClass::Plain), AdvanceSpec{}, span, pen, pen);
    h.specs.pop_back();
    h.items[i].aux = (u32)h.discs.size();
    h.discs.push_back(d);
  }

  void forbidLast() {
    if (!B_.pend.empty()) {
      if (!(B_.pend.back() <= -kPenInf)) B_.pend.back() = kPenInf;
      B_.forbidGlue.back() = 1;
    }
  }

  // Invariant 3 (Spec 04 §1.2): cover Word, Autospace, Blank, Fill glues,
  // BidiControl boxes, AND any immediately preceding box (e.g. ZWSP-zeroed).
  void noBreakBefore(Flow& u) {
    size_t k = count(u);
    while (k > 0) {
      const HItem& prev = B_.list.items[k - 1];
      const bool glue = prev.k == IK::Glue &&
                        (prev.cls == (u8)GC::Word || prev.cls == (u8)GC::Autospace ||
                         prev.cls == (u8)GC::Blank || prev.cls == (u8)GC::Fill);
      const bool bidi = prev.k == IK::Box && prev.cls == (u8)CC::BidiControl;
      if (!glue && !bidi) break;
      if (!(B_.pend[k - 1] <= -kPenInf)) {
        B_.pend[k - 1] = kPenInf;
        B_.forbidGlue[k - 1] = 1;
      }
      k--;
    }
    if (k > 0 && !(B_.pend[k - 1] <= -kPenInf)) {
      B_.pend[k - 1] = kPenInf;
      B_.forbidGlue[k - 1] = 1;
    }
  }

  void breakAfterLatinPunct(Flow& u) {
    const size_t c = count(u);
    if (c == 0 || B_.list.items[c - 1].k != IK::Box || !(B_.pend[c - 1] >= kPenInf) || B_.nowrap) return;
    const RealizeClass rc = runOf(c - 1).rc;
    if (rc != RealizeClass::Plain && rc != RealizeClass::Rigid) return;
    const std::string_view t = strs.get(B_.list.specs[B_.list.items[c - 1].aux].str);
    u32 pos = (u32)t.size();
    while (pos > 0) {
      const u32 cp = utf8PrevCp(t, pos);
      if (ccOf(cp) == CC::BidiControl) {
        while (pos > 0 && ((u8)t[pos - 1] & 0xC0) == 0x80) pos--;
        if (pos > 0) pos--;
        continue;
      }
      if (!InlineFlattener::narrowNoEnd(cp)) B_.pend[c - 1] = 0.0f;
      return;
    }
  }

  void doWalk(const ContentNode* n, Flow& u, ICtx ctx) {
    if (n->insertRef) ctx.insertRef = n->insertRef;
    copyPolicy(n, u, ctx);
    const ArgVal* at = attr(n, ArgK::attach);
    if (!at || at->tag != ArgTag::Str) return shape(n, u, ctx);
    const std::string_view a = strs.get(at->ref);
    const bool prev = a != "next", next = a != "prev";
    struct {
      bool on = false;
      HItem it;
      AdvanceSpec spec;
      ColdRec cold;
      RunRec run;
      float pen = 0;
    } moved;
    if (prev && count(u) > 0) {
      if (B_.collapsibleAt == count(u) - 1) popCarrier(u);
      const size_t c = count(u);
      if (c > 0 && isBlank(c - 1, /*ownedByNext=*/false)) {
        moved = {true, B_.list.items[c - 1], B_.list.specs[B_.list.items[c - 1].aux],
                 B_.list.cold[B_.list.items[c - 1].cold], runOf(c - 1), B_.pend[c - 1]};
        popCarrier(u);
      }
    }
    const size_t before = count(u);
    if (prev) B_.glueBan = before;
    shape(n, u, ctx);
    if (count(u) > before && prev && before > 0 && !(B_.pend[before - 1] <= -kPenInf)) {
      B_.pend[before - 1] = kPenInf;
      B_.forbidGlue[before - 1] = 1;
    }
    if (moved.on) {
      const bool after = count(u) > before;
      RunRec rk = moved.run;
      rk.rc = RealizeClass::Plain;
      const Span sp{moved.cold.srcStart, moved.cold.srcEnd};
      const u32 i = push(u, IK::Glue, (u8)GC::Blank, after ? IA_Displaced : 0, rk, moved.spec, sp, 0.0f, moved.pen);
      B_.list.items[i].w = moved.it.w;
      B_.list.items[i].st = moved.it.st;
      B_.list.cold[B_.list.items[i].cold] = moved.cold;
    }
    if (count(u) == before) return;
    if (next) {
      forbidLast();
      B_.glueBan = count(u);
      B_.collapsibleAt = count(u) - 1;
    }
  }

  void omitAsError(ICtx& ctx) {
    ctx.copy = CopyMode::Omit;
    ctx.syn = E.errorSyn;
    ctx.copyText = 0;
    ctx.copyGroup = 0;
  }

  Span diagSpan(const ContentNode* n, const Flow& u) const {
    return n->span.empty() && &u == E.leafFlow ? E.leafSpan : n->span;
  }

  void emitHardbreakBox(const ContentNode* n, Flow& u, const ICtx& ctx, Span span, float pen) {
    AdvanceSpec sp;
    sp.k = AdvanceSpec::Fixed;
    sp.str = E.emptyRef;
    RunRec rk = key(E.compose(n ? n->style : B_.juBase, ctx.add, ctx.mul), ctx, RealizeClass::Plain);
    rk.copy = CopyMode::Omit;
    rk.synName = strs.intern("hardbreak");
    rk.anchor = 0;
    const NowrapGuard ng(B_.nowrap);
    B_.nowrap = false;
    const u32 idx = push(u, IK::Box, 0, 0, rk, sp, span, 0.0f, pen);
    fixWidth(u, idx, 0.0, 0);
  }

  void shape(const ContentNode* n, Flow& u, ICtx ctx) {
    switch (kKinds[(u16)n->kind].inl) {
      case InlineShape::Text:
        emitText(n, u, ctx);
        return;
      case InlineShape::Container:
        container(n, u, ctx);
        return;
      case InlineShape::Code:
        code(n, u, ctx);
        return;
      case InlineShape::Object:
        object(n, u, ctx, objectKindOf(n->kind));
        return;
      case InlineShape::Break:
        if (count(u) == 0 || B_.pend.back() <= -kPenInf) {
          emitHardbreakBox(n, u, ctx, n->span, -kPenInf);
        } else {
          B_.pend.back() = -kPenInf;
        }
        return;
      case InlineShape::Fill: {
        AdvanceSpec sp;
        sp.k = AdvanceSpec::Fixed;
        sp.str = E.spaceRef;
        const u32 i = push(u, IK::Glue, (u8)GC::Fill, 0,
                           key(E.compose(n->style, ctx.add, ctx.mul), ctx, RealizeClass::Plain), sp,
                           n->span, 0.0f, 0.0f);
        fixWidth(u, i, 0.0, 0);
        return;
      }
      case InlineShape::Error:
        errorText(n, u, ctx);
        return;
      case InlineShape::Skip:
        if (StrRef label = attrStr(n, ArgK::label)) {
          AdvanceSpec sp;
          sp.k = AdvanceSpec::Fixed;
          sp.str = E.emptyRef;
          const StrRef outer = B_.anchorNext;
          B_.anchorNext = label;
          const u32 i = push(u, IK::Box, 0, 0, key(E.compose(n->style, ctx.add, ctx.mul), ctx, RealizeClass::Plain),
                             sp, n->span, 0.0f, kPenInf);
          B_.anchorNext = outer;
          B_.single = true;
          fixWidth(u, i, 0.0, 0);
        }
        return;
      case InlineShape::Unsupported:
        if (levelOf(n->kind) != Level::Block)
          E.diags.add(Sev::Warning, "shape-unsupported", diagSpan(n, u),
                      std::string(kKinds[(u16)n->kind].name) + " cannot appear inline");
        object(n, u, ctx, ObjKind::Error);
        return;
    }
  }

  void container(const ContentNode* n, Flow& u, ICtx ctx) {
    if (n->kind == Kind::link) {
      if (n->anchorTo) ctx.url = {n->anchorTo, true, n->anchorDoc};
      else
        for (const ArgVal& a : n->args)
          if (a.key == ArgK::url && a.tag == ArgTag::Str) ctx.url = {a.ref, false};
    } else if (n->kind == Kind::ref) {
      ref(n, u, ctx);
      return;
    }
    const StrRef outer = B_.anchorNext;
    if (const StrRef label = attrStr(n, ArgK::label); label && !B_.anchorNext) B_.anchorNext = label;
    for (const ContentNode* k : n->kids) doWalk(k, u, ctx);
    if (B_.anchorNext && B_.anchorNext != outer) {
      if (!u.anchor) u.anchor = B_.anchorNext;
      B_.anchorNext = outer;
    }
  }

  void code(const ContentNode* n, Flow& u, ICtx ctx) {
    if (n->kids.empty() || n->kids[0]->kind != Kind::text) return;
    const StyleId st = E.compose(n->style, ctx.add, ctx.mul);
    if (count(u) > 0 && isCjkChar(count(u) - 1)) autospace(u, st, ctx, n->span);
    const Styling& sty = styles.get(st);
    const std::string_view text = strs.get(n->kids[0]->str);
    const NowrapGuard ng(B_.nowrap);  // Invariant 4: inline code never leaks nowrap
    B_.nowrap = sty.wrap == WRAP_NOWRAP;
    if (!B_.nowrap && sty.overflowWrap != OVERFLOWWRAP_NORMAL && cfg.urlBreakPenalty < kPenInf &&
        text.size() >= cfg.urlBreakMinLen) {
      u32 chars = 0;
      for (u32 i = 0; i < text.size(); i = clusterEnd(text, i)) chars++;
      if (chars >= cfg.urlBreakMinLen) {
        tsrc_.n = n->kids[0];
        emitWord(text, 0, u, st, ctx, chars);
        return;
      }
    }
    AdvanceSpec sp;
    sp.str = n->kids[0]->str;
    push(u, IK::Box, firstCc(text), 0, key(st, ctx, RealizeClass::Rigid), sp, n->span, 0.0f, kPenInf);
  }

  void ref(const ContentNode* n, Flow& u, ICtx ctx) {
    if (n->anchorTo) ctx.url = {n->anchorTo, true, n->anchorDoc};
    ctx.synKind = SynKind::Ref;
    const StrRef outer = B_.anchorNext;
    if (StrRef label = attrStr(n, ArgK::label)) B_.anchorNext = label;
    for (const ContentNode* k : n->kids) doWalk(k, u, ctx);
    B_.anchorNext = outer;
  }

  void errorText(const ContentNode* n, Flow& u, ICtx ctx) {
    omitAsError(ctx);
    for (const ArgVal& a : n->args)
      if (a.key == ArgK::message && a.tag == ArgTag::Str) ctx.error = a.ref;
    ContentNode tmp;
    tmp.kind = Kind::text;
    tmp.span = n->span;
    tmp.style = n->style;
    tmp.str = strs.intern(InlineFlattener::errorTextOf(n, strs));
    emitText(&tmp, u, ctx, n);
  }

  u32 addObject(Flow& u, ObjKind k, const ContentNode* n, StyleId st) {
    open(u);
    InlineObject ob;
    ob.kind = k;
    ob.firstCC = (u8)objectKind(k).firstCC;
    ob.lastCC = (u8)objectKind(k).lastCC;
    ob.node = n;
    ob.style = st;
    B_.list.objs.push_back(ob);
    return (u32)B_.list.objs.size() - 1;
  }

  u32 objectBox(Flow& u, u32 obj, const ObjPart& part, StyleId st, const ICtx& ctx, Span span, StrRef str,
                bool resolved, float pen) {
    InlineObject& ob = B_.list.objs[obj];
    if (ob.nParts == 0) ob.part0 = (u32)B_.list.parts.size();
    ob.nParts++;
    B_.list.parts.push_back(part);
    AdvanceSpec bs;
    bs.k = AdvanceSpec::Object;
    bs.obj = (u32)B_.list.parts.size() - 1;
    bs.str = str;
    const u32 b = push(u, IK::Box, ob.firstCC, 0, key(st, ctx, RealizeClass::Object), bs, span, 0.0f, pen);
    if (resolved) fixWidth(u, b, suToPx(part.w), part.w);
    return b;
  }

  void object(const ContentNode* n, Flow& u, ICtx ctx, ObjKind k) {
    const float pen = fl_.breakAfterObject(k, fl_.contextOf(n));
    const StrRef outerAnchor = B_.anchorNext;
    StrRef setLabel = 0;
    if (k != ObjKind::Error && !outerAnchor)
      if (const StrRef label = attrStr(n, ArgK::label)) {
        B_.anchorNext = label;
        setLabel = label;
      }
    auto restore = [&] {
      if (setLabel && B_.anchorNext == setLabel) B_.anchorNext = 0;
    };
    switch (k) {
      case ObjKind::Math:
        math(n, u, ctx, pen);
        restore();
        return;
      case ObjKind::Image: {
        const StyleId st = E.compose(n->style, ctx.add, ctx.mul);
        double iw = 0, ih = 0;
        StrRef src = 0, alt = 0;
        for (const ArgVal& a : n->args) {
          if (a.key == ArgK::src && a.tag == ArgTag::Str) src = a.ref;
          if (a.key == ArgK::alt && a.tag == ArgTag::Str) alt = a.ref;
          if (a.key == ArgK::w && a.tag == ArgTag::Num) iw = a.num;
          if (a.key == ArgK::h && a.tag == ArgTag::Num) ih = a.num;
        }
        const bool safe = src && safeImageSrc(strs.get(src));
        const bool declared = iw > 0 && ih > 0;
        const u32 obj = addObject(u, ObjKind::Image, n, st);
        B_.list.objs[obj].src = safe ? src : 0;
        B_.list.objs[obj].alt = alt;
        ObjPart pt;
        pt.obj = obj;
        if (safe && !declared) {
          B_.list.objs[obj].deferred = true;
          B_.list.hasDeferred = true;
          objectBox(u, obj, pt, st, ctx, n->span, 0, false, pen);
          restore();
          return;
        }
        const double em = E.fontPx(st);
        pt.w = suRoundPx(safe ? iw : em);
        pt.asc = suRoundPx(safe ? ih : em);
        objectBox(u, obj, pt, st, ctx, n->span, 0, true, pen);
        restore();
        return;
      }
      case ObjKind::Raw: {
        const StyleId st = E.compose(n->style, ctx.add, ctx.mul);
        double w = 0, hh = 0;
        StrRef html = 0;
        bool host = false;
        for (const ArgVal& a : n->args) {
          if (a.key == ArgK::html && a.tag == ArgTag::Str) html = a.ref;
          if (a.key == ArgK::w && a.tag == ArgTag::Num) w = a.num;
          if (a.key == ArgK::h && a.tag == ArgTag::Num) hh = a.num;
          if (a.key == ArgK::measure) host = attrEnum(n, ArgK::measure, strs) == 2;
        }
        const double em = E.fontPx(st);
        const u32 obj = addObject(u, ObjKind::Raw, n, st);
        B_.list.objs[obj].src = html;
        ObjPart pt;
        pt.obj = obj;
        pt.w = suRoundPx(w > 0 ? w : em);
        pt.asc = suRoundPx(hh > 0 ? hh : em);
        if (host && !(w > 0))
          E.diags.add(Sev::Warning, "raw-measure", n->span,
                      "an inline raw(measure: 'host') is measured at its width: give it w; its declared size is used");
        else if (host && E.boxes && html)
          if (const BoxAnswer a = E.boxes->ask(boxKindOf(strs.get(html)), html, w, n->span); a.ready) {
            pt.asc = suRoundPx(a.baseline);
            pt.desc = suRoundPx(a.h) - pt.asc;
          }
        objectBox(u, obj, pt, st, ctx, n->span, 0, true, pen);
        restore();
        return;
      }
      case ObjKind::Error: {
        const StyleId st = E.compose(n->style, ctx.add + E.mono, ctx.mul);
        omitAsError(ctx);
        const StrRef text = strs.intern(std::string("\xE2\x9A\xA0 ") + kKinds[(u16)n->kind].name);
        ctx.error = strs.intern(std::string(kKinds[(u16)n->kind].name) + " cannot appear inline");
        const u32 obj = addObject(u, ObjKind::Error, n, st);
        B_.list.objs[obj].src = text;
        ObjPart pt;
        pt.obj = obj;
        objectBox(u, obj, pt, st, ctx, n->span, text, false, pen);
        return;
      }
    }
  }

  void math(const ContentNode* n, Flow& u, ICtx ctx, float pen) {
    StrRef srcRef = mathSourceRef(n, strs), formula = srcRef;
    if (!srcRef) {
      const MathSource ms = mathSource(n, strs, &E.diags);
      srcRef = strs.intern(ms.copy);
      formula = strs.intern(ms.text);
    }
    const MathScope scope{E.math, n->declEpoch};
    const StyleId st = E.compose(n->style, ctx.add, ctx.mul);
    if (count(u) > 0 && isCjkChar(count(u) - 1)) autospace(u, st, ctx, n->span);
    reportFormula(n, formula, scope, strs, E.diags, E.arena);
    const u32 obj = addObject(u, ObjKind::Math, n, st);
    B_.list.objs[obj].src = srcRef;
    B_.list.objs[obj].formula = formula;
    B_.list.objs[obj].epoch = n->declEpoch;
    B_.list.objs[obj].deferred = true;
    B_.list.hasDeferred = true;
    ObjPart pt;
    pt.obj = obj;
    objectBox(u, obj, pt, st, ctx, n->span, srcRef, false, pen);
  }

  void emitWord(std::string_view w, u32 at, Flow& u, StyleId st, const ICtx& ctx, u32 tokenChars) {
    auto src = [&](u32 a, u32 b) { return tsrc_.of(at + a, at + b); };
    const Styling& sty = styles.get(st);
    const bool rigid = sty.space == SPACE_PRE || B_.nowrap;
    const u8 hyphens = sty.hyphens ? sty.hyphens : ctx.hyphens;
    const u8 wrap = B_.nowrap ? OVERFLOWWRAP_NORMAL : sty.overflowWrap ? sty.overflowWrap : OVERFLOWWRAP_SEPARATORS;
    bool hasShy = false, hasHyphen = false;
    for (u32 i = 0; i < w.size(); i++) {
      const u8 c = (u8)w[i];
      if (c == '-') hasHyphen = true;
      else if (c == 0xC2 && i + 1 < w.size() && (u8)w[i + 1] == 0xAD) hasShy = true;
      else if (c == 0xE2 && w.substr(i, 3) == "\xE2\x80\x90") hasHyphen = true;
    }
    const bool plain = !hasShy && !hasHyphen && (wrap == OVERFLOWWRAP_NORMAL || tokenChars < cfg.urlBreakMinLen);
    const bool auto_ = !rigid && hyphens == HYPHENS_AUTO && cfg.hyphenPenalty < kPenInf;
    const HyphenDict* dict = nullptr;
    if (auto_ || hasShy || !plain) {
      if (sty.lang != seg_.dictLang || !seg_.dictSet) {
        seg_.dictLang = sty.lang;
        seg_.dict = E.rt ? E.rt->hyphFor(sty.lang) : &residentHyphenDict();
        seg_.dictSet = true;
      }
      dict = seg_.dict;
    }
    if (plain && (!auto_ || !dict || w.size() < dict->minWord())) {
      word(w, u, st, kPenInf, ctx, src(0, (u32)w.size()));
      return;
    }
    std::vector<u32>& cl = seg_.clus;
    std::vector<u32>& bs = seg_.bases;
    cl.clear();
    bs.clear();
    if (std::all_of(w.begin(), w.end(), [](char c) { return (u8)c < 0x80 && c != '\r'; })) {
      for (u32 i = 0; i < w.size(); i++) {
        cl.push_back(i);
        bs.push_back((u8)w[i]);
      }
    } else {
      for (u32 i = 0; i < w.size();) {
        cl.push_back(i);
        u32 j = i;
        const u32 cp = utf8Next(w, j);
        i = clusterEnd(w, i);
        bs.push_back(cp | (j == i ? 0 : 0x80000000u));
      }
    }
    const u32 n = (u32)cl.size();
    cl.push_back((u32)w.size());
    auto base = [&](u32 k) { return bs[k] & 0x7FFFFFFFu; };
    std::vector<WordSegmenter::Cut>& cuts = seg_.cuts;
    cuts.clear();
    if (hasShy) {
      const bool points = !rigid && hyphens != HYPHENS_NONE && cfg.hyphenPenalty < kPenInf;
      for (u32 k = 0; k < n; k++)
        if (base(k) == 0xAD) cuts.push_back({cl[k], 2, points ? WordSegmenter::kCutPoint : WordSegmenter::kCutNone});
    }
    if (!rigid) {
      u32 a = 0, b = n;
      while (a < b && !isLetter(base(a))) a++;
      while (b > a && !isLetter(base(b - 1))) b--;
      bool isWord = a < b;
      for (u32 k = a; k < b && isWord; k++) {
        const u32 c = base(k);
        isWord = isLetter(c) || ccOf(c) == CC::Digit || isHyphenChar(c) || c == '\'' || c == 0x2019 || c == 0xAD;
      }
      const u32 lmin = dict ? dict->leftmin : 2, rmin = dict ? dict->rightmin : 2;
      if (isWord && hasHyphen && cfg.exHyphenPenalty < kPenInf)
        for (u32 k = a + 1; k + 1 < b; k++) {
          if (!isHyphenChar(base(k))) continue;
          u32 l = k, r = k + 1;
          while (l > a && isLetter(base(l - 1))) l--;
          while (r < b && isLetter(base(r))) r++;
          if (k - l >= lmin && r - (k + 1) >= rmin) cuts.push_back({cl[k + 1], 0, WordSegmenter::kCutExplicit});
        }
      if (isWord && auto_ && !hasShy && dict) {
        for (u32 p = a; p < b;) {
          u32 q = p;
          bool spelled = true;
          seg_.lower.clear();
          while (q < b && isLetter(base(q))) {
            u32 cp = base(q);
            if (bs[q] >> 31) {
              // Normalize NFD letter + combining mark(s) to NFC before dictionary lookup,
              // keeping cluster byte indices aligned 1:1 with `cl`.
              const u32 comp = nfcComposeCluster(w.substr(cl[q], cl[q + 1] - cl[q]));
              if (comp && isLetter(comp)) cp = comp;
              else spelled = false;
            }
            const u32 c = lowerOf(cp);
            spelled = spelled && dict->has(c);
            seg_.lower.push_back(c);
            q++;
          }
          if (spelled && q - p >= dict->minWord()) {
            seg_.pts.clear();
            dict->points(seg_.lower.data(), q - p, seg_.pts);
            for (u32 x : seg_.pts)
              if (x > 0 && x < q - p) cuts.push_back({cl[p + x], 0, WordSegmenter::kCutPoint});
          }
          p = q + 1;
        }
      }
      auto byAt = [](const WordSegmenter::Cut& x, const WordSegmenter::Cut& y) { return x.at < y.at; };
      if (!std::is_sorted(cuts.begin(), cuts.end(), byAt)) std::sort(cuts.begin(), cuts.end(), byAt);
    }
    const bool breaks =
        std::any_of(cuts.begin(), cuts.end(), [](const WordSegmenter::Cut& c) { return c.kind != WordSegmenter::kCutNone; });
    if (!breaks && wrap != OVERFLOWWRAP_NORMAL && tokenChars >= cfg.urlBreakMinLen && cfg.urlBreakPenalty < kPenInf)
      emergencyCuts(w, wrap == OVERFLOWWRAP_ANYWHERE);
    StrRef glyph = 0;
    u32 from = 0;
    for (const WordSegmenter::Cut& c : cuts) {
      const bool between = c.at > from && c.at + c.skip < w.size();
      if (c.at > from) word(w.substr(from, c.at - from), u, st, kPenInf, ctx, src(from, c.at));
      if (between && c.kind == WordSegmenter::kCutPoint) {
        if (!glyph) glyph = dict == &residentHyphenDict() ? E.hyphenRef : strs.intern(dict ? dict->hyphenChar : "-");
        disc(u, st, ctx, src(c.at, c.at + c.skip), glyph, (float)cfg.hyphenPenalty);
      } else if (between && c.kind != WordSegmenter::kCutNone) {
        disc(u, st, ctx, src(c.at, c.at), 0,
             (float)(c.kind == WordSegmenter::kCutExplicit ? cfg.exHyphenPenalty : cfg.urlBreakPenalty));
      }
      from = std::max(from, c.at + c.skip);
    }
    if (from < w.size()) word(w.substr(from), u, st, kPenInf, ctx, src(from, (u32)w.size()));
  }

  void emergencyCuts(std::string_view w, bool anywhere) {
    const std::vector<u32>& cl = seg_.clus;
    const u32 n = (u32)cl.size() - 1;
    u32 scheme = 0;
    if (const size_t p = w.find("://"); p != std::string_view::npos && p > 0 && isLetter((u8)w[0])) {
      bool ok = true;
      for (size_t k = 0; k < p && ok; k++) {
        const char c = w[k];
        ok = (u8)c < 0x80 && (isLetter((u8)c) || (c >= '0' && c <= '9') || c == '+' || c == '.' || c == '-');
      }
      if (ok) scheme = (u32)p + 3;
    }
    std::vector<u32>& cand = seg_.cand;
    cand.clear();
    auto clusterAt = [&](u32 byte) { return (u32)(std::lower_bound(cl.begin(), cl.end(), byte) - cl.begin()); };
    for (u32 k = 0; k < n;) {
      u32 j = cl[k];
      const u32 first = utf8Next(w, j);
      u32 end = 0;
      const u8 side = emergencySepAt(w, cl[k], first, end);
      if (anywhere && k > 0) cand.push_back(k);
      if (!side) {
        k++;
        continue;
      }
      const u32 next = clusterAt(end);
      if ((side & 1) && k > 0) cand.push_back(k);
      if ((side & 2) && next < n) cand.push_back(next);
      if (anywhere)
        for (u32 m = k + 1; m < next; m++) cand.push_back(m);
      k = std::max(next, k + 1);
    }
    std::sort(cand.begin(), cand.end());
    cand.erase(std::unique(cand.begin(), cand.end()), cand.end());
    const u32 minPiece = (u32)kRule_emergencyMinPiece;
    u32 last = 0;
    for (u32 k : cand) {
      if (cl[k] < scheme || k - last < minPiece || n - k < minPiece) continue;
      seg_.cuts.push_back({cl[k], 0, WordSegmenter::kCutEmergency});
      last = k;
    }
  }

  void emitText(const ContentNode* n, Flow& u, ICtx ctx, const void* scanned = nullptr) {
    const StyleId st = E.compose(n->style, ctx.add, ctx.mul);
    const StyleId stCjk = E.compose(st, E.cjk, 1.0f);
    const std::string_view s = strs.get(n->str);
    const Styling& sty = styles.get(st);
    const PunctLocale pLoc = punctLocaleOf(sty.lang ? strs.get(sty.lang) : std::string_view(cfg.lang));

    const u32 base = fl_.contextOf(scanned ? scanned : n);
    tsrc_.n = n;
    auto src = [&](u32 a, u32 b) { return tsrc_.of(a, b); };
    auto wideAt = [&](u32 k) { return base != ~0u && base + k < fl_.cx.size() && fl_.cx[base + k].wide; };
    PrevClass prev = fl_.prevAt(base);
    const bool pre = sty.space == SPACE_PRE;
    const NowrapGuard ng(B_.nowrap);
    B_.nowrap = sty.wrap == WRAP_NOWRAP;

    std::string wordBuf;
    u32 i = 0;
    u32 wordFrom = 0, wordEnd = 0, wordByte = 0;
    auto addWord = [&](u32 start, u32 at) {
      if (wordBuf.empty()) {
        wordFrom = at;
        wordByte = start;
      }
      wordBuf.append(s.data() + start, i - start);
      wordEnd = at + 1;
    };
    auto narrowAt = [&](size_t k) {
      return fl_.cx[k].k == CtxEntry::Char && !fl_.cx[k].wide && ccOf(fl_.cx[k].cp) != CC::Emoji;
    };
    auto flushWord = [&](bool atEnd = false) {
      if (wordBuf.empty()) return;
      u32 chars = wordEnd - wordFrom;
      if (base != ~0u) {
        if (wordFrom == 0) {
          size_t kl = base;
          while (kl > 0) {
            if (fl_.cx[kl - 1].k == CtxEntry::Transparent) { kl--; continue; }
            if (narrowAt(kl - 1)) { chars++; kl--; continue; }
            break;
          }
        }
        if (atEnd) {
          size_t kr = base + wordEnd;
          while (kr < fl_.cx.size()) {
            if (fl_.cx[kr].k == CtxEntry::Transparent) { kr++; continue; }
            if (narrowAt(kr)) { chars++; kr++; continue; }
            break;
          }
        }
      }
      // Pure BidiControl sequences stay transparent to breaking (inherit preceding penalty when >= kPenInf).
      bool onlyBidi = true;
      for (u32 p = 0; p < wordBuf.size() && onlyBidi;) onlyBidi = ccOf(utf8Next(wordBuf, p)) == CC::BidiControl;
      if (onlyBidi) {
        const float pen = (count(u) > 0 && B_.pend.back() >= kPenInf) ? kPenInf : 0.0f;
        const bool forbid = count(u) > 0 && B_.forbidGlue.back() != 0;
        word(wordBuf, u, st, pen, ctx, src(wordByte, wordByte + (u32)wordBuf.size()), forbid);
      } else {
        emitWord(wordBuf, wordByte, u, st, ctx, chars);
      }
      wordBuf.clear();
    };
    auto boundary = [&](u32 p) { autospace(u, st, ctx, src(p, p)); };
    auto lastIsCloseSp = [&] {
      return count(u) > 0 && isBlank(count(u) - 1, /*ownedByNext=*/false) && !(B_.pend.back() <= -kPenInf);
    };
    auto lastIsGlyph = [&] {
      return count(u) > 0 && B_.list.items[count(u) - 1].k == IK::Box &&
             runOf(count(u) - 1).rc == RealizeClass::BlankBearing;
    };
    auto pushCjkChar = [&](std::string_view chars, Span span, double definedEm = 0) {
      AdvanceSpec sp;
      sp.str = strs.intern(chars);
      if (definedEm > 0) {
        sp.k = AdvanceSpec::Defined;
        sp.em = definedEm;
      }
      const RealizeClass rc = definedEm > 0 ? RealizeClass::Pinned : RealizeClass::LetterSpaced;
      const u32 b = push(u, IK::Box, firstCc(chars), 0, key(stCjk, ctx, rc), sp, span, (float)cfg.cjkJustifyK, 0.0f);
      if (definedEm > 0) {
        const double px = definedEm * E.fontPx(stCjk);
        fixWidth(u, b, px, suRoundPx(px));
      }
    };

    const u8 runPunct = sty.punct;
    auto pushPunct = [&](std::string_view ch, Span span, u32 cp) {
      const PunctCompress mode = runPunct ? (PunctCompress)(runPunct - 1) : cfg.punctCompress;
      const Blank bl = blankOf(cp, pLoc);
      const bool nostart = isClosePunct(cp) || noStart(cp);
      if (nostart) noBreakBefore(u);
      const float leadPen = nostart ? kPenInf : 0.0f;
      if (bl.l > 0) {
        if (lastIsCloseSp()) {
          if (mode == PunctCompress::Full) pop(u);
          else if (mode == PunctCompress::None) blank(u, stCjk, ctx, span, bl.l, true, leadPen);
          else if (nostart) forbidLast();
        } else if (lastIsGlyph()) {
          if (mode == PunctCompress::None) blank(u, stCjk, ctx, span, bl.l, true, kPenInf);
        } else {
          blank(u, stCjk, ctx, span, bl.l, true, leadPen);
        }
      } else if (lastIsCloseSp()) {
        if (mode == PunctCompress::None) forbidLast();
        else pop(u);
      }
      const u8 cls = firstCc(ch);
      const bool openPunct = (kCCFlags[cls] & kCC_open) != 0;
      AdvanceSpec sp;
      sp.k = AdvanceSpec::MeasuredMinusBlanks;
      sp.str = strs.intern(ch);
      sp.punctLoc = (u8)pLoc;
      push(u, IK::Box, cls, 0, key(stCjk, ctx, RealizeClass::BlankBearing), sp, span, 0.0f,
           openPunct ? kPenInf : 0.0f, /*forbidNextGlue=*/openPunct);
      if (bl.r > 0) blank(u, stCjk, ctx, span, bl.r, false, 0.0f);
    };

    for (u32 e = 0; i < s.size();) {
      const u32 start = i;
      const u32 at = e++;
      i = clusterEnd(s, i);
      u32 j0 = start;
      const u32 cp = (u8)s[start] < 0x80 ? (u8)s[start] : utf8Next(s, j0);
      const CC ccl = cp < 0x80 ? CC::Other : ccOf(cp);

      if (pre && (cp == ' ' || cp == '\t' || ccl == CC::NbSpace)) {
        addWord(start, at);
        prev = PrevClass::Latin;
        continue;
      }
      if (cp == ' ' || cp == '\t') {
        flushWord();
        const size_t c = count(u);
        if (c > 0 && B_.collapsibleAt == c - 1) {
          prev = PrevClass::None;
          continue;
        }
        AdvanceSpec sp;
        sp.str = E.spaceRef;
        push(u, IK::Glue, (u8)GC::Word, IA_SourceSpace, key(st, ctx, RealizeClass::Plain), sp, src(start, i), 1.0f,
             0.0f);
        B_.collapsibleAt = count(u) - 1;
        prev = PrevClass::None;
        continue;
      }
      if (ccl == CC::BidiControl) {
        addWord(start, at);
        continue;
      }
      if (ccl == CC::NbRigid || cp == 0x2007) {
        // U+202F and U+2007 are rigid non-breaking spaces (never turned into
        // stretchable ASCII word spaces), and flushing isolates adjacent words
        // so French hyphenation stays intact beside U+202F.
        flushWord();
        AdvanceSpec sp;
        sp.str = strs.intern(s.substr(start, i - start));
        push(u, IK::Box, (u8)ccl, 0, key(st, ctx, RealizeClass::Rigid), sp, src(start, i), 0.0f, kPenInf,
             /*forbidNextGlue=*/true);
        prev = PrevClass::None;
        continue;
      }
      if (ccl == CC::NbSpace) {
        flushWord();
        AdvanceSpec sp;
        sp.str = E.spaceRef;
        push(u, IK::Glue, (u8)GC::Word, IA_SourceSpace, key(st, ctx, RealizeClass::Plain), sp, src(start, i), 1.0f,
             kPenInf);
        prev = PrevClass::None;
        continue;
      }
      if (ccl == CC::ZwSpace) {
        flushWord();
        const size_t c = count(u);
        if (c > 0 && B_.list.items[c - 1].k == IK::Box && B_.pend[c - 1] >= kPenInf && !B_.forbidGlue[c - 1])
          B_.pend[c - 1] = 0.0f;
        continue;
      }
      if (ccl == CC::WordJoiner) {
        if (!wordBuf.empty()) continue;
        if (count(u) > 0) forbidLast();
        B_.noBreakNext = true;
        continue;
      }
      if (ccl == CC::Emoji) {
        flushWord();
        if (prev == PrevClass::LatinPunct) breakAfterLatinPunct(u);
        if (noStart(cp)) noBreakBefore(u);
        AdvanceSpec sp;
        sp.str = strs.intern(s.substr(start, i - start));
        push(u, IK::Box, (u8)CC::Emoji, 0, key(st, ctx, RealizeClass::Plain), sp, src(start, i), 0.0f, 0.0f);
        prev = PrevClass::Wide;
        continue;
      }
      if (!isPunctGlyph(cp) && (isIdeo(cp) || wideAt(at))) {
        const bool glue = takesAutospace(cp) || isAmbDashOrEllipsis(cp);
        flushWord();
        if (prev == PrevClass::Latin && glue) boundary(start);
        else if (prev == PrevClass::LatinPunct) breakAfterLatinPunct(u);
        if (noStart(cp)) noBreakBefore(u);
        u32 end = 0;
        if (const DefinedAdvance* da = definedAdvanceAt(s, start, cp, end)) {
          u32 cur = start, consumed = 0;
          while (cur < end) {
            cur = clusterEnd(s, cur);
            consumed++;
          }
          end = std::max(cur, i);
          pushCjkChar(s.substr(start, end - start), src(start, end), da->em);
          if (consumed > 1) e += consumed - 1;
          i = end;
        } else {
          pushCjkChar(s.substr(start, i - start), src(start, i));
        }
        prev = glue ? PrevClass::Cjk : PrevClass::Wide;
        continue;
      }
      if (isPunctGlyph(cp)) {
        if (isAmbQuote(cp) && !wideAt(at)) {
          addWord(start, at);
          prev = PrevClass::Latin;
          continue;
        }
        flushWord();
        pushPunct(s.substr(start, i - start), src(start, i), cp);
        prev = PrevClass::Punct;
        continue;
      }
      if (prev == PrevClass::Cjk || prev == PrevClass::Wide || prev == PrevClass::Punct) {
        if (prev == PrevClass::Cjk && InlineFlattener::alnum(cp)) boundary(start);
        else if (InlineFlattener::narrowNoStart(cp) && count(u) > 0) noBreakBefore(u);
      }
      addWord(start, at);
      prev = InlineFlattener::alnum(cp) ? PrevClass::Latin : PrevClass::LatinPunct;
    }
    flushWord(/*atEnd=*/true);
  }

  void doIndent(Flow& u, StyleId st, Span span, double px, double em) {
    AdvanceSpec sp;
    sp.k = AdvanceSpec::Fixed;
    sp.em = em;
    sp.str = E.spaceRef;
    RunRec rk = key(st, ICtx{}, RealizeClass::Pinned);
    rk.syn = SynKind::Indent;
    const u32 i = push(u, IK::Box, 0, 0, rk, sp, span, 0.0f, kPenInf, /*forbidNextGlue=*/true);
    fixWidth(u, i, px, suRoundPx(px));
  }
};

void HlInline::finish(Flow& u) {
  if (fl_.recUnit == &u) replay(u);
  if (B_.cur != &u) return;
  if (!B_.list.items.empty() && B_.pend.back() <= -kPenInf) {
    const u32 lastIdx = (u32)B_.list.items.size() - 1;
    const ColdRec& lc = B_.list.cold[B_.list.items[lastIdx].cold];
    ICtx c;
    c.url = B_.list.runs[B_.list.items[lastIdx].run].link;
    emitHardbreakBox(nullptr, u, c, Span{lc.srcEnd, lc.srcEnd}, kPenInf);
  }
  HList& h = B_.list;
  const size_t n = h.items.size();
  kernContexts(h, strs, styles);
  auto gapAfter = [&](size_t i) { return B_.gapKind[i] == 1 && i + 1 < n && B_.gapKind[i + 1] != 0; };
  auto trailingBlankBreak = [&](size_t i, float p) {
    return p == 0.0f && i + 1 < n && h.items[i + 1].k == IK::Glue && h.items[i + 1].cls == (u8)GC::Blank &&
           !(h.items[i + 1].attrs & IA_OwnedByNext) && B_.pend[i + 1] <= 0.0f;
  };
  auto boxNeedsInfGlueGuard = [&](size_t i, float p) {
    return B_.forbidGlue[i] && p >= kPenInf && i + 1 < n && h.items[i + 1].k == IK::Glue && B_.pend[i + 1] == 0.0f;
  };

  size_t extra = 0;
  for (size_t i = 0; i < n; i++) {
    const HItem& it = h.items[i];
    const float p = B_.pend[i];
    if (it.k == IK::Glue) extra += p != 0;
    else if (it.k == IK::Box) {
      if (gapAfter(i)) extra += 1 + (p != 0);
      else if (boxNeedsInfGlueGuard(i, p) || (p < kPenInf && !trailingBlankBreak(i, p))) extra += 1;
    }
  }

  std::vector<HItem>& out = u.hl.items;
  out.clear();
  out.reserve(n + extra);
  auto penalty = [&](float p, size_t i) {
    HItem& pi = out.emplace_back();
    pi.k = IK::Penalty;
    pi.st = IS_Resolved;
    pi.x = p;
    pi.run = h.items[i].run;
    pi.cold = h.items[i].cold;
  };
  for (size_t i = 0; i < n; i++) {
    HItem it = h.items[i];
    const float p = B_.pend[i];
    if (it.k == IK::Glue) {
      if (p != 0) penalty(p, i);
      out.push_back(it);
      continue;
    }
    if (it.k == IK::Disc) {
      it.x = p;
      out.push_back(it);
      const DiscRec& d = h.discs[it.aux];
      for (u32 s = d.pre; s < d.pre + d.preN; s++) h.side[s].run = it.run;
      continue;
    }
    out.push_back(it);
    if (gapAfter(i)) {
      if (p != 0) penalty(p, i);
      HItem& g = out.emplace_back();
      g.k = IK::Glue;
      g.cls = (u8)GC::InterChar;
      g.st = IS_Resolved;
      g.x = it.x;
      g.run = it.run;
      g.cold = it.cold;
    } else if (boxNeedsInfGlueGuard(i, p)) {
      penalty(kPenInf, i);
    } else if (p < kPenInf && !trailingBlankBreak(i, p)) {
      penalty(p, i);
    }
  }
  HList& dst = u.hl;
  dst.side.assign(h.side.begin(), h.side.end());
  dst.cold.assign(h.cold.begin(), h.cold.end());
  dst.specs.assign(h.specs.begin(), h.specs.end());
  dst.discs.assign(h.discs.begin(), h.discs.end());
  dst.runs.assign(h.runs.begin(), h.runs.end());
  dst.objs.assign(h.objs.begin(), h.objs.end());
  dst.parts.assign(h.parts.begin(), h.parts.end());
  dst.hasDeferred = h.hasDeferred;
  dst.juStyle = B_.juBase;
  dst.juStr = E.spaceRef;
  B_.juBase = 0;
  B_.cur = nullptr;
}

}  // namespace

std::unique_ptr<InlineSink> makeHlInline(EmitEnv& env) { return std::make_unique<HlInline>(env); }

}  // namespace tsr
