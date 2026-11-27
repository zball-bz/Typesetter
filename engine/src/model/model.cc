#include "model.h"

#include "../elements/registry.h"
#include "cascade.h"

#include <algorithm>
#include <unordered_map>

namespace tsr {

namespace {
struct Inst {
  const RawOps& raw;
  Arena& arena;
  Interner& strs;
  StyleTable& styles;
  DiagSink& diags;
  const Registry& reg;
  Cascade& cascade;
  NodePropsTable& propsTable;
  bool allowRawHtml = false;
  u32 epoch = 0;  // the positional declarations before the EMIT being copied
  bool depth = false;  // a rule selects by depth: ancestors are tracked
  struct PathRec {
    u16 kind;
    u32 up;  // ~0u: none
  };
  std::vector<PathRec> paths;
  StrRef captionRole = strs.intern("caption");
  const std::unordered_map<u32, size_t>* declById = nullptr;
  std::vector<u32>* assignedEpoch = nullptr;
  std::unordered_map<const ContentNode*, NodeSource>* nodeSources = nullptr;

  // an attribute with its strings in the document's interner
  ArgVal interned(const ArgVal& a) const {
    ArgVal v = a;
    if (a.tag == ArgTag::Str) v.ref = strs.intern(raw.strings[a.ref]);
    if (a.key == ArgK::ext) v.name = strs.intern(raw.strings[a.name]);
    return v;
  }
  static bool isMatch(ArgK k) {
    return k == ArgK::matchKind || k == ArgK::matchRole || k == ArgK::matchClass || k == ArgK::matchLang ||
           k == ArgK::matchDepth || k == ArgK::matchWhere;
  }
  // a node in a slot of `parent` whose model is data (schema "slots": a
  // code block's margin)
  bool dataPart(u32 id, Kind parent) const {
    const RawNode& c = resolveAlias(raw, id);
    for (const ArgVal& a : c.args)
      if (a.key == ArgK::slot && a.tag == ArgTag::Str)
        for (u8 i = 1; i < SLOT_COUNT; i++)
          if (raw.strings[a.ref] == kSlots[i].name)
            return kSlots[i].model == Body::Data && slotOn((SlotId)i, parent);
    return false;
  }
  // a styled node with match attributes is a rule (plan P3-01: $.set,
  // style.where), its other attributes the patch
  static bool isRule(const RawNode& n) {
    if (n.kind != Kind::styled) return false;
    for (const ArgVal& a : n.args)
      if (isMatch(a.key)) return true;
    return false;
  }
  StyleRule ruleOf(const RawNode& n) {
    StyleRule r;
    bool valid = true;
    for (const ArgVal& a : n.args) {
      const std::string_view v = a.tag == ArgTag::Str ? raw.strings[a.ref] : std::string_view{};
      // the selector's keys (match*); every other attribute is the patch
      // (an ArgK is one of ~110 rows: the few the selector reads, not a
      // switch over all of them)
      if (a.key == ArgK::matchKind) {
        bool found = false;
        for (u16 k = 0; k < KIND_COUNT; k++)
          if (v == kKinds[k].name) {
            r.sel.kind = k;
            found = true;
          }
        if (!found) valid = false;
      } else if (a.key == ArgK::matchRole) {
        r.sel.role = strs.intern(v);
      } else if (a.key == ArgK::matchClass) {
        r.sel.cls = strs.intern(v);
      } else if (a.key == ArgK::matchLang) {
        r.sel.lang = strs.intern(v);
      } else if (a.key == ArgK::matchDepth) {
        if (a.tag == ArgTag::Num && a.num > 0 && a.num <= 1e9) r.sel.depth = (u16)std::clamp(a.num, 0.0, 65535.0);
        else valid = false;
      } else if (a.key == ArgK::matchWhere) {  // "level=1;ordered=true"
        for (size_t at = 0; at < v.size();) {
          size_t semi = v.find(';', at);
          if (semi == std::string_view::npos) semi = v.size();
          const std::string_view pair = v.substr(at, semi - at);
          if (!pair.empty()) {
            const size_t eq = pair.find('=');
            bool found = false;
            if (eq != std::string_view::npos) {
              const std::string_view keyName = pair.substr(0, eq);
              for (u16 k = 0; k < ARGK_COUNT; k++)
                if (keyName == argName((ArgK)k)) {
                  r.sel.where.push_back({(ArgK)k, strs.intern(pair.substr(eq + 1))});
                  found = true;
                  break;
                }
            }
            if (!found) valid = false;  // fail-closed on malformed where predicate
          }
          at = semi + 1;
        }
      } else if (a.key != ArgK::style) {
        r.patch.push_back(interned(a));
      }
    }
    if (!valid) r.sel.kind = 0xFFFE;  // fail-closed sentinel: matches nothing
    return r;
  }

  // fold one style attribute onto an effective style
  void applyPatch(Styling& st, const ArgVal& a) {
    applyStyleArg(st, a, [&](u32 ref) { return strs.intern(raw.strings[ref]); },
                  [&](u32 ref) { return raw.strings[ref]; });
    if (a.key == ArgK::class_ && a.tag == ArgTag::Str) st.classes = mergeClasses(strs, st.classes, raw.strings[a.ref]);
  }
  // fold a delta node (plan P2-08: a childless styled node — a STYLE_PUSH's,
  // a node's own `style`) onto an effective style and block properties
  void applyDelta(Styling& st, NodeProps* np, u32 id) {
    const auto intern = [&](u32 ref) { return strs.intern(raw.strings[ref]); };
    const auto view = [&](u32 ref) { return raw.strings[ref]; };
    for (const ArgVal& a : resolveAlias(raw, id).args) {
      if (np && isNodeArg(a.key)) applyNodeArg(*np, a, intern, view);
      else applyPatch(st, a);
    }
  }

  // InstLimits (plan P0-07, D-I03): a DAG value emitted many times is copied
  // per occurrence, so a few bytes of ops can describe an exponential tree.
  // The copy runs on an explicit stack and stops at a node budget and a depth
  // bound; the cut-off subtree becomes an error{inst-limit} node.
  size_t budget = 0;
  bool limitReported = false;
  bool cutQueued = false;
  static constexpr u32 kMaxDepth = 256;

  ContentNode* limitNode(Span sp, const char* what) {
    if (!limitReported) {
      diags.add(Sev::Error, "inst-limit", sp, std::string("document exceeds the ") + what);
      limitReported = true;
    }
    ContentNode* e = arena.make<ContentNode>();
    e->kind = Kind::error;
    e->span = sp;
    e->args.push_back({ArgK::message, ArgTag::Str, 0, strs.intern(std::string("content cut: ") + what)});
    e->args.push_back({ArgK::code, ArgTag::Str, 0, strs.intern("inst-limit")});
    return e;
  }

  // rules: whether the rules in force apply (a declaration's template is
  // style-neutral: they apply where it is used)
  ContentNode* copy(u32 rootId, const Styling& inherited, RuleEnvId env0 = 0, bool rules = true,
                    PropsId props0 = 0, bool trackDeclMarks = true) {
    // verb: inside a code or verbatim body, whose newlines are its lines;
    // props: the parent's block properties, env: the rules in force
    struct Pending {
      ContentNode* parent;
      u32 id;
      Styling inh;
      StyleId scope;  // the parent's scope (model.h)
      u32 depth;
      u16 inside;
      bool verb;
      PropsId props;
      RuleEnvId env;
      u32 path;
      bool directFigure;
      bool overBudget;
      u32 sourceId = 0;
    };
    const bool rootOver = budget == 0;
    if (!rootOver) budget--;
    std::vector<Pending> work;
    work.push_back({nullptr, rootId, inherited, styles.idOf(inherited), 0, 0, false, props0, env0, ~0u, false, rootOver, 0});
    ContentNode* result = nullptr;
    while (!work.empty()) {
      Pending p = std::move(work.back());
      work.pop_back();
      // an AT alias (plan P2-04) is its target at the alias's span
      const RawNode& an = raw.nodes[p.id];
      const RawNode& rn = an.alias != kNoAlias ? raw.nodes[an.alias] : an;
      const RawNodeSource* rsPtr = nullptr;
      if (!raw.nodeSources.empty()) {
        auto sit = raw.nodeSources.find(p.id);
        if (sit == raw.nodeSources.end() && an.alias != kNoAlias) sit = raw.nodeSources.find(an.alias);
        if (sit != raw.nodeSources.end() && sit->second.sourceId != 0) rsPtr = &sit->second;
      }
      const u32 mySourceId = rsPtr ? rsPtr->sourceId : 0;
      // span containment (design T2 S7, document-model §1): a node whose span
      // is empty or outside its parent's takes the parent's, only within the
      // same source (host nodes under template wrappers keep host spans;
      // cross-source template nodes map to callSite with origSpan preserved)
      Span sp = an.span;
      if (mySourceId != 0) {
        sp = rsPtr->callSite;
      } else if (p.parent && p.sourceId == 0 && !p.parent->span.empty() &&
                 (sp.empty() || sp.start < p.parent->span.start || sp.end > p.parent->span.end)) {
        sp = p.parent->span;
      }
      if (rn.kind == Kind::decl_mark && !p.overBudget) {
        if (trackDeclMarks && declById && assignedEpoch) {
          u32 markEpoch = 0;
          for (const ArgVal& a : rn.args)
            if (a.key == ArgK::epoch && a.tag == ArgTag::Num && a.num > 0) {
              markEpoch = (u32)std::clamp(a.num, 0.0, 1073741824.0);
              break;
            }
          if (markEpoch > 0) {
            auto dit = declById->find(markEpoch - 1);
            if (dit != declById->end() && (*assignedEpoch)[dit->second] == 0)
              (*assignedEpoch)[dit->second] = ++epoch;
          }
        }
        continue;
      }
      ContentNode* n;
      Styling ownStyle = p.inh;
      if (p.overBudget) {
        n = limitNode(sp, "instantiation node budget");
      } else if (p.depth > kMaxDepth) {
        n = limitNode(sp, "maximum nesting depth");
      } else if (rn.kind == Kind::raw && !allowRawHtml) {
        diags.add(Sev::Error, "raw-disabled", sp, "raw HTML is disabled");
        n = arena.make<ContentNode>();
        n->kind = Kind::error;
        n->span = sp;
        n->declEpoch = epoch;
        n->args.push_back({ArgK::message, ArgTag::Str, 0, strs.intern("raw HTML is disabled")});
        n->args.push_back({ArgK::code, ArgTag::Str, 0, strs.intern("raw-disabled")});
      } else {
        // its own delta: a styled node's attributes (unless it is a rule: a
        // style.where, whose patch is its subtree's), then its `style` (plan
        // P2-08); the cascade folds the rules in force under it (plan P3-01)
        std::vector<ArgVal> delta;
        RuleEnvId kidsEnv = p.env;
        if (rn.kind == Kind::styled && isRule(rn)) {
          kidsEnv = cascade.extend(p.env, ruleOf(rn));
        } else if (rn.kind == Kind::styled) {
          for (const ArgVal& a : rn.args)
            if (a.key != ArgK::style) delta.push_back(interned(a));
        }
        // a kind's settable arguments that alias property rows (plan P3-02:
        // a code block's snapKerning, features, …) are its own style first
        for (const ArgVal& a : rn.args) {
          ArgK to;
          if (!propAlias(rn.kind, a.key, to)) continue;
          ArgVal v = interned(a);
          v.key = to;  // (plan P3-14: a declared alias patches its row)
          delta.push_back(v);
        }
        for (const ArgVal& a : rn.args)
          if (a.key == ArgK::style && a.tag == ArgTag::Node)
            for (const ArgVal& b : resolveAlias(raw, a.ref).args) delta.push_back(interned(b));
        n = arena.make<ContentNode>();
        n->kind = rn.kind;
        n->span = sp;
        n->declEpoch = epoch;
        n->env = kidsEnv;
        if (nodeSources && rsPtr) {
          (*nodeSources)[n] = NodeSource{rsPtr->sourceId, strs.intern(raw.strings[rsPtr->uri]), rsPtr->callSite, an.span};
        }
        const bool own = mySourceId == 0 && an.alias == kNoAlias && sp.start == rn.span.start && sp.end == rn.span.end;
        const std::vector<u32>* map = own && !rn.rawmap.empty() ? &rn.rawmap : nullptr;
        std::vector<u32> identity;
        if (rn.isText) {
          std::string_view str = raw.strings[rn.str];
          n->str = strs.intern(str);
          const u32 rawLen = rn.span.end - rn.span.start;
          const bool mapped = own && !rn.span.empty() && (map || str.size() == rawLen);
          n->srcExact = mapped;  // (plan P4-03) its clusters' source spans are exact
          if (!p.verb && str.find('\n') != std::string_view::npos) {
            // soft breaks (plan P2-10) stay until the paragraph context
            // resolves them (plan P4-02: resolveSoftBreaks, after the normal
            // form); a mapped text keeps an explicit map for it to rebuild
            if (mapped && !map) {
              identity = {0, 0};
              map = &identity;
            } else if (!mapped) {
              map = nullptr;
            }
          }
        }
        if (map) {
          u32* m = arena.allocArray<u32>(map->size());
          std::copy(map->begin(), map->end(), m);
          n->rawmap = m;
          n->nrawmap = (u32)map->size();
        }
        // a formula (plan P2-15): `math` on the wire, the engine's level
        // forms inside — display is a block (mathblock), else inline
        // (mathinline) —, its mathsrc fragments and holes as kids
        bool display = false;
        if (rn.kind == Kind::math) {
          for (const ArgVal& a : rn.args) display = display || (a.key == ArgK::display && a.tag == ArgTag::Bool && a.num != 0);
          n->kind = display ? Kind::mathblock : Kind::mathinline;
        }
        if (rn.kind == Kind::mathsrc && (!p.parent || (p.parent->kind != Kind::mathinline &&
                                                       p.parent->kind != Kind::mathblock))) {
          diags.add(Sev::Warning, "content-model", sp, "a mathsrc fragment outside a formula is dropped");
          n->kind = Kind::error;
          n->args.push_back({ArgK::message, ArgTag::Str, 0, strs.intern("a mathsrc fragment outside a formula")});
          n->args.push_back({ArgK::code, ArgTag::Str, 0, strs.intern("content-model")});
          if (p.parent) p.parent->kids.push_back(n);
          else result = n;
          continue;
        }
        for (const ArgVal& a : rn.args) {
          if (a.key == ArgK::style) continue;  // folded into n->style
          if (rn.kind == Kind::math && a.key == ArgK::display) continue;  // its kind says it
          ArgVal v = a;
          if (a.tag == ArgTag::Str) v.ref = strs.intern(raw.strings[a.ref]);
          if (a.key == ArgK::ext) v.name = strs.intern(raw.strings[a.name]);
          n->args.push_back(v);
        }
        // the cascade (plan P3-01): the rules in force, then its own delta
        NodeProps np = inheritProps(propsTable.get(p.props));
        Cascade::NodeView view{n->kind};
        view.args = &n->args;
        view.role = attrStr(n, ArgK::role);
        const SlotId nodeSlot = slotOf(n, strs);
        // a direct paragraph of a figure-box element (or caption slot / transparent
        // wrapper directly inside it) reads as its caption, without leaking into
        // nested quote/list/non-caption group blocks
        if (!view.role && n->kind == Kind::para && (p.directFigure || nodeSlot == SlotId::Caption))
          view.role = captionRole;
        view.cls = attrStr(n, ArgK::class_);
        view.lang = ownStyle.lang;
        for (const ArgVal& a : delta)
          if (a.key == ArgK::lang && a.tag == ArgTag::Str) view.lang = a.ref;
        u32 path = p.path;
        if (depth) {
          paths.push_back({(u16)n->kind, p.path});
          path = (u32)paths.size() - 1;
          for (u32 up = p.path; up != ~0u; up = paths[up].up) view.depth += paths[up].kind == (u16)n->kind;
        }
        cascade.fold(ownStyle, np, view, rules ? p.env : 0, delta, rules);
        // (plan P3-18) its class tokens join the classes in force on its runs and scope
        if (view.cls) ownStyle.classes = mergeClasses(strs, ownStyle.classes, strs.get(view.cls));
        n->style = styles.idOf(ownStyle);
        if (delta.empty() && !view.cls) {  // its scope: its own delta, no rule
          n->scope = p.scope;
        } else {
          Styling a = styles.get(p.scope);
          if (!delta.empty()) {
            NodeProps unused;
            cascade.fold(a, unused, view, 0, delta, false);
          }
          if (view.cls) a.classes = mergeClasses(strs, a.classes, strs.get(view.cls));
          n->scope = styles.idOf(a);
        }
        n->props = propsTable.idOf(np);
        n->cls = reg.classify(n, p.inside, strs);  // membership, once (plan P1-10)
        const bool isFigureBox = n->cls && reg.cls(n->cls).box == ElementClass::Box::Figure;
        const bool keepDirectFigure =
            isFigureBox || (p.directFigure && (levelOf(n->kind) == Level::Transparent || nodeSlot == SlotId::Caption));
        const size_t avail = std::min(rn.children.size(), budget);
        budget -= avail;
        const bool needCut = avail < rn.children.size() && !limitReported && !cutQueued;
        if (needCut) cutQueued = true;
        n->kids.reserve(avail + (needCut ? 1 : 0));
        if (needCut) {
          const u32 cid = rn.children[avail];
          const bool beside = dataPart(cid, n->kind);
          work.push_back({n, cid, beside ? p.inh : ownStyle, beside ? p.scope : n->scope, p.depth + 1,
                          n->cls ? n->cls : p.inside,
                          p.verb || kKinds[(u16)n->kind].body == Body::Code || kKinds[(u16)n->kind].body == Body::Text,
                          beside ? p.props : n->props, beside ? p.env : kidsEnv, path,
                          beside ? false : keepDirectFigure, true, mySourceId});
        }
        for (size_t c = avail; c-- > 0;) {
          const u32 cid = rn.children[c];
          // a part in a data slot of this node (a code block's margin,
          // plan P3-01) is beside its content, not in it: it takes the
          // node's own context, not its computed style
          const bool beside = dataPart(cid, n->kind);
          work.push_back({n, cid, beside ? p.inh : ownStyle, beside ? p.scope : n->scope, p.depth + 1,
                          n->cls ? n->cls : p.inside,
                          p.verb || kKinds[(u16)n->kind].body == Body::Code ||
                              kKinds[(u16)n->kind].body == Body::Text,
                          beside ? p.props : n->props, beside ? p.env : kidsEnv, path,
                          beside ? false : keepDirectFigure, false, mySourceId});
        }
      }
      if (p.parent) p.parent->kids.push_back(n);
      else result = n;
    }
    return result;
  }
};
}  // namespace

ContentTree instantiate(const RawOps& raw, Arena& arena, Interner& strs, StyleTable& styles, NodePropsTable& props,
                        Cascade& cascade, DiagSink& diags, const Registry& reg, bool allowRawHtml) {
  ContentTree t;
  ContentNode* root = arena.make<ContentNode>();
  root->kind = Kind::doc;
  t.root = root;
  if (!raw.ok) return t;

  std::unordered_map<u32, size_t> declById;
  std::vector<u32> assignedEpoch(raw.decls.size(), 0);
  bool hasPositional = false;
  for (size_t i = 0; i < raw.decls.size(); i++) {
    const RawDecl& rd = raw.decls[i];
    if (rd.type && !kDecls[rd.type].hoisted) {
      hasPositional = true;
      declById[rd.declId] = i;
    }
  }
  std::vector<bool> deferred(raw.decls.size(), false);
  if (hasPositional) {
    for (const RawNode& rn : raw.nodes) {
      if (rn.kind != Kind::decl_mark) continue;
      for (const ArgVal& a : rn.args) {
        if (a.key == ArgK::epoch && a.tag == ArgTag::Num && a.num > 0) {
          const u32 targetId = (u32)std::clamp(a.num, 0.0, 1073741824.0) - 1;
          auto it = declById.find(targetId);
          if (it != declById.end()) deferred[it->second] = true;
          break;
        }
      }
    }
  }
  std::vector<size_t> nonDeferred;
  for (size_t i = 0; i < raw.decls.size(); i++) {
    const RawDecl& rd = raw.decls[i];
    if (rd.type && !kDecls[rd.type].hoisted && !deferred[i]) nonDeferred.push_back(i);
  }
  std::stable_sort(nonDeferred.begin(), nonDeferred.end(),
                   [&](size_t a, size_t b) { return raw.decls[a].flowIndex < raw.decls[b].flowIndex; });

  Inst inst{raw, arena, strs, styles, diags, reg, cascade, props, allowRawHtml, 0, false, {},
            strs.intern("caption"), &declById, &assignedEpoch, &t.nodeSources};
  inst.budget = std::max<size_t>(kInstMinBudget, kInstPerRawNode * raw.nodes.size());
  // depth selectors (plan P3-01) need each node's ancestors
  inst.depth = cascade.usesDepth();
  for (const RawNode& rn : raw.nodes)
    for (const ArgVal& a : rn.args) inst.depth = inst.depth || a.key == ArgK::matchDepth;
  size_t posCursor = 0;
  u32 emits = 0;
  // O(1) schedule snapshot stack: style delta, props delta, rule env before push
  struct SchedSnap {
    Styling st;
    NodeProps np;
    RuleEnvId env;
  };
  std::vector<SchedSnap> stack;
  Styling cur{};
  NodeProps curProps{};
  RuleEnvId env = 0;
  AmbientMap topAmbient;
  for (const SchedItem& s : raw.sched) {
    switch (s.op) {
      case Op::STYLE_PUSH: {
        stack.push_back({cur, curProps, env});
        const RawNode& dn = resolveAlias(raw, s.a);
        if (Inst::isRule(dn)) env = cascade.extend(env, inst.ruleOf(dn));
        else inst.applyDelta(cur, &curProps, s.a);
        break;
      }
      case Op::STYLE_POP_TO: {
        u32 h = s.a;
        if (h > stack.size()) {
          diags.add(Sev::Warning, "style-underflow", {}, "STYLE_POP_TO above height");
          h = (u32)stack.size();
        }
        if (h < stack.size()) {
          cur = std::move(stack[h].st);
          curProps = std::move(stack[h].np);
          env = stack[h].env;
          stack.resize(h);
        }
        break;
      }
      case Op::EMIT: {
        while (posCursor < nonDeferred.size() && raw.decls[nonDeferred[posCursor]].flowIndex <= emits)
          assignedEpoch[nonDeferred[posCursor++]] = ++inst.epoch;
        if (inst.budget > 0 || (!inst.limitReported && !inst.cutQueued)) {
          const PropsId curPropsId = props.idOf(curProps);
          const StyleId curStyleId = styles.idOf(cur);
          if (ContentNode* emitted = inst.copy(s.a, cur, env, true, curPropsId, true)) {
            root->kids.push_back(emitted);
            if (curStyleId != 0 || curPropsId != 0) topAmbient.emplace(emitted, std::pair{curStyleId, curPropsId});
          }
        }
        emits++;
        break;
      }
      case Op::MAKE_TEXT: case Op::MAKE_NODE: case Op::SPAN: case Op::DIAG: case Op::AT: case Op::RAWMAP:
      case Op::DECL: case Op::SETTING: case Op::FONT: case Op::TOKEN: case Op::SOURCE:
        break;
    }
  }
  while (posCursor < nonDeferred.size()) assignedEpoch[nonDeferred[posCursor++]] = ++inst.epoch;
  if (root->kids.empty() && !raw.nodes.empty() && raw.decls.empty())
    diags.add(Sev::Warning, "ops-invalid", {}, "buffer has nodes but no EMIT");
  // declarations (plan P2-05; D-I07: read after the whole buffer decoded,
  // in any order): templates instantiate style-neutral (their styles bind
  // where they are used); a hoisted name's last declaration wins
  std::unordered_map<u64, size_t> last;
  for (size_t i = 0; i < raw.decls.size(); i++) {
    const RawDecl& rd = raw.decls[i];
    Decl d;
    d.type = rd.type;
    d.flowIndex = rd.flowIndex;
    d.span = rd.span;
    d.deferred = deferred[i];
    d.epoch = assignedEpoch[i];
    for (const ArgVal& a : rd.args) {
      ArgVal v = a;
      if (a.tag == ArgTag::Str) v.ref = strs.intern(raw.strings[a.ref]);
      if (a.key == ArgK::name) {
        d.name = v.ref;
        continue;
      }
      if (a.key == ArgK::ext) v.name = strs.intern(raw.strings[a.name]);
      d.args.push_back(v);
    }
    if (inst.budget > 0 || (!inst.limitReported && !inst.cutQueued)) {
      for (u32 id : rd.templates) {
        if (ContentNode* tn = inst.copy(id, Styling{}, 0, false, 0, false)) d.templates.push_back(tn);
        if (!inst.budget && (inst.limitReported || inst.cutQueued)) break;
      }
    }
    if (kDecls[d.type].hoisted) {
      const u64 key = ((u64)d.type << 32) | (u64)d.name;
      auto it = last.find(key);
      if (it != last.end()) {
        Decl& prev = t.decls[it->second];
        prev.superseded = true;
        diags.add(Sev::Info, "decl-redeclared", d.span,
                  std::string(kDecls[d.type].name) + " '" + std::string(strs.get(d.name)) +
                      "' declared again: the later declaration wins");
        it->second = t.decls.size();
      } else {
        last.emplace(key, t.decls.size());
      }
    }
    t.decls.push_back(std::move(d));
  }
  root->span = root->kids.empty()
                   ? Span{}
                   : Span{root->kids.front()->span.start, root->kids.back()->span.end};
  // after the root span: an unwrapped block keeps its span; its wrappers
  // take the cascade at their place (plan P3-01)
  if (normalize(root, arena, strs, diags, &reg, &topAmbient))
    settleMade(root, cascade, props, styles, true, &topAmbient);
  return t;
}

static void styleStr(std::string& out, const Styling& s, const Interner& strs) {
  // the flag tokens keep the spellings and order of the class bits they
  // replaced (plan P2-08): script, italic, weight, mono role, decorations,
  // baseline
  out += "[";
  bool first = true;
  auto f = [&](bool on, const char* n) {
    if (on) {
      if (!first) out += "+";
      out += n;
      first = false;
    }
  };
  f(s.script == SCRIPT_CJK, "CJK");
  f(s.italic, "EM");
  f(s.weight == 700, "BOLD");
  if (s.weight && s.weight != 700) {
    if (!first) out += "+";
    appendf(out, "W%u", (unsigned)s.weight);
    first = false;
  }
  f(s.fontRole == FONTROLE_MONO, "CODE");
  f(s.decoration & DECORATION_UNDER, "U");
  f(s.decoration & DECORATION_OVER, "O");
  f(s.decoration & DECORATION_STRIKE, "S");
  f(s.baseline == BASELINE_SUPER, "SUP");
  f(s.baseline == BASELINE_SUB, "SUB");
  if (first) out += "base";
  if (s.sizeMul != 1.0f) appendf(out, "x%.2f", (double)s.sizeMul);
  if (s.fontRole == FONTROLE_BODY) out += " role=body";
  appendStyleFields(out, s, strs);
  out += "]";
}

// a styled node's attributes the style part of its line already shows (the
// rows that were class bits, plan P2-08, and the size multiplier)
static bool hiddenStyleArg(ArgK k) {
  return k == ArgK::weight || k == ArgK::italic || k == ArgK::decoration || k == ArgK::fontRole ||
         k == ArgK::baseline || k == ArgK::size || k == ArgK::hang;
}

static void dumpNode(std::string& out, const ContentNode* n, const Interner& strs,
                     const StyleTable& styles, int depth) {
  for (int i = 0; i < depth; i++) out += "  ";
  appendf(out, "%s @[%u,%u) ", kindName(n->kind), n->span.start, n->span.end);
  styleStr(out, styles.get(n->style), strs);
  if (n->kind == Kind::text) {
    out += " str=\"";
    appendEscaped(out, strs.get(n->str));
    out += "\"";
    for (u32 k = 0; k < n->nrawmap; k += 2)  // the cooked→raw map (plan P2-04)
      appendf(out, "%s%u:%u", k ? "," : " raw=", n->rawmap[k], n->rawmap[k + 1]);
  }
  for (const ArgVal& a : n->args) {
    if (n->kind == Kind::styled && hiddenStyleArg(a.key)) continue;  // shown via style
    if (a.key == ArgK::ext) appendf(out, " ext.%s=", std::string(strs.get(a.name)).c_str());
    else appendf(out, " %s=", argName(a.key));
    switch (a.tag) {
      case ArgTag::Null: out += "null"; break;
      case ArgTag::Bool: out += a.num ? "true" : "false"; break;
      case ArgTag::Num: appendf(out, "%g", a.num); break;
      case ArgTag::Str:
        out += "\"";
        appendEscaped(out, strs.get(a.ref));
        out += "\"";
        break;
      case ArgTag::Node: appendf(out, "%%%u", a.ref); break;
    }
  }
  out += "\n";
  for (const ContentNode* k : n->kids) dumpNode(out, k, strs, styles, depth + 1);
}

std::string dumpTree(const ContentTree& t, const Interner& strs, const StyleTable& styles) {
  std::string out;
  if (t.root) dumpNode(out, t.root, strs, styles, 0);
  for (const Decl& d : t.decls) {  // declarations (plan P2-05), after the tree
    appendf(out, "decl %s name=\"", kDecls[d.type].name);
    appendEscaped(out, strs.get(d.name));
    appendf(out, "\" flow=%u @[%u,%u)%s", d.flowIndex, d.span.start, d.span.end, d.superseded ? " superseded" : "");
    for (const ArgVal& a : d.args) {
      appendf(out, " ext.%s=", std::string(strs.get(a.name)).c_str());
      if (a.tag == ArgTag::Str) {
        out += "\"";
        appendEscaped(out, strs.get(a.ref));
        out += "\"";
      } else if (a.tag == ArgTag::Bool) out += a.num ? "true" : "false";
      else appendf(out, "%g", a.num);
    }
    out += "\n";
    for (const ContentNode* k : d.templates) dumpNode(out, k, strs, styles, 1);
  }
  return out;
}

}  // namespace tsr
