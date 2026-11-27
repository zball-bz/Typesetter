#include "numbering.h"

#include <algorithm>

namespace tsr {

namespace {

// a counting symbol at p: its length (and the system's name for {name}), 0 = none
size_t symbolAt(std::string_view p, size_t i, std::string& name) {
  static constexpr std::string_view kSymbols[] = {"1", "a", "A", "i", "I", "\xE2\x91\xA0" /* ① */,
                                                  "\xE4\xB8\x80" /* 一 */, "*"};
  if (p[i] == '{') {
    size_t e = p.find('}', i);
    if (e != std::string_view::npos && e > i + 1) {
      name = std::string(p.substr(i + 1, e - i - 1));
      return e + 1 - i;
    }
    return 0;
  }
  for (std::string_view s : kSymbols)
    if (p.substr(i, s.size()) == s) {
      name = std::string(s);
      return s.size();
    }
  return 0;
}

struct Pattern {
  std::string prefix, suffix;
  std::vector<std::string> syms, seps;
};

Pattern parse(std::string_view p) {
  Pattern out;
  std::string lit;
  bool any = false;
  for (size_t i = 0; i < p.size();) {
    if (p[i] == '\\' && i + 1 < p.size()) {
      lit += p[i + 1];
      i += 2;
      continue;
    }
    std::string name;
    if (size_t n = symbolAt(p, i, name)) {
      if (any) out.seps.push_back(lit);
      else out.prefix = lit;
      lit.clear();
      out.syms.push_back(name);
      any = true;
      i += n;
    } else {
      lit += p[i++];
    }
  }
  if (!any) {  // no symbol: decimal, with the text as a prefix
    out.prefix = lit;
    out.syms.push_back("1");
  } else {
    out.suffix = lit;
  }
  return out;
}

std::string roman(int n, bool upper) {
  if (n <= 0 || n >= 4000) return std::to_string(n);
  static const struct { int v; const char* s; } kR[] = {{1000, "m"}, {900, "cm"}, {500, "d"}, {400, "cd"}, {100, "c"},
                                                        {90, "xc"},  {50, "l"},   {40, "xl"},  {10, "x"},   {9, "ix"},
                                                        {5, "v"},    {4, "iv"},   {1, "i"}};
  std::string out;
  for (const auto& r : kR)
    while (n >= r.v) {
      out += r.s;
      n -= r.v;
    }
  if (upper)
    for (char& c : out) c = (char)(c - 'a' + 'A');
  return out;
}

// bijective base-k (a, b, ..., z, aa, ...), capped at 64 output bytes
std::string alpha(int n, const std::vector<std::string>& syms, bool* overflow = nullptr) {
  const int k = (int)syms.size();
  if (n <= 0 || k < 2) return std::to_string(n);
  std::vector<std::string_view> parts;
  size_t bytes = 0;
  int m = n;
  while (m > 0) {
    m--;
    const std::string& sym = syms[m % k];
    if (bytes + sym.size() > 64) {
      if (overflow) *overflow = true;
      return std::to_string(n);
    }
    bytes += sym.size();
    parts.push_back(sym);
    m /= k;
  }
  std::string out;
  out.reserve(bytes);
  for (size_t i = parts.size(); i-- > 0;) out += parts[i];
  return out;
}

std::string chinese(int n) {
  static const char* kD[] = {"\xE9\x9B\xB6", "\xE4\xB8\x80", "\xE4\xBA\x8C", "\xE4\xB8\x89", "\xE5\x9B\x9B",
                             "\xE4\xBA\x94", "\xE5\x85\xAD", "\xE4\xB8\x83", "\xE5\x85\xAB", "\xE4\xB9\x9D"};
  static const char* kTen = "\xE5\x8D\x81";  // 十
  if (n < 0 || n >= 100) return std::to_string(n);
  if (n < 10) return kD[n];
  std::string out;
  if (n >= 20) out += kD[n / 10];
  out += kTen;
  if (n % 10) out += kD[n % 10];
  return out;
}

std::string component(const std::string& sym, int n, const Registry& reg, bool* overflow) {
  if (sym == "1") return std::to_string(n);
  if (sym == "a" || sym == "A") {
    std::vector<std::string> letters;
    for (char c = 'a'; c <= 'z'; c++) letters.push_back(std::string(1, sym == "a" ? c : (char)(c - 'a' + 'A')));
    return alpha(n, letters);
  }
  if (sym == "i" || sym == "I") return roman(n, sym == "I");
  if (sym == "\xE2\x91\xA0") {  // ①…⑳ ㉑…㉟ ㊱…㊿, then arabic
    const u32 cp = n >= 1 && n <= 20 ? 0x2460 + (u32)(n - 1) : n >= 21 && n <= 35 ? 0x3251 + (u32)(n - 21)
                   : n >= 36 && n <= 50 ? 0x32B1 + (u32)(n - 36) : 0;
    if (!cp) return std::to_string(n);
    std::string out;
    out += (char)(0xE0 | (cp >> 12));
    out += (char)(0x80 | ((cp >> 6) & 0x3F));
    out += (char)(0x80 | (cp & 0x3F));
    return out;
  }
  if (sym == "\xE4\xB8\x80") return chinese(n);
  if (sym == "*") {  // *, †, ‡, §, ¶, ‖, then doubled, capped at 64 chars
    static const char* kS[] = {"*", "\xE2\x80\xA0", "\xE2\x80\xA1", "\xC2\xA7", "\xC2\xB6", "\xE2\x80\x96"};
    if (n <= 0) return std::to_string(n);
    const int reps = (n - 1) / 6 + 1;
    std::string s = kS[(n - 1) % 6];
    if (reps > 64 || (size_t)reps * s.size() > 64) {
      if (overflow) *overflow = true;
      return std::to_string(n);
    }
    std::string out;
    out.reserve((size_t)reps * s.size());
    for (int k = 0; k < reps; k++) out += s;
    return out;
  }
  for (const CounterSystem& s : reg.systems) {
    if (s.name != sym) continue;
    const int k = (int)s.symbols.size();
    switch (s.mode) {
      case CounterSystem::Mode::Alphabetic: return alpha(n, s.symbols, overflow);
      case CounterSystem::Mode::Cyclic: return n > 0 ? s.symbols[(n - 1) % k] : std::to_string(n);
      case CounterSystem::Mode::Fixed: return n >= 1 && n <= k ? s.symbols[n - 1] : std::to_string(n);
      case CounterSystem::Mode::Additive: {  // greedy, largest weight first, capped at 64 chars
        if (n <= 0) return std::to_string(n);
        std::string out;
        int m = n;
        for (size_t q = 0; q < s.weights.size() && m > 0; q++)
          for (; m >= s.weights[q]; m -= s.weights[q]) {
            if (out.size() + s.symbols[q].size() > 64) {
              if (overflow) *overflow = true;
              return std::to_string(n);
            }
            out += s.symbols[q];
          }
        return m == 0 ? out : std::to_string(n);  // (not representable: arabic)
      }
      case CounterSystem::Mode::Numeric: {
        if (n < 0 || k < 2) return std::to_string(n);
        if (n == 0) return s.symbols[0];
        std::vector<std::string_view> parts;
        size_t bytes = 0;
        for (int m = n; m > 0; m /= k) {
          const std::string& sym = s.symbols[m % k];
          if (bytes + sym.size() > 64) {
            if (overflow) *overflow = true;
            return std::to_string(n);
          }
          bytes += sym.size();
          parts.push_back(sym);
        }
        std::string out;
        out.reserve(bytes);
        for (size_t i = parts.size(); i-- > 0;) out += parts[i];
        return out;
      }
    }
  }
  return std::to_string(n);
}

}  // namespace

std::string formatNumber(std::string_view pattern, const std::vector<int>& comps, const Registry& reg, bool* overflow) {
  if (pattern.empty()) {  // 1.1: decimal components joined by '.'
    std::string out;
    for (size_t i = 0; i < comps.size(); i++) {
      if (i) out += '.';
      out += std::to_string(comps[i]);
    }
    return out;
  }
  const Pattern p = parse(pattern);
  std::string out = p.prefix;
  for (size_t i = 0; i < comps.size(); i++) {
    if (i) out += p.seps.empty() ? "." : p.seps[std::min(i - 1, p.seps.size() - 1)];
    out += component(p.syms[std::min(i, p.syms.size() - 1)], comps[i], reg, overflow);
  }
  return out + p.suffix;
}

Counters::Counters(const Registry& reg, DiagSink* diags)
    : reg_(reg), diags_(diags), v_(reg.counters.size()), pattern_(reg.counters.size()),
      sup_(reg.counters.size()), keyed_(reg.counters.size()) {
  for (size_t c = 0; c < reg.counters.size(); c++) {
    v_[c] = reg.counters[c].start;
    pattern_[c] = reg.counters[c].pattern;
  }
}

void Counters::enterScope(ClassId cls, const ContentNode* n, const Interner& strs) {
  for (u16 c = 0; c < (u16)reg_.counters.size(); c++) {
    if (reg_.counters[c].scope != cls) continue;
    scopes_.push_back({c, v_[c], pattern_[c]});
    if (attr(n, ArgK::start)) v_[c] = {attrInt(n, ArgK::start, 1) - 1};
    else v_[c] = reg_.counters[c].start;
    if (StrRef p = attrStr(n, ArgK::numbering)) pattern_[c] = strs.get(p);
    else pattern_[c] = reg_.counters[c].pattern;
  }
}

void Counters::leaveScope(ClassId cls) {
  for (u16 c = (u16)reg_.counters.size(); c-- > 0;) {
    if (reg_.counters[c].scope != cls || scopes_.empty() || scopes_.back().c != c) continue;
    v_[c] = std::move(scopes_.back().v);
    pattern_[c] = std::move(scopes_.back().pattern);
    scopes_.pop_back();
  }
}

int Counters::levelOf(u16 c, const ContentNode* n) const {
  const CounterDef& d = reg_.counters[c];
  if (!d.byLevel) return 1;
  int level = attrInt(n, d.levelArg, 1);
  return level < 1 ? 1 : level > d.depth ? d.depth : level;
}

// counters within c restart when c steps at a level they are numbered under
void Counters::restartWithinImpl(u16 c, int level, std::vector<u8>& visited) {
  for (size_t d = 0; d < reg_.counters.size(); d++) {
    if (visited[d]) continue;
    if (reg_.counters[d].within == c && reg_.counters[d].withinDepth >= level) {
      visited[d] = 1;
      v_[d] = reg_.counters[d].start;
      restartWithinImpl((u16)d, 1, visited);
    }
  }
}

void Counters::restartWithin(u16 c, int level) {
  std::vector<u8> visited(reg_.counters.size(), 0);
  if (c < visited.size()) visited[c] = 1;
  restartWithinImpl(c, level, visited);
}

std::string Counters::step(u16 c, int level) {
  const CounterDef& d = reg_.counters[c];
  std::vector<int>& v = v_[c];
  size_t depth = d.byLevel ? (size_t)level : 1;
  // a skipped level counts 0 (1.0.1) or 1 (1.1.1); the new level starts at 0
  if (v.size() < depth) {
    v.resize(depth - 1, d.gapOne ? 1 : 0);
    v.push_back(0);
  }
  v.resize(depth);
  v[depth - 1]++;
  restartWithin(c, (int)depth);
  bool ov = false;
  std::string out = format(c, &ov);
  if (ov && diags_ && !overflowReported_) {
    overflowReported_ = true;
    diags_->add(Sev::Warning, "counter-overflow", {},
                "counter '" + d.name + "' exceeds numbering symbol limit; falling back to decimal");
  }
  return out;
}

// a counter's components with its parents' first (withinDepth) components
// before them, each in its own current pattern
std::string Counters::formatComps(u16 c, const std::vector<int>& comps, int depth, bool* overflow) const {
  if (depth >= 16) return {};
  const CounterDef& d = reg_.counters[c];
  std::string out;
  if (d.within != kNoIndex && d.withinPrefix) {
    std::vector<int> pv = v_[d.within];
    pv.resize((size_t)d.withinDepth, 0);
    out = formatComps(d.within, pv, depth + 1, overflow) + d.withinSep;
  }
  return out + formatNumber(pattern_[c], comps, reg_, overflow);
}

std::string Counters::format(u16 c, bool* overflow) const { return formatComps(c, v_[c], 0, overflow); }

std::vector<std::pair<u16, std::vector<int>>> Counters::groupsImpl(u16 c, int depth) const {
  if (depth >= 16) return {};
  const CounterDef& d = reg_.counters[c];
  std::vector<std::pair<u16, std::vector<int>>> out;
  if (d.within != kNoIndex && d.withinPrefix) {
    out = groupsImpl(d.within, depth + 1);
    if (!out.empty()) out.back().second.resize((size_t)d.withinDepth, 0);
  }
  out.push_back({c, v_[c]});
  return out;
}

std::vector<std::pair<u16, std::vector<int>>> Counters::groups(u16 c) const { return groupsImpl(c, 0); }

void Counters::offset(u16 c, int n) {
  std::vector<int>& v = v_[c];
  if (v.empty()) v.push_back(0);
  v[0] = (int)std::clamp<i64>((i64)v[0] + (i64)n, -1000000000LL, 1000000000LL);
}

void Counters::apply(u16 c, const Event& ev) {
  const CounterDef& d = reg_.counters[c];
  std::vector<int>& v = v_[c];
  if (!ev.set.empty()) {
    v.clear();
    i64 cur = 0;
    bool digit = false, neg = false;
    auto pushCur = [&] {
      const i64 val = std::clamp<i64>(neg ? -cur : cur, -1000000000LL, 1000000000LL);
      v.push_back((int)val);
      cur = 0;
      digit = neg = false;
    };
    for (char ch : ev.set) {
      if (ch == '-' && !digit) neg = true;
      else if (ch >= '0' && ch <= '9') {
        if (cur <= 1000000000LL) cur = cur * 10 + (ch - '0');
        digit = true;
      } else if (digit || neg) {
        pushCur();
      }
    }
    if (digit) pushCur();
    restartWithin(c, 1);
  }
  if (ev.step > 0) step(c, std::min(ev.step, d.depth));
  if (ev.add) {
    if (v.empty()) v.push_back(0);
    v.back() = (int)std::clamp<i64>((i64)v.back() + (i64)ev.add, -1000000000LL, 1000000000LL);
  }
  if (!ev.pattern.empty()) pattern_[c] = ev.pattern;
  if (ev.supplement.set()) sup_[c] = ev.supplement;
}

int Counters::keyed(u16 c, const std::string& key, u32 scope) {
  Keyed& k = keyed_[c][scope];
  auto it = k.ord.find(key);
  if (it != k.ord.end()) return it->second;
  int n = (int)k.order.size() + 1;
  k.ord.emplace(key, n);
  k.order.push_back(key);
  return n;
}

int Counters::keyedIfSeen(u16 c, const std::string& key, u32 scope) const {
  auto s = keyed_[c].find(scope);
  if (s == keyed_[c].end()) return 0;
  auto it = s->second.ord.find(key);
  return it == s->second.ord.end() ? 0 : it->second;
}

int Counters::keyedIfSeenAnyScope(u16 c, const std::string& key) const {
  if (int n = keyedIfSeen(c, key, kDocScope)) return n;
  u32 bestScope = ~0u;
  int bestOrd = 0;
  for (const auto& [sc, k] : keyed_[c]) {
    if (sc == kDocScope || sc >= bestScope) continue;
    auto it = k.ord.find(key);
    if (it != k.ord.end()) {
      bestScope = sc;
      bestOrd = it->second;
    }
  }
  return bestOrd;
}

const std::vector<std::string>& Counters::keyOrder(u16 c, u32 scope) const {
  static const std::vector<std::string> kNone;
  auto s = keyed_[c].find(scope);
  return s == keyed_[c].end() ? kNone : s->second.order;
}

u16 Counters::counterNamed(std::string_view name) const {
  for (size_t k = 0; k < reg_.counters.size(); k++)
    if (reg_.counters[k].name == name) return (u16)k;
  return kNoIndex;
}

}  // namespace tsr
