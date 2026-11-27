#include "registry.h"

#include <algorithm>
#include <cmath>
#include <cstdio>

#include "semantic_data.gen.h"

namespace tsr {

namespace {

struct Loader {
  std::string err;
  Registry& r;

  bool fail(std::string m) {
    if (err.empty()) err = std::move(m);
    return false;
  }
  static const JsonValue* member(const JsonValue& v, std::string_view k) {
    return v.t == JsonValue::T::Obj ? v.get(k) : nullptr;
  }
  static std::string str(const JsonValue* v, std::string_view dflt = "") {
    return v && v->t == JsonValue::T::Str ? v->str : std::string(dflt);
  }

  bool kindOf(std::string_view name, Kind& out) {
    for (u16 k = 0; k < KIND_COUNT; k++)
      if (name == kindName((Kind)k)) {
        out = (Kind)k;
        return true;
      }
    return fail("unknown node kind '" + std::string(name) + "'");
  }
  bool argOf(std::string_view name, ArgK& out) {
    for (u16 k = 0; k < ARGK_COUNT; k++)
      if (name == argName((ArgK)k)) {
        out = (ArgK)k;
        return true;
      }
    return fail("unknown argument '" + std::string(name) + "'");
  }
  // a styled template item (plan P2-08): {weight, italic, decoration:
  // [under|over|strike], role: body|mono, baseline: super|sub, size: ×}
  bool styledOf(const JsonValue& s, TItem& it) {
    if (s.t != JsonValue::T::Obj) return fail("styled is an object of style rows");
    for (size_t k = 0; k < s.keys.size(); k++) {
      const std::string& key = s.keys[k];
      const JsonValue& v = s.vals[k];
      if (key == "weight" && v.t == JsonValue::T::Num && v.num >= 100 && v.num <= 900) it.delta.weight = (u16)v.num;
      else if (key == "italic" && v.t == JsonValue::T::Bool) it.delta.italic = v.b;
      else if (key == "decoration" && v.t == JsonValue::T::Arr) {
        for (const JsonValue& d : v.arr) {
          if (d.str == "under") it.delta.decoration |= DECORATION_UNDER;
          else if (d.str == "over") it.delta.decoration |= DECORATION_OVER;
          else if (d.str == "strike") it.delta.decoration |= DECORATION_STRIKE;
          else return fail("a decoration is under, over or strike");
        }
      } else if (key == "role" && (v.str == "body" || v.str == "mono"))
        it.delta.fontRole = v.str == "mono" ? FONTROLE_MONO : FONTROLE_BODY;
      else if (key == "baseline" && (v.str == "super" || v.str == "sub"))
        it.delta.baseline = v.str == "super" ? BASELINE_SUPER : BASELINE_SUB;
      else if (key == "size" && v.t == JsonValue::T::Num && v.num > 0) it.size = (float)v.num;
      else return fail("styled: unknown or invalid row '" + key + "'");
    }
    return true;
  }

  bool targ(const JsonValue& v, TArg& out) {
    switch (v.t) {
      case JsonValue::T::Str: out = {TArg::K::Text, v.str}; return true;
      case JsonValue::T::Bool: out = {TArg::K::Bool, "", v.b}; return true;
      case JsonValue::T::Num: out = {TArg::K::Num, "", false, v.num}; return true;
      case JsonValue::T::Obj:
        if (const JsonValue* s = v.get("slot")) return out = {TArg::K::Slot, str(s)}, true;
        if (const JsonValue* s = v.get("anchor")) return out = {TArg::K::Anchor, str(s)}, true;
        return fail("an argument value is a string, a number, a boolean, {slot} or {anchor}");
      case JsonValue::T::Null:
      case JsonValue::T::Arr:
        break;
    }
    return fail("an argument value is a string, a number, a boolean, {slot} or {anchor}");
  }

  bool tmpl(const JsonValue* v, Template& out) {
    if (!v) return true;
    if (v->t != JsonValue::T::Arr) return fail("a template is an array");
    for (const JsonValue& x : v->arr) {
      TItem it;
      if (x.t == JsonValue::T::Str) {
        it.name = x.str;
        out.push_back(std::move(it));
        continue;
      }
      if (x.t != JsonValue::T::Obj) return fail("a template item is a string or an object");
      if (const JsonValue* s = x.get("slot")) {
        it.k = TItem::K::Slot;
        it.name = str(s);
        if (const JsonValue* o = x.get("or")) {  // the slot, else the `or` slot (plan P2-07)
          TItem a = it, b = it;
          b.name = str(o);
          it.k = TItem::K::When;
          it.kids.push_back(std::move(a));
          it.orElse.push_back(std::move(b));
        }
      } else if (const JsonValue* s = x.get("term")) {
        it.k = TItem::K::Term;
        it.name = str(s);
      } else if (const JsonValue* s = x.get("node")) {
        it.k = TItem::K::Node;
        if (!kindOf(str(s), it.kind)) return false;
        it.siteStyle = str(x.get("style")) == "site";
        if (const JsonValue* a = x.get("args")) {
          for (size_t k = 0; k < a->keys.size(); k++) {
            std::pair<ArgK, TArg> p;
            if (!argOf(a->keys[k], p.first) || !targ(a->vals[k], p.second)) return false;
            it.args.push_back(std::move(p));
          }
        }
        if (!tmpl(x.get("kids"), it.kids) || !tmpl(x.get("marker"), it.marker)) return false;
      } else if (const JsonValue* s = x.get("styled")) {
        it.k = TItem::K::Styled;
        if (!styledOf(*s, it) || !tmpl(x.get("kids"), it.kids)) return false;
      } else if (const JsonValue* s = x.get("when")) {
        it.k = TItem::K::When;
        it.name = str(s);
        if (!tmpl(x.get("kids"), it.kids) || !tmpl(x.get("else"), it.orElse)) return false;
      } else if (const JsonValue* s = x.get("each")) {
        it.k = TItem::K::Each;
        it.name = str(s);
        if (!tmpl(x.get("kids"), it.kids) || !tmpl(x.get("sep"), it.sep)) return false;
      } else if (const JsonValue* s = x.get("paras")) {
        it.k = TItem::K::Paras;
        if (const JsonValue* a = member(*s, "anchor"); a && !targ(*a, it.anchor)) return false;
        if (const JsonValue* r = member(*s, "role")) it.name = str(r);
        if (!tmpl(member(*s, "tail"), it.tail)) return false;
      } else {
        return fail("unknown template item");
      }
      out.push_back(std::move(it));
    }
    return true;
  }

  // (a patch that gives no reference form keeps the one it replaces: a
  // class like another renaming its anchors, plan P3-13)
  bool alias(const JsonValue* v, AliasRule& out) {
    if (!v) return true;
    if (!member(*v, "ref") && out.hasRef) {
      Template keep = out.ref;
      out.hasRef = false;
      if (!alias(v, out)) return false;
      out.ref = std::move(keep);
      out.hasRef = true;
      return true;
    }
    out.ref.clear();
    out.prefix = str(member(*v, "prefix"));
    std::string body = str(member(*v, "body"));
    out.body = body == "number"    ? AliasRule::Body::Number
               : body == "key"     ? AliasRule::Body::Key
               : body == "ordinal" ? AliasRule::Body::Ordinal
                                   : AliasRule::Body::None;
    if (out.body == AliasRule::Body::None) return fail("an alias body is number, key or ordinal");
    out.hasRef = member(*v, "ref") != nullptr;
    return tmpl(member(*v, "ref"), out.ref);
  }

  u16 counterIndex(std::string_view name) {
    for (size_t k = 0; k < r.counters.size(); k++)
      if (r.counters[k].name == name) return (u16)k;
    return kNoIndex;
  }
  ClassId classIndex(std::string_view name) {
    for (size_t k = 1; k < r.classes.size(); k++)
      if (r.classes[k].name == name) return (ClassId)k;
    return 0;
  }

  bool supplement(const JsonValue& v, Supplement& out) {
    return parseSupplement(v, out) || fail("a supplement is a term key, {term}, {text} or texts by language");
  }

  bool intBound(const JsonValue* v, int lo, int hi, int& out, const char* what) {
    if (!v || v->t != JsonValue::T::Num || !std::isfinite(v->num))
      return fail(std::string(what) + " must be a finite number");
    if (v->num < (double)lo || v->num > (double)hi)
      return fail(std::string(what) + " out of range [" + std::to_string(lo) + ", " + std::to_string(hi) + "]");
    out = (int)v->num;
    return true;
  }

  // counters: shape (by-level: level-arg, depth), gap, keyed, and (plan
  // P2-07) within {counter, depth, sep}, pattern, start; the within
  // counters resolve once every counter is known
  bool counters(const JsonValue* v) {
    if (!v) return true;
    std::vector<std::pair<size_t, std::string>> within;
    for (size_t k = 0; k < v->keys.size(); k++) {
      const JsonValue& c = v->vals[k];
      CounterDef d;
      d.name = v->keys[k];
      d.byLevel = str(member(c, "shape")) == "by-level";
      if (const JsonValue* a = member(c, "level-arg"); a && !argOf(a->str, d.levelArg)) return false;
      if (const JsonValue* a = member(c, "depth"); a && !intBound(a, 1, 16, d.depth, "counter depth")) return false;
      d.gapOne = str(member(c, "gap")) == "one";
      if (const JsonValue* a = member(c, "keyed")) d.keyed = a->b;
      if (const JsonValue* w = member(c, "within")) {
        within.push_back({r.counters.size(), str(member(*w, "counter"))});
        if (const JsonValue* a = member(*w, "depth"); a && !intBound(a, 1, 16, d.withinDepth, "within depth"))
          return false;
        if (const JsonValue* a = member(*w, "sep")) d.withinSep = str(a);
        if (const JsonValue* a = member(*w, "prefix")) d.withinPrefix = a->t != JsonValue::T::Bool || a->b;
      }
      d.pattern = str(member(c, "pattern"));
      d.scopeName = str(member(c, "scope"));
      if (const JsonValue* a = member(c, "start"))
        for (const JsonValue& x : a->arr) {
          int sv = 0;
          if (!intBound(&x, -1000000000, 1000000000, sv, "counter start")) return false;
          d.start.push_back(sv);
        }
      r.counters.push_back(std::move(d));
    }
    for (auto& [i, name] : within) {
      u16 w = counterIndex(name);
      if (w == kNoIndex || w == i) return fail("counter '" + r.counters[i].name + "' is within an undeclared counter");
      r.counters[i].within = w;
    }
    for (size_t i = 0; i < r.counters.size(); i++) {
      u16 at = r.counters[i].within;
      for (size_t steps = 0; at != kNoIndex && steps <= r.counters.size(); steps++) at = r.counters[at].within;
      if (at != kNoIndex) return fail("counter '" + r.counters[i].name + "' has a within cycle");
    }
    return true;
  }

  // counter systems (plan P2-07): {symbols: […], mode}
  bool systems(const JsonValue* v) {
    if (!v) return true;
    for (size_t k = 0; k < v->keys.size(); k++) {
      CounterSystem s;
      s.name = v->keys[k];
      if (const JsonValue* a = member(v->vals[k], "symbols"))
        for (const JsonValue& x : a->arr) {
          std::string sym = str(&x);
          if (sym.size() > 32) return fail("counter system '" + s.name + "' symbol exceeds 32 bytes");
          s.symbols.push_back(std::move(sym));
        }
      if (s.symbols.empty()) return fail("counter system '" + s.name + "' has no symbols");
      std::string m = str(member(v->vals[k], "mode"), "numeric");
      s.mode = m == "alphabetic" ? CounterSystem::Mode::Alphabetic
               : m == "cyclic"   ? CounterSystem::Mode::Cyclic
               : m == "fixed"    ? CounterSystem::Mode::Fixed
               : m == "additive" ? CounterSystem::Mode::Additive
                                 : CounterSystem::Mode::Numeric;
      if ((s.mode == CounterSystem::Mode::Alphabetic || s.mode == CounterSystem::Mode::Numeric) && s.symbols.size() < 2)
        return fail("counter system '" + s.name + "' requires at least 2 symbols for " + m);
      if (s.mode == CounterSystem::Mode::Additive) {
        if (const JsonValue* w = member(v->vals[k], "weights"))
          for (const JsonValue& x : w->arr) {
            int wt = 0;
            if (!intBound(&x, 1, 1000000000, wt, "additive weight")) return false;
            s.weights.push_back(wt);
          }
        bool descending = s.weights.size() == s.symbols.size();
        for (size_t q = 1; descending && q < s.weights.size(); q++)
          descending = s.weights[q] < s.weights[q - 1] && s.weights[q] > 0;
        if (!descending || s.weights.empty() || s.weights.back() <= 0)
          return fail("counter system '" + s.name + "': additive weights are positive, descending, one per symbol");
      }
      r.systems.push_back(std::move(s));
    }
    return true;
  }

  // a selector's `inside`, resolved once every class is known
  struct Inside {
    ClassId cls;
    size_t sel;  // its selector's index in the class
    std::string name;
  };
  bool klass(const std::string& name, const JsonValue& v, std::vector<Inside>& insides) {
    ElementClass c;
    if (const JsonValue* l = member(v, "like")) {
      ClassId base = classIndex(str(l));
      if (!base) return fail("class '" + name + "' is like an undeclared class");
      c = r.classes[base];
      c.select.clear();  // selectors never inherit
      if (c.flow) c.flow = FlowDef(*c.flow);
      c.like = base;
    }
    c.name = name;
    ClassId self = (ClassId)r.classes.size();
    if (const JsonValue* s = member(v, "select")) {
      for (const JsonValue& x : s->arr) {
        Selector sel;
        for (size_t k = 0; k < x.keys.size(); k++) {
          const std::string& key = x.keys[k];
          if (key == "node") {
            if (x.vals[k].str == "any") continue;
            sel.anyKind = false;
            if (!kindOf(x.vals[k].str, sel.kind)) return false;
          } else if (key == "inside") {
            insides.push_back({self, c.select.size(), x.vals[k].str});  // resolved once every class is known
            sel.inside = kNoIndex;
          } else {
            std::pair<ArgK, std::string> p;
            if (!argOf(key, p.first)) return false;
            const JsonValue& val = x.vals[k];
            p.second = val.t == JsonValue::T::Bool ? (val.b ? "true" : "false")
                       : val.t == JsonValue::T::Num ? std::to_string((long long)val.num)
                                                     : val.str;
            sel.preds.push_back(std::move(p));
          }
        }
        c.select.push_back(std::move(sel));
      }
    } else {  // the default selector (plan P2-07): {role: name} on any kind
      Selector sel;
      sel.preds.push_back({ArgK::role, name});
      c.select.push_back(std::move(sel));
    }
    if (const JsonValue* x = member(v, "counter")) {
      c.counter = counterIndex(str(x));
      if (c.counter == kNoIndex) return fail("class '" + name + "' uses an undeclared counter");
    }
    if (const JsonValue* x = member(v, "numbering")) {
      std::string p = str(x);
      c.numbering = p == "always"     ? ElementClass::Numbering::Always
                    : p == "labelled" ? ElementClass::Numbering::Labelled
                                      : ElementClass::Numbering::Never;
    }
    if (const JsonValue* x = member(v, "supplement") ; x && !supplement(*x, c.supplement)) return false;
    if (const JsonValue* x = member(v, "labels")) {
      if (x->t == JsonValue::T::Obj) {
        c.labels = ElementClass::Labels::FromArg;
        if (!argOf(str(member(*x, "arg")), c.labelArg)) return false;
      } else {
        c.labels = str(x) == "none" ? ElementClass::Labels::None : ElementClass::Labels::User;
      }
    }
    if (const JsonValue* x = member(v, "title")) {
      if (x->t == JsonValue::T::Obj && member(*x, "ext")) {  // EXT data (plan P2-07)
        c.title = ElementClass::Title::Ext;
        c.titleExt = str(member(*x, "ext"));
      } else if (x->t == JsonValue::T::Obj && member(*x, "part")) {  // a part's content (plan P3-13)
        c.title = ElementClass::Title::Part;
        const std::string part = str(member(*x, "part"));
        for (u8 k = 1; k < SLOT_COUNT; k++)
          if (part == kSlots[k].name) c.titlePart = (SlotId)k;
        if (c.titlePart == SlotId::None) return fail("title part '" + part + "' is no slot");
      } else if (x->t == JsonValue::T::Obj) {
        c.title = ElementClass::Title::Arg;
        if (!argOf(str(member(*x, "arg")), c.titleArg)) return false;
      } else {
        c.title = str(x) == "text" ? ElementClass::Title::Text : ElementClass::Title::None;
      }
    }
    if (const JsonValue* x = member(v, "outline")) c.outline = x->b;
    if (const JsonValue* x = member(v, "marker")) c.marker = x->b;
    if (const JsonValue* x = member(v, "display")) c.display = x->b;
    if (const JsonValue* x = member(v, "multi")) c.multi = x->t == JsonValue::T::Bool && x->b;
    if (const JsonValue* x = member(v, "refers-to"))
      c.refersTo = str(x) == "enclosing" ? ElementClass::RefersTo::Enclosing : ElementClass::RefersTo::Self;
    if (const JsonValue* x = member(v, "preview"))
      c.preview = str(x) == "block" ? ElementClass::Preview::Block : ElementClass::Preview::None;
    if (!alias(member(v, "alias"), c.alias)) return false;
    if (const JsonValue* x = member(v, "sites")) {
      c.sites.clear();
      for (const JsonValue& s : x->arr) {
        SiteDef d;
        std::string where = str(member(s, "where"));
        d.where = where == "arg"       ? SiteDef::Where::Arg
                  : where == "replace" ? SiteDef::Where::Replace
                  : where == "append"  ? SiteDef::Where::Append
                  : where == "tag"     ? SiteDef::Where::Tag
                                       : SiteDef::Where::Prepend;
        // at: self | first-para | last-para | a slot's name (a part)
        const std::string at = str(member(s, "at"));
        d.at = at == "first-para" ? SiteDef::At::FirstPara : at == "last-para" ? SiteDef::At::LastPara : SiteDef::At::Self;
        for (u8 k = 1; k < SLOT_COUNT && d.at == SiteDef::At::Self && !at.empty() && at != "self"; k++)
          if (at == kSlots[k].name) {
            d.at = SiteDef::At::Part;
            d.part = (SlotId)k;
          }
        if (d.at == SiteDef::At::Self && !at.empty() && at != "self")
          return fail("a site's at is self, first-para, last-para or a slot ('" + at + "')");
        if (const JsonValue* a = member(s, "arg"); a && !argOf(a->str, d.arg)) return false;
        if (!tmpl(member(s, "template"), d.tmpl)) return false;
        c.sites.push_back(std::move(d));
      }
    }
    if (const JsonValue* x = member(v, "ref")) {
      c.ref.clear();
      c.hasRef = true;
      if (!tmpl(x, c.ref)) return false;
    }
    if (const JsonValue* x = member(v, "flow")) {
      // (a class like another patches its flow: the fields given)
      FlowDef f = c.flow ? *c.flow : FlowDef{};
      if (const JsonValue* a = member(*x, "name")) f.name = str(a);
      if (const JsonValue* a = member(*x, "placement")) {
        const std::string p = str(a);
        using P = FlowDef::Placement;
        if (p == "end") f.placement = P::End;
        else if (p == "section-end") f.placement = P::SectionEnd;
        else if (p == "deferred") f.placement = P::Deferred;
        else if (p == "collector-only") f.placement = P::CollectorOnly;
        else return fail("a flow's placement is end, section-end, deferred or collector-only ('" + p + "')");
      }
      if (const JsonValue* a = member(*x, "depth"); a && !intBound(a, 1, 16, f.depth, "flow depth")) return false;
      if (f.name.empty()) return fail("class '" + name + "': a flow has a name");
      if (const JsonValue* a = member(*x, "marker-alias"); a && !alias(a, f.markerAlias)) return false;
      if (const JsonValue* a = member(*x, "marker")) {
        f.marker.clear();
        if (!tmpl(a, f.marker)) return false;
      }
      c.flow = std::move(f);
    }
    if (const JsonValue* x = member(v, "table")) c.table = str(x);
    if (const JsonValue* x = member(v, "row-key")) {
      c.rowKeyed = true;
      if (!argOf(str(x), c.rowKey)) return false;
    }
    if (const JsonValue* x = member(v, "forms")) {
      if (x->t != JsonValue::T::Obj) return fail("class forms: an object of templates");
      for (size_t k = 0; k < x->keys.size(); k++) {
        auto it = std::find_if(c.forms.begin(), c.forms.end(), [&](const auto& f) { return f.first == x->keys[k]; });
        if (it == c.forms.end()) it = c.forms.insert(c.forms.end(), {x->keys[k], {}});
        it->second.clear();
        if (!tmpl(&x->vals[k], it->second)) return false;
      }
    }
    if (const JsonValue* x = member(v, "box")) {
      if (str(x) != "figure") return fail("class box: only 'figure'");
      c.box = ElementClass::Box::Figure;
    }
    if (c.numbering != ElementClass::Numbering::Never && c.counter == kNoIndex)
      return fail("class '" + name + "' is numbered but has no counter");
    // a numbered class reads, by default, as its supplement (or the
    // reference's bracket, plan P2-09) and its number
    if (!c.hasRef && c.counter != kNoIndex && c.numbering != ElementClass::Numbering::Never) {
      c.hasRef = true;
      TItem word{TItem::K::When, "extra"};
      word.kids = {TItem{TItem::K::Slot, "extra"}, TItem{TItem::K::Text, " "}};
      word.orElse = {TItem{TItem::K::Slot, "supplement"}};
      c.ref = {word, TItem{TItem::K::Slot, "number"}};
    }
    r.classes.push_back(std::move(c));
    return true;
  }

  bool collector(const std::string& name, const JsonValue& v) {
    CollectorDef d;
    // (plan P3-13) like another: its query and templates, the fields given
    // replacing theirs
    const JsonValue* like = member(v, "like");
    if (like) {
      const CollectorDef* base = nullptr;
      for (const CollectorDef& c : r.collectors)
        if (c.name == str(like)) base = &c;
      if (!base) return fail("collector '" + name + "' is like an undeclared collector");
      d = *base;
    }
    d.name = name;
    const JsonValue* q = member(v, "query");
    if (!q && !like) return fail("collector '" + name + "' has no query");
    static const JsonValue kNoQuery;
    if (!q) q = &kNoQuery;
    if (const JsonValue* x = member(*q, "classes")) {
      d.classes.clear();
      d.table.clear();
      d.flow.clear();
      if (x->t == JsonValue::T::Arr) {  // (plan P3-13) instances of these classes
        d.src = CollectorDef::Src::Classes;
        for (const JsonValue& c : x->arr) {
          const ClassId id = classIndex(str(&c));
          if (id == 0) return fail("collector '" + name + "': unknown class '" + str(&c) + "'");
          d.classes.push_back(id);
        }
      } else {
        d.src = CollectorDef::Src::Outline;
        if (str(x) != "outline") return fail("collector classes: 'outline' or a list of class names");
      }
    } else if (const JsonValue* x = member(*q, "table")) {
      d.classes.clear();
      d.flow.clear();
      d.src = CollectorDef::Src::Table;
      d.table = str(x);
    } else if (const JsonValue* x = member(*q, "flow")) {
      d.classes.clear();
      d.table.clear();
      d.src = CollectorDef::Src::Flow;
      d.flow = str(x);
    } else if (!like) {
      return fail("collector '" + name + "': a query names classes, a table or a flow");
    }
    if (d.src != CollectorDef::Src::Table) {
      d.keyedRows = false;
      d.citeable = false;
      d.cite.clear();
      d.rowCounter = kNoIndex;
      d.rowAnchor = {};
    }
    // each field: given, else (like) the base's
    auto field = [&](const JsonValue* o, const char* k, auto&& set) {
      if (const JsonValue* x = member(*o, k)) set(str(x), x);
      else if (!like) set(std::string(), nullptr);
    };
    field(q, "nest", [&](const std::string& x, auto) { d.nestByDepth = x == "depth"; });
    field(q, "group", [&](const std::string& x, auto) { d.groupByKey = x == "key"; });
    field(q, "order", [&](const std::string& x, auto) { d.bySortKey = x == "sort-key"; });
    field(q, "cited", [&](const std::string& x, auto) {
      d.cited = x == "cited-then-all" ? CollectorDef::Cited::CitedThenAll : CollectorDef::Cited::Cited;
    });
    bool ok = true;
    field(q, "scope", [&](const std::string& x, auto) {
      if (x == "section") d.scope = CollectorDef::Scope::Section;
      else if (x.empty() || x == "doc") d.scope = CollectorDef::Scope::Doc;
      else ok = fail("collector '" + name + "': a scope is doc or section");
    });
    field(q, "depth", [&](const std::string&, const JsonValue* x) {
      if (x && !intBound(x, 1, 16, d.scopeDepth, "collector scope depth")) ok = false;
      else if (!x) d.scopeDepth = 1;
    });
    field(&v, "context", [&](const std::string& x, auto) {
      d.ctx = x == "instance" ? CollectorDef::Ctx::Instance
              : x == "row"    ? CollectorDef::Ctx::Row
                              : CollectorDef::Ctx::Collector;
    });
    if (!ok) return false;
    for (auto [k, t] : {std::pair{"wrap", &d.wrap}, std::pair{"entry", &d.entry}})
      if (const JsonValue* x = member(v, k); x || !like) {
        t->clear();
        if (!tmpl(x, *t)) return false;
      }
    if (const JsonValue* x = member(v, "empty"); x || !like) {
      d.hasEmpty = x != nullptr;
      d.empty.clear();
      if (!tmpl(x, d.empty)) return false;
    }
    if (const JsonValue* x = member(v, "head"); x || !like) {
      d.hasHead = x != nullptr;
      d.head.clear();
      if (!tmpl(x, d.head)) return false;
    }
    if (const JsonValue* rows = member(v, "rows")) {
      d.keyedRows = true;
      d.rowCounter = counterIndex(str(member(*rows, "counter")));
      if (d.rowCounter == kNoIndex || !r.counters[d.rowCounter].keyed)
        return fail("collector '" + name + "': rows need a keyed counter");
      if (!alias(member(*rows, "anchor"), d.rowAnchor)) return false;
    }
    if (const JsonValue* c = member(v, "cite")) {
      d.citeable = true;
      d.cite.clear();
      if (!tmpl(c, d.cite)) return false;
    }
    if (const JsonValue* c = member(v, "compress")) d.compress = c->t == JsonValue::T::Bool && c->b;
    r.collectors.push_back(std::move(d));
    return true;
  }

  bool load(const JsonValue& v) {
    if (v.t != JsonValue::T::Obj) return fail("expected an object");
    r.classes.emplace_back();  // ClassId 0: no class
    if (!systems(member(v, "systems")) || !counters(member(v, "counters"))) return false;
    if (!tmpl(member(v, "unresolved"), r.unresolved) || !tmpl(member(v, "unnumbered"), r.unnumbered))
      return false;
    std::vector<Inside> insides;
    if (const JsonValue* cs = member(v, "classes"))
      for (size_t k = 0; k < cs->keys.size(); k++)
        if (!klass(cs->keys[k], cs->vals[k], insides)) return false;
    for (const Inside& x : insides) {
      ClassId in = classIndex(x.name);
      if (!in) return fail("selector inside an undeclared class '" + x.name + "'");
      r.classes[x.cls].select[x.sel].inside = in;  // its own selector (plan P3-03: one per selector)
    }
    for (CounterDef& d : r.counters)  // a scoped counter's class (plan P3-03)
      if (!d.scopeName.empty() && !(d.scope = classIndex(d.scopeName)))
        return fail("counter '" + d.name + "' is scoped to an undeclared class '" + d.scopeName + "'");
    if (const JsonValue* cs = member(v, "collectors"))
      for (size_t k = 0; k < cs->keys.size(); k++)
        if (!collector(cs->keys[k], cs->vals[k])) return false;
    if (member(v, "roles")) return fail("roles: their elements are rows of the html section (plan P3-23)");
    if (const JsonValue* hs = member(v, "html")) {
      for (size_t k = 0; k < hs->keys.size(); k++) {
        if (hs->keys[k] == "$comment") continue;
        HtmlShape h;
        if (!htmlRow(*hs, hs->keys[k], h, 0)) return false;
        r.html.push_back(std::move(h));
      }
    }
    return true;
  }

  // (plan P3-23; D-R09) a presentation row, its `like:` row's fields first;
  // every element, role and projection from the allowlists (presentation.h)
  bool htmlRow(const JsonValue& section, const std::string& name, HtmlShape& h, int depth) {
    const JsonValue* v = member(section, name);
    if (!v || v->t != JsonValue::T::Obj) return fail("html '" + name + "': a row is an object");
    if (const JsonValue* l = member(*v, "like")) {
      if (depth > 8 || !member(section, str(l))) return fail("html '" + name + "' is like an undeclared row");
      if (!htmlRow(section, str(l), h, depth + 1)) return false;
    }
    h.name = name;
    auto in = [](std::string_view x, const auto& xs) {
      for (std::string_view e : xs)
        if (e == x) return true;
      return false;
    };
    if (const JsonValue* x = member(*v, "inline")) h.inlineLevel = x->t == JsonValue::T::Bool && x->b;
    if (const JsonValue* x = member(*v, "element")) {
      std::string el = str(x);
      h.levelSuffix = el.size() > 7 && el.substr(el.size() - 7) == "{level}";
      if (h.levelSuffix) el.resize(el.size() - 7);
      h.element = el;
    }
    if (!h.element.empty()) {
      const bool ok = h.inlineLevel ? in(h.element, kHtmlPhrasingElements)
                                    : (h.levelSuffix ? h.element == "h" : h.element != "h" && in(h.element, kHtmlBlockElements));
      if (!ok)
        return fail("html '" + name + "': '" + h.element + "' is not " +
                    (h.inlineLevel ? "a phrasing element" : "a flow element") + " of the allowlist");
    }
    h.says = h.element == "sup" ? HtmlShape::Says::Super
             : h.element == "strong" || h.element == "b" ? HtmlShape::Says::Bold
             : h.element == "em" || h.element == "i"     ? HtmlShape::Says::Italic
                                                         : HtmlShape::Says::Nothing;
    if (const JsonValue* x = member(*v, "projection")) {
      static constexpr std::pair<std::string_view, HtmlShape::Projection> kProj[] = {
          {"none", HtmlShape::Projection::None},   {"list", HtmlShape::Projection::List},
          {"table", HtmlShape::Projection::Table}, {"codeblock", HtmlShape::Projection::Codeblock},
          {"math", HtmlShape::Projection::Math},   {"term", HtmlShape::Projection::Term}};
      bool ok = false;
      for (const auto& [n, p] : kProj)
        if (str(x) == n) h.projection = p, ok = true;
      if (!ok) return fail("html '" + name + "': no projection '" + str(x) + "'");
    }
    if (const JsonValue* x = member(*v, "slots")) {
      if (x->t != JsonValue::T::Obj) return fail("html '" + name + "' slots: an object of slot: element");
      for (size_t k = 0; k < x->keys.size(); k++) {
        SlotId id = SlotId::None;
        for (u8 i = 1; i < SLOT_COUNT; i++)
          if (x->keys[k] == kSlots[i].name) id = (SlotId)i;
        if (id == SlotId::None) return fail("html '" + name + "' slots: no slot '" + x->keys[k] + "'");
        const std::string el = str(&x->vals[k]);
        if (!in(el, kHtmlBlockElements) || el == "h")
          return fail("html '" + name + "' slot " + x->keys[k] + ": '" + el + "' is not a flow element of the allowlist");
        std::erase_if(h.slots, [&](const auto& p) { return p.first == id; });
        h.slots.push_back({id, el});
      }
    }
    if (const JsonValue* x = member(*v, "aria")) {
      h.aria = str(x);
      if (!h.aria.empty() && !in(h.aria, kAriaRoles)) return fail("html '" + name + "': no ARIA role '" + h.aria + "' of the allowlist");
    }
    if (const JsonValue* t = member(*v, "typeset")) {
      if (const JsonValue* x = member(*t, "dataRole")) h.dataRole = x->t == JsonValue::T::Bool && x->b;
      if (const JsonValue* x = member(*t, "frame")) h.frame = x->t == JsonValue::T::Bool && x->b;
    }
    return true;
  }
};

bool digitsDots(std::string_view t, bool dots) {
  if (t.empty()) return false;
  bool prevDot = true;
  for (char c : t) {
    if (c >= '0' && c <= '9') {
      prevDot = false;
      continue;
    }
    if (dots && c == '.' && !prevDot) {
      prevDot = true;
      continue;
    }
    return false;
  }
  return !prevDot;
}

}  // namespace

// a supplement (plan P2-07): "key" or {"term": key} (a locale word),
// {"text": "…"}, or {"en": "…", "zh": "…"} (per language)
bool parseSupplement(const JsonValue& v, Supplement& out) {
  out = Supplement{};
  if (v.t == JsonValue::T::Str) {
    out.term = v.str;
    return true;
  }
  if (v.t != JsonValue::T::Obj) return false;
  auto text = [](const JsonValue* x) { return x && x->t == JsonValue::T::Str ? x->str : std::string(); };
  if (const JsonValue* t = v.get("term")) {
    out.term = text(t);
    return !out.term.empty();
  }
  if (const JsonValue* t = v.get("text")) {
    out.text = text(t);
    out.literal = true;
    return true;
  }
  for (size_t k = 0; k < v.keys.size(); k++) {
    if (v.vals[k].t != JsonValue::T::Str) return false;
    out.byLang.push_back({v.keys[k], v.vals[k].str});
  }
  return !out.byLang.empty();
}

const HtmlShape* Registry::shapeOf(const ContentNode* n, const Interner& strs) const {
  for (ClassId c = n->cls; c && c < classes.size(); c = classes[c].like)
    if (const HtmlShape* h = htmlRow(classes[c].name)) return h;
  if (const StrRef role = attrStr(n, ArgK::role))
    if (const HtmlShape* h = htmlRow(strs.get(role))) return h;
  return (u16)n->kind < KIND_COUNT ? htmlRow(kKinds[(u16)n->kind].name) : nullptr;
}

ClassId Registry::classNamed(std::string_view name) const {
  for (size_t k = 1; k < classes.size(); k++)
    if (classes[k].name == name) return (ClassId)k;
  return 0;
}

std::unique_ptr<Registry> Registry::fromJsonValue(const JsonValue& v, std::string& error) {
  auto r = std::make_unique<Registry>();
  Loader ld{{}, *r};
  if (!ld.load(v)) {
    error = ld.err;
    return nullptr;
  }
  r->index();
  return r;
}

std::unique_ptr<Registry> Registry::fromJson(std::string_view json, std::string& error) {
  JsonValue v;
  JsonReader rd;
  if (!rd.parse(json, v)) {
    error = rd.error() ? rd.error() : "expected JSON";
    return nullptr;
  }
  return fromJsonValue(v, error);
}

const Registry& Registry::builtin() {
  static const std::unique_ptr<Registry> r = [] {
    std::string err;
    std::unique_ptr<Registry> b = fromJson(kElementsJson, err);
    if (!b) __builtin_trap();  // the built-in rows are checked by the native tests
    return b;
  }();
  return *r;
}

void Registry::index() {
  for (auto& v : byKind_) v.clear();
  for (size_t c = 1; c < classes.size(); c++)
    for (const Selector& s : classes[c].select)
      byKind_[s.anyKind ? KIND_COUNT : (u16)s.kind].push_back({(ClassId)c, &s});
}

ClassId Registry::classify(const ContentNode* n, ClassId inside, const Interner& strs) const {
  ClassId best = 0;
  int bestSpec = -1;
  auto test = [&](const std::vector<std::pair<ClassId, const Selector*>>& cands) {
    for (const auto& [c, s] : cands) {
      if (s->inside && s->inside != inside) continue;
      bool ok = true;
      for (const auto& [k, want] : s->preds) {
        const ArgVal* a = attr(n, k);
        bool matchVal = false;
        if (a) {
          if (a->tag == ArgTag::Str) {
            matchVal = strs.get(a->ref) == want;
          } else if (a->tag == ArgTag::Bool) {
            matchVal = (a->num != 0 ? std::string_view("true") : std::string_view("false")) == want;
          } else {
            char buf[32];
            const int len = std::snprintf(buf, sizeof buf, "%lld", (long long)a->num);
            matchVal = len > 0 && std::string_view(want) == std::string_view(buf, (size_t)std::min(len, (int)sizeof buf - 1));
          }
        } else if ((u16)n->kind < KIND_COUNT) {
          const KindInfo& ki = kKinds[(u16)n->kind];
          for (u8 i = 0; i < ki.nAttrs; i++) {
            const AttrSpec& sp = ki.attrs[i];
            if (sp.key == (u16)k && sp.hasDef) {
              if (sp.dom == Dom::Bool) {
                matchVal = want == (sp.def != 0 ? "true" : "false");
              } else if (sp.dom == Dom::Int || sp.dom == Dom::Num) {
                char buf[32];
                const int len = std::snprintf(buf, sizeof buf, "%g", sp.def);
                matchVal = len > 0 && std::string_view(want) == std::string_view(buf, (size_t)std::min(len, (int)sizeof buf - 1));
              }
              break;
            }
          }
        }
        if (!matchVal) {
          ok = false;
          break;
        }
      }
      // the most specific selector wins; on a tie, the latest declaration
      if (ok && s->specificity() >= bestSpec && (s->specificity() > bestSpec || c > best)) {
        best = c;
        bestSpec = s->specificity();
      }
    }
  };
  if ((u16)n->kind < KIND_COUNT) test(byKind_[(u16)n->kind]);
  test(byKind_[KIND_COUNT]);
  return best;
}

const CollectorDef* Registry::collector(std::string_view name) const {
  for (const CollectorDef& c : collectors)
    if (c.name == name) return &c;
  return nullptr;
}
const CollectorDef* Registry::tableOwner(std::string_view table) const {
  for (const CollectorDef& c : collectors)
    if (c.keyedRows && c.table == table) return &c;
  return nullptr;
}
const CollectorDef* Registry::flowCollector(std::string_view flow) const {
  for (const CollectorDef& c : collectors)
    if (c.src == CollectorDef::Src::Flow && c.flow == flow) return &c;
  return nullptr;
}

bool Registry::reservedShape(std::string_view l) const {
  auto check = [&](const AliasRule& a, bool dotted) {
    if (a.body == AliasRule::Body::None || l.substr(0, a.prefix.size()) != a.prefix) return false;
    if (a.body == AliasRule::Body::Key) return true;
    return digitsDots(l.substr(a.prefix.size()), dotted);
  };
  for (const ElementClass& c : classes) {
    bool dotted = c.counter != kNoIndex && counters[c.counter].byLevel;
    if (check(c.alias, dotted)) return true;
    if (c.flow && check(c.flow->markerAlias, true)) return true;  // (a marker's occurrences: dotted)
  }
  for (const CollectorDef& c : collectors)
    if (check(c.rowAnchor, false)) return true;
  return false;
}

}  // namespace tsr
