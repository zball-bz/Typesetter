#include "cascade.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>

#include "../support/json.h"
#include "semantic_data.gen.h"

namespace tsr {

static_assert(KIND_COUNT <= 127, "kindMask supports up to 127 kinds");

void Cascade::setBase(std::vector<StyleRule> defaults, std::vector<StyleRule> host) {
  ext_.clear();  // a new instantiation: the document's envs start over
  chunks_.assign(1, std::array<RuleEnvId, 16>{});
  depthRules_ = false;
  hasForced_ = false;
  base_ = std::move(defaults);
  for (StyleRule& r : host) base_.push_back(std::move(r));
  byKind_.assign(KIND_COUNT + 1, {});
  forcedByKind_.assign(KIND_COUNT + 1, {});
  for (u32 i = 0; i < (u32)base_.size(); i++) {
    const u16 k = base_[i].sel.kind;
    if (k == 0xFFFE) continue;  // fail-closed never-match sentinel
    const u16 bucket = k < KIND_COUNT ? k : KIND_COUNT;
    if (base_[i].force) {
      forcedByKind_[bucket].push_back(i);
      hasForced_ = true;
    } else {
      byKind_[bucket].push_back(i);
    }
    depthRules_ = depthRules_ || base_[i].sel.depth;
  }
}

RuleEnvId Cascade::extend(RuleEnvId env, StyleRule r) {
  depthRules_ = depthRules_ || r.sel.depth;
  Ext next;
  next.parent = env;
  if (env && env <= ext_.size()) {
    const Ext& p = ext_[env - 1];
    next.kindMaskLo = p.kindMaskLo;
    next.kindMaskHi = p.kindMaskHi;
    next.lastWild = p.lastWild;
    std::memcpy(next.bucketChunk, p.bucketChunk, sizeof(next.bucketChunk));
  }
  const RuleEnvId id = (RuleEnvId)ext_.size() + 1;
  const u16 sk = r.sel.kind;
  if (sk == 0xFFFF) {
    next.prevSameKind = next.lastWild;
    next.lastWild = id;
    next.kindMaskHi |= (1ull << 63);
  } else if (sk < KIND_COUNT && sk < 127) {
    const u32 cIdx = sk >> 4;
    const u32 slot = sk & 15;
    const u32 oldChunk = next.bucketChunk[cIdx];
    next.prevSameKind = chunks_[oldChunk][slot];
    const u32 newChunk = (u32)chunks_.size();
    chunks_.push_back(chunks_[oldChunk]);
    chunks_[newChunk][slot] = id;
    next.bucketChunk[cIdx] = newChunk;
    if (sk < 64) next.kindMaskLo |= (1ull << sk);
    else next.kindMaskHi |= (1ull << (sk - 64));
  }
  next.rule = std::move(r);
  ext_.push_back(std::move(next));
  return id;
}

bool Cascade::matches(const StyleSelector& s, const NodeView& n) const {
  if (s.kind != 0xFFFF && s.kind != (u16)n.kind) return false;
  if (s.role && s.role != n.role) return false;
  if (s.depth && s.depth != n.depth) return false;
  if (s.cls) {  // one of its class tokens
    if (!n.cls) return false;
    const std::string_view want = strs_.get(s.cls), have = strs_.get(n.cls);
    bool hit = false;
    for (size_t at = 0; at <= have.size() && !hit;) {
      size_t sp = have.find(' ', at);
      if (sp == std::string_view::npos) sp = have.size();
      hit = have.substr(at, sp - at) == want;
      at = sp + 1;
    }
    if (!hit) return false;
  }
  if (s.lang) {  // a BCP-47 prefix: zh matches zh-Hans
    if (!n.lang) return false;
    const std::string_view want = strs_.get(s.lang), have = strs_.get(n.lang);
    if (have.size() < want.size()) return false;
    for (size_t i = 0; i < want.size(); i++)
      if (std::tolower((unsigned char)have[i]) != std::tolower((unsigned char)want[i])) return false;
    if (have.size() > want.size() && have[want.size()] != '-') return false;
  }
  for (const auto& [key, val] : s.where) {
    const ArgVal* a = nullptr;
    if (n.args)
      for (const ArgVal& x : *n.args)
        if (x.key == key) {
          a = &x;
          break;  // first item wins, matching attr()
        }
    const std::string_view want = strs_.get(val);
    if (!a) {
      bool matchedDef = false;
      if ((u16)n.kind < KIND_COUNT) {
        const KindInfo& ki = kKinds[(u16)n.kind];
        for (u8 i = 0; i < ki.nAttrs; i++) {
          const AttrSpec& sp = ki.attrs[i];
          if (sp.key == (u16)key && sp.hasDef) {
            if (sp.dom == Dom::Bool) {
              matchedDef = want == (sp.def != 0 ? "true" : "false");
            } else if (sp.dom == Dom::Int || sp.dom == Dom::Num) {
              char buf[32];
              const int len = std::snprintf(buf, sizeof buf, "%g", sp.def);
              matchedDef = len > 0 && want == std::string_view(buf, (size_t)std::min(len, (int)sizeof buf - 1));
            }
            break;
          }
        }
      }
      if (!matchedDef) return false;
      continue;
    }
    if (a->tag == ArgTag::Str) {
      if (strs_.get(a->ref) != want) return false;
    } else if (a->tag == ArgTag::Bool) {
      if ((a->num != 0 ? std::string_view("true") : std::string_view("false")) != want) return false;
    } else if (a->tag == ArgTag::Num) {
      char buf[32];
      const int len = std::snprintf(buf, sizeof buf, "%g", a->num);
      if (len <= 0 || want != std::string_view(buf, (size_t)std::min(len, (int)sizeof buf - 1))) return false;
    } else {
      return false;
    }
  }
  return true;
}

namespace {
struct ClassAccum {
  StrRef buf[8]{};
  size_t n = 0;
  std::vector<StrRef> extra;
  void add(StrRef r) {
    if (!r) return;
    if (n < 8) buf[n++] = r;
    else extra.push_back(r);
  }
  void flush(Interner& strs, StrRef& target) const {
    const size_t total = n + extra.size();
    if (total == 0) return;
    if (total == 1) {
      target = mergeClasses(strs, target, strs.get(buf[0]));
      return;
    }
    std::string joined;
    for (size_t i = extra.size(); i-- > 0;) {
      if (!joined.empty()) joined += ' ';
      joined += strs.get(extra[i]);
    }
    for (size_t i = n; i-- > 0;) {
      if (!joined.empty()) joined += ' ';
      joined += strs.get(buf[i]);
    }
    target = mergeClasses(strs, target, joined);
  }
};
}  // namespace

void Cascade::foldImpl(Styling& st, NodeProps* props, const NodeView& n, RuleEnvId env,
                       const std::vector<ArgVal>& own, bool base, bool includeForced) const {
  static_assert(ARGK_COUNT <= 128, "seen prop bitmask supports up to 128 ArgKs");
  u64 seenLo = 0, seenHi = 0;
  u8 deco = 0;
  bool decoSet = false;
  ClassAccum cls;
  const auto intern = [](u32 r) { return r; };  // rule strings are document StrRefs already
  const auto view = [&](u32 r) { return strs_.get(r); };

  // Patches are applied in STRICTLY REVERSE priority order (highest -> lowest):
  // the first setter of any property slot wins immediately without buffering!
  auto applyRev = [&](const std::vector<ArgVal>& patch) {
    for (size_t k = patch.size(); k-- > 0;) {
      const ArgVal& a = patch[k];
      if ((u16)a.key >= ARGK_COUNT) continue;
      if (a.key == ArgK::decoration && a.tag == ArgTag::Num) {
        deco |= (u8)(u64)a.num;
        decoSet = true;
        continue;
      }
      if (a.key == ArgK::class_) {
        if (a.tag == ArgTag::Str) cls.add(a.ref);
        continue;
      }
      const u16 slot = a.key == ArgK::sizePx ? (u16)ArgK::size : (u16)a.key;
      if (slot < 64) {
        const u64 bit = 1ull << slot;
        if (seenLo & bit) continue;
        seenLo |= bit;
      } else {
        const u64 bit = 1ull << (slot - 64);
        if (seenHi & bit) continue;
        seenHi |= bit;
      }
      if (isNodeArg(a.key)) {
        if (props) applyNodeArg(*props, a, intern, view);
      } else {
        applyStyleArg(st, a, intern, view);
      }
    }
  };

  // 0. Forced host rules (highest priority; supersede own size/props cleanly)
  if (includeForced && hasForced_) {
    const u16 bucket = (u16)n.kind < KIND_COUNT ? (u16)n.kind : KIND_COUNT;
    const std::vector<u32>& fa = forcedByKind_[bucket];
    const std::vector<u32>& fb = forcedByKind_[KIND_COUNT];
    size_t i = fa.size(), j = (bucket == KIND_COUNT) ? 0 : fb.size();
    while (i > 0 || j > 0) {
      u32 r;
      if (j == 0 || (i > 0 && fa[i - 1] > fb[j - 1])) r = fa[--i];
      else r = fb[--j];
      if (matches(base_[r].sel, n)) applyRev(base_[r].patch);
    }
  }

  // 1. Node's own delta (highest before forced)
  if (!own.empty()) applyRev(own);

  // 2. Dynamic ext_ rules in this lexical chain, inner -> outer (descending RuleEnvId)
  if (env && env <= ext_.size()) {
    const Ext& e = ext_[env - 1];
    const u16 k = (u16)n.kind;
    const bool hasWild = (e.kindMaskHi & (1ull << 63)) != 0;
    const bool hasKind = k < KIND_COUNT && k < 127 &&
                         ((k < 64 ? (e.kindMaskLo >> k) : (e.kindMaskHi >> (k - 64))) & 1ull) != 0;
    if (hasWild || hasKind) {
      RuleEnvId a = hasKind ? chunks_[e.bucketChunk[k >> 4]][k & 15] : 0;
      RuleEnvId b = hasWild ? e.lastWild : 0;
      while (a || b) {
        RuleEnvId r;
        if (!b || (a && a > b)) {
          r = a;
          a = ext_[a - 1].prevSameKind;
        } else {
          r = b;
          b = ext_[b - 1].prevSameKind;
        }
        if (matches(ext_[r - 1].rule.sel, n)) applyRev(ext_[r - 1].rule.patch);
      }
    }
  }

  // 3. Base non-forced rules, descending source order (host env 1 -> defaults env 0)
  if (base && !base_.empty()) {
    const u16 bucket = (u16)n.kind < KIND_COUNT ? (u16)n.kind : KIND_COUNT;
    const std::vector<u32>& a = byKind_[bucket];
    const std::vector<u32>& b = byKind_[KIND_COUNT];
    size_t i = a.size(), j = (bucket == KIND_COUNT) ? 0 : b.size();
    while (i > 0 || j > 0) {
      u32 r;
      if (j == 0 || (i > 0 && a[i - 1] > b[j - 1])) r = a[--i];
      else r = b[--j];
      if (matches(base_[r].sel, n)) applyRev(base_[r].patch);
    }
  }

  if (decoSet) st.decoration |= deco;
  cls.flush(strs_, st.classes);
}

void Cascade::applyForced(Styling& st, NodeProps* props, const NodeView& n, const Styling* resetSizeFrom) const {
  if (!hasForced_) return;
  u64 seenLo = 0, seenHi = 0;
  u8 deco = 0;
  bool decoSet = false;
  ClassAccum cls;
  const auto intern = [](u32 r) { return r; };
  const auto view = [&](u32 r) { return strs_.get(r); };
  const u16 bucket = (u16)n.kind < KIND_COUNT ? (u16)n.kind : KIND_COUNT;
  const std::vector<u32>& a = forcedByKind_[bucket];
  const std::vector<u32>& b = forcedByKind_[KIND_COUNT];
  size_t i = a.size(), j = (bucket == KIND_COUNT) ? 0 : b.size();
  while (i > 0 || j > 0) {
    u32 r;
    if (j == 0 || (i > 0 && a[i - 1] > b[j - 1])) r = a[--i];
    else r = b[--j];
    if (!matches(base_[r].sel, n)) continue;
    const std::vector<ArgVal>& patch = base_[r].patch;
    for (size_t k = patch.size(); k-- > 0;) {
      const ArgVal& av = patch[k];
      if ((u16)av.key >= ARGK_COUNT) continue;
      if (av.key == ArgK::decoration && av.tag == ArgTag::Num) {
        deco |= (u8)(u64)av.num;
        decoSet = true;
        continue;
      }
      if (av.key == ArgK::class_) {
        if (av.tag == ArgTag::Str) cls.add(av.ref);
        continue;
      }
      const u16 slot = av.key == ArgK::sizePx ? (u16)ArgK::size : (u16)av.key;
      if (slot < 64) {
        const u64 bit = 1ull << slot;
        if (seenLo & bit) continue;
        seenLo |= bit;
      } else {
        const u64 bit = 1ull << (slot - 64);
        if (seenHi & bit) continue;
        seenHi |= bit;
      }
      if (resetSizeFrom && slot == (u16)ArgK::size) {
        st.sizePx = resetSizeFrom->sizePx;
        st.sizeMul = resetSizeFrom->sizeMul;
      }
      if (isNodeArg(av.key)) {
        if (props) applyNodeArg(*props, av, intern, view);
      } else {
        applyStyleArg(st, av, intern, view);
      }
    }
  }
  if (decoSet) st.decoration |= deco;
  cls.flush(strs_, st.classes);
}

void Cascade::fold(Styling& st, NodeProps& props, const NodeView& n, RuleEnvId env,
                   const std::vector<ArgVal>& own, bool base) const {
  foldImpl(st, &props, n, env, own, base, base && hasForced_);
}

size_t settleMade(ContentNode* root, const Cascade& cascade, NodePropsTable& props, StyleTable& styles,
                  bool foldStyle, const AmbientMap* topAmbient) {
  if (!root) return 0;
  size_t settled = 0;
  // (node, its parent) in preorder; `up`: the ancestors' kinds when a
  // depth selector needs them
  struct At {
    ContentNode* n;
    const ContentNode* parent;
    u32 depth;  // its index in `up`
  };
  const bool depth = cascade.usesDepth();
  std::vector<u16> up;
  std::vector<At> work{{root, nullptr, 0}};
  while (!work.empty()) {
    At a = work.back();
    work.pop_back();
    ContentNode* n = a.n;
    if (depth) up.resize(a.depth);
    if (n->props == kPropsUnset) {
      PropsId parentProps = a.parent && a.parent->props != kPropsUnset ? a.parent->props : 0;
      StyleId parentStyle = a.parent ? a.parent->style : 0;
      StyleId parentScope = a.parent ? a.parent->scope : 0;
      if (a.parent == root && topAmbient) {
        if (auto it = topAmbient->find(n); it != topAmbient->end()) {
          parentStyle = it->second.first;
          parentScope = it->second.first;
          parentProps = it->second.second;
        }
      }
      NodeProps np = inheritProps(props.get(parentProps));
      const StyleId oldStyle = n->style;
      const StyleId oldScope = n->scope;
      const RuleEnvId env = n->env != kEnvUnset ? n->env : a.parent ? a.parent->env : 0;
      Cascade::NodeView view{n->kind};
      view.args = &n->args;
      view.role = attrStr(n, ArgK::role);
      view.cls = attrStr(n, ArgK::class_);
      if (depth)
        for (u16 k : up) view.depth += k == (u16)n->kind;
      if (!foldStyle) {
        Styling st = styles.get(oldStyle);  // Mat-made nodes already computed n->style; resolve props only
        view.lang = st.lang;
        cascade.fold(st, np, view, env, {});
        n->props = props.idOf(np);
        n->env = env;
        settled++;
      } else {
        Styling st = styles.get(parentStyle);
        const Styling& sc = styles.get(oldScope);
        const Styling& psc = styles.get(parentScope);
        view.lang = sc.lang != psc.lang ? sc.lang : st.lang;
        cascade.reenter(st, view, env, sc, psc, &np);
        const StyleId newStyle = styles.idOf(st);
        n->style = newStyle;
        n->props = props.idOf(np);
        n->env = env;
        settled++;
        // If settling this normalized/unwrapped node changed its style (e.g. para{cont} or N2 role transfer),
        // re-enter existing content descendants so their computed styles reflect it.
        if (newStyle != oldStyle && !n->kids.empty()) {
          struct Re {
            ContentNode* c;
            StyleId parentStyle;
            StyleId oldParentScope;
            PropsId parentProps;
            RuleEnvId parentEnv;
            u32 upDepth;
          };
          std::vector<u16> reUp;
          if (depth) {
            reUp = up;
            reUp.push_back((u16)n->kind);
          }
          const u32 childBase = depth ? (u32)reUp.size() : 0;
          std::vector<Re> reWork;
          reWork.reserve(n->kids.size());
          for (size_t k = n->kids.size(); k-- > 0;) {
            ContentNode* kid = n->kids[k];
            if (isInlineLevel(kid->kind) ||
                (kid->props != kPropsUnset && !(n->kind == Kind::codeblock && slotOf(kid, cascade.interner()) == SlotId::Margin)))
              reWork.push_back({kid, newStyle, oldScope, n->props, env, childBase});
          }
          while (!reWork.empty()) {
            Re r = reWork.back();
            reWork.pop_back();
            ContentNode* c = r.c;
            if (depth) reUp.resize(r.upDepth);
            const StyleId cOldScope = c->scope;
            const RuleEnvId cEnv = c->env != kEnvUnset ? c->env : r.parentEnv;
            Styling childSt = styles.get(r.parentStyle);
            const Styling& csc = styles.get(cOldScope);
            const Styling& cpsc = styles.get(r.oldParentScope);
            Cascade::NodeView cv{c->kind};
            cv.args = &c->args;
            cv.role = attrStr(c, ArgK::role);
            cv.cls = attrStr(c, ArgK::class_);
            cv.lang = csc.lang != cpsc.lang ? csc.lang : childSt.lang;
            if (depth)
              for (u16 k : reUp) cv.depth += k == (u16)c->kind;
            const bool needProps = c->props == kPropsUnset;
            NodeProps cnp = inheritProps(props.get(r.parentProps));
            cascade.reenter(childSt, cv, cEnv, csc, cpsc, &cnp);
            c->style = styles.idOf(childSt);
            if (needProps) {
              c->env = cEnv;
              settled++;
            }
            c->props = props.idOf(cnp);
            if (depth) reUp.push_back((u16)c->kind);
            const PropsId nextProps = c->props != kPropsUnset ? c->props : r.parentProps;
            for (size_t k = c->kids.size(); k-- > 0;) {
              ContentNode* gk = c->kids[k];
              if (isInlineLevel(gk->kind) ||
                  (gk->props != kPropsUnset && !(c->kind == Kind::codeblock && slotOf(gk, cascade.interner()) == SlotId::Margin)))
                reWork.push_back({gk, c->style, cOldScope, nextProps, cEnv, r.upDepth + 1});
            }
          }
        }
      }
    }
    if (depth) up.push_back((u16)n->kind);
    for (size_t k = n->kids.size(); k-- > 0;) work.push_back({n->kids[k], n, a.depth + 1});
  }
  return settled;
}

void Cascade::make(Styling& st, Styling& scope, const NodeView& n, RuleEnvId env, const StyleDelta& own,
                   float mul) const {
  const Styling parent = st;
  foldImpl(st, nullptr, n, env, {}, true, false);
  applyDelta(st, own);
  if (mul != 1.0f) {  // relative to the parent's size, over a rule's
    st.sizePx = parent.sizePx;
    st.sizeMul = parent.sizeMul * mul;
  }
  applyDelta(scope, own);
  scope.sizeMul *= mul;
  applyForced(st, nullptr, n, &parent);
}

void Cascade::reenter(Styling& st, const NodeView& n, RuleEnvId env, const Styling& scope,
                      const Styling& scopeParent, NodeProps* props) const {
  const Styling parent = st;
  foldImpl(st, props, n, env, {}, true, false);
  const Styling& a = scope;
  const Styling& b = scopeParent;
  if (a.weight != b.weight) st.weight = a.weight;
  if (a.italic != b.italic) st.italic = a.italic;
  st.decoration |= a.decoration & ~b.decoration;
  if (a.fontRole != b.fontRole) st.fontRole = a.fontRole;
  if (a.baseline != b.baseline) st.baseline = a.baseline;
  if (a.hang != b.hang) st.hang = a.hang;
  if (a.fontFamily != b.fontFamily) st.fontFamily = a.fontFamily;
  if (a.lang != b.lang) st.lang = a.lang;
  if (a.color != b.color) st.color = a.color;
  if (a.features != b.features) st.features = a.features;
  if (a.punct != b.punct) st.punct = a.punct;
  if (a.space != b.space) st.space = a.space;
  if (a.wrap != b.wrap) st.wrap = a.wrap;
  if (a.autospace != b.autospace) st.autospace = a.autospace;
  if (a.hyphens != b.hyphens) st.hyphens = a.hyphens;
  if (a.overflowWrap != b.overflowWrap) st.overflowWrap = a.overflowWrap;
  if (a.dir != b.dir) st.dir = a.dir;
  if (a.classes != b.classes && a.classes) {
    // Only propagate class tokens introduced between scopeParent and scope.
    const std::string_view have = b.classes ? strs_.get(b.classes) : std::string_view{};
    const std::string_view cur = strs_.get(a.classes);
    std::string added;
    for (size_t at = 0; at < cur.size();) {
      size_t sp = cur.find(' ', at);
      if (sp == std::string_view::npos) sp = cur.size();
      const std::string_view tok = cur.substr(at, sp - at);
      if (!tok.empty()) {
        bool inB = false;
        for (size_t bt = 0; bt < have.size() && !inB;) {
          size_t bsp = have.find(' ', bt);
          if (bsp == std::string_view::npos) bsp = have.size();
          inB = have.substr(bt, bsp - bt) == tok;
          bt = bsp + 1;
        }
        if (!inB) {
          if (!added.empty()) added += ' ';
          added += tok;
        }
      }
      at = sp + 1;
    }
    if (!added.empty()) st.classes = mergeClasses(strs_, st.classes, added);
  }
  if (a.script != b.script) st.script = a.script;
  if (a.sizePx != b.sizePx) {  // an absolute size
    st.sizePx = a.sizePx;
    st.sizeMul = a.sizeMul;
  } else if (a.sizeMul != b.sizeMul) {  // a relative one, against the new parent's
    st.sizePx = parent.sizePx;
    st.sizeMul = b.sizeMul > 0.0f ? parent.sizeMul * (a.sizeMul / b.sizeMul) : a.sizeMul;
  }
  applyForced(st, props, n, &parent);
}

// ---- rules in JSON ------------------------------------------------------------

std::string_view defaultRulesJson() { return kDefaultsJson; }

namespace {
ArgK styleKey(std::string_view k, bool& ok) {
  for (const StyleKeyRow& r : kStyleKeys)
    if (k == r.key) {
      ok = true;
      return r.attr;
    }
  ok = false;
  return ArgK::weight;
}
ArgK argKeyNamed(std::string_view k, bool& ok) {
  for (u16 i = 0; i < ARGK_COUNT; i++)
    if (k == argName((ArgK)i)) {
      ok = true;
      return (ArgK)i;
    }
  ok = false;
  return ArgK::weight;
}
u16 kindNamed(std::string_view k) {
  for (u16 i = 0; i < KIND_COUNT; i++)
    if (k == kKinds[i].name) return i;
  return 0xFFFF;
}
}  // namespace

std::vector<StyleRule> parseRules(std::string_view json, Interner& strs, DiagSink& diags, const char* origin,
                             const SettingText& setting, bool allowForce) {
  std::vector<StyleRule> out;
  JsonValue doc;
  JsonReader rd;
  auto bad = [&](const std::string& why) { diags.add(Sev::Warning, "style-rule", {}, std::string(origin) + ": " + why); };
  if (!rd.parse(json, doc)) {
    bad(std::string("not JSON (") + rd.error() + ")");
    return out;
  }
  if (doc.t != JsonValue::T::Arr) {
    bad("rules are an array");
    return out;
  }
  for (const JsonValue& item : doc.arr) {
    const JsonValue *sel = nullptr, *patch = nullptr, *force = nullptr;
    if (item.t == JsonValue::T::Arr && item.arr.size() == 2) {
      sel = &item.arr[0];
      patch = &item.arr[1];
    } else if (item.t == JsonValue::T::Obj) {
      sel = item.get("select");
      patch = item.get("patch");
      force = item.get("force");
    }
    if (!sel || !patch || patch->t != JsonValue::T::Obj) {
      bad("a rule is [selector, patch] or {select, patch, force}");
      continue;
    }
    StyleRule r;
    const bool wantsForce = force && force->t == JsonValue::T::Bool && force->b;
    if (wantsForce && !allowForce)
      bad("force is only permitted in host style.rules");
    r.force = allowForce && wantsForce;
    bool ok = true;
    auto selKind = [&](std::string_view k) {
      r.sel.kind = kindNamed(k);
      if (r.sel.kind == 0xFFFF) {
        bad("no kind '" + std::string(k) + "'");
        ok = false;
      }
    };
    if (sel->t == JsonValue::T::Str) {
      selKind(sel->str);
    } else if (sel->t == JsonValue::T::Obj) {
      for (size_t i = 0; i < sel->keys.size() && ok; i++) {
        const std::string& k = sel->keys[i];
        const JsonValue& v = sel->vals[i];
        auto text = [&]() -> std::string {
          if (v.t == JsonValue::T::Str) return v.str;
          if (v.t == JsonValue::T::Bool) return v.b ? "true" : "false";
          if (v.t == JsonValue::T::Num) {
            std::string t;
            appendf(t, "%g", v.num);
            return t;
          }
          return "";
        };
        if (k == "kind") selKind(text());
        else if (k == "role") r.sel.role = strs.intern(text());
        else if (k == "class") r.sel.cls = strs.intern(text());
        else if (k == "lang" || k == "textLang") r.sel.lang = strs.intern(text());
        else if (k == "depth") {
          if (v.t == JsonValue::T::Num && std::isfinite(v.num)) {
            r.sel.depth = (u8)std::clamp(v.num, 1.0, 16.0);
          } else {
            bad("selector depth must be a finite number");
            ok = false;
          }
        }
        else {  // where: one of its own attributes
          bool known;
          const ArgK key = argKeyNamed(k, known);
          if (!known) {
            bad("a selector key '" + k + "' names no attribute");
            ok = false;
          } else {
            r.sel.where.push_back({key, strs.intern(text())});
          }
        }
      }
    } else {
      bad("a selector is a kind name or an object");
      ok = false;
    }
    if (!ok) continue;
    // the patch: style keys (as $.style.push takes them) or attribute names;
    // nested objects are key paths (par: {indent} = par.indent)
    std::function<void(const JsonValue&, const std::string&)> keys = [&](const JsonValue& o, const std::string& pre) {
      for (size_t i = 0; i < o.keys.size(); i++) {
        const std::string path = pre.empty() ? o.keys[i] : pre + "." + o.keys[i];
        const JsonValue& v = o.vals[i];
        if (v.t == JsonValue::T::Obj && !v.get("setting")) {
          keys(v, path);
          continue;
        }
        bool known;
        ArgK key = styleKey(path, known);
        if (!known) key = argKeyNamed(path, known);
        if (!known) {
          bad("a patch key '" + path + "' is no style property");
          continue;
        }
        ArgVal a{key, ArgTag::Null, 0, 0};
        std::string text;
        if (v.t == JsonValue::T::Obj) {  // {"setting": "code.scale", "unit": "em"}
          const JsonValue* s = v.get("setting");
          const JsonValue* u = v.get("unit");
          if (!setting || !s || s->t != JsonValue::T::Str || !setting(s->str, text)) {
            bad("a patch names an unknown setting");
            continue;
          }
          if (text.empty()) continue;  // unset: no value
          if (u && u->t == JsonValue::T::Str) text += u->str;
          // its tag from the attribute's domain (plan P3-02)
          const Dom dom = styledDom(key);
          if (dom == Dom::Bool) {
            a.tag = ArgTag::Bool;
            a.num = text == "true" ? 1 : 0;
          } else if (dom == Dom::Num || dom == Dom::Int) {
            a.tag = ArgTag::Num;
            a.num = std::strtod(text.c_str(), nullptr);
          } else {
            a.tag = ArgTag::Str;
          }
        } else if (v.t == JsonValue::T::Str) {
          a.tag = ArgTag::Str;
          text = v.str;
        } else if (v.t == JsonValue::T::Num) {
          a.tag = ArgTag::Num;
          a.num = v.num;
        } else if (v.t == JsonValue::T::Bool) {
          a.tag = ArgTag::Bool;
          a.num = v.b ? 1 : 0;
        }
        std::string why;
        if (!checkStyledValue(a, text, why)) {
          bad("'" + path + "': " + why);
          continue;
        }
        if (a.tag == ArgTag::Str) a.ref = strs.intern(text);
        r.patch.push_back(a);
      }
    };
    keys(*patch, "");
    out.push_back(std::move(r));
  }
  return out;
}

}  // namespace tsr
