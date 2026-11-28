#include "codegen.h"

#include <algorithm>
#include <cassert>
#include <charconv>
#include <cmath>
#include <cstring>
#include <iterator>
#include <unordered_set>

#include "../inline/jslex.h"
#include "../linepass/linepass.h"
#include "../support/json.h"
#include "stdnames.gen.h"

namespace tsr {

namespace {
const char* sugarCtor(SugarId s) { return kSugarName[(u32)s]; }

bool hoistable(std::string_view inner, JsSimpleLet& sl) {
  sl = jsSimpleLet(inner);
  return sl.ok && !jsReservedWord(inner.substr(sl.identStart, sl.identEnd - sl.identStart));
}

bool isElse(Span head) { return head.start == 0 && head.end == 0; }

void appendJs(std::string& out, std::string_view s) { appendUtf8Sanitized(out, s); }

bool isStdName(std::string_view name) {
  for (const char* s : kStdNames)
    if (name == s) return true;
  return false;
}
bool isStdAsyncName(std::string_view name) {
  for (const char* s : kStdAsync)
    if (name == s) return true;
  return false;
}

// Collect identifiers declared in the document (via #let, #{ let/const/var/function/class },
// or loop headers) so Pure Data optimization never bypasses lexical shadowing.
void collectDeclNamesFromJs(std::string_view s, bool isLet, std::unordered_set<std::string>& out) {
  bool inDecl = isLet;
  bool binding = isLet;
  int bindDepth = 0;
  bool afterDot = false;
  jsTokens(s, [&](char k, u32 a, u32 b, int depth) {
    std::string_view w = s.substr(a, b - a);
    if (k == 'p') {
      if (w == ";" && depth <= bindDepth) {
        inDecl = false;
        binding = false;
      } else if (w == "=" && depth == bindDepth) {
        binding = false;
      } else if (w == "," && depth == bindDepth && inDecl) {
        binding = true;
      }
      afterDot = (w == ".");
      return;
    }
    if (binding && !jsReservedWord(w)) {
      out.emplace(w);
    }
    if (depth == 0 && !afterDot &&
        (w == "let" || w == "const" || w == "var" || w == "function" || w == "class")) {
      inDecl = (w == "let" || w == "const" || w == "var");
      binding = true;
      bindDepth = 0;
    }
    afterDot = false;
  });
}

void collectDocDecls(const AstNode* n, const SourceText& src, const Interner& strs,
                     std::unordered_set<std::string>& out) {
  if (!n) return;
  if (n->kind == AstKind::Stmt) {
    const StmtP& st = side<StmtP>(n);
    if (!st.exp) {
      std::string_view js = strs.get(st.js);
      if (st.content) {
        if (!js.empty() && !jsReservedWord(js)) out.emplace(js);
      } else {
        collectDeclNamesFromJs(js, st.let, out);
      }
    }
  } else if (n->kind == AstKind::Branch) {
    const BranchP& bp = side<BranchP>(n);
    std::string_view hs = bp.headText ? strs.get(bp.headText) : src.slice(bp.head);
    if (!hs.empty()) collectDeclNamesFromJs(hs, false, out);
  }
  for (const AstNode* k : n->kids()) collectDocDecls(k, src, strs, out);
}

// Pure Data AST for argument parsing (strings, finite numbers, booleans, null,
// arrays, plain objects, and #[...] pure-content literals).
struct PureVal {
  enum K : u8 { Null, Bool, Num, Str, Array, Object, Content } k = Null;
  bool b = false;
  double num = 0;
  std::string str;
  std::vector<PureVal> arr;
  std::vector<std::string> keys;
  std::vector<PureVal> vals;
  u32 contentStart = 0;  // offsets inside parent expression slice (after #[ and before ])
  u32 contentEnd = 0;

  void setField(std::string key, PureVal val) {
    for (size_t i = 0; i < keys.size(); i++) {
      if (keys[i] == key) { vals[i] = std::move(val); return; }
    }
    keys.push_back(std::move(key));
    vals.push_back(std::move(val));
  }
};

struct PureParser {
  std::string_view s;
  u32 p = 0;
  bool ok = true;

  void skipWs() {
    while (p < s.size()) {
      char c = s[p];
      if (c == ' ' || c == '\t' || c == '\r' || c == '\n') { p++; continue; }
      if (p + 1 < s.size() && c == '/' && s[p + 1] == '/') {
        while (p < s.size() && s[p] != '\n') p++;
        continue;
      }
      if (p + 1 < s.size() && c == '/' && s[p + 1] == '*') {
        p += 2;
        while (p + 1 < s.size() && !(s[p] == '*' && s[p + 1] == '/')) p++;
        if (p + 1 >= s.size()) { ok = false; return; }
        p += 2;
        continue;
      }
      break;
    }
  }

  static void appendUtf8Cp(std::string& out, u32 cp) {
    jslex_detail::appendCpUtf8(out, cp);
  }

  bool parseEscape(std::string& out, bool templateLit) {
    if (p >= s.size()) return false;
    char c = s[p++];
    switch (c) {
      case 'n': out += '\n'; return true;
      case 'r': out += '\r'; return true;
      case 't': out += '\t'; return true;
      case 'b': out += '\b'; return true;
      case 'f': out += '\f'; return true;
      case 'v': out += '\v'; return true;
      case '\\': out += '\\'; return true;
      case '\'': out += '\''; return true;
      case '"': out += '"'; return true;
      case '`': out += '`'; return true;
      case '$': out += '$'; return true;
      case '\n': return true;  // line continuation
      case '\r':
        if (p < s.size() && s[p] == '\n') p++;
        return true;
      case '0':
        if (p < s.size() && s[p] >= '0' && s[p] <= '9') return false;
        out += '\0';
        return true;
      case 'x': {
        if (p + 2 > s.size()) return false;
        int h0 = jslex_detail::hexVal(s[p]), h1 = jslex_detail::hexVal(s[p + 1]);
        if (h0 < 0 || h1 < 0) return false;
        p += 2;
        appendUtf8Cp(out, (u32)(h0 * 16 + h1));
        return true;
      }
      case 'u': {
        u32 cp = 0;
        u32 len = jslex_detail::scanUnicodeEscape(s, p - 2, cp);
        if (!len) return false;
        p = (p - 2) + len;
        if (cp >= 0xD800 && cp <= 0xDFFF) return false;
        appendUtf8Cp(out, cp);
        return true;
      }
      default:
        if (c >= '1' && c <= '9') return false;
        if (templateLit && c == '\n') return true;
        out += c;
        return true;
    }
  }

  bool parseString(std::string& out) {
    char q = s[p++];
    out.clear();
    while (p < s.size()) {
      char c = s[p++];
      if (c == q) return true;
      if (c == '\n' || c == '\r') return false;
      if (c == '\\') {
        if (!parseEscape(out, false)) return false;
      } else {
        out += c;
      }
    }
    return false;
  }

  bool parseTemplate(std::string& out) {
    p++;  // consume '`'
    out.clear();
    while (p < s.size()) {
      char c = s[p++];
      if (c == '`') return true;
      if (c == '$' && p < s.size() && s[p] == '{') return false;  // interpolation is JS
      if (c == '\\') {
        if (!parseEscape(out, true)) return false;
      } else if (c == '\r') {
        if (p < s.size() && s[p] == '\n') p++;
        out += '\n';
      } else {
        out += c;
      }
    }
    return false;
  }

  bool parseNumber(double& out) {
    u32 start = p;
    bool neg = false;
    if (s[p] == '+' || s[p] == '-') {
      neg = (s[p] == '-');
      p++;
      skipWs();
      if (p >= s.size()) return false;
    }
    u32 numStart = p;
    if (s[p] == '0' && p + 1 < s.size() && (s[p + 1] == 'x' || s[p + 1] == 'X' ||
        s[p + 1] == 'b' || s[p + 1] == 'B' || s[p + 1] == 'o' || s[p + 1] == 'O')) {
      int base = (s[p + 1] == 'x' || s[p + 1] == 'X') ? 16 : (s[p + 1] == 'b' || s[p + 1] == 'B') ? 2 : 8;
      p += 2;
      if (p >= s.size()) return false;
      u64 iv = 0;
      u32 digits = 0;
      while (p < s.size()) {
        char c = s[p];
        int d = -1;
        if (c >= '0' && c <= '9') d = c - '0';
        else if (c >= 'a' && c <= 'f') d = c - 'a' + 10;
        else if (c >= 'A' && c <= 'F') d = c - 'A' + 10;
        else if (c == '_') { p++; continue; }
        if (d < 0 || d >= base) break;
        if (iv > (UINT64_MAX - (u64)d) / (u64)base) return false;
        iv = iv * (u64)base + (u64)d;
        digits++;
        p++;
      }
      if (!digits || (p < s.size() && isIdentCont(s[p]))) return false;
      out = neg ? -(double)iv : (double)iv;
      return std::isfinite(out);
    }
    bool hasDigits = false;
    if (s[p] >= '0' && s[p] <= '9') {
      hasDigits = true;
      while (p < s.size() && ((s[p] >= '0' && s[p] <= '9') || s[p] == '_')) p++;
    }
    if (p < s.size() && s[p] == '.') {
      p++;
      while (p < s.size() && ((s[p] >= '0' && s[p] <= '9') || s[p] == '_')) {
        hasDigits = true;
        p++;
      }
    }
    if (!hasDigits) { p = start; return false; }
    if (p < s.size() && (s[p] == 'e' || s[p] == 'E')) {
      p++;
      if (p < s.size() && (s[p] == '+' || s[p] == '-')) p++;
      if (p >= s.size() || s[p] < '0' || s[p] > '9') return false;
      while (p < s.size() && ((s[p] >= '0' && s[p] <= '9') || s[p] == '_')) p++;
    }
    if (p < s.size() && (isIdentCont(s[p]) || s[p] == '.')) return false;
    std::string clean;
    for (u32 k = numStart; k < p; k++) if (s[k] != '_') clean += s[k];
    if (clean.empty()) return false;
    double val = 0;
    auto res = std::from_chars(clean.data(), clean.data() + clean.size(), val);
    if (res.ptr != clean.data() + clean.size() || (res.ec != std::errc{} && res.ec != std::errc::result_out_of_range))
      return false;
    if (res.ec == std::errc::result_out_of_range) {
      if (std::isinf(val)) return false;
    }
    if (!std::isfinite(val)) return false;
    out = neg ? -val : val;
    return true;
  }

  bool parseKey(std::string& keyOut) {
    skipWs();
    if (!ok || p >= s.size()) return false;
    if (s[p] == '"' || s[p] == '\'') return parseString(keyOut);
    if (isIdentStart(s[p])) {
      u32 a = p;
      while (p < s.size() && isIdentCont(s[p])) p++;
      keyOut.assign(s.substr(a, p - a));
      return true;
    }
    if (s[p] >= '0' && s[p] <= '9') {
      double d = 0;
      if (!parseNumber(d) || d < 0 || d >= 4294967296.0 || d != std::floor(d)) return false;
      keyOut = std::to_string((u32)d);
      return true;
    }
    return false;
  }

  bool parseValue(PureVal& out, u32 depth) {
    if (depth >= kLowerMaxConstDepth) return false;
    skipWs();
    if (!ok || p >= s.size()) return false;
    char c = s[p];
    if (c == 'n' && s.substr(p, 4) == "null" && (p + 4 >= s.size() || !isIdentCont(s[p + 4]))) {
      p += 4;
      out = PureVal{};
      out.k = PureVal::Null;
      return true;
    }
    if (c == 't' && s.substr(p, 4) == "true" && (p + 4 >= s.size() || !isIdentCont(s[p + 4]))) {
      p += 4;
      out = PureVal{};
      out.k = PureVal::Bool;
      out.b = true;
      return true;
    }
    if (c == 'f' && s.substr(p, 5) == "false" && (p + 5 >= s.size() || !isIdentCont(s[p + 5]))) {
      p += 5;
      out = PureVal{};
      out.k = PureVal::Bool;
      out.b = false;
      return true;
    }
    if (c == '\'' || c == '"') {
      out = PureVal{};
      out.k = PureVal::Str;
      return parseString(out.str);
    }
    if (c == '`') {
      out = PureVal{};
      out.k = PureVal::Str;
      return parseTemplate(out.str);
    }
    if (c == '#' && p + 1 < s.size() && s[p + 1] == '[') {
      i32 close = scanContentBracket(s, p + 1);
      if (close < 0) return false;
      out = PureVal{};
      out.k = PureVal::Content;
      out.contentStart = p + 2;
      out.contentEnd = (u32)close;
      p = (u32)close + 1;
      return true;
    }
    if (c == '[' ) {
      p++;
      out = PureVal{};
      out.k = PureVal::Array;
      for (;;) {
        skipWs();
        if (!ok || p >= s.size()) return false;
        if (s[p] == ']') { p++; return true; }
        if (out.arr.size() >= kLowerMaxCollectionLen) return false;
        PureVal item;
        if (!parseValue(item, depth + 1)) return false;
        out.arr.push_back(std::move(item));
        skipWs();
        if (!ok || p >= s.size()) return false;
        if (s[p] == ',') { p++; continue; }
        if (s[p] == ']') { p++; return true; }
        return false;
      }
    }
    if (c == '{') {
      p++;
      out = PureVal{};
      out.k = PureVal::Object;
      for (;;) {
        skipWs();
        if (!ok || p >= s.size()) return false;
        if (s[p] == '}') { p++; return true; }
        if (out.keys.size() >= kLowerMaxCollectionLen) return false;
        std::string key;
        if (!parseKey(key)) return false;
        skipWs();
        if (!ok || p >= s.size() || s[p] != ':') return false;
        p++;
        PureVal val;
        if (!parseValue(val, depth + 1)) return false;
        out.setField(std::move(key), std::move(val));
        skipWs();
        if (!ok || p >= s.size()) return false;
        if (s[p] == ',') { p++; continue; }
        if (s[p] == '}') { p++; return true; }
        return false;
      }
    }
    if ((c >= '0' && c <= '9') || c == '.' || c == '-' || c == '+') {
      out = PureVal{};
      out.k = PureVal::Num;
      return parseNumber(out.num);
    }
    return false;
  }

  // Parse an entire single PureVal expression (e.g. #(42) in mathHole).
  bool parseSingle(PureVal& out) {
    p = 0;
    ok = true;
    if (!parseValue(out, 0)) return false;
    skipWs();
    return ok && p == s.size();
  }

  // Parse a pure named argument list (`a: 1, b: #[*x*]`), used by headers and named calls.
  bool parseNamedArgs(PureVal& objOut) {
    p = 0;
    ok = true;
    objOut = PureVal{};
    objOut.k = PureVal::Object;
    for (;;) {
      skipWs();
      if (!ok) return false;
      if (p == s.size()) return true;
      if (objOut.keys.size() >= kLowerMaxCollectionLen) return false;
      std::string key;
      if (!parseKey(key)) return false;
      skipWs();
      if (!ok || p >= s.size() || s[p] != ':') return false;
      p++;
      PureVal val;
      if (!parseValue(val, 1)) return false;
      objOut.setField(std::move(key), std::move(val));
      skipWs();
      if (!ok) return false;
      if (p == s.size()) return true;
      if (s[p] == ',') { p++; continue; }
      return false;
    }
  }

  // Parse an argument list (either named `key: val, ...` or positional `val, ...`).
  bool parseArgList(bool& isNamedOut, std::vector<PureVal>& argsOut) {
    argsOut.clear();
    isNamedOut = false;
    p = 0;
    ok = true;
    skipWs();
    if (!ok) return false;
    if (p == s.size()) return true;
    const JsArgList al = jsArgList(s);
    if (al.form == JsArgList::Empty) return true;
    if (al.form == JsArgList::Mixed || al.hasSpread || al.hasShorthand) return false;
    if (al.form == JsArgList::Named) {
      PureVal obj;
      if (!parseNamedArgs(obj)) return false;
      isNamedOut = true;
      argsOut.push_back(std::move(obj));
      return true;
    }
    for (;;) {
      skipWs();
      if (!ok) return false;
      if (p == s.size()) return true;
      if (argsOut.size() >= kLowerMaxCollectionLen) return false;
      PureVal val;
      if (!parseValue(val, 0)) return false;
      argsOut.push_back(std::move(val));
      skipWs();
      if (!ok) return false;
      if (p == s.size()) return true;
      if (s[p] == ',') { p++; continue; }
      return false;
    }
  }
};

struct CompiledContent {
  LContentRow row;
  std::string body;
};

struct Gen {
  const SourceText* src;
  const Interner* strs;
  LowerWriter& w;
  std::vector<std::string> holes{};
  bool frag = false;
  bool inMath = false;
  bool inJsContent = false;
  bool safe = false;
  u32 base = 0;
  const Span* clamp = nullptr;
  DiagSink* fdiags = nullptr;
  const std::unordered_set<std::string>* decls = nullptr;
  std::vector<CompiledContent> compiledContents{};
  std::vector<std::string> subHoleCodeForUsedScan{};
  u32 contentDepth = 0;
  u32 astNestDepth = 0;

  u32 newHole() {
    holes.emplace_back();
    return (u32)holes.size() - 1;
  }
  Span at(Span s) const { return !frag ? s : clamp ? *clamp : Span{s.start + base, s.end + base}; }

  static bool barePath(std::string_view e) {
    if (e.empty() || !isIdentStart(e[0]) || e.back() == '.') return false;
    for (size_t i = 0; i < e.size(); i++) {
      if (e[i] == '.') {
        if (i + 1 >= e.size() || !isIdentStart(e[i + 1])) return false;
      } else if (!isIdentCont(e[i])) {
        return false;
      }
    }
    return true;
  }
  static bool interpolation(std::string_view e, u32& k) {
    if (e.size() < 6 || e.substr(0, 4) != "(__m" || e.back() != ')') return false;
    k = 0;
    for (char c : e.substr(4, e.size() - 5)) {
      if (c < '0' || c > '9') return false;
      k = k * 10 + (u32)(c - '0');
    }
    return true;
  }
  bool fragHole(const AstNode* n) const {
    const SpliceP& sp = side<SpliceP>(n);
    std::string_view e = strs->get(sp.expr);
    u32 k;
    return (interpolation(e, k) && !n->nkids) || (barePath(e) && !sp.named);
  }

  // Does a subtree require JS holes or runtime statements/keywords?
  bool subtreePure(const AstNode* n, bool mathCtx = false) const {
    if (!n) return true;
    switch (n->kind) {
      case AstKind::Stmt:
      case AstKind::Keyword:
      case AstKind::Branch:
        return false;
      case AstKind::Splice: {
        if (mathCtx) return false;
        bool isNamed = false;
        std::string_view head;
        std::string_view argStr;
        bool isCall = false;
        if (!classifyPureSplice(n, head, argStr, isNamed, isCall)) return false;
        PureParser pp{argStr};
        std::vector<PureVal> parsedArgs;
        bool parsedNamed = false;
        if (isCall && !pp.parseArgList(parsedNamed, parsedArgs)) return false;
        for (const PureVal& pv : parsedArgs) {
          if (!pureValCheckContent(pv, argStr)) return false;
        }
        break;
      }
      case AstKind::Call: {
        if (n->isCall(SugarId::fence) && !side<FenceP>(n).args.empty()) {
          PureParser pp{src->slice(side<FenceP>(n).args)};
          PureVal obj;
          if (!pp.parseNamedArgs(obj) || !pureValCheckContent(obj, src->slice(side<FenceP>(n).args))) return false;
        } else if (n->isCall(SugarId::region) && !side<RegionP>(n).args.empty()) {
          PureParser pp{src->slice(side<RegionP>(n).args)};
          PureVal obj;
          if (!pp.parseNamedArgs(obj) || !pureValCheckContent(obj, src->slice(side<RegionP>(n).args))) return false;
        }
        break;
      }
      case AstKind::Doc:
      case AstKind::Text:
      case AstKind::Comment:
      case AstKind::Error:
        break;
    }
    const bool nextMath = mathCtx || n->isCall(SugarId::math);
    for (const AstNode* k : n->kids())
      if (!subtreePure(k, nextMath)) return false;
    return true;
  }

  bool pureValCheckContent(const PureVal& v, std::string_view slice) const {
    if (v.k == PureVal::Array) {
      for (const PureVal& e : v.arr) if (!pureValCheckContent(e, slice)) return false;
      return true;
    }
    if (v.k == PureVal::Object) {
      for (const PureVal& val : v.vals) {
        if (!pureValCheckContent(val, slice)) return false;
      }
      return true;
    }
    if (v.k == PureVal::Content) {
      if (contentDepth + 1 >= kLowerMaxConstDepth || astNestDepth >= kMaxNesting) return false;
      std::string_view bodyView = slice.substr(v.contentStart, v.contentEnd - v.contentStart);
      SourceText tmpSrc;
      tmpSrc.init(std::string(bodyView));
      std::vector<Span> lines;
      for (u32 s0 = 0; s0 <= tmpSrc.size();) {
        u32 e = s0;
        while (e < tmpSrc.size() && tmpSrc.view()[e] != '\n') e++;
        lines.push_back({s0, e});
        s0 = e + 1;
      }
      Arena tmpArena;
      Interner tmpStrs(tmpArena);
      DiagSink tmpDiags;
      std::vector<AstNode*> kids = parseContentLines(tmpSrc, std::move(lines), tmpArena, tmpStrs, tmpDiags, astNestDepth + 1);
      Gen probe{&tmpSrc, &tmpStrs, w, {}, false, false, false, safe, 0, nullptr, nullptr, decls, {}, {}, contentDepth + 1, astNestDepth + 1};
      for (const AstNode* k : kids)
        if (!probe.subtreePure(k)) return false;
      return true;
    }
    return true;
  }

  bool classifyPureSplice(const AstNode* n, std::string_view& headOut, std::string_view& argStrOut,
                          bool& isNamedOut, bool& isCallOut) const {
    if (frag || inMath || inJsContent || n->kind != AstKind::Splice) return false;
    const SpliceP& sp = side<SpliceP>(n);
    std::string_view expr = strs->get(sp.expr);
    if (!sp.lastCall) {
      if (!barePath(expr)) return false;
      headOut = expr;
      argStrOut = {};
      isNamedOut = false;
      isCallOut = n->nkids > 0;
    } else {
      if (expr.back() != ')' || sp.lastCall >= expr.size()) return false;
      headOut = expr.substr(0, sp.lastCall);
      if (!barePath(headOut)) return false;
      argStrOut = expr.substr(sp.lastCall + 1, expr.size() - 1 - (sp.lastCall + 1));
      isNamedOut = sp.named;
      isCallOut = true;
    }
    size_t dot = headOut.find('.');
    std::string_view root = dot == std::string_view::npos ? headOut : headOut.substr(0, dot);
    if (!isStdName(root)) return false;
    if (decls && decls->count(std::string(root))) return false;
    return true;
  }

  bool tryPureSplice(const AstNode* n, std::string_view& headOut, std::string_view& argStrOut,
                     bool& isNamedOut, bool& isCallOut, std::vector<PureVal>& argsOut) const {
    if (!classifyPureSplice(n, headOut, argStrOut, isNamedOut, isCallOut)) return false;
    argsOut.clear();
    if (argStrOut.empty() && side<SpliceP>(n).lastCall == 0) {
      return true;
    }
    PureParser pp{argStrOut};
    bool parsedNamed = false;
    if (!pp.parseArgList(parsedNamed, argsOut)) return false;
    isNamedOut = parsedNamed;
    return true;
  }

  // Holes allocated for subtree `n` in the current hole table (tracking math context).
  u32 holeCount(const AstNode* n) const { return holeCount(n, inMath); }
  u32 holeCount(const AstNode* n, bool mathCtx) const {
    u32 c = 0;
    switch (n->kind) {
      case AstKind::Splice: {
        if (frag && !fragHole(n)) return 0;
        if (safe) return 0;  // safe mode emits error node or PCALL, zero holes
        if (!frag && !mathCtx) {
          std::string_view head, argStr;
          bool isNamed = false, isCall = false;
          std::vector<PureVal> parsed;
          if (tryPureSplice(n, head, argStr, isNamed, isCall, parsed)) {
            bool allPureContent = true;
            for (const PureVal& pv : parsed) {
              if (!pureValCheckContent(pv, argStr)) { allPureContent = false; break; }
            }
            if (allPureContent) { c = 0; break; }
          }
        }
        c = 1;
        break;
      }
      case AstKind::Stmt:
        if (frag || safe) return 0;
        c = 1;
        break;
      case AstKind::Keyword: {
        if (frag || safe || !n->nkids) return 0;
        if (strs->get(n->str) != "if") return 1;
        for (const AstNode* br : n->kids())
          c += (isElse(side<BranchP>(br).head) ? 0 : 1) + (declares(br) ? 1 : kidHoles(br, mathCtx));
        return c;
      }
      case AstKind::Call:
        if (frag) break;
        if (n->isCall(SugarId::fence) && !side<FenceP>(n).args.empty()) {
          PureParser pp{src->slice(side<FenceP>(n).args)};
          PureVal obj;
          if (!(pp.parseNamedArgs(obj) && pureValCheckContent(obj, src->slice(side<FenceP>(n).args))) && !safe)
            c = 1;
        } else if (n->isCall(SugarId::region) && !side<RegionP>(n).args.empty()) {
          PureParser pp{src->slice(side<RegionP>(n).args)};
          PureVal obj;
          if (!(pp.parseNamedArgs(obj) && pureValCheckContent(obj, src->slice(side<RegionP>(n).args))) && !safe)
            c = 1;
        }
        break;
      case AstKind::Doc:
      case AstKind::Text:
      case AstKind::Comment:
      case AstKind::Error:
      case AstKind::Branch:
        break;
    }
    return c + kidHoles(n, mathCtx || n->isCall(SugarId::math));
  }
  u32 kidHoles(const AstNode* n) const { return kidHoles(n, inMath || n->isCall(SugarId::math)); }
  u32 kidHoles(const AstNode* n, bool mathCtx) const {
    u32 c = 0;
    for (const AstNode* k : n->kids()) c += holeCount(k, mathCtx);
    return c;
  }

  // Does block subtree need runtime exception framing (either JS holes or PCALLs)?
  bool hasFrame(const AstNode* n) const { return hasFrame(n, inMath); }
  bool hasFrame(const AstNode* n, bool mathCtx) const {
    if (holeCount(n, mathCtx) > 0) return true;
    if (n->kind == AstKind::Splice && !frag) return true;
    const bool nextMath = mathCtx || n->isCall(SugarId::math);
    for (const AstNode* k : n->kids())
      if (hasFrame(k, nextMath)) return true;
    return false;
  }

  void scopeNames(const AstNode* n, std::vector<std::string>& out) const {
    for (const AstNode* k : n->kids()) {
      if (k->kind == AstKind::Keyword) continue;
      if (k->kind == AstKind::Stmt && side<StmtP>(k).let) {
        std::string_view name = bound(k);
        if (!name.empty() && std::find(out.begin(), out.end(), name) == out.end()) out.emplace_back(name);
      }
      scopeNames(k, out);
    }
  }
  std::string_view bound(const AstNode* st) const {
    std::string_view js = strs->get(side<StmtP>(st).js);
    if (side<StmtP>(st).content) return jsReservedWord(js) ? std::string_view{} : js;
    JsSimpleLet sl;
    return hoistable(js, sl) ? js.substr(sl.identStart, sl.identEnd - sl.identStart) : std::string_view{};
  }
  bool declares(const AstNode* br) const {
    std::vector<std::string> names;
    scopeNames(br, names);
    return !names.empty();
  }
  void span(Span s) {
    s = at(s);
    w.u(s.start);
    w.u(s.end);
  }
  size_t callHead(std::string_view ctor, const Span* sp, u32 nAttrs) {
    size_t at = w.op(Lop::CALL);
    w.body += (char)(sp ? kCallSpanned : 0);
    w.u(w.ctor(ctor));
    if (sp) span(*sp);
    w.u(nAttrs);
    return at;
  }
  void key(std::string_view k) { w.u(w.str(k)); }
  void num(double v) {
    if (v >= 0 && v < 4294967296.0 && v == (double)(u32)v) {
      w.constUint((u32)v);
    } else {
      w.body += (char)(u8)LConst::F64;
      u64 bits;
      std::memcpy(&bits, &v, 8);
      for (int i = 0; i < 8; i++) w.body += (char)((bits >> (8 * i)) & 0xff);
    }
  }
  bool done(size_t at, bool async) {
    if (async) w.markAsync(at);
    return async;
  }
  bool kids(std::span<AstNode* const> ks) {
    w.u((u32)ks.size());
    bool a = false;
    for (const AstNode* k : ks) a |= value(k);
    return a;
  }
  bool blockKids(std::span<AstNode* const> ks) {
    w.u((u32)ks.size());
    bool a = false;
    for (const AstNode* k : ks) a |= block(k);
    return a;
  }
  bool block(const AstNode* k) {
    const u32 hc = holeCount(k);
    if (!hc && !hasFrame(k)) return value(k);
    size_t at = w.op(Lop::FRAME);
    span(k->span);
    w.u((u32)holes.size());
    w.u((u32)holes.size() + hc);
    return done(at, value(k));
  }
  bool blockBody(const AstNode* n) { return blockList(n->kids()); }
  bool blockList(std::span<AstNode* const> ks) {
    if (ks.size() == 1) return block(ks[0]);
    size_t at = callHead("seq", nullptr, 0);
    return done(at, blockKids(ks));
  }
  bool body(const AstNode* n) {
    if (n->nkids == 1) return value(n->kids()[0]);
    size_t at = callHead("seq", nullptr, 0);
    return done(at, kids(n->kids()));
  }
  void emptyText(std::string_view s = "") {
    callHead("text", nullptr, 1);
    key("text");
    w.constStr(s);
    w.u(0);
  }
  bool strCall(std::string_view ctor, const AstNode* n, std::string_view k, StrRef v) {
    callHead(ctor, &n->span, 1);
    key(k);
    w.constStr(strs->get(v));
    w.u(0);
    return false;
  }

  bool unsafeError(const AstNode* n, std::string_view detail) {
    std::string msg = "JavaScript execution is disabled in trust: 'safe' mode";
    if (!detail.empty()) {
      msg += ": ";
      msg += detail;
    }
    const Span sp = at(n->span);
    if (fdiags) fdiags->add(Sev::Error, "unsafe-script", sp, msg);
    callHead("error", &n->span, 2);
    key("code");
    w.constStr("unsafe-script");
    key("message");
    w.constStr(msg);
    w.u(0);
    return false;
  }

  // Compile a `#[ ... ]` slice into `compiledContents` and return its content index.
  bool compileContent(std::string_view slice, u32 c0, u32 c1, u32 srcExprStart, bool exactSrcMatch,
                      u32 astDepth, Span callSite, bool requirePure,
                      std::vector<std::string>& outHoles, std::vector<std::string>& outHoisted,
                      bool& outAsync, u32& outIdx) {
    outHoisted.clear();
    if (requirePure && contentDepth >= kLowerMaxConstDepth) return false;
    if (astNestDepth >= kMaxNesting) return false;
    const u32 effectiveDepth = std::max(astDepth, astNestDepth + 1);
    Arena subArena;
    Interner subStrs(subArena);
    DiagSink subDiags;
    const SourceText* parseSrc = src;
    SourceText localSrc;
    std::vector<Span> lines;
    const bool useExact = !frag && exactSrcMatch && srcExprStart != UINT32_MAX &&
                          srcExprStart + c1 <= src->size() &&
                          src->slice({srcExprStart, static_cast<u32>(srcExprStart + slice.size())}) == slice;
    if (useExact) {
      const u32 bs = srcExprStart + c0, be = srcExprStart + c1;
      for (u32 s0 = bs; s0 <= be;) {
        u32 e = s0;
        while (e < be && src->view()[e] != '\n') e++;
        lines.push_back({s0, e});
        s0 = e + 1;
      }
    } else {
      localSrc.init(std::string(slice.substr(c0, c1 - c0)));
      parseSrc = &localSrc;
      for (u32 s0 = 0; s0 <= localSrc.size();) {
        u32 e = s0;
        while (e < localSrc.size() && localSrc.view()[e] != '\n') e++;
        lines.push_back({s0, e});
        s0 = e + 1;
      }
    }
    std::vector<AstNode*> parsed = parseContentLines(*parseSrc, std::move(lines), subArena, subStrs, subDiags, effectiveDepth);
    // Check pure requirement BEFORE emitting anything if requested.
    if (requirePure) {
      Gen checker{parseSrc, &subStrs, w, {}, false, false, false, safe, 0, nullptr, nullptr, decls, {}, {}, contentDepth + 1, effectiveDepth};
      for (const AstNode* k : parsed)
        if (!checker.subtreePure(k)) return false;
    }
    // Emit content ops into isolated w.body buffer (sharing w.strs_/ctors_).
    std::string savedBody = std::move(w.body);
    std::vector<std::string> savedHoles = std::move(holes);
    const SourceText* savedSrc = src;
    const Interner* savedStrs = strs;
    const bool savedFrag = frag;
    const bool savedMath = inMath;
    const bool savedInJsContent = inJsContent;
    const u32 savedBase = base;
    const Span* savedClamp = clamp;
    const u32 savedAstNestDepth = astNestDepth;

    w.body.clear();
    holes.clear();
    src = parseSrc;
    strs = &subStrs;
    if (!useExact) {
      frag = false;
      clamp = &callSite;
    }
    inMath = false;
    inJsContent = !requirePure;
    contentDepth++;
    astNestDepth = effectiveDepth;

    if (!requirePure) {
      for (const AstNode* k : parsed) {
        if (k->kind == AstKind::Keyword) continue;
        if (k->kind == AstKind::Stmt && side<StmtP>(k).let) {
          std::string_view name = bound(k);
          if (!name.empty() && std::find(outHoisted.begin(), outHoisted.end(), name) == outHoisted.end())
            outHoisted.emplace_back(name);
        }
        scopeNames(k, outHoisted);
      }
    }

    std::vector<AstNode*> spanVec(parsed.begin(), parsed.end());
    outAsync = blockList(spanVec);
    outHoles = std::move(holes);
    std::string contentBody = std::move(w.body);

    astNestDepth = savedAstNestDepth;
    contentDepth--;
    clamp = savedClamp;
    base = savedBase;
    inJsContent = savedInJsContent;
    inMath = savedMath;
    frag = savedFrag;
    strs = savedStrs;
    src = savedSrc;
    holes = std::move(savedHoles);
    w.body = std::move(savedBody);

    if (fdiags) {
      for (const Diag& d : subDiags.items) {
        Span ds = useExact ? d.span : callSite;
        fdiags->add(d.sev, d.code, ds, d.msg);
      }
    }
    for (const std::string& h : outHoles) subHoleCodeForUsedScan.push_back(h);

    const Span contentSpan = useExact ? Span{srcExprStart + c0, srcExprStart + c1} : callSite;
    outIdx = (u32)compiledContents.size();
    compiledContents.push_back({{(u8)(outAsync ? kBlockAsync : 0), contentSpan.start, contentSpan.end, (u32)outHoles.size(), 0},
                                std::move(contentBody)});
    return true;
  }

  // Emit a validated PureVal into w.body; propagates async if any LConst::Content is async.
  bool emitPureConst(const PureVal& v, std::string_view slice, u32 srcExprStart, bool exactSrcMatch,
                     Span callSite, bool& awaitsOut) {
    switch (v.k) {
      case PureVal::Null:
        w.constNull();
        return true;
      case PureVal::Bool:
        w.constBool(v.b);
        return true;
      case PureVal::Num:
        num(v.num);
        return true;
      case PureVal::Str:
        w.constStr(v.str);
        return true;
      case PureVal::Array:
        w.constArrayHead((u32)v.arr.size());
        for (const PureVal& item : v.arr) {
          if (!emitPureConst(item, slice, srcExprStart, exactSrcMatch, callSite, awaitsOut)) return false;
        }
        return true;
      case PureVal::Object:
        w.constObjectHead((u32)v.keys.size());
        for (size_t i = 0; i < v.keys.size(); i++) {
          w.u(w.str(v.keys[i]));
          if (!emitPureConst(v.vals[i], slice, srcExprStart, exactSrcMatch, callSite, awaitsOut)) return false;
        }
        return true;
      case PureVal::Content: {
        std::vector<std::string> subHoles, unusedHoisted;
        bool subAsync = false;
        u32 idx = 0;
        if (!compileContent(slice, v.contentStart, v.contentEnd, srcExprStart, exactSrcMatch,
                            0, callSite, /*requirePure=*/true, subHoles, unusedHoisted, subAsync, idx)) {
          return false;
        }
        awaitsOut |= subAsync;
        w.constContent(idx);
        return true;
      }
    }
    return false;
  }

  // Expand `#[...]` inside Trusted JS code into `__rt.content(idx[, [...]])`.
  std::string appendJsWithContent(std::string_view jsCode, u32 srcExprStart, bool exactSrcMatch,
                                  Span callSite, bool& asyncOut) {
    using namespace jslex_detail;
    if (jsCode.find("#[") == std::string_view::npos) {
      std::string out;
      appendJs(out, jsCode);
      return out;
    }
    std::string out;
    std::vector<u8> st;
    struct FnFrame {
      u32 depth;
      bool isAsync;
      bool arrowExpr;
    };
    struct ParenInfo {
      u32 depth;
      bool fnHeader;
      bool isAsync;
    };
    struct ComputedBracket {
      u32 depth;
      bool isAsync;
    };
    enum class PrevTok : u8 { Other, Ident, Async, Function, MethodStart, ControlKw, Dot, CloseParen, CloseBracket };
    std::vector<FnFrame> fnStack;
    std::vector<ParenInfo> parens;
    std::vector<ComputedBracket> computedBrackets;
    PrevTok prev = PrevTok::MethodStart;
    bool inFnSig = false, inFnSigAsync = false;
    bool methodStart = true, prevWasAsyncIdent = false;
    bool closedFnHeader = false, closedFnAsync = false, closedParenAsync = false;
    bool pendingArrow = false, pendingArrowAsync = false;

    auto pushArrowIfPending = [&](bool nextIsBrace) {
      if (!pendingArrow) return false;
      pendingArrow = false;
      if (nextIsBrace) return true;
      fnStack.push_back({(u32)st.size(), pendingArrowAsync, true});
      return false;
    };
    auto popArrowExprs = [&](u32 d) {
      while (!fnStack.empty() && fnStack.back().arrowExpr && fnStack.back().depth >= d) fnStack.pop_back();
    };
    auto clearAfterToken = [&]() {
      closedFnHeader = false;
      closedFnAsync = false;
      closedParenAsync = false;
      inFnSig = false;
      inFnSigAsync = false;
      methodStart = false;
      prevWasAsyncIdent = false;
    };

    const u32 n = (u32)jsCode.size();
    u32 i = 0, copyFrom = 0;
    bool regexOk = true;
    while (i < n) {
      char c = jsCode[i];
      if (!st.empty() && st.back() == TmplLit) {
        if (c == '\\') { i = std::min(n, i + 2); continue; }
        if (c == '`') { st.pop_back(); regexOk = false; prev = PrevTok::Other; clearAfterToken(); i++; continue; }
        if (c == '$' && i + 1 < n && jsCode[i + 1] == '{') {
          st.push_back(TmplHole);
          regexOk = true;
          prev = PrevTok::Other;
          clearAfterToken();
          i += 2;
          continue;
        }
        i++;
        continue;
      }
      if (c == '#' && i + 1 < n && jsCode[i + 1] == '[') {
        i32 close = scanContentBracket(jsCode, i + 1);
        if (close >= 0) {
          pushArrowIfPending(false);
          clearAfterToken();
          prev = PrevTok::Other;
          appendJs(out, jsCode.substr(copyFrom, i - copyFrom));
          std::vector<std::string> subHoles, subHoisted;
          bool subAsync = false;
          u32 idx = 0;
          if (!compileContent(jsCode, i + 2, (u32)close, srcExprStart, exactSrcMatch,
                              0, callSite, /*requirePure=*/false, subHoles, subHoisted, subAsync, idx)) {
            if (fdiags) fdiags->add(Sev::Error, "nest-limit", callSite, "content literal nesting limit exceeded");
            subHoleCodeForUsedScan.emplace_back("error");
            out += "__rt.std.error(\"nest-limit\",\"content literal nesting limit exceeded\")";
          } else {
            const bool inNested = !fnStack.empty();
            const bool canAwait = !inNested || fnStack.back().isAsync;
            if (subAsync && !inNested) asyncOut = true;
            std::string call = "__rt.content(" + std::to_string(idx);
            if (!subHoles.empty()) {
              call += ", [\n";
              for (const std::string& h : subHoles) {
                call += h;
                call += ",\n";
              }
              call += "]";
            }
            call += ")";
            if (subHoisted.empty()) {
              if (subAsync && canAwait) out += "(await " + call + ")";
              else out += call;
            } else {
              if (subAsync && canAwait) out += "(await (async () => { let ";
              else if (subAsync) out += "((async () => { let ";
              else out += "(() => { let ";
              for (size_t hi = 0; hi < subHoisted.size(); hi++) {
                if (hi) out += ", ";
                out += subHoisted[hi];
              }
              out += "; return ";
              if (subAsync) out += "await ";
              out += call;
              out += subAsync ? "; })())" : "; })()";
            }
          }
          i = (u32)close + 1;
          copyFrom = i;
          regexOk = false;
          continue;
        }
      }
      if (c == ' ' || c == '\t' || c == '\n' || c == '\r') { i++; continue; }
      if (c == '\'' || c == '"') {
        pushArrowIfPending(false);
        clearAfterToken();
        prev = PrevTok::Other;
        char q = c;
        i++;
        while (i < n && jsCode[i] != q && jsCode[i] != '\n') i += (jsCode[i] == '\\' && i + 1 < n) ? 2 : 1;
        if (i < n) i++;
        regexOk = false;
        continue;
      }
      if (c == '`') {
        pushArrowIfPending(false);
        clearAfterToken();
        prev = PrevTok::Other;
        st.push_back(TmplLit);
        i++;
        continue;
      }
      if (c == '/' && i + 1 < n && jsCode[i + 1] == '/') {
        while (i < n && jsCode[i] != '\n') i++;
        continue;
      }
      if (c == '/' && i + 1 < n && jsCode[i + 1] == '*') {
        i += 2;
        while (i + 1 < n && !(jsCode[i] == '*' && jsCode[i + 1] == '/')) i++;
        i = (i + 1 < n) ? i + 2 : n;
        continue;
      }
      if (c == '/' && regexOk) {
        if (u32 reEnd = scanJsRegex(jsCode, i)) {
          pushArrowIfPending(false);
          clearAfterToken();
          prev = PrevTok::Other;
          i = reEnd;
          regexOk = false;
          continue;
        }
      }
      if (c == '=' && i + 1 < n && jsCode[i + 1] == '>') {
        const bool isArrowAsync =
            (prev == PrevTok::CloseParen && closedParenAsync) || (prev == PrevTok::Ident && prevWasAsyncIdent);
        clearAfterToken();
        pendingArrow = true;
        pendingArrowAsync = isArrowAsync;
        prev = PrevTok::Other;
        regexOk = true;
        i += 2;
        continue;
      }
      if (c == '(') {
        pushArrowIfPending(false);
        const bool isMethodHdr =
            (prev == PrevTok::Ident || prev == PrevTok::Async || prev == PrevTok::CloseBracket) && methodStart;
        const bool hdr = inFnSig || isMethodHdr;
        const bool isAsyncHdr = inFnSig ? inFnSigAsync : (isMethodHdr ? prevWasAsyncIdent : (prev == PrevTok::Async));
        parens.push_back({(u32)st.size(), hdr, isAsyncHdr});
        st.push_back(Paren);
        clearAfterToken();
        prev = PrevTok::Other;
        regexOk = true;
        i++;
        continue;
      }
      if (c == '[') {
        const bool isComputed = methodStart;
        const bool compAsync = (prev == PrevTok::Async);
        pushArrowIfPending(false);
        if (isComputed) computedBrackets.push_back({(u32)st.size(), compAsync});
        st.push_back(Bracket);
        clearAfterToken();
        prev = PrevTok::Other;
        regexOk = true;
        i++;
        continue;
      }
      if (c == '{') {
        const bool arrowBrace = pushArrowIfPending(true);
        const bool pushBlockFn = arrowBrace || closedFnHeader;
        const bool blockAsync = arrowBrace ? pendingArrowAsync : closedFnAsync;
        st.push_back(Brace);
        if (pushBlockFn) fnStack.push_back({(u32)st.size(), blockAsync, false});
        clearAfterToken();
        methodStart = true;
        prev = PrevTok::Other;
        regexOk = true;
        i++;
        continue;
      }
      if (c == ')' || c == ']' || c == '}') {
        popArrowExprs((u32)st.size());
        clearAfterToken();
        u8 want = c == ')' ? Paren : c == ']' ? Bracket : Brace;
        if (c == ')' && !st.empty() && st.back() == Paren) {
          st.pop_back();
          if (!parens.empty() && parens.back().depth == st.size()) {
            closedFnHeader = parens.back().fnHeader;
            closedFnAsync = parens.back().isAsync;
            closedParenAsync = parens.back().isAsync;
            parens.pop_back();
          }
          prev = PrevTok::CloseParen;
        } else if (c == '}' && !st.empty() && (st.back() == Brace || st.back() == TmplHole)) {
          st.pop_back();
          while (!fnStack.empty() && fnStack.back().depth > st.size()) fnStack.pop_back();
          while (!computedBrackets.empty() && computedBrackets.back().depth > st.size()) computedBrackets.pop_back();
          popArrowExprs((u32)st.size());
          methodStart = (!st.empty() && st.back() == Brace) || st.empty();
          prev = PrevTok::Other;
        } else {
          if (!st.empty() && st.back() == want) {
            st.pop_back();
            if (c == ']' && !computedBrackets.empty() && computedBrackets.back().depth == st.size()) {
              const bool wasAsync = computedBrackets.back().isAsync;
              computedBrackets.pop_back();
              methodStart = true;
              prevWasAsyncIdent = wasAsync;
              prev = PrevTok::CloseBracket;
            } else {
              prev = PrevTok::Other;
            }
          } else {
            prev = PrevTok::Other;
          }
        }
        regexOk = false;
        i++;
        continue;
      }
      u32 idEnd = 0;
      if (scanJsIdent(jsCode, i, idEnd)) {
        std::string_view w = jsCode.substr(i, idEnd - i);
        if (!fnStack.empty() && fnStack.back().arrowExpr && st.size() == fnStack.back().depth &&
            (w == "const" || w == "let" || w == "var" || w == "function" || w == "class" ||
             w == "return" || w == "if" || w == "for" || w == "while" || w == "switch" ||
             w == "try" || w == "throw" || w == "export" || w == "import")) {
          popArrowExprs((u32)st.size());
        }
        pushArrowIfPending(false);
        const bool wasDot = (prev == PrevTok::Dot);
        const bool wasAsync = (prev == PrevTok::Async);
        const bool keepMethodStart = methodStart || prev == PrevTok::MethodStart || wasAsync;
        closedFnHeader = false;
        closedFnAsync = false;
        closedParenAsync = false;
        if (!wasDot && w == "function") {
          inFnSig = true;
          inFnSigAsync = wasAsync;
          methodStart = false;
          prevWasAsyncIdent = false;
          prev = PrevTok::Function;
        } else if (!wasDot && w == "async") {
          inFnSig = false;
          methodStart = keepMethodStart;
          prevWasAsyncIdent = false;
          prev = PrevTok::Async;
        } else if (!wasDot && (w == "static" || w == "get" || w == "set")) {
          inFnSig = false;
          methodStart = keepMethodStart;
          prevWasAsyncIdent = false;
          prev = PrevTok::MethodStart;
        } else if (!wasDot && (w == "if" || w == "for" || w == "while" || w == "switch" || w == "with" ||
                               w == "catch" || w == "return" || w == "throw" || w == "typeof" || w == "await" ||
                               w == "void" || w == "delete" || w == "yield" || w == "new" || w == "else" ||
                               w == "do" || w == "case" || w == "of" || w == "in" || w == "instanceof")) {
          inFnSig = false;
          methodStart = false;
          prevWasAsyncIdent = false;
          prev = PrevTok::ControlKw;
        } else if (inFnSig) {
          // optional generator function name between `function` and `(`
          prevWasAsyncIdent = false;
          prev = PrevTok::Function;
        } else {
          methodStart = !wasDot && keepMethodStart;
          prevWasAsyncIdent = !wasDot && wasAsync;
          prev = PrevTok::Ident;
        }
        regexOk = isRegexKeyword(w);
        i = idEnd;
        continue;
      }
      if (c >= '0' && c <= '9') {
        pushArrowIfPending(false);
        clearAfterToken();
        prev = PrevTok::Other;
        while (i < n && (isIdentContChar(jsCode[i]) || jsCode[i] == '.')) i++;
        regexOk = false;
        continue;
      }
      if (c == '*' && (inFnSig || methodStart)) {
        pushArrowIfPending(false);
        regexOk = true;
        if (!inFnSig) prev = PrevTok::MethodStart;
        i++;
        continue;
      }
      if (c == ',' || c == ';') popArrowExprs((u32)st.size());
      pushArrowIfPending(false);
      clearAfterToken();
      if (c == '.') prev = PrevTok::Dot;
      else if (c == ',' || c == ';') { methodStart = true; prev = PrevTok::Other; }
      else prev = PrevTok::Other;
      if (isRegexPunct(c) || c == '/') regexOk = true;
      else if (c == '.') regexOk = false;
      i++;
    }
    if (copyFrom < n) appendJs(out, jsCode.substr(copyFrom));
    return out;
  }

  bool value(const AstNode* n) {
    switch (n->kind) {
      case AstKind::Text: {
        const std::string_view cooked = strs->get(n->str);
        w.op(Lop::TEXT);
        w.u(w.str(cooked));
        span(n->span);
        const TextP& tp = side<TextP>(n);
        std::vector<u32> pairs;
        if (!clamp && !tp.rawmap.empty()) pairs.assign(tp.rawmap.begin(), tp.rawmap.end());
        std::vector<u32> seps(tp.seps.begin(), tp.seps.end());
        // Spec 01 §6: sync rawmap & seps cooked offsets when invalid UTF-8 expands to 3-byte U+FFFD.
        std::string sanitized;
        appendUtf8Sanitized(sanitized, cooked);
        if (sanitized.size() != cooked.size()) {
          std::vector<u32> byteMap(cooked.size() + 1, 0);
          u32 outOff = 0;
          for (size_t bi = 0; bi < cooked.size();) {
            bool ok = false;
            const size_t k = utf8ValidSeqLen(cooked, bi, ok);
            for (size_t j = 0; j < k; j++) byteMap[bi + j] = outOff;
            outOff += ok ? (u32)k : 3u;
            bi += k;
          }
          byteMap[cooked.size()] = outOff;
          if (!clamp && !cooked.empty()) {
            size_t pi = 0;
            auto origRaw = [&](size_t c) -> u32 {
              if (pairs.empty()) return (u32)c;
              while (pi + 3 < pairs.size() && pairs[pi + 2] <= c) pi += 2;
              return pairs[pi + 1] + (u32)(c - pairs[pi]);
            };
            std::vector<u32> remapped;
            remapped.reserve(pairs.size() + 8);
            auto emitAnchor = [&](u32 c, u32 r) {
              if (!remapped.empty()) {
                const u32 lc = remapped[remapped.size() - 2];
                const u32 lr = remapped[remapped.size() - 1];
                if (r < lr) r = lr;
                if (c == lc) {
                  remapped[remapped.size() - 1] = r;
                  return;
                }
                if (lr + (c - lc) == r) return;
              }
              remapped.push_back(c);
              remapped.push_back(r);
            };
            u32 curOut = 0;
            size_t nextPair = 0;
            for (size_t bi = 0; bi < cooked.size();) {
              while (nextPair + 1 < pairs.size() && pairs[nextPair] < bi) nextPair += 2;
              bool ok = false;
              const size_t k = utf8ValidSeqLen(cooked, bi, ok);
              const u32 r0 = origRaw(bi);
              if (remapped.empty()) {
                emitAnchor(0, 0);
              } else {
                emitAnchor(curOut, r0);
              }
              while (nextPair + 1 < pairs.size() && pairs[nextPair] < bi + k) {
                if (ok && pairs[nextPair] > bi) {
                  emitAnchor(curOut + (u32)(pairs[nextPair] - bi), pairs[nextPair + 1]);
                }
                nextPair += 2;
              }
              curOut += ok ? (u32)k : 3u;
              bi += k;
            }
            const u32 spanLen = n->span.end - n->span.start;
            if (!remapped.empty()) {
              const u32 lc = remapped[remapped.size() - 2];
              const u32 lr = remapped[remapped.size() - 1];
              if (lr + (outOff - lc) != spanLen) emitAnchor(outOff, spanLen);
            }
            pairs.swap(remapped);
          }
          for (u32& x : seps) x = byteMap[std::min<size_t>(x, cooked.size())];
        }
        w.u((u32)pairs.size() / 2);
        for (u32 x : pairs) w.u(x);
        w.u((u32)seps.size());
        for (u32 x : seps) w.u(x);
        return false;
      }
      case AstKind::Comment:
        return strCall("comment", n, "text", n->str);
      case AstKind::Call: {
        const bool nests = n->sugar == SugarId::arg || n->sugar == SugarId::region || n->sugar == SugarId::quote ||
                           n->sugar == SugarId::list || n->sugar == SugarId::item || n->sugar == SugarId::terms ||
                           n->sugar == SugarId::note || n->sugar == SugarId::link || n->sugar == SugarId::strong ||
                           n->sugar == SugarId::em;
        if (nests) astNestDepth++;
        const bool res = call(n);
        if (nests) astNestDepth--;
        return res;
      }
      case AstKind::Splice:
        return splice(n);
      case AstKind::Error:
        callHead("error", &n->span, 2);
        key("code");
        w.constStr(strs->get(n->str));
        key("message");
        w.constStr(strs->get(side<ErrorP>(n).message));
        w.u(0);
        return false;
      case AstKind::Stmt:
        if (frag) return literal(n);
        if (safe) return unsafeError(n, "statements are not allowed");
        return stmt(n);
      case AstKind::Keyword: {
        if (frag) return literal(n);
        if (safe) return unsafeError(n, "control-flow scripts are not allowed");
        astNestDepth++;
        const bool res = keyword(n);
        astNestDepth--;
        return res;
      }
      case AstKind::Branch:
      case AstKind::Doc:
        emptyText();
        return false;
    }
    return false;
  }

  bool literal(const AstNode* n) {
    if (fdiags)
      fdiags->add(Sev::Info, "fragment-splice", n->span,
                  "a fragment runs no JavaScript: only #name, #a.b and m`…` interpolations are values");
    w.op(Lop::TEXT);
    w.u(w.str(src->slice(n->span)));
    span(n->span);
    w.u(0);
    w.u(0);
    return false;
  }

  std::string stmtHole(std::string_view inner, bool let, bool& aw, Span sp) {
    JsSimpleLet sl;
    std::string hole;
    u32 srcStart = let ? sp.start + 4 : sp.start + 2;
    if (let && hoistable(inner, sl)) {
      std::string expr = appendJsWithContent(inner.substr(sl.exprStart), srcStart + sl.exprStart, !clamp, sp, aw);
      hole = aw ? "async () => { " : "() => { ";
      appendJs(hole, inner.substr(sl.identStart, sl.identEnd - sl.identStart));
      hole += " = (\n";
      hole += expr;
      hole += "\n); }";
      return hole;
    }
    std::string body = appendJsWithContent(inner, srcStart, !clamp, sp, aw);
    hole = aw ? "async () => {\n" : "() => {\n";
    if (let) hole += "let";
    hole += body;
    if (let) hole += ";";
    hole += "\n}";
    return hole;
  }

  bool stmt(const AstNode* n) {
    const StmtP& st = side<StmtP>(n);
    std::string_view inner = strs->get(st.js);
    if (st.content) {
      const u32 h = newHole();
      size_t at = w.op(Lop::LET);
      w.u(h);
      std::string t = bound(n).empty() ? "(__v) => { let " : "(__v) => { ";
      appendJs(t, inner);
      t += " = __v; }";
      holes[h] = std::move(t);
      astNestDepth++;
      const bool res = blockBody(n);
      astNestDepth--;
      return done(at, res);
    }
    bool aw = jsMentions(inner, "await");
    const u32 h = newHole();
    size_t at = w.op(Lop::STMT);
    w.u(h);
    holes[h] = stmtHole(inner, st.let, aw, n->span);
    return done(at, aw);
  }

  std::string_view branchHeadText(const AstNode* br, bool* isCooked = nullptr) const {
    const BranchP& bp = side<BranchP>(br);
    if (bp.headText) {
      if (isCooked) *isCooked = true;
      return strs->get(bp.headText);
    }
    if (isCooked) *isCooked = false;
    return src->slice(bp.head);
  }

  bool keyword(const AstNode* n) {
    std::string_view kw = strs->get(n->str);
    if (!n->nkids) {
      emptyText();
      return false;
    }
    if (kw != "if") return ownTable(n->kids()[0], n, kw);
    size_t at = w.op(Lop::IF);
    w.u(n->nkids);
    bool a = false;
    for (const AstNode* br : n->kids()) {
      const Span head = side<BranchP>(br).head;
      if (isElse(head)) {
        w.u(0);
      } else {
        bool cooked = false;
        std::string_view c = branchHeadText(br, &cooked);
        bool aw = jsMentions(c, "await");
        const u32 h = newHole();
        std::string expr = appendJsWithContent(c, head.start, !clamp && !cooked, br->span, aw);
        std::string t = aw ? "async () => (\n" : "() => (\n";
        t += expr;
        t += "\n)";
        holes[h] = std::move(t);
        w.u(h + 1);
        a |= aw;
      }
      a |= declares(br) ? ownTable(br, n, "") : blockBody(br);
    }
    return done(at, a);
  }

  bool ownTable(const AstNode* br, const AstNode* form, std::string_view kw) {
    const u32 h = newHole();
    size_t at = w.op(kw.empty() ? Lop::SCOPE : Lop::LOOP);
    w.u(h);
    const u32 nh = kidHoles(br);
    w.u(nh);
    if (!kw.empty()) span(form->span);
    std::vector<std::string> outer = std::move(holes);
    holes.clear();
    bool a = blockBody(br);
    std::vector<std::string> inner = std::move(holes);
    holes = std::move(outer);
    const Span headSpan = side<BranchP>(br).head;
    bool cooked = false;
    std::string_view head = kw.empty() ? std::string_view{} : branchHeadText(br, &cooked);
    a |= jsMentions(head, "await");
    std::string headExpanded =
        kw.empty() ? std::string{} : appendJsWithContent(head, headSpan.start, !clamp && !cooked, form->span, a);
    std::vector<std::string> names;
    scopeNames(br, names);
    std::string t = a ? "async (__b) => {\n" : "(__b) => {\n";
    if (!kw.empty()) {
      t += "const __r = [];\n";
      t += kw;
      t += " (\n";
      t += headExpanded;
      t += "\n) {\n";
    }
    for (size_t i = 0; i < names.size(); i++) {
      t += "const __s" + std::to_string(i) + " = typeof " + names[i] + " === \"undefined\" ? undefined : " + names[i] + ";\n";
    }
    t += "{\n";
    if (!names.empty()) {
      t += "let ";
      for (size_t i = 0; i < names.size(); i++) {
        if (i) t += ", ";
        t += names[i] + " = __s" + std::to_string(i);
      }
      t += ";\n";
    }
    t += kw.empty() ? "return " : "__r.push(";
    t += a ? "await __b([\n" : "__b([\n";
    for (const std::string& x : inner) {
      t += x;
      t += ",\n";
    }
    t += kw.empty() ? "]);\n}\n}" : "]));\n}\n}\nreturn __r;\n}";
    holes[h] = std::move(t);
    (void)nh;
    return done(at, a);
  }

  bool splice(const AstNode* n) {
    if (frag) return fragSplice(n);
    const SpliceP& sp = side<SpliceP>(n);
    std::string_view expr = strs->get(sp.expr);
    // In math: pure literal `#(42)` / `#("x")` may become PCALL mathHole in safe mode (or trusted pure literals).
    if (inMath && safe) {
      if (expr.size() >= 2 && expr.front() == '(' && expr.back() == ')') {
        PureVal pv;
        PureParser pp{expr.substr(1, expr.size() - 2)};
        if (pp.parseSingle(pv) && pv.k != PureVal::Content && pv.k != PureVal::Array && pv.k != PureVal::Object) {
          size_t at = w.op(Lop::PCALL);
          w.u(w.str("mathHole"));
          w.body += (char)kPcallCall;
          span(n->span);
          w.u(1);
          bool unused = false;
          emitPureConst(pv, {}, UINT32_MAX, false, n->span, unused);
          w.u(0);
          return done(at, false);
        }
      }
      return unsafeError(n, "math expressions with JS are not allowed");
    }
    // Try Pure Data PCALL when outside math formulas.
    std::string_view head, argStr;
    bool isNamed = false, isCall = false;
    std::vector<PureVal> parsedArgs;
    if (!inMath && tryPureSplice(n, head, argStr, isNamed, isCall, parsedArgs)) {
      bool allPure = true;
      for (const PureVal& pv : parsedArgs) {
        if (!pureValCheckContent(pv, argStr)) { allPure = false; break; }
      }
      if (allPure) {
        size_t dot = head.find('.');
        std::string_view root = dot == std::string_view::npos ? head : head.substr(0, dot);
        size_t at = w.op(Lop::PCALL);
        w.u(w.str(head));
        u8 flags = (isCall ? kPcallCall : 0) | ((isCall && isNamed) ? kPcallNamed : 0);
        w.body += (char)flags;
        span(n->span);
        w.u((u32)parsedArgs.size());
        bool argsAwait = false;
        const u32 argOffset = sp.lastCall ? n->span.start + 1 + sp.lastCall + 1 : UINT32_MAX;
        for (const PureVal& pv : parsedArgs) {
          emitPureConst(pv, argStr, argOffset, !clamp, n->span, argsAwait);
        }
        bool kidsAwait = kids(n->kids());
        bool loads = isStdAsyncName(root);
        return done(at, loads || argsAwait || kidsAwait);
      }
    }
    if (safe) return unsafeError(n, expr);

    const u32 h = newHole();
    size_t at = w.op(Lop::HOLE);
    w.u(h);
    span(n->span);
    const bool kidsAwait = kids(n->kids());
    bool loads = false;
    for (const char* nm : kStdAsync) loads = loads || jsMentions(expr, nm);
    bool async = kidsAwait || loads || jsMentions(expr, "await");
    const u32 exprStart = n->span.start + 1;
    std::string t;
    auto args = [&](std::string& o) {
      std::string_view a = expr.substr(sp.lastCall + 1, expr.size() - 1 - (sp.lastCall + 1));
      o += sp.named ? "(({" : "(...[";
      o += appendJsWithContent(a, exprStart + sp.lastCall + 1, !clamp, n->span, async);
      o += sp.named ? "})" : "]";
    };
    std::string body;
    if (n->nkids == 0 && sp.named) {
      body += "() => (";
      body += appendJsWithContent(expr.substr(0, sp.lastCall), exprStart, !clamp, n->span, async);
      args(body);
      body += "))";
    } else if (n->nkids == 0 && inMath) {
      body += "() => (__rt.std.mathHole(";
      body += appendJsWithContent(expr, exprStart, !clamp, n->span, async);
      body += "))";
    } else if (n->nkids == 0) {
      body += "() => (";
      body += appendJsWithContent(expr, exprStart, !clamp, n->span, async);
      body += ")";
    } else {
      const char* k = kidsAwait ? "...(await __k())" : "...__k()";
      body += "(__k) => (";
      if (sp.lastCall > 0) {
        body += appendJsWithContent(expr.substr(0, sp.lastCall), exprStart, !clamp, n->span, async);
        args(body);
        body += ", ";
      } else {
        body += "(";
        body += appendJsWithContent(expr, exprStart, !clamp, n->span, async);
        body += ")(";
      }
      body += k;
      body += "))";
    }
    t = async ? "async " : "";
    t += body;
    holes[h] = std::move(t);
    return done(at, async);
  }

  bool fragSplice(const AstNode* n) {
    if (!fragHole(n)) return literal(n);
    std::string_view expr = strs->get(side<SpliceP>(n).expr);
    const u32 h = newHole();
    size_t at = w.op(Lop::HOLE);
    w.u(h);
    span(n->span);
    const bool a = kids(n->kids());
    u32 k;
    if (interpolation(expr, k)) {
      holes[h] = "{\"v\":" + std::to_string(k) + "}";
    } else {
      holes[h] = "{\"p\":\"" + std::string(expr) + "\"";
      if (n->nkids) holes[h] += ",\"k\":1";
      if (a) holes[h] += ",\"a\":1";
      holes[h] += "}";
    }
    return done(at, a);
  }

  // Emit inline Pure Data args (returns true & writes u(1)+Object) or falls back to argsHole.
  bool tryEmitPureArgs(Span argsSpan, bool& awaitsOut) {
    std::string_view a = src->slice(argsSpan);
    PureParser pp{a};
    PureVal obj;
    if (!pp.parseNamedArgs(obj) || !pureValCheckContent(obj, a)) return false;
    w.u(1);
    return emitPureConst(obj, a, argsSpan.start, !clamp, argsSpan, awaitsOut);
  }

  u32 argsHole(Span args, bool& awaits) {
    awaits = false;
    if (args.empty()) return 0;
    if (frag) {
      if (fdiags)
        fdiags->add(Sev::Info, "fragment-splice", args,
                    "a fragment runs no JavaScript: this argument list is dropped");
      return 0;
    }
    if (safe) {
      if (fdiags)
        fdiags->add(Sev::Error, "unsafe-script", args,
                    "JavaScript arguments are disabled in trust: 'safe' mode");
      return 0;
    }
    const u32 h = newHole();
    std::string_view a = src->slice(args);
    awaits = jsMentions(a, "await");
    std::string expanded = appendJsWithContent(a, args.start, !clamp, args, awaits);
    std::string t = awaits ? "async () => ({" : "() => ({";
    t += expanded;
    t += "})";
    holes[h] = std::move(t);
    return (h + 1) << 1 | (awaits ? 1 : 0);
  }

  bool call(const AstNode* n) {
    switch (n->sugar) {
      case SugarId::strong:
      case SugarId::em: {
        size_t at = callHead(sugarCtor(n->sugar), &n->span, 0);
        return done(at, kids(n->kids()));
      }
      case SugarId::code:
        return strCall(sugarCtor(n->sugar), n, "text", n->str);
      case SugarId::note: {
        size_t at = callHead(sugarCtor(n->sugar), &n->span, 0);
        return done(at, kids(n->kids()));
      }
      case SugarId::link: {
        size_t at = callHead(sugarCtor(n->sugar), &n->span, 1);
        key("url");
        w.constStr(strs->get(side<LinkP>(n).url));
        return done(at, kids(n->kids()));
      }
      case SugarId::arg:
        return body(n);
      case SugarId::para: {
        size_t at = callHead(sugarCtor(n->sugar), &n->span, 0);
        return done(at, kids(n->kids()));
      }
      case SugarId::math: {
        const bool display = side<MathP>(n).display;
        const StrRef label = side<MathP>(n).label;
        size_t at = callHead(sugarCtor(n->sugar), &n->span, (display ? 1 : 0) + (label ? 1 : 0));
        if (display) {
          key("display");
          w.constBool(true);
        }
        if (label) {
          key("label");
          w.constStr(strs->get(label));
        }
        w.u(n->nkids);
        bool a = false;
        for (const AstNode* k : n->kids()) {
          if (k->kind == AstKind::Text) {
            callHead("mathsrc", &k->span, 1);
            key("src");
            w.constStr(strs->get(k->str));
            w.u(0);
            continue;
          }
          const bool savedMath = inMath;
          inMath = true;
          a |= block(k);
          inMath = savedMath;
        }
        return done(at, a);
      }
      case SugarId::heading: {
        const HeadingP& h = side<HeadingP>(n);
        size_t at = callHead(sugarCtor(n->sugar), &n->span, 2);
        key("level");
        num(h.level);
        key("label");
        if (h.label) w.constStr(strs->get(h.label));
        else w.constNull();
        return done(at, kids(n->kids()));
      }
      case SugarId::ref: {
        std::string_view target = strs->get(n->str);
        const StrSlice tslice = side<RefP>(n).targets;
        // Spec 01 §3.4: use parsed RefP::targets slice directly so `@[a\,b]` is never re-split on ','.
        const bool multi = tslice.len > 1;
        if (!n->nkids && !multi) return strCall(sugarCtor(n->sugar), n, "target", n->str);
        size_t at = callHead(sugarCtor(n->sugar), &n->span, 1);
        key("target");
        w.constStr(target);
        w.u((multi ? tslice.len : 0u) + (n->nkids ? 1u : 0u));
        if (multi) {
          for (StrRef idRef : tslice) {
            callHead(sugarCtor(SugarId::ref), nullptr, 1);
            key("target");
            w.constStr(strs->get(idRef));
            w.u(0);
          }
        }
        bool a = false;
        if (n->nkids) {
          const size_t seq = callHead("seq", nullptr, 1);
          key("slot");
          w.constStr("extra");
          a = done(seq, kids(n->kids()));
        }
        return done(at, a);
      }
      case SugarId::list: {
        const ListP& l = side<ListP>(n);
        size_t at = callHead(sugarCtor(n->sugar), &n->span, 2);
        key("ordered");
        w.constBool(l.ordered);
        key("start");
        num(l.start);
        return done(at, kids(n->kids()));
      }
      case SugarId::terms: {
        size_t at = callHead(sugarCtor(n->sugar), &n->span, 0);
        return done(at, kids(n->kids()));
      }
      case SugarId::termpart: {
        size_t at = callHead("seq", &n->span, 1);
        key("slot");
        w.constStr("term");
        return done(at, kids(n->kids()));
      }
      case SugarId::item:
      case SugarId::quote: {
        size_t at = callHead(sugarCtor(n->sugar), &n->span, 0);
        return done(at, blockKids(n->kids()));
      }
      case SugarId::fence: {
        const FenceP& f = side<FenceP>(n);
        size_t at = w.op(Lop::FENCE);
        w.u(w.str(strs->get(f.lang)));
        bool argsAwait = false;
        if (f.args.empty()) {
          w.u(0);
        } else if (frag) {
          w.u(argsHole(f.args, argsAwait));
        } else if (!tryEmitPureArgs(f.args, argsAwait)) {
          w.u(argsHole(f.args, argsAwait));
        }
        w.u(f.label ? w.str(strs->get(f.label)) + 1 : 0);
        w.u(f.info ? w.str(strs->get(f.info)) + 1 : 0);
        w.u(w.str(strs->get(n->str)));
        const Span body = this->at({f.bodyOffset, f.bodyEnd});
        w.u(body.start);
        w.u(body.end);
        if (!f.lines.empty() && !clamp) {
          w.constArrayHead(f.lines.len);
          for (u32 o : f.lines) w.constUint(this->at({o, o}).start);
        } else {
          w.constNull();
        }
        span(n->span);
        return done(at, true);
      }
      case SugarId::region: {
        const RegionP& r = side<RegionP>(n);
        size_t at = w.op(Lop::REGION);
        w.u(w.str(strs->get(n->str)));
        bool a = false;
        if (r.args.empty()) {
          w.u(0);
        } else if (frag) {
          w.u(argsHole(r.args, a));
        } else if (!tryEmitPureArgs(r.args, a)) {
          w.u(argsHole(r.args, a));
        }
        w.u(r.label ? w.str(strs->get(r.label)) + 1 : 0);
        span(n->span);
        std::span<AstNode* const> ks = n->kids();
        w.u((u32)ks.size());
        for (const AstNode* k : ks) a |= block(k);
        (void)a;
        return done(at, true);
      }
      case SugarId::rule:
        callHead(sugarCtor(n->sugar), &n->span, 0);
        w.u(0);
        return false;
      case SugarId::linebreak:
        callHead(sugarCtor(n->sugar), &n->span, 0);
        w.u(0);
        return false;
    }
    return false;
  }

  void finalizeContents() {
    for (CompiledContent& cc : compiledContents) {
      cc.row.pc = (u32)w.body.size();
      w.contents.push_back(cc.row);
      w.body += cc.body;
    }
  }
};

}  // namespace

Lowered codegen(const AstNode* doc, const SourceText& src, const Interner& strs,
                CodegenOptions opts, DiagSink* diags) {
  Lowered L;
  LowerWriter w;
  std::unordered_set<std::string> docDecls;
  collectDocDecls(doc, src, strs, docDecls);
  Gen g{&src, &strs, w, {}, false, false, false, opts.safe, 0, nullptr, diags, &docDecls, {}, {}, 0};

  std::vector<std::string> hoisted;
  g.scopeNames(doc, hoisted);

  struct Verbatim {
    u32 block;
    std::string text;
  };
  std::vector<Verbatim> verbatims;

  for (const AstNode* n : doc->kids()) {
    LBlockRow b;
    b.s = n->span.start;
    b.e = n->span.end;
    b.pc = (u32)w.body.size();
    b.holeLo = (u32)g.holes.size();
    if (!opts.safe && n->kind == AstKind::Stmt && side<StmtP>(n).exp) {
      std::string_view inner = strs.get(side<StmtP>(n).js);
      bool aw = false;
      std::string expJs = g.appendJsWithContent(inner, n->span.start + 7, true, n->span, aw);
      size_t k = 0;
      while (k < expJs.size()) {
        if (expJs[k] == ' ' || expJs[k] == '\t' || expJs[k] == '\n' || expJs[k] == '\r') k++;
        else if (k + 1 < expJs.size() && expJs[k] == '/' && expJs[k + 1] == '/') {
          k += 2;
          while (k < expJs.size() && expJs[k] != '\n') k++;
        } else if (k + 1 < expJs.size() && expJs[k] == '/' && expJs[k + 1] == '*') {
          k += 2;
          while (k + 1 < expJs.size() && !(expJs[k] == '*' && expJs[k + 1] == '/')) k++;
          k = (k + 1 < expJs.size()) ? k + 2 : expJs.size();
        } else break;
      }
      if (expJs.compare(k, 8, "template") == 0 &&
          (k + 8 >= expJs.size() || !jslex_detail::isIdentContChar(expJs[k + 8]))) {
        expJs.replace(k, 8, "__rt.defineTemplate");
      } else if (expJs.compare(k, 7, "package") == 0 &&
                 (k + 7 >= expJs.size() || !jslex_detail::isIdentContChar(expJs[k + 7]))) {
        expJs.replace(k, 7, "__rt.definePackage");
      }
      aw = aw || jsMentions(expJs, "await");
      const u32 h = g.newHole();
      g.holes[h] = (aw ? "async () => { __rt.export(\n" : "() => { __rt.export(\n") + expJs + "\n); }";
      b.kind = LBlock::Stmt;
      b.flags = kBlockUser | kBlockFramed | (aw ? kBlockAsync : 0);
      size_t at = w.op(Lop::STMT);
      if (aw) w.markAsync(at);
      w.u(h);
    } else if (!opts.safe && n->kind == AstKind::Stmt && !side<StmtP>(n).content) {
      std::string_view inner = strs.get(side<StmtP>(n).js);
      bool aw = jsMentions(inner, "await");
      std::string verb;
      JsSimpleLet sl;
      bool isHole = true;
      if (side<StmtP>(n).let) {
        if (!hoistable(inner, sl)) {
          isHole = false;
          bool unused = false;
          verb = "let" + g.appendJsWithContent(inner, n->span.start + 4, true, n->span, unused) + ";";
        }
      } else if (jsDeclares(inner)) {
        isHole = false;
        bool unused = false;
        verb = g.appendJsWithContent(inner, n->span.start + 2, true, n->span, unused);
      }
      if (isHole) {
        const u32 h = g.newHole();
        g.holes[h] = g.stmtHole(inner, side<StmtP>(n).let, aw, n->span);
        b.kind = LBlock::Stmt;
        b.flags = kBlockUser | kBlockFramed | (aw ? kBlockAsync : 0);
        size_t at = w.op(Lop::STMT);
        if (aw) w.markAsync(at);
        w.u(h);
      } else {
        b.kind = LBlock::Verbatim;
        b.flags = kBlockUser;
        w.op(Lop::VERBATIM);
        w.u((u32)verbatims.size());
        verbatims.push_back({(u32)w.blocks.size(), std::move(verb)});
      }
    } else {
      b.kind = LBlock::Content;
      b.flags = (g.holeCount(n) || g.hasFrame(n)) ? kBlockUser | kBlockFramed : 0;
      if (g.value(n)) b.flags |= kBlockAsync;
    }
    b.holeHi = (u32)g.holes.size();
    w.blocks.push_back(b);
  }
  w.holes = (u32)g.holes.size();
  g.finalizeContents();

  if (opts.safe) {
    assert(g.holes.empty() && verbatims.empty());
  }

  const bool module = !opts.safe && (!g.holes.empty() || !verbatims.empty());
  if (module) {
    std::string& js = L.js;
    std::vector<size_t> marks;
    std::vector<bool> used(std::size(kStdNames), false);
    auto mark = [&](std::string_view code) {
      jsIdentsDeep(code, [&](std::string_view id) {
        for (size_t i = 0; i < std::size(kStdNames); i++)
          if (id == kStdNames[i]) used[i] = true;
        return true;
      });
    };
    for (const std::string& h : g.holes) mark(h);
    for (const Verbatim& v : verbatims) mark(v.text);
    for (const std::string& h : g.subHoleCodeForUsedScan) mark(h);
    js += "\"use strict\";\n";
    std::string names;
    for (size_t i = 0; i < std::size(kStdNames); i++) {
      if (!used[i]) continue;
      if (!names.empty()) names += ", ";
      names += kStdNames[i];
    }
    if (!names.empty()) js += "const {" + names + "} = __rt.std;\n";
    js += "return (async () => {\n";
    if (!hoisted.empty()) {
      js += "let ";
      for (size_t i = 0; i < hoisted.size(); i++) {
        if (i) js += ", ";
        js += hoisted[i];
      }
      js += ";\n";
    }
    js += "const __h = [\n";
    for (const std::string& h : g.holes) {
      marks.push_back(js.size());
      js += h;
      marks.push_back(js.size());
      js += ",\n";
    }
    js += "];\n";
    for (size_t k = 0; k < verbatims.size(); k++) {
      appendf(js, "await __rt.run(__h, %zu);\n", k);
      marks.push_back(js.size());
      js += verbatims[k].text;
      marks.push_back(js.size());
      js += "\n";
    }
    appendf(js, "await __rt.run(__h, %zu);\n", verbatims.size());
    js += "})();\n//# sourceURL=tsm:doc\n";
    std::vector<u32> u16(marks.size());
    u32 units = 0;
    size_t bi = 0;
    for (size_t m = 0; m < marks.size(); m++) {
      for (; bi < marks[m]; bi++) {
        const u8 c = (u8)js[bi];
        if ((c & 0xC0) != 0x80) units++;
        if (c >= 0xF0) units++;
      }
      u16[m] = units;
    }
    for (u32 i = 0; i < g.holes.size(); i++)
      w.pieces.push_back({LPiece::Hole, i, u16[2 * i], u16[2 * i + 1]});
    for (size_t k = 0; k < verbatims.size(); k++) {
      const size_t m = 2 * (g.holes.size() + k);
      w.pieces.push_back({LPiece::Verbatim, verbatims[k].block, u16[m], u16[m + 1]});
    }
  }
  L.program = w.finish(module ? fnv1a64(L.js) : 0, module, doc->span.end);
  return L;
}

// ---- fragments (plan P2-13) ---------------------------------------------------

Lowered codegenFragments(const std::vector<FragmentText>& texts, const Span* clamp) {
  Lowered L;
  LowerWriter w;
  Arena arena;
  Interner strs(arena);
  std::vector<std::string> holes;
  std::string diags;
  u32 docEnd = clamp ? clamp->end : 0;
  for (const FragmentText& ft : texts) {
    SourceText src;
    src.init(ft.text);
    DiagSink d;
    const Skeleton sk = linepass(src, arena, d);
    const AstNode* doc = parseDoc(src, sk, arena, strs, d);
    Gen g{&src, &strs, w, std::move(holes)};
    g.frag = true;
    g.base = ft.base;
    g.clamp = clamp;
    g.fdiags = &d;
    std::vector<AstNode*> kids(doc->kids().begin(), doc->kids().end());
    size_t paras = 0, other = 0;
    for (const AstNode* k : kids) {
      if (k->isCall(SugarId::para)) paras++;
      else if (k->kind != AstKind::Stmt) other++;
    }
    if (paras == 1 && other == 0) {
      std::vector<AstNode*> inl;
      for (AstNode* k : kids) {
        if (k->kind == AstKind::Stmt) inl.push_back(k);
        else inl.insert(inl.end(), k->kids().begin(), k->kids().end());
      }
      kids = std::move(inl);
    }
    LBlockRow b;
    const Span sp = g.at({0, src.size()});
    b.s = sp.start;
    b.e = sp.end;
    b.pc = (u32)w.body.size();
    b.holeLo = (u32)g.holes.size();
    b.kind = LBlock::Content;
    u32 hc = 0;
    for (const AstNode* k : kids) hc += g.holeCount(k);
    b.flags = hc ? kBlockUser | kBlockFramed : 0;
    if (g.blockList(kids)) b.flags |= kBlockAsync;
    b.holeHi = (u32)g.holes.size();
    w.blocks.push_back(b);
    holes = std::move(g.holes);
    for (const Diag& x : d.items) {
      const Span ds = g.at(x.span);
      if (!diags.empty()) diags += ",";
      appendf(diags, "{\"sev\":%d,\"code\":", x.sev == Sev::Error ? 2 : x.sev == Sev::Warning ? 1 : 0);
      jsonString(diags, x.code);
      diags += ",\"msg\":";
      jsonString(diags, x.msg);
      appendf(diags, ",\"s\":%u,\"e\":%u}", ds.start, ds.end);
    }
    if (!clamp) docEnd = std::max(docEnd, ft.base + src.size());
  }
  w.holes = (u32)holes.size();
  L.program = w.finish(0, false, docEnd);
  L.js = "{\"holes\":[";
  for (size_t i = 0; i < holes.size(); i++) {
    if (i) L.js += ",";
    L.js += holes[i];
  }
  L.js += "],\"diags\":[" + diags + "]}";
  return L;
}

namespace {
bool getU32(std::string_view b, size_t& p, u32& v) {
  if (p + 4 > b.size()) return false;
  v = (u32)(u8)b[p] | (u32)(u8)b[p + 1] << 8 | (u32)(u8)b[p + 2] << 16 | (u32)(u8)b[p + 3] << 24;
  p += 4;
  return true;
}
void putU32(std::string& out, u32 v) {
  for (int i = 0; i < 4; i++) out += (char)((v >> (8 * i)) & 0xff);
}
}  // namespace

bool decodeFragmentRequest(std::string_view b, FragmentRequest& r) {
  r = FragmentRequest{};
  size_t p = 0;
  u32 n, s, e;
  if (!getU32(b, p, n) || p >= b.size()) return false;
  r.clamped = b[p++] != 0;
  if (!getU32(b, p, s) || !getU32(b, p, e) || s > e) return false;
  r.clamp = {s, e};
  if (n > (b.size() - p) / 8) return false;
  for (u32 i = 0; i < n; i++) {
    FragmentText t;
    u32 len;
    if (!getU32(b, p, t.base) || !getU32(b, p, len) || len > b.size() - p) return false;
    if ((u64)t.base + len > 0xffffffffu) return false;
    t.text.assign(b.substr(p, len));
    p += len;
    r.texts.push_back(std::move(t));
  }
  return p == b.size();
}

std::string runFragmentRequest(std::string_view request) {
  FragmentRequest r;
  Lowered L;
  if (decodeFragmentRequest(request, r)) L = codegenFragments(r.texts, r.clamped ? &r.clamp : nullptr);
  else L.js = "{\"error\":\"bad fragment request\"}";
  std::string out;
  putU32(out, (u32)L.program.size());
  out += L.program;
  putU32(out, (u32)L.js.size());
  out += L.js;
  return out;
}

}  // namespace tsr
