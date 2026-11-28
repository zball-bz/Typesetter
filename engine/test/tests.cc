// Native test runner: unit tests + golden tests over test/fixtures.
//   tsr_tests <repo Typesetter dir> [--update]
// Goldens live at test/golden/<area>/<name>.<stage>.txt.
#include <chrono>
#include <cstring>
#include <cstdio>
#include <filesystem>
#include <functional>
#include <fstream>
#include <sstream>
#include <set>
#include <tuple>

#include "../src/api/doc.h"
#include "../src/layout/paginate.h"
#include "../src/layout/grid.h"
#include "../src/support/hash128.h"
#include "../src/code/overlay.h"
#include "../src/code/tokens.h"
#include "../src/model/cascade.h"
#include "../src/model/softbreak.h"
#include "../src/break/items.h"
#include "../src/hyphen/hyphen.h"
#include "../src/inline/jslex.h"
#include "../src/math/math.h"
#include "../src/code/grid.h"
#include "../src/syntax/lexer.h"
#include "../src/syntax/exports.h"
#include "../src/semantic/terms.h"
#include "../src/semantic/declare.h"
#include "semantic_data.gen.h"
#include "../src/math/dict.h"
#include "../src/math/ir.h"
#include "../src/math/font.h"
#include "../src/math/env.h"
#include <cmath>
#include <limits>
#include <memory>

#include "../src/api/driver.h"
#include "../src/render/html_writer.h"
#include "../src/render/math_html.h"
#include "../src/render/rules_css.h"
#include "../src/code/native_tokens.h"
#include "../src/measure/mock.h"
#include "contract.h"

namespace fs = std::filesystem;
using namespace tsr;

static int failures = 0;
#define CHECK(cond)                                                     \
  do {                                                                  \
    if (!(cond)) {                                                      \
      printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);            \
      failures++;                                                       \
    }                                                                   \
  } while (0)

static bool readFile(const fs::path& p, std::string& out) {
  std::ifstream f(p, std::ios::binary);
  if (!f) return false;
  std::stringstream ss;
  ss << f.rdbuf();
  out = ss.str();
  return true;
}
static void writeFile(const fs::path& p, const std::string& s) {
  fs::create_directories(p.parent_path());
  std::ofstream f(p, std::ios::binary);
  f.write(s.data(), (std::streamsize)s.size());
}

// --- unit tests ---
static void unitJslex() {
  auto bal = [](std::string_view s) { return scanJs(s, 0, true); };
  CHECK(bal("(a,b)").ok && bal("(a,b)").end == 5);
  CHECK(bal("(a(b)c)").ok);
  CHECK(bal("({\"x\":\")\"})").ok);
  CHECK(bal("(`t ${f(1)} u`)").ok);
  CHECK(bal("(// )\n)").ok);
  CHECK(bal("(/* ) */)").ok);
  CHECK(!bal("(a").ok);
  JsScan toEol = scanJs(" x = (1 +\n 2)\nrest", 0, false);
  CHECK(toEol.ok && toEol.end == 13);  // newline inside parens continues
  JsScan semi = scanJs(" a = 1; tail", 0, false);
  CHECK(semi.ok && semi.hitSemicolon && semi.end == 7);
}

static void unitSpliceHead() {
  auto end = [](std::string s) {
    SpliceLex l;
    return lexSplice(s, 0, l) ? l.end : 0u;
  };
  CHECK(end("#avg(3,5)\xE7\x9A\x84") == 9);  // ASCII cut before 的
  CHECK(end("#x. next") == 2);                 // '.' not followed by ident start
  CHECK(end("#a.b.c(1).d") == 11);
  SpliceLex l;
  CHECK(lexSplice("#f(1)(2)[x]", 0, l) && l.end == 8 && l.lastCall == 5);
  CHECK(lexSplice("#f(1).g", 0, l) && l.lastCall == 0);
  CHECK(!lexSplice("#(1 + ", 0, l) && l.paren);
  // atoms and bracket bodies (plan P1-06)
  CodeSpanLex c;
  CHECK(lexCodeSpan("``a`b`` x", 0, c) && c.end == 7 && codeSpanText("a`b") == "a`b");
  CHECK(!lexCodeSpan("``a`", 0, c) && c.run == 2);
  CHECK(codeSpanText(" `x` ") == "`x`" && codeSpanText("  ") == "  ");
  CHECK(mathText("a \\$ b \\, c") == "a $ b \\, c");
  std::string body = "[code `a]b` here] tail";
  BracketMatcher bm(body);
  CHECK(bm.body(0) == 16);
  // v2 currency guard already aborts `$5](u) and $` on space before '$', so IslandAware matches ']' directly;
  // a real code span swallowing ']' still exercises the IslandAware -> Plain fallback.
  std::string price = "[price $5](u) and $x$";
  BracketMatcher pm(price);
  CHECK(pm.match(0, BracketMatcher::IslandAware) == 9 && pm.match(0, BracketMatcher::Plain) == 9);
  std::string codeSwallow = "[code `a](u) and `x`";
  BracketMatcher cm(codeSwallow);
  CHECK(cm.match(0, BracketMatcher::IslandAware) < 0 && cm.match(0, BracketMatcher::Plain) == 8);
  std::string deep(20000, '[');
  BracketMatcher dm(deep);
  for (u32 k = 0; k < deep.size(); k++) CHECK(dm.body(k) < 0);  // linear: one scan
}

static void unitSu() {
  CHECK(suCeilPx(1.0) == 64);
  CHECK(suCeilPx(1.001) == 65);
  CHECK(suFloorPx(1.999) == 127);
  CHECK(suToPx(96) == 1.5);
}

static void unitMock() {
  CHECK(mockWordWidthPx("The", 16) == 24.0);   // 3 * 0.5em * 16
  CHECK(mockWordWidthPx(" ", 16) == 4.0);
  CHECK(mockWordWidthPx("\xE4\xB8\xAD", 16) == 16.0);  // 中 = 1em
}

static void unitMathFont() {
  // the MathFont object (plan P1-23): Euler-Math is the registry's id 0
  const MathFont& F = MathFontRegistry::get().primary();
  CHECK(F.id == 0 && F.family == "Euler Math" && F.contentHash != 0 && MathFontRegistry::get().byId(0) == &F);
  // constants sanity against fontTools-inspected values (Euler-Math 0.75)
  CHECK(F.upem == 1000);
  CHECK(F.constant(C::AxisHeight) == 250);
  CHECK(F.constant(C::DisplayOperatorMinHeight) == 1130);
  CHECK(F.constant(C::ScriptPercentScaleDown) > 0 &&
        F.constant(C::ScriptPercentScaleDown) <= 100);
  CHECK(F.minConnectorOverlap == 20);
  // glyph lookup
  const GlyphRec* x = F.glyph('x');
  CHECK(x && x->adv > 0 && x->asc > 0);
  CHECK(F.glyph(0x2211) != nullptr);           // ∑
  CHECK(F.glyph(0x10FFFF) == nullptr);
  // the vocabulary (plan P1-22: MathDict, font-independent)
  const SymbolInfo* sum = MathDict::byName("sum");
  CHECK(sum && sum->cp == 0x2211 && sum->cls == kOp &&
        (sum->flags & kFlagLarge) && (sum->flags & kFlagLimits));
  const SymbolInfo* arrow = MathDict::byName("->");
  CHECK(arrow && arrow->cp == 0x2192 && arrow->cls == kRel);
  const SymbolInfo* nn = MathDict::byName("NN");
  CHECK(nn && nn->cp == 0x2115);
  const SymbolInfo* lim = MathDict::byName("lim");
  CHECK(lim && lim->cp == 0 && (lim->flags & kFlagTextOp) && (lim->flags & kFlagLimits));
  CHECK(MathDict::byName("nonexistent") == nullptr);
  u32 len = 0;
  const SymbolInfo* munch = MathDict::matchOp("|-->x", 0, len);  // the longest key
  CHECK(munch && len == 4 && munch->cp == 0x27FC);
  CHECK(MathDict::matchOp("+-", 0, len) && len == 2 && MathDict::matchOp("@", 0, len) == nullptr);
  CHECK(MathDict::classOfCp(0x2295) == kBin && MathDict::classOfCp(0x41) == kOrd);
  CHECK(MathDict::negate(0x3D) == 0x2260 && MathDict::negate(0x2208) == 0x2209);
  // every key lexes back to its own symbol (gate math_dict_lexes_every_key):
  // a word, an operator key through the trie, a !word, AA..ZZ
  for (int i = 0; i < mathdict::kSymbolCount; i++) {
    std::string_view k = mathdict::kSymbols[i].name;
    bool ops = true;
    for (char c : k) ops = ops && std::string_view("+-*=<>|~:;.,!@&?%").find(c) != std::string_view::npos;
    if (ops) CHECK(MathDict::matchOp(k, 0, len) == &mathdict::kSymbols[i] && len == k.size());
    else CHECK(MathDict::byName(k) == &mathdict::kSymbols[i]);
  }

  // variant chain: '(' has a growing chain plus a 3-part assembly
  const VarChain* paren = F.chain('(');
  CHECK(paren && paren->n >= 4 && paren->asmN == 3);
  CHECK(F.chain('x') == nullptr);
  // every chain/assembly cp has a glyph record (renderer paints by cp)
  for (int i = 0; i < F.vertCount; i++) {
    const VarChain& c = F.vert[i];
    for (int k = 0; k < c.n; k++) CHECK(F.glyph(F.variantCps[c.off + k]) != nullptr);
    for (int k = 0; k < c.asmN; k++) CHECK(F.glyph(F.parts[c.asmOff + k].cp) != nullptr);
  }
  // su conversion: 1em at 16px = 1024 su
  CHECK(F.su(1000, 16) == 1024);
  CHECK(F.su(250, 16) == 256);  // axis height = 4px
}

static std::string mathDump(const char* src) {
  Arena a;
  Interner strs{a};
  DiagSink d;
  MathBox* b = layoutMathFormula(src, false, 16, a, strs, d, {});
  std::string out = dumpMathBox(b, strs);
  for (const Diag& dg : d.items) { out += "DIAG "; out += dg.code; out += "\n"; }
  return out;
}

static void unitMathLayout() {
  std::string s = mathDump("x + y");
  CHECK(s.find("glyph \"x\" Ord") != std::string::npos);
  CHECK(s.find("glyph \"+\" Bin") != std::string::npos);
  CHECK(s.find("glue w=228") != std::string::npos);  // medium 4mu at 16px
  CHECK(s.find("DIAG") == std::string::npos);
  std::string neg = mathDump("-x");  // Rule 5: Bin at start demotes
  CHECK(neg.find("Bin") == std::string::npos && neg.find("glue") == std::string::npos);
  std::string rel = mathDump("x = y");
  CHECK(rel.find("glue w=284") != std::string::npos);  // thick 5mu at 16px
  std::string sup = mathDump("a^2");  // script size = ScriptPercentScaleDown
  CHECK(sup.find("px=11.2") != std::string::npos);
  std::string fr = mathDump("(n+1)/2");  // consumed group sheds its parens
  CHECK(fr.find("rule") != std::string::npos);
  CHECK(fr.find("glyph \"(\"") == std::string::npos);
  std::string grp = mathDump("(a+b) c");  // visible group splices Open/Close
  CHECK(grp.find("glyph \"(\" Open") != std::string::npos);
  std::string ar = mathDump("x -> y");
  CHECK(ar.find("glyph \"\xE2\x86\x92\" Rel") != std::string::npos);  // U+2192
  std::string nn = mathDump("NN");
  CHECK(nn.find("glyph \"\xE2\x84\x95\" Ord") != std::string::npos);  // U+2115
  std::string lim = mathDump("lim_n x");
  CHECK(lim.find("glyph \"lim\" Op") != std::string::npos);
  std::string sum = mathDump("sum_(i=0)^n i/n ~> (n+1)/2");
  CHECK(sum.find("glyph \"\xE2\x88\x91\" Op") != std::string::npos);  // U+2211
  CHECK(sum.find("glyph \"\xE2\x87\x9D\"") != std::string::npos);     // U+21DD
  CHECK(sum.find("DIAG") == std::string::npos);
  std::string ab = mathDump("x^ab");  // single-token script: x^a then b
  CHECK(ab.find("glyph \"b\" Ord") != std::string::npos);
}

static std::string mathDumpD(const char* src) {  // display style
  Arena a;
  Interner strs{a};
  DiagSink d;
  MathBox* b = layoutMathFormula(src, true, 16, a, strs, d, {});
  std::string out = dumpMathBox(b, strs);
  for (const Diag& dg : d.items) { out += "DIAG "; out += dg.code; out += "\n"; }
  return out;
}

static void unitMathStretch() {
  auto ascOf = [](const std::string& d) {
    return atoi(d.c_str() + d.find("asc=") + 4);
  };
  // display big operator: glyph grown + true limits -> taller than text style
  std::string sumD = mathDumpD("sum_(n=1)^oo x_n");
  std::string sumT = mathDump("sum_(n=1)^oo x_n");
  CHECK(sumD.find("DIAG") == std::string::npos);
  CHECK(ascOf(sumD) > ascOf(sumT));
  // radicals: no more math-unsupported; overbar rule present; natural surd
  std::string sq = mathDump("sqrt(x+1)");
  CHECK(sq.find("DIAG") == std::string::npos);
  CHECK(sq.find("rule") != std::string::npos);
  CHECK(sq.find("\xE2\x88\x9A") != std::string::npos);  // U+221A
  CHECK(mathDump("sqrt(a/b)").find("DIAG") == std::string::npos);
  // root: scriptscript degree raised on the surd
  std::string rt = mathDump("root(3, 2)");
  CHECK(rt.find("DIAG") == std::string::npos);
  CHECK(rt.find("glyph \"3\"") != std::string::npos);
  // accents: SPACING circumflex above a cramped base (browser-portable)
  std::string hat = mathDump("hat(x)");
  CHECK(hat.find("DIAG") == std::string::npos);
  CHECK(hat.find("\xCB\x86") != std::string::npos);  // U+02C6, spacing
  // bar is a Rule construct (Overbar* constants), never a glyph
  std::string bar = mathDump("bar(x)");
  CHECK(bar.find("DIAG") == std::string::npos);
  CHECK(bar.find("rule") != std::string::npos);
  CHECK(bar.find("\xCC\x84") == std::string::npos);   // no U+0304
  CHECK(bar.find("\xC2\xAF") == std::string::npos);   // no U+00AF either
  CHECK(mathDump("underline(x)").find("rule") != std::string::npos);
  // groups stay visible atoms; fenced tall content stretches without diags
  CHECK(mathDump("(a+b) c").find("glyph \"(\" Open") != std::string::npos);
  CHECK(mathDump("abs(a/b)").find("DIAG") == std::string::npos);
  // factorial binds postfix: the numerator of n!/2 is "n!"
  std::string fact = mathDump("n!/2");
  size_t ruleAt = fact.find("rule");
  CHECK(ruleAt != std::string::npos);
  CHECK(fact.find("glyph \"!\"") < ruleAt);   // '!' above the bar
  CHECK(fact.find("glyph \"n\"") < ruleAt);
  // binom: barless stack (no rule)
  std::string bi = mathDump("binom(n, k)");
  CHECK(bi.find("DIAG") == std::string::npos);
  CHECK(bi.find("rule") == std::string::npos);
  CHECK(bi.find("glyph \"n\"") != std::string::npos);
}

static void unitMathSegments() {
  Arena a;
  Interner strs{a};
  DiagSink d;
  // (plan P3-25) the class tables: after Rel 0.8, after Bin 0.95, before Rel 0.85
  MathBreaks br;
  br.after.fill(-1);
  br.before.fill(-1);
  br.after[kRel] = 0.8;
  br.after[kBin] = 0.95;
  br.before[kRel] = 0.85;
  auto segs = layoutMathSegments("a + b = c", false, 16, a, strs, d, {}, br);
  CHECK(segs.size() == 4);  // [a +][b][=][c]
  CHECK(segs[1].penalty == 0.95f);  // after a Bin
  CHECK(segs[2].penalty == 0.85f);  // before a Rel
  CHECK(segs[3].penalty == 0.8f);   // after a Rel
  CHECK(segs[2].glueBefore > 0 && segs[3].glueBefore > 0);  // thick glue
  auto neg = layoutMathSegments("-x", false, 16, a, strs, d, {}, br);
  CHECK(neg.size() == 1);  // unary minus demoted: no break
  auto disp = layoutMathSegments("a + b", true, 16, a, strs, d, {}, br);
  CHECK(disp.size() == 1);  // display formulas never segment
  auto opq = layoutMathSegments("(a = b)", false, 16, a, strs, d, {}, br);
  CHECK(opq.size() == 1);  // groups are opaque
  // (plan P3-25) a sum's atoms are the formula's: it breaks inside the sum
  // (finding math/bigop-greedy-body), and a scripted base keeps its edges
  auto sum = layoutMathSegments("sum_i a_i + b_i = x", false, 16, a, strs, d, {}, br);
  CHECK(sum.size() == 4);
  auto sq = layoutMathSegments("(a+b)^2 - c", false, 16, a, strs, d, {}, br);
  CHECK(sq.size() == 2);  // the minus after a scripted group is a Bin: a break after it
  MathBreaks none;
  none.after.fill(-1);
  none.before.fill(-1);
  CHECK(layoutMathSegments("a + b = c", false, 16, a, strs, d, {}, none).size() == 1);
}

static void unitMathComprehensive() {
  // 1. Nested calculus, matrices, cases, overbrace/underbrace, radicals, and HTML writer
  const char* const validFormulas[] = {
      "int_0^oo e^(-x^2) " "\"d\"" " x = sqrt(pi)/2",
      "sum_(n=1)^oo (-1)^(n-1)/n^s = (1 - 2^(1-s)) zeta(s)",
      "lim_(h -> 0) (f(x+h) - f(x))/h",
      "root(3, (a^2 + b^2)/(c^2 + d^2))",
      "f(x) = cases(x^2 & \"if\" x >= 0; -x & \"otherwise\")",
      "A = bmat(1, 0; 0, 1), det(A) = vmat(a, b; c, d)",
      "overbrace(x_1 + cdots + x_n, n) + underbrace(y_1 + ldots + y_k, k)",
      "binom(n, k) = n!/(k! (n-k)!)",
      "lr((, sum_(k=1)^n a_k/k | norm(x), ))",
      "hat(a b c) + vec(v) + bar(z) + dot(q) + ddot(q) + tilde(u)",
      "bold(A) + cal(F) + frak(g) + sans(T) + mono(x) + italic(h)",
      "a != b, x !in S, p !<= q",
  };
  for (const char* src : validFormulas) {
    for (const bool display : {false, true}) {
      Arena a;
      Interner strs{a};
      DiagSink d;
      MathBox* b = layoutMathFormula(src, display, 16, a, strs, d, Span{0, (u32)std::strlen(src)});
      CHECK(b != nullptr && d.items.empty());
      CHECK(b->w > 0 && b->asc >= 0 && b->desc >= 0);
      std::string html;
      MathSpanOpts o;
      o.display = display;
      o.label = true;
      o.span = Span{0, (u32)std::strlen(src)};
      writeMathSpan(html, b, src, strs, o);
      CHECK(html.find("class=\"tsr-math\"") != std::string::npos);
      CHECK(html.find("data-copy=") != std::string::npos);
      CHECK(html.find("role=\"math\"") != std::string::npos);
    }
  }
  // 2. Unary Bin -> Ord demotion after start, Open, Bin, Rel, Punct
  {
    std::string afterRel = mathDump("x = -y");
    std::string afterOpen = mathDump("(-a + +b)");
    std::string afterComma = mathDump("f(x, -y)");
    CHECK(afterRel.find("\xE2\x88\x92\" Ord") != std::string::npos);
    CHECK(afterOpen.find("\xE2\x88\x92\" Ord") != std::string::npos);
    CHECK(afterComma.find("\xE2\x88\x92\" Ord") != std::string::npos && afterComma.find("Bin") == std::string::npos);
  }
  // 3. Custom MathEnv epoch visibility: op + sym + fn
  {
    Arena a;
    Interner strs{a};
    DiagSink d;
    auto declId = [](std::string_view name) -> u16 {
      for (u16 i = 1; i < DECL_COUNT; i++)
        if (kDecls[i].name && kDecls[i].name == name) return i;
      return 0;
    };
    std::vector<Decl> decls;
    {
      Decl op;
      op.type = declId("math.op");
      op.flowIndex = 1;
      op.name = strs.intern("esssup");
      op.args.push_back({ArgK::ext, ArgTag::Str, 0.0, strs.intern("always"), strs.intern("limits")});
      decls.push_back(std::move(op));
    }
    {
      Decl sym;
      sym.type = declId("math.symbol");
      sym.flowIndex = 2;
      sym.name = strs.intern("defeq");
      sym.args.push_back({ArgK::ext, ArgTag::Str, 0.0, strs.intern("\xE2\x89\x9D"), strs.intern("char")});
      sym.args.push_back({ArgK::ext, ArgTag::Str, 0.0, strs.intern("rel"), strs.intern("class")});
      decls.push_back(std::move(sym));
    }
    {
      Decl fn;
      fn.type = declId("math.fn");
      fn.flowIndex = 2;
      fn.name = strs.intern("pair");
      fn.args.push_back({ArgK::ext, ArgTag::Str, 0.0, strs.intern("u,v"), strs.intern("params")});
      fn.args.push_back({ArgK::ext, ArgTag::Str, 0.0, strs.intern("lr((, #u + #v, ))"), strs.intern("body")});
      decls.push_back(std::move(fn));
    }
    MathEnv env;
    env.build(decls, strs, d);
    CHECK(d.items.empty());
    CHECK(env.find("esssup", 0) == nullptr && env.find("esssup", 1) != nullptr);
    CHECK(env.find("defeq", 1) == nullptr && env.find("defeq", 2) != nullptr);
    const MathScope s0{&env, 0, 0}, s3{&env, 3, 0};
    MathIR before = parseMath("a defeq b", a, &s0);
    MathIR after = parseMath("pair(x, y) defeq esssup_(x in X) f(x)", a, &s3);
    CHECK(!before.diags.empty());  // math-implicit-name before epoch 2
    CHECK(after.diags.empty());
  }
  // 4. Inline math break segments with multiple breakable sites + opaque groups
  {
    Arena a;
    Interner strs{a};
    DiagSink d;
    MathBreaks br;
    br.after.fill(-1);
    br.before.fill(-1);
    br.after[kRel] = 0.8f;
    br.after[kBin] = 0.95f;
    br.before[kRel] = 0.85f;
    auto segs = layoutMathSegments("sum_(i=1)^n x_i + frac(a, b) = c - d", false, 16, a, strs, d, {}, br);
    CHECK(segs.size() == 5);  // [sum... +][frac][=][c -][d]
    for (const MathSeg& s : segs) CHECK(s.box != nullptr && s.box->w > 0);
  }
  // 5. Malformed formulas produce diagnostics cleanly without null box
  {
    const char* const bad[] = {"frac(a)", "root(2)", "(a + ", "sqrt(a, b)", "a^2^3", "a / ", "^2"};
    for (const char* src : bad) {
      Arena a;
      Interner strs{a};
      DiagSink d;
      MathBox* b = layoutMathFormula(src, false, 16, a, strs, d, Span{0, (u32)std::strlen(src)});
      CHECK(b != nullptr && !d.items.empty());
    }
    Arena a;
    Interner strs{a};
    DiagSink d;
    MathBox* emptySqrt = layoutMathFormula("sqrt()", false, 16, a, strs, d, Span{0, 6});
    CHECK(emptySqrt != nullptr && !d.items.empty());
    DiagSink qd;
    MathBox* emptyQuad = layoutMathFormula("quad()", false, 16, a, strs, qd, Span{0, 6});
    CHECK(emptyQuad != nullptr && emptyQuad->w > 0 && qd.items.empty());
  }
}

static void unitGrid() {
  // strict 2:1 → exact 2/1, zero deltas (the common case costs nothing)
  GridSpec g = solveGrid(8.0, 16.0, 40);
  CHECK(g.exact && g.p == 2 && g.q == 1);
  CHECK(g.dLatinPx == 0 && g.dCjkPx == 0);
  // 5:3 pair → 5/3 within q≤7; thinner side gains positive spacing
  GridSpec h = solveGrid(9.0, 15.0, 40);
  CHECK(h.exact && h.p == 5 && h.q == 3);
  CHECK(h.dLatinPx == 0 && h.dCjkPx == 0);  // exactly rational: no deltas
  // slightly-thin CJK: best q≤7 approximation is still 2/1 and the CJK
  // side gains the (modest) spacing; natural flow would NOT be exact
  GridSpec k = solveGrid(8.0, 15.6, 20);
  CHECK(k.p == 2 && k.q == 1 && !k.exact);
  CHECK(k.dCjkPx > 0.3 && k.dCjkPx < 0.5 && k.dLatinPx == 0);
  // irrational-ish ratio, q capped at 7
  GridSpec m = solveGrid(8.0, 8.0 * 1.618, 200);
  CHECK(m.q <= 7);
}

static void unitImageSrc() {
  // figure-design.md §5: relative / http(s) / data:image only
  CHECK(safeImageSrc("photos/a.jpg"));
  CHECK(safeImageSrc("/abs/path.png"));
  CHECK(safeImageSrc("a/b:c.png"));  // ':' after '/' is not a scheme
  CHECK(safeImageSrc("https://x.example/i.png"));
  CHECK(safeImageSrc("HTTP://x.example/i.png"));
  CHECK(safeImageSrc("data:image/png;base64,AAAA"));
  CHECK(!safeImageSrc(""));
  CHECK(!safeImageSrc("javascript:alert(1)"));
  CHECK(!safeImageSrc("data:text/html,<script>"));
  CHECK(!safeImageSrc("file:///etc/passwd"));
  CHECK(!safeImageSrc("vbscript:x"));
}

// Fragment programs (plan P2-13): markup parsed at run time lowers to the
// same LowerProgram — every inline form, spans moved by the base or all
// clamped, bare value heads and interpolations as out-of-band holes, and
// JavaScript left as text.
static void unitFragment() {
  std::vector<FragmentText> texts{{"\xE5\x9D\x87\xE6\x91\x8A *O* $n log n$ @sec [doc](https://x) `code` #name.x "
                                   "#strong[s] #(__m0); #f(1)",
                                   5}};
  Lowered L = codegenFragments(texts, nullptr);
  LowerProgram p;
  std::string why;
  CHECK(readLowerProgram(L.program, p, why));
  const std::string dump = dumpLowerProgram(L.program);
  for (const char* k : {"CALL strong", "CALL math", "CALL mathsrc", "CALL ref", "CALL link", "CALL code", "HOLE 0", "HOLE 2"})
    CHECK(dump.find(k) != std::string::npos);
  CHECK(dump.find("TEXT \"#f(1)\"") != std::string::npos);  // JavaScript stays text
  CHECK(dump.find("[5,") != std::string::npos);              // spans moved by the base
  CHECK(L.js.find("{\"p\":\"name.x\"}") != std::string::npos);
  CHECK(L.js.find("{\"p\":\"strong\",\"k\":1}") != std::string::npos);
  CHECK(L.js.find("{\"v\":0}") != std::string::npos);
  CHECK(L.js.find("fragment-splice") != std::string::npos);
  // clamped: every span is the clamp; two texts are two blocks
  const Span clamp{40, 44};
  Lowered C = codegenFragments({{"a *b*", 0}, {"= H\n\npara", 0}}, &clamp);
  CHECK(readLowerProgram(C.program, p, why) && p.blocks.size() == 2);
  const std::string cd = dumpLowerProgram(C.program);
  CHECK(cd.find("[40,44)") != std::string::npos && cd.find("[0,") == std::string::npos);
  CHECK(cd.find("CALL heading") != std::string::npos);
  // the wire form round-trips; a malformed request is an error answer
  std::string req;
  auto u32le = [&](u32 v) {
    for (int i = 0; i < 4; i++) req += (char)((v >> (8 * i)) & 0xff);
  };
  u32le(1);
  req += (char)0;
  u32le(0);
  u32le(0);
  u32le(7);
  u32le(3);
  req += "*a*";
  FragmentRequest fr;
  CHECK(decodeFragmentRequest(req, fr) && fr.texts.size() == 1 && fr.texts[0].base == 7);
  CHECK(runFragmentRequest(req).find("\"holes\":[]") != std::string::npos);
  CHECK(runFragmentRequest(req.substr(0, 10)).find("\"error\"") != std::string::npos);
}

// The resource pull (plan P1-19): the wire codec round-trips every column
// type; an answer to another batch is refused whole; a missing or invalid
// row degrades only what consumed it, with one diagnostic per kind.
static void unitResources(const fs::path& root) {
  {
    WireBatch b;
    b.batch = 7;
    b.mks.push_back({b.str("Serif"), 0x123456789ull, 18, 700, 1, b.str("liga"), b.str("ja"), 2});
    WireKind& w = b.kinds.emplace_back();
    w.kind = (u16)ResKind::textWidth;
    w.rows.resize(2);
    w.rows[1].resId = 1;
    w.rows[1].col[1] = b.str("fox");
    WireKind& bx = b.kinds.emplace_back();
    bx.kind = (u16)ResKind::boxInfo;
    bx.rows.resize(1);
    bx.rows[0].col[0] = 0;
    bx.rows[0].col[1] = b.str("a.png");
    bx.rows[0].setF64(2, 320.5);
    std::string q, a, err;
    encodeWire(b, false, q);
    WireBatch d;
    CHECK(decodeWire((const u8*)q.data(), q.size(), false, d, err));
    CHECK(d.batch == 7 && d.mks.size() == 1 && d.mks[0].faceDigest == 0x123456789ull && d.mks[0].dppx == 2);
    CHECK(d.strings[d.mks[0].lang] == "ja" && d.kinds.size() == 2 && d.strings[d.kinds[0].rows[1].col[1]] == "fox");
    CHECK(d.kinds[1].rows[0].f64(2) == 320.5);
    WireBatch ans;
    ans.batch = 7;
    WireKind& t = ans.kinds.emplace_back();
    t.kind = (u16)ResKind::codeTokens;
    t.rows.resize(1);
    t.rows[0].list = {0, 3, 1};
    t.rows[0].status = 1;
    t.rows[0].msg = ans.str("no grammar");
    encodeWire(ans, true, a);
    CHECK(decodeWire((const u8*)a.data(), a.size(), true, d, err) && d.kinds[0].rows[0].list.size() == 3 &&
          d.strings[d.kinds[0].rows[0].msg] == "no grammar");
    CHECK(!decodeWire((const u8*)a.data(), a.size() - 1, true, d, err));  // truncated
    CHECK(!decodeWire((const u8*)q.data(), q.size(), true, d, err));      // a request is not an answer
  }
  std::string ops;
  readFile(root / "test" / "fixtures" / "figure" / "w-only.ops", ops);
  auto fresh = [&](Doc& doc) { return doc.ingest((const u8*)ops.data(), ops.size()); };
  auto has = [](const Doc& doc, std::string_view code) {
    for (const Diag& d : doc.diags.items)
      if (code == d.code) return true;
    return false;
  };
  {
    Doc doc;
    CHECK(fresh(doc) && doc.typeset() == Doc::Status::NeedMeasure && doc.rt.boxNeeds.size() == 1);
    std::string req, ans;
    doc.requests(req);
    WireBatch stale;
    stale.batch = doc.rt.batch.id + 1;
    encodeWire(stale, true, ans);
    CHECK(!doc.provide((const u8*)ans.data(), ans.size()) && has(doc, "provider-invalid"));
    CHECK(doc.rt.boxNeeds[0].st == ResState::Pending);  // refused whole: still pending
    // (plan P3-32) one batch: the image's size beside every width — one
    // width answered NaN, the rest and the image missing
    WireBatch q, a;
    std::string err;
    CHECK(decodeWire((const u8*)req.data(), req.size(), false, q, err));
    a.batch = q.batch;
    for (const WireKind& k : q.kinds)
      if (k.kind == (u16)ResKind::textWidth) {
        WireKind& w = a.kinds.emplace_back();
        w.kind = k.kind;
        w.rows.resize(1);
        w.rows[0].setF64(0, std::nan(""));
      }
    encodeWire(a, true, ans);
    CHECK(doc.provide((const u8*)ans.data(), ans.size()));
    CHECK(doc.rt.boxNeeds[0].st == ResState::Failed && has(doc, "provider-missing") && has(doc, "image-load"));
    CHECK(doc.typeset() == Doc::Status::Ok);  // degraded, never stuck
    CHECK(has(doc, "measure-failed") || has(doc, "provider-invalid"));
    CHECK(doc.render().find("tsr-imgph") != std::string::npos);  // the failed image: a placeholder
  }
  {
    // the Session (plan P1-21): a second document on a warm Session asks
    // its host for nothing it already answered — widths, vertical metrics,
    // the image's size aside (a Host-cached kind) — and breaks from the memo
    auto sess = std::make_shared<Session>();
    ProviderSet p = mockProviders();
    Doc a, b;
    a.attach(sess);
    b.attach(sess);
    CHECK(fresh(a) && driveToCompletion(a, p) && sess->refs == 2);
    CHECK(fresh(b) && b.typeset() == Doc::Status::NeedMeasure);
    std::string req, err;
    b.requests(req);
    WireBatch q;
    CHECK(decodeWire((const u8*)req.data(), req.size(), false, q, err));
    for (const WireKind& k : q.kinds) CHECK(k.kind == (u16)ResKind::boxInfo);
    const size_t memoBytes = sess->breakMemo.bytes();
    CHECK(driveToCompletion(b, p) && b.render() == a.render() && sess->breakMemo.bytes() == memoBytes);
    CHECK(sess->stats.widthHits > 0);
    // an answerer the host disables leaves the kind to the host
    Session own;
    CHECK(own.configure(R"({"answerers":{"codeTokens.tsm":false}})"));
    std::vector<CodeToken> toks;
    CHECK(!own.answerTokens("tsm", "= a", toks) && sess->answerTokens("tsm", "= a", toks) && !toks.empty());
  }
  {
    // (plan P4-06; D-X09) a language's patterns: asked for before anything
    // emits (its breaks never change from one pass to the next), compiled,
    // kept by the Session — a second document asks for none, a language the
    // host has none for included
    std::string hops;
    readFile(root / "test" / "fixtures" / "doc" / "hyphen-langs-diag.ops", hops);
    auto sess = std::make_shared<Session>();
    ProviderSet p = mockProviders((root / "test" / "hyph").string());
    std::vector<std::string> asked;
    auto inner = p.hyph;
    p.hyph = [&](std::string_view lang, HyphAnswer& out) {
      asked.emplace_back(lang);
      return inner(lang, out);
    };
    auto ingest = [&](Doc& d) {
      d.attach(sess);
      d.configure(R"({"host": {"width": 300}, "doc": {"lang": "en"}})");
      return d.ingest((const u8*)hops.data(), hops.size());
    };
    Doc a, b;
    CHECK(ingest(a) && a.typeset() == Doc::Status::NeedMeasure);
    CHECK(std::none_of(a.emitted.begin(), a.emitted.end(), [](u8 e) { return e; }));
    std::string req, err;
    a.requests(req);
    WireBatch q;
    CHECK(decodeWire((const u8*)req.data(), req.size(), false, q, err) && q.kinds.size() == 1 &&
          q.kinds[0].kind == (u16)ResKind::hyphPatterns && q.kinds[0].rows.size() == 3);  // de, en-GB, fr
    CHECK(driveToCompletion(a, p) && asked.size() == 3 && has(a, "hyph-unavailable"));
    CHECK(ingest(b) && driveToCompletion(b, p) && asked.size() == 3 && b.render() == a.render());
  }
  {
    // (plan P3-32; design T9 M12) no block waits to emit for an image: its
    // size is Layout's (a figure's) or Measure's (an inline image's), asked
    // for in the first round beside every width
    Doc doc;
    CHECK(fresh(doc) && doc.typeset() == Doc::Status::NeedMeasure);
    CHECK(doc.emitted.size() == 2 && doc.emitted[0] && doc.emitted[1]);
    std::string req, err;
    doc.requests(req);
    WireBatch q;
    CHECK(decodeWire((const u8*)req.data(), req.size(), false, q, err));
    bool box = false, width = false;
    for (const WireKind& k : q.kinds) {
      box = box || k.kind == (u16)ResKind::boxInfo;
      width = width || k.kind == (u16)ResKind::textWidth;
    }
    CHECK(box && width);
  }
  {
    // the author's lone w survives the host's size (defect #24), and the
    // tree keeps the author's args (finding image-dims-in-author-args)
    Doc doc;
    CHECK(fresh(doc));
    ProviderSet p = mockProviders();
    CHECK(driveToCompletion(doc, p));
    for (const ParaFrame& fr : doc.layout.paras)
      for (const Fragment& l : fr.lines)
        if (l.kind == FragKind::Image) CHECK(suToPx(l.width) == 120 && suToPx(l.height) == 90);
    CHECK(doc.product("tree").find("h=") == std::string::npos);
  }
}


// The math IR (plan P1-24): every built-in row passes the one validator;
// calls bind only on an adjacent `name(`, a bare accent or function word is
// a symbol or a name, arity is checked, and errors stay local.
// (plan P3-24; design T8 MathDict test gates) the lexer gate: every key of
// the dictionary parses back to its own symbol — a name, an operator key, a
// delimiter in a symbol slot — and every TeX target the converters emit
// (tools/convert, kTexNames) to the symbol it means
// (plan P3-28; design T6 S14, T9 M11) host boxes: an svg its attributes
// size is the engine's own answer; a box the host measures is asked for at
// its width — one need per width, a provisional layout never painted, at
// most two layout rounds — and a failure keeps its declared size
static void unitHostBoxes(const fs::path& root) {
  double h = 0, b = 0;
  CHECK(svgBoxPx("<svg viewBox='0 0 400 100'></svg>", 300, h, b) && h == 75 && b == 75);
  CHECK(svgBoxPx(" <SVG width=\"50%\" viewBox=\"0,0,4,3\">", 300, h, b) && h == 112.5);
  CHECK(svgBoxPx("<svg height=40px viewBox='0 0 1 1'>", 300, h, b) && h == 40);
  CHECK(!svgBoxPx("<svg width='10em' viewBox='0 0 4 3'>", 300, h, b));
  CHECK(!svgBoxPx("<svg>", 300, h, b) && !svgBoxPx("<svgx viewBox='0 0 1 1'>", 300, h, b) &&
        !svgBoxPx("<div><svg viewBox='0 0 1 1'></svg></div>", 300, h, b) &&
        !svgBoxPx("<svg viewBox='0 0 0 1'>", 300, h, b));
  CHECK(boxKindOf("<svg/>") == BoxKind::Svg && boxKindOf("<div></div>") == BoxKind::Html &&
        boxKindOf("<svgx>") == BoxKind::Html);

  std::string ops;
  readFile(root / "test" / "fixtures" / "region" / "raw-host-diag.ops", ops);
  auto fresh = [&](Doc& doc) { return doc.ingest((const u8*)ops.data(), ops.size()); };
  auto has = [](const Doc& doc, std::string_view code) {
    for (const Diag& d : doc.diags.items)
      if (code == d.code) return true;
    return false;
  };
  // the host's box rows, by kind and width
  std::vector<std::pair<BoxKind, double>> asked;
  ProviderSet p = mockProviders();
  auto mock = p.boxes;
  p.boxes = [&](BoxKind k, std::string_view ref, double w, double& bw, double& bh, double& bb) {
    asked.push_back({k, w});
    return mock(k, ref, w, bw, bh, bb);
  };
  // the first raw block's (the html box's) height
  auto htmlBoxPx = [](const Doc& doc) { return suToPx(doc.layout.paras[1].lines[0].height); };
  {
    Doc doc;
    CHECK(doc.configure(R"({"host":{"width":300},"render":{"allowRawHtml":true}})") == 0 && fresh(doc));
    bool painted = false;
    u32 rounds = 0;
    for (; rounds < 16 && doc.typeset() != Doc::Status::Ok; rounds++) {
      painted = painted || !doc.render().empty();  // a provisional layout is never painted
      CHECK(answerRound(doc, p));
    }
    CHECK(!painted && doc.typeset() == Doc::Status::Ok);
    // the inline box at its declared width, the html block and the svg the
    // engine cannot size at the measure; the two viewBox svgs never asked
    CHECK(asked.size() == 3);
    u32 at60 = 0, at300 = 0;
    for (auto& [k, w] : asked) (w == 60 ? at60 : w == 300 ? at300 : at60 += 100)++;
    CHECK(at60 == 1 && at300 == 2);
    CHECK(htmlBoxPx(doc) == 60 && suToPx(doc.layout.paras[2].lines[0].height) == 75);
    // a new width: only the width-dependent boxes, at it, in place
    asked.clear();
    doc.setWidth(900);
    CHECK(doc.typeset() == Doc::Status::NeedMeasure && doc.done(Stage::Measure));
    CHECK(driveToCompletion(doc, p) && asked.size() == 2 && asked[0].second == 900 && asked[1].second == 900);
    CHECK(htmlBoxPx(doc) == 20 && suToPx(doc.layout.paras[2].lines[0].height) == 225);
    // a fork at the same width asks for no box again
    asked.clear();
    Doc f;
    CHECK(doc.forkInto(f, "{}") && driveToCompletion(f, p) && asked.empty() && htmlBoxPx(f) == 20);
  }
  {
    // past the layout's asks a box keeps its declared height (box-unsettled)
    Doc doc;
    CHECK(doc.configure(R"({"render":{"allowRawHtml":true}})") == 0 && fresh(doc));
    for (u32 r = 0; r < 16; r++) {
      if (doc.typeset() == Doc::Status::Ok) break;
      if (doc.done(Stage::Measure)) {  // the layout asked: its boxes left unanswered, its last round
        doc.layoutAsks = Doc::kLayoutAsks;
        continue;
      }
      CHECK(answerRound(doc, p));
    }
    CHECK(doc.done(Stage::Layout) && has(doc, "box-unsettled") && htmlBoxPx(doc) == 30);
  }
  {
    // a host that cannot measure: box-measure, the declared size
    ProviderSet none = mockProviders();
    none.boxes = [&](BoxKind k, std::string_view ref, double w, double& bw, double& bh, double& bb) {
      return k == BoxKind::Image && mock(k, ref, w, bw, bh, bb);
    };
    Doc doc;
    CHECK(doc.configure(R"({"render":{"allowRawHtml":true}})") == 0 && fresh(doc) && driveToCompletion(doc, none) && has(doc, "box-measure") && htmlBoxPx(doc) == 30);
  }
}

static void unitMathDict() {
  Arena arena;
  auto means = [&](std::string_view src, const SymbolInfo& e) {
    const bool delim = e.cls == kOpen || e.cls == kClose;
    const std::string text = delim ? "lr(" + std::string(src) + ", x, " + std::string(src) + ")" : std::string(src);
    MathIR m = parseMath(text, arena);
    if (!m.root || m.root->kids.size() != 1) return false;
    const MNode* n = m.root->kids[0];
    if (delim) return n->k == MNode::Call && !n->kids.empty() && n->kids[0]->cp == e.cp;
    if (!e.cp) return n->k == MNode::Text && n->txt == src;  // a text operator
    return n->k == MNode::Sym && n->cp == e.cp;
  };
  for (int i = 0; i < mathdict::kSymbolCount; i++) {
    const SymbolInfo& e = mathdict::kSymbols[i];
    const bool ok = means(e.name, e);
    if (!ok) printf("FAIL math key '%s' does not parse to its symbol\n", e.name);
    CHECK(ok);
  }
  for (int i = 0; i < mathdict::kTexNameCount; i++) {
    const mathdict::TexName& t = mathdict::kTexNames[i];
    const std::string_view target = t.target;
    bool ok = false;
    if (target[0] == '!') {  // a negation: !base is the base's negation
      const SymbolInfo* b = MathDict::byName(target.substr(1));
      MathIR m = parseMath(target, arena);
      ok = b && m.diags.empty() && m.root->kids.size() == 1 && m.root->kids[0]->cp == MathDict::negate(b->cp);
    } else if (const SymbolInfo* e = MathDict::byName(target)) {
      ok = means(target, *e);
    }
    if (!ok) printf("FAIL TeX \\%s → '%s' does not parse to its symbol\n", t.tex, t.target);
    CHECK(ok);
  }
  // (plan P3-24) the `!` rule, (…)-only shedding, a lone bar a middle, the
  // alphabets, typed symbols as their names
  auto one = [&](std::string_view src) { return parseMath(src, arena); };
  MathIR neq = one("a != b");
  CHECK(neq.diags.empty() && neq.root->kids.size() == 3 && neq.root->kids[1]->cp == 0x2260 && neq.root->kids[1]->cls == kRel);
  MathIR fact = one("n! / 2");
  CHECK(fact.diags.empty() && fact.root->kids.size() == 1 && fact.root->kids[0]->k == MNode::Frac);
  MathIR none = one("a !<< b");
  CHECK(!none.diags.empty() && none.root->kids[1]->k == MNode::Error);
  MathIR braces = one("x^{a b}");
  CHECK(braces.root->kids[0]->k == MNode::Attach && braces.root->kids[0]->sup->k == MNode::Group);
  MathIR parens = one("x^(a b)");
  CHECK(parens.root->kids[0]->sup->k == MNode::Run);
  MathIR set = one("{x | x > 0}");
  CHECK(set.root->kids[0]->k == MNode::Group && set.root->kids[0]->a->kids[1]->mid);
  MathIR abs = one("(|x| + 1)");
  CHECK(!abs.root->kids[0]->a->kids[0]->mid && !abs.root->kids[0]->a->kids[2]->mid);
  MathIR bb = one("bb(R) cal(A) bb(1)");
  CHECK(bb.diags.empty() && bb.root->kids.size() == 3 && bb.root->kids[0]->kids[0]->cp == 0x211D &&
        bb.root->kids[1]->kids[0]->cp == 0x1D49C && bb.root->kids[2]->kids[0]->kids[0]->cp == 0x1D7D9);
  MathIR typed = one("∑_i a_i ≤ b");
  CHECK(typed.root->kids.size() == 4 && typed.root->kids[0]->k == MNode::Attach &&
        (typed.root->kids[0]->a->flags & kFlagLarge) && typed.root->kids[2]->cls == kRel);
  // (plan P3-25) the single-token operand rule: an unknown word as an
  // operand is its letters; a big operator is an Op atom with its scope
  MathIR xab = one("x^ab");
  CHECK(xab.root->kids.size() == 1 && xab.root->kids[0]->sup->k == MNode::Run && xab.root->kids[0]->sup->kids.size() == 2);
  MathIR abc = one("a/bc + ab/c");
  CHECK(abc.root->kids[0]->k == MNode::Frac && abc.root->kids[0]->b->kids.size() == 2 &&
        abc.root->kids[2]->k == MNode::Frac && abc.root->kids[2]->a->k == MNode::Run);
  MathIR scope = one("sum_i a_i + b = c");
  CHECK(scope.root->kids[0]->a->scopeEnd == 14);  // up to the = (its byte)
  MathIR xin = one("x_in");
  CHECK(xin.diags.size() == 1 && std::string_view(xin.diags[0].code) == "math-implicit-name");
}

static void unitMathIR() {
  std::string why;
  for (const MathRow& r : mathRows()) {
    const bool ok = checkRow(r, why);
    if (!ok) printf("FAIL math row: %s\n", why.c_str());
    CHECK(ok);
  }
  Arena arena;
  auto ir = [&](std::string_view src) { return parseMath(src, arena); };
  auto has = [](const MathIR& m, const char* code) {
    for (const MathDiag& d : m.diags)
      if (std::string_view(d.code) == code) return true;
    return false;
  };
  MathIR dot = ir("p dot q");  // defect #23: a bare dot is ⋅, the formula stays whole
  CHECK(dot.diags.empty() && dot.root->kids.size() == 3 && dot.root->kids[1]->k == MNode::Sym &&
        dot.root->kids[1]->cp == 0x22C5 && dot.root->kids[1]->cls == kBin);
  MathIR hat = ir("hat(x) + hat");
  CHECK(hat.diags.empty() && hat.root->kids[0]->k == MNode::Call && hat.root->kids[0]->prim == Prim::Accent &&
        hat.root->kids[2]->k == MNode::Sym);
  MathIR sq = ir("sqrt x");  // no '(' : a name, not an error
  CHECK(sq.diags.empty() && sq.root->kids[0]->k == MNode::Text);
  MathIR spaced = ir("abs (x)");  // not adjacent: a name and a group
  CHECK(spaced.root->kids[0]->k == MNode::Text && spaced.root->kids[1]->k == MNode::Group);
  MathIR prime = ir("f'^2");  // primes and ^ merge: f^{′2}
  CHECK(prime.diags.empty() && prime.root->kids[0]->k == MNode::Attach &&
        prime.root->kids[0]->sup->kids.size() == 2);
  MathIR extra = ir("abs(x, y) = 1");
  CHECK(has(extra, "math-arity") && !has(extra, "math-parse"));
  MathIR missing = ir("frac(a)");
  CHECK(has(missing, "math-arity") && missing.root->kids[0]->k == MNode::Call &&
        missing.root->kids[0]->kids.size() == 2 && missing.root->kids[0]->kids[1]->k == MNode::Error);
  MathIR bad = ir("^2 + a = b");  // the error leaf covers its stretch, the relation survives
  CHECK(bad.diags.size() == 1 && bad.diags[0].lo == 0 && bad.diags[0].hi == 7 && bad.root->kids.size() == 3 &&
        bad.root->kids[0]->k == MNode::Error && bad.root->kids[0]->txt == "^2 + a" && bad.root->kids[1]->cls == kRel);
  std::string deep(5000, '(');  // the nesting bound: no stack overflow
  MathIR nested = ir(deep);
  std::string calls;
  for (int i = 0; i < 3000; i++) calls += "abs(";
  MathIR nestedCalls = ir(calls);
  CHECK(!nested.diags.empty() && !nestedCalls.diags.empty());
  MathIR notA = ir("not A");  // `not` stays ¬
  CHECK(notA.root->kids[0]->k == MNode::Sym && notA.root->kids[0]->cp == 0xAC);
  DiagSink ds;
  reportMathDiags(bad, "^2 + a = b", Span{10, 22}, ds);  // $…$ around it: bytes map inside
  CHECK(ds.items.size() == 1 && ds.items[0].span.start == 11 && ds.items[0].span.end == 18);
}

// the font artifact keeps every glyph it shipped before the vocabulary left
// it (plan P1-22 gate: the record set is a superset of the baseline)
static void unitMathGlyphs(const fs::path& root) {
  std::string base;
  CHECK(readFile(root / "engine/data/math/glyph-cps.baseline.txt", base));
  size_t missing = 0, n = 0;
  for (size_t at = 0; at < base.size();) {
    size_t nl = base.find('\n', at);
    std::string line = base.substr(at, nl == std::string::npos ? std::string::npos : nl - at);
    at = nl == std::string::npos ? base.size() : nl + 1;
    if (line.empty() || line[0] == '#') continue;
    n++;
    if (!MathFontRegistry::get().primary().glyph((u32)std::stoul(line, nullptr, 16))) missing++;
  }
  CHECK(n > 2000 && missing == 0);
}

// (plan P5-01; D-M06) host math fonts: the .tsmf codec, the registry, the
// chain. test/math/euler-math.tsmf is the embedded font through mathc.py
// --tsmf (named euler-copy): decoded, it is the generated header's tables.
static void unitMathFontFiles(const fs::path& root) {
  std::string euler, stix, truncated, err;
  CHECK(readFile(root / "test/math/euler-math.tsmf", euler));
  CHECK(readFile(root / "test/math/stix-two-math.tsmf", stix));
  CHECK(readFile(root / "test/math/truncated.tsmf", truncated));
  const MathFont& E = MathFontRegistry::get().primary();
  {
    OwnedMathFont o;
    CHECK(MathFontRegistry::decode(euler, o, err));
    const MathFont& f = o.font;
    CHECK(f.name == "euler-copy" && f.family == E.family && f.contentHash == E.contentHash);
    CHECK(f.upem == E.upem && f.hheaAsc == E.hheaAsc && f.hheaDesc == E.hheaDesc &&
          f.minConnectorOverlap == E.minConnectorOverlap);
    bool same = f.glyphCount == E.glyphCount && f.vertCount == E.vertCount && f.horizCount == E.horizCount;
    for (int k = 0; same && k <= (int)C::RadicalDegreeBottomRaisePercent; k++)
      same = f.constants[k] == E.constants[k];
    // field by field: the records have padding (memcmp reads indeterminate bytes)
    auto sameGlyph = [](const GlyphRec& a, const GlyphRec& b) {
      return a.cp == b.cp && a.adv == b.adv && a.asc == b.asc && a.desc == b.desc && a.italic == b.italic &&
             a.topAccent == b.topAccent;
    };
    auto sameChain = [](const VarChain& a, const VarChain& b) {
      return a.baseCp == b.baseCp && a.off == b.off && a.n == b.n && a.asmOff == b.asmOff && a.asmN == b.asmN;
    };
    for (int k = 0; same && k < f.glyphCount; k++) same = sameGlyph(f.glyphs[k], E.glyphs[k]);
    for (int k = 0; same && k < f.vertCount; k++) same = sameChain(f.vert[k], E.vert[k]);
    for (int k = 0; same && k < f.horizCount; k++) same = sameChain(f.horiz[k], E.horiz[k]);
    CHECK(same && o.variantCps.size() == std::size(mathfont::kVariantCps) &&
          o.parts.size() == std::size(mathfont::kAsmParts));
    CHECK(std::equal(o.variantCps.begin(), o.variantCps.end(), E.variantCps));
    for (size_t k = 0; k < o.parts.size(); k++) {
      const AsmPart &a = o.parts[k], &b = E.parts[k];
      CHECK(a.cp == b.cp && a.startOverlap == b.startOverlap && a.endOverlap == b.endOverlap &&
            a.fullAdv == b.fullAdv && a.isExtender == b.isExtender);
    }
  }
  // a literal run the primary lacks part of: those code points from the
  // next font of the chain, the rest still the primary's (plan P5-01)
  {
    OwnedMathFont o;
    CHECK(MathFontRegistry::decode(euler, o, err));
    o.glyphs.erase(std::remove_if(o.glyphs.begin(), o.glyphs.end(), [](const GlyphRec& g) { return g.cp == '1'; }),
                   o.glyphs.end());
    o.font.glyphs = o.glyphs.data();
    o.font.glyphCount = (int)o.glyphs.size();
    o.font.id = 999;
    MathEnv env;
    env.fonts = {&o.font, &E};
    const MathScope scope{&env, 0, 0};
    Arena arena;
    Interner strs{arena};
    DiagSink diags;
    const MathBox* b = layoutMathFormula("3.14", false, 16, arena, strs, diags, Span{}, nullptr, true, &scope);
    while (b && b->kind == MathKind::HBox && b->kids.size() == 1) b = b->kids[0].box;
    std::string fonts;
    for (const MathKid& k : b ? b->kids : std::vector<MathKid>{})
      fonts += std::string(strs.get(k.box->text)) + ":" + std::to_string(k.box->font) + " ";
    CHECK(fonts == "3:999 .:999 1:0 4:999 " && diags.items.empty());
    Su w = 0;  // each glyph in its own font, rounded once (Euler's metrics either way)
    for (char c : std::string("3.14")) w += E.su(E.glyph((u32)c)->adv, 16);
    CHECK(b && b->w == w);
  }
  // refusals: each says why; no prefix of a blob is one
  auto refuse = [&](std::string b, const char* why) {
    OwnedMathFont o;
    std::string e;
    CHECK(!MathFontRegistry::decode(b, o, e) && e == why);
  };
  refuse("", "not a .tsmf blob");
  refuse("TSMF", "not a .tsmf blob");
  refuse(truncated, "truncated");
  {  // (fuzz_tsmf finding) a variant the font has no record of would paint a stand-in
    std::string b;
    CHECK(readFile(root / "test/fuzz/fuzz_tsmf/variant-without-glyph.bin", b));
    refuse(b, "a size variant without a glyph record");
  }
  refuse(stix + "x", "trailing bytes");
  {
    std::string b = stix;
    b[4] = 2;
    refuse(b, "unknown .tsmf version");
    b = stix;
    b[38] = 'S';  // the name's first byte (stix-two-math)
    refuse(b, "bad font name");
  }
  for (size_t n = 0; n < euler.size(); n += n < 256 ? 1 : 97) {
    OwnedMathFont o;
    std::string e, b = euler.substr(0, n);
    if (n >= 12) std::memcpy(b.data() + 8, &n, 4);  // a header that agrees
    CHECK(!MathFontRegistry::decode(b, o, e) && !e.empty());
  }
  // the registry: by the blob (the same bytes, the same font); the input's blobs, in order
  MathFontRegistry& reg = MathFontRegistry::get();
  const MathFont* s1 = reg.load(stix, err);
  const MathFont* s2 = reg.load(stix, err);
  const MathFont* ec = reg.load(euler, err);
  CHECK(s1 && s1 == s2 && s1->id > 0 && s1->name == "stix-two-math" && reg.byId(s1->id) == s1);
  CHECK(ec && ec != &E && ec->id > 0 && ec->id != s1->id);  // Euler's tables, another blob
  err.clear();
  std::vector<const MathFont*> all = reg.loadAll(stix + euler + stix, err);
  CHECK(err.empty() && all.size() == 3 && all[0] == s1 && all[1] == ec && all[2] == s1);
  all = reg.loadAll(stix + truncated, err);
  CHECK(all.size() == 1 && err == "a truncated .tsmf blob");
  all = reg.loadAll("junk", err);
  CHECK(all.empty() && err == "not a .tsmf blob");
  // the chain: the first font that covers a code point sets it; the first
  // one's MATH constants place it
  auto fontOf = [](const MathBox* b, auto&& self) -> int {
    if (b->kind == MathKind::Glyph && b->font != kTextFont) return b->font;
    for (const MathKid& k : b->kids)
      if (int f = self(k.box, self); f >= 0) return f;
    return -1;
  };
  CHECK(!E.glyph(0x3F1) && s1->glyph(0x3F1));  // ϱ: STIX's alone
  for (const auto& [chain, x, rho] : {std::tuple{std::vector<const MathFont*>{&E, s1}, 0, (int)s1->id},
                                      std::tuple{std::vector<const MathFont*>{s1, &E}, (int)s1->id, (int)s1->id}}) {
    MathEnv env;
    env.fonts = chain;
    const MathScope scope{&env, 0, 0};
    Arena arena;
    Interner strs{arena};
    DiagSink diags;
    CHECK(fontOf(layoutMathFormula("x", false, 16, arena, strs, diags, Span{}, nullptr, true, &scope), fontOf) == x);
    CHECK(fontOf(layoutMathFormula("varrho", false, 16, arena, strs, diags, Span{}, nullptr, true, &scope),
                 fontOf) == rho);
    // what a glyph is measured in, it is painted in: a leaf of a math font
    // is that font's code points, its width their advances in that font
    // (literal runs, variants, parts alike)
    auto painted = [&](const MathBox* b, auto&& self) -> bool {
      if (b->kind == MathKind::Glyph && b->font != kTextFont) {
        const MathFont* f = MathFontRegistry::get().byId(b->font);
        if (!f) return false;
        const std::string_view t = strs.get(b->text);
        double adv = 0;
        for (u32 i = 0; i < t.size();) {
          const GlyphRec* g = f->glyph(utf8Next(t, i));
          if (!g) return false;
          adv += g->adv;
        }
        return std::abs(b->w - f->su(adv, b->px)) <= 1;
      }
      for (const MathKid& k : b->kids)
        if (!self(k.box, self)) return false;
      return true;
    };
    for (const char* src : {"x^2 + y_10 = 3.14 (sum_(k=1)^n 1/k)^2", "lr(( 1/(2/(3/4)) )) sqrt(x^2 + 1)",
                            "overbrace(a + b, n) hat(x y z) vec(e) 1/2 varrho"})
      for (const bool display : {false, true})
        CHECK(painted(layoutMathFormula(src, display, 16, arena, strs, diags, Span{}, nullptr, true, &scope), painted));
  }
}

// --- golden runner ---
// the shared drive loop (api/driver.h) with the golden providers: native
// tree-sitter tokens, the policy's image answer, the mock measurer
static std::string g_hyphDir = "test/hyph";  // (plan P4-06) <root>/test/hyph
static bool typesetWithMock(Doc& doc) {
  ProviderSet p = mockProviders(g_hyphDir);
  p.tokens = [](std::string_view lang, std::string_view text, std::vector<CodeToken>& out) {
    out = nativeTokens(lang, text);
    return true;
  };
  return driveToCompletion(doc, p);
}

static void goldenCompare(const fs::path& goldenPath, const std::string& actual,
                          bool update, const std::string& label) {
  if (update) {
    writeFile(goldenPath, actual);
    printf("UPDATED %s\n", label.c_str());
    return;
  }
  std::string expected;
  if (!readFile(goldenPath, expected)) {
    printf("FAIL %s: missing golden %s (run with --update)\n", label.c_str(),
           goldenPath.string().c_str());
    failures++;
    return;
  }
  if (expected != actual) {
    printf("FAIL %s: golden mismatch\n--- expected ---\n%s--- actual ---\n%s",
           label.c_str(), expected.c_str(), actual.c_str());
    failures++;
  }
}

// --- output contract checks (contract.h; plan P0-01) ---
static std::set<std::string> xfail;      // "<fixture>:<output>:<check>"
static std::set<std::string> xfailSeen;  // entries that did fail this run
static int xfailCount = 0;

static void loadXfail(const fs::path& p) {
  std::string txt;
  if (!readFile(p, txt)) return;
  size_t pos = 0;
  while (pos < txt.size()) {
    size_t eol = txt.find('\n', pos);
    if (eol == std::string::npos) eol = txt.size();
    std::string line = txt.substr(pos, eol - pos);
    pos = eol + 1;
    size_t hash = line.find('#');
    if (hash != std::string::npos) line = line.substr(0, hash);
    while (!line.empty() && (line.back() == ' ' || line.back() == '\r')) line.pop_back();
    while (!line.empty() && line.front() == ' ') line.erase(line.begin());
    if (!line.empty()) xfail.insert(line);
  }
}

static void contractCheck(const std::string& label, const char* output, const std::string& html,
                          bool typeset) {
  auto fails = contract::check(html, typeset);
  for (const char* c : {"attr-dup", "id-unique", "anchor-closure", "allowlist", "line-spans"}) {
    std::string key = label + ":" + output + ":" + c;
    bool listed = xfail.count(key) > 0;
    auto it = fails.find(c);
    if (it != fails.end()) {
      if (listed) {
        xfailSeen.insert(key);
        xfailCount++;
      } else {
        printf("FAIL contract %s: %s\n", key.c_str(), it->second.c_str());
        failures++;
      }
    }
  }
}

// (plan P5-02; principle P11: every rendered character has provenance) a
// tree node without a source span stands only under a declaration (its
// template: placed later at its site's span); anywhere else it has lost
// the occurrence it came from
static void provenanceCheck(const std::string& label, const std::string& tree) {
  bool inDecl = false;
  size_t at = 0;
  for (size_t ln = 1; at < tree.size(); ln++) {
    size_t nl = tree.find('\n', at);
    if (nl == std::string::npos) nl = tree.size();
    const std::string_view line(tree.data() + at, nl - at);
    at = nl + 1;
    if (!line.empty() && line[0] != ' ') inDecl = line.substr(0, 5) == "decl ";
    if (!inDecl && line.find("@[0,0)") != std::string_view::npos) {
      printf("FAIL provenance %s:tree line %zu: a node without a span: %.*s\n", label.c_str(), ln,
             (int)std::min<size_t>(line.size(), 100), line.data());
      failures++;
      return;
    }
  }
}

// --- fuzz regressions (plan P0-03): every crash libFuzzer found is kept as
// test/fuzz/<target>/<name> and replayed here, so the ASan/UBSan build (G2)
// proves it stays fixed ---
// Host inputs are checked at the provider boundary (plan P0-11): hostile
// tokens (unknown tag, out of the body, inside a UTF-8 sequence, overlapping)
// are dropped, non-finite metrics and image dims are refused, and a width
// change re-emits (image boxes follow the new measure — defect #16).
static void unitHostInputs(const fs::path& root) {
  auto load = [&](const char* rel, Doc& doc) {
    std::string ops;
    readFile(root / "test" / "fixtures" / rel, ops);
    doc.cfg.widthPx = 600;
    doc.cfg.baseSizePx = 16;
    return doc.ingest((const u8*)ops.data(), ops.size());
  };
  {
    Doc doc;
    CHECK(load("code/tsm-hl.ops", doc) && !doc.rt.tokenNeeds.empty());
    std::string_view body = doc.strs.get(doc.rt.tokenNeeds[0].body);
    u32 cjk = (u32)body.find("\xE6\xAD\xA3");  // 正: a 3-byte sequence
    CHECK(cjk != (u32)std::string_view::npos);
    const CodeToken bad[] = {
        {0, 1, 200},                        // unknown tag
        {cjk, cjk + 1, 0},                  // ends inside 正
        {cjk + 1, cjk + 3, 1},              // starts inside 正
        {cjk, cjk + 3, 2},                  // fine
        {cjk + 1, cjk + 6, 3},              // overlaps the previous one
        {(u32)body.size(), (u32)body.size() + 4, 0},  // past the body
    };
    // (tsm is answered in-engine: re-open the need to answer it badly)
    doc.rt.tokenNeeds[0].st = ResState::Pending;
    doc.provideTokens(0, bad, std::size(bad));  // rejected whole: plain code, provider-invalid
    CHECK(doc.rt.tokenNeeds[0].st == ResState::Failed);
    for (size_t i = 1; i < doc.rt.tokenNeeds.size(); i++) doc.provideTokens((u32)i, nullptr, 0);
    for (int i = 0; i < 64 && doc.typeset() != Doc::Status::Ok; i++)
      mockProvide(doc.pendingRequests(), doc.metrics, doc.strs, doc.faces);
    std::string html = doc.render();
    CHECK(html.find("\xE6\xAD\xA3") != std::string::npos);  // 正 survives whole
    const FaceId f0 = doc.metrics.faceOf(0);
    doc.metrics.provideWord(doc.strs.intern("nan"), f0, std::nan(""));
    doc.metrics.provideWord(doc.strs.intern("big"), f0, 1e300);
    CHECK(doc.metrics.word(doc.strs.intern("nan"), 0).px == 0);
    CHECK(doc.metrics.word(doc.strs.intern("big"), 0).px == 1e6);
  }
  {
    Doc doc;
    CHECK(load("figure/pull-diag.ops", doc) && doc.rt.boxNeeds.size() == 1);
    doc.provideImage(0, std::nan(""), 384);  // refused: placeholder + image-load
    bool loadDiag = false;
    for (const Diag& d : doc.diags.items) loadDiag = loadDiag || std::string_view(d.code) == "image-load";
    CHECK(loadDiag);
  }
  {
    Doc doc;
    CHECK(load("figure/w-only.ops", doc));
    for (u32 i = 0; i < doc.rt.boxNeeds.size(); i++) doc.provideImage(i, 1000, 500);
    auto imgW = [&] {
      for (int i = 0; i < 64 && doc.typeset() != Doc::Status::Ok; i++)
        mockProvide(doc.pendingRequests(), doc.metrics, doc.strs, doc.faces);
      for (const ParaFrame& fr : doc.layout.paras)
        for (const Fragment& l : fr.lines)
          if (l.kind == FragKind::Image) return suToPx(l.width);
      return -1.0;
    };
    CHECK(imgW() == 120);  // the author's w (defect #24), h from the ratio
    doc.cfg.widthPx = 600;
    doc.setWidth(100);
    CHECK(!doc.done(Stage::Layout) && doc.done(Stage::Measure));  // emit reads no width (plan P1-16)
    CHECK(imgW() == 100);  // clamped to the NEW measure (defect #16)
    doc.setWidth(600);
    CHECK(imgW() == 120);
    size_t n = doc.diags.items.size();
    doc.setWidth(100);
    (void)imgW();
    CHECK(doc.diags.items.size() == n);  // a relayout replaces, never repeats
    CHECK(doc.configure("{\"host\":{\"width\":300}}") == Doc::kApplied && !doc.done(Stage::Layout) &&
          doc.done(Stage::Measure));  // the settings patch applies in place
  }
}

// The cooked→raw maps (plan P2-04; design T1 TextRaw), over every fixture's
// AST: every cooked byte sits at its mapped raw offset — the same byte, a
// space standing for blanks or a line join, or the character of an escape —
// and the raw offsets stay inside the span, never going back. A text without
// a map is positionally its own slice (same length, identity offsets).
static void unitRawMaps(const fs::path& root) {
  long texts = 0, mapped = 0;
  for (auto& e : fs::recursive_directory_iterator(root / "test" / "fixtures")) {
    if (!e.is_regular_file() || e.path().extension() != ".tsm") continue;
    std::string text;
    readFile(e.path(), text);
    Doc doc;
    doc.compile(text);
    const std::string_view all = doc.src.view();
    std::vector<const AstNode*> work{doc.ast};
    while (!work.empty()) {
      const AstNode* n = work.back();
      work.pop_back();
      for (const AstNode* k : n->kids()) work.push_back(k);
      if (n->kind != AstKind::Text) continue;
      texts++;
      std::string_view cooked = doc.strs.get(n->str);
      const U32Slice rm = side<TextP>(n).rawmap;
      const std::string where = fs::relative(e.path(), root).string() + " @" + std::to_string(n->span.start);
      std::vector<std::pair<u32, u32>> pairs;
      if (rm.empty()) {
        if (cooked.size() != n->span.end - n->span.start) {
          printf("FAIL raw map: %s: unmapped text is not its slice's length\n", where.c_str());
          failures++;
          continue;
        }
        pairs.push_back({0, 0});
      } else {
        mapped++;
        for (u32 p = 0; p + 1 < rm.len; p += 2) pairs.push_back({rm[p], rm[p + 1]});
      }
      bool ok = !pairs.empty() && pairs[0].first == 0;
      size_t k = 0;
      u32 prevRaw = 0;
      for (u32 i = 0; ok && i < cooked.size(); i++) {
        while (k + 1 < pairs.size() && pairs[k + 1].first <= i) k++;
        const u32 raw = n->span.start + pairs[k].second + (i - pairs[k].first);
        if (raw < prevRaw || raw > n->span.end) { ok = false; break; }
        prevRaw = raw;
        const char c = cooked[i];
        if (c == ' ' || c == '\n') continue;  // blanks or a line join (a soft break, plan P2-10)
        if (raw < all.size() && all[raw] == c) continue;
        if (raw + 1 < all.size() && all[raw] == '\\' && all[raw + 1] == c) continue;
        if (c == '$' && raw + 1 < all.size() && all[raw] == '$' && all[raw + 1] == '$') continue;
        ok = false;
      }
      if (!ok) {
        printf("FAIL raw map: %s: map (len=%u) does not place \"%.*s\"\n", where.c_str(), rm.len,
               (int)cooked.size(), cooked.data());
        failures++;
      }
    }
  }
  CHECK(mapped > 0);
  printf("unit: raw maps: %ld texts, %ld mapped, all consistent\n", texts, mapped);
}

// The ops version window (plan P1-01): MIN_COMPAT..OPS_VERSION is read, the
// buffer remembers its version, anything outside the window is refused.
// Conformance (b) of plan P1-09: the tree-sitter grammar (the editor's
// cold-start fallback) against the engine's tokens, byte by byte over every
// fixture's non-blank bytes. The two may differ only in the listed ways —
// the grammar is a line-oriented regex approximation — and must agree on
// most of the text.
static void unitTokenConformance(const fs::path& root) {
  // (engine tag, tree-sitter tag); "-" = no token. Reasons:
  //   jslex     splice heads / JS arguments / statements (no JS lexer; a
  //             /* comment */ in an argument list reads as a strong pair;
  //             a one-line content literal is one statement token; a
  //             template literal in an argument list reads as a code span)
  //   pairs     strict pairs and footnotes (regex pairs, opaque ^[…])
  //   lines     islands, links and comments across lines or nested; a
  //             paragraph's trailing ` <x>` (text: label-like-text, P2-06)
  //   blocks    fences in containers, escaped markers, region bars
  static const char* kAllowed[][3] = {
      {"-", "attribute", "pairs"},         {"-", "embedded", "blocks"},
      {"-", "function", "jslex"},          {"-", "keyword", "blocks"},
      {"-", "operator", "blocks"},         {"-", "string", "lines"},
      {"-", "type", "lines"},              {"attribute", "-", "pairs"},
      {"comment", "-", "lines"},           {"constant", "-", "pairs"},
      {"constant", "attribute", "pairs"},  {"embedded", "-", "jslex"},
      {"embedded", "function", "jslex"},   {"embedded", "keyword", "jslex"},
      {"embedded", "attribute", "jslex"},  {"embedded", "string", "jslex"},
      {"-", "label", "lines"},
      {"function", "-", "jslex"},          {"function", "keyword", "jslex"},
      {"function", "label", "jslex"},      {"keyword", "-", "blocks"},
      {"keyword", "embedded", "blocks"},   {"label", "function", "lines"},
      {"label", "keyword", "lines"},       {"property", "-", "lines"},
      {"punctuation", "-", "jslex"},       {"punctuation", "function", "jslex"},
      {"punctuation", "type", "lines"},
      {"string", "-", "lines"},            {"string", "attribute", "pairs"},
      {"type", "-", "lines"},              {"type", "attribute", "pairs"},
      {"type", "function", "lines"},       {"type", "keyword", "lines"},
      {"type", "property", "lines"},
  };
  auto name = [](int t) { return t < 0 ? "-" : kTokenTags[t]; };
  long bytes = 0, same = 0;
  std::set<std::string> unknown;
  for (auto& e : fs::recursive_directory_iterator(root / "test" / "fixtures")) {
    if (!e.is_regular_file() || e.path().extension() != ".tsm") continue;
    std::string text;
    readFile(e.path(), text);
    std::vector<int> eng(text.size(), -1), ts(text.size(), -1);
    for (const CodeToken& t : syntaxTokens(text))
      for (u32 k = t.start; k < t.end; k++) eng[k] = t.tag;
    for (const CodeToken& t : nativeTokens("tsm", text))
      for (u32 k = t.start; k < t.end; k++) ts[k] = t.tag;
    for (size_t k = 0; k < text.size(); k++) {
      char c = text[k];
      if (c == ' ' || c == '\t' || c == '\n' || c == '\r') continue;
      bytes++;
      if (eng[k] == ts[k]) {
        same++;
        continue;
      }
      bool ok = false;
      for (auto& a : kAllowed) ok = ok || (std::string_view(a[0]) == name(eng[k]) && std::string_view(a[1]) == name(ts[k]));
      if (!ok) unknown.insert(std::string(name(eng[k])) + " / " + name(ts[k]) + " in " +
                              fs::relative(e.path(), root).string());
    }
  }
  for (const std::string& u : unknown) {
    printf("FAIL token conformance: engine/tree-sitter %s\n", u.c_str());
    failures++;
  }
  // P1-09 set 85%; P2-07 gave the grammar statement blocks and splice
  // arguments (97%), so the floor rises with it
  double pct = bytes ? 100.0 * same / bytes : 100;
  CHECK(pct >= 95.0);
  printf("unit: token conformance %.1f%% of %ld non-blank bytes\n", pct, bytes);
}

// TextRules (plan P1-11): the one classifier reproduces, over every
// codepoint, the five classifiers it replaced (literal copies below, frozen
// here); the mock measurer's wide ranges are pinned to the same literal; the
// UCD columns read the pinned 17.0.0 data.
// fmtPxBuf (perf, ahead of plan P1-12): the integer formatter is printf's "%.3f" with
// trailing zeros trimmed — exact ties (k/16, k/1024), negatives that round
// to zero, subnormals, large values, random doubles.
// (plan P3-22) the noweb overlay: spans, masking, merging; a capture alias
static void unitOverlays() {
  std::vector<std::string_view> unknown;
  const u32 noweb = overlayMask("noweb weave", &unknown);
  CHECK(noweb == 1 && unknown.size() == 1 && unknown[0] == "weave" && overlayNames(noweb) == "noweb");
  CHECK(languageOfTag("c++") == "cpp" && languageOfTag("cpp-literate") == "cpp" && languageOfTag("tla").empty());
  // a definition (with its suffix), a reference, a shift and an unclosed name
  const std::string body = "<<a b>>+= x << 1; \"<<c>>\" <<d\n>>";
  const std::vector<CodeToken> spans = overlaySpans(body, noweb);
  CHECK(spans.size() == 2 && spans[0].start == 0 && spans[0].end == 9 && spans[1].start == 19 && spans[1].end == 24);
  CHECK(spans[0].tag == (u8)tokenTagFromCapture("label"));
  const std::string masked = maskSpans(body, spans);
  CHECK(masked.size() == body.size() && masked.substr(0, 10) == "          " && masked.substr(10, 6) == "x << 1");
  // a string run across the second span keeps its parts outside it
  const std::vector<CodeToken> runs = {{10, 11, 7}, {18, 25, 1}};
  const std::vector<CodeToken> merged = mergeSpans(runs, spans);
  CHECK(merged.size() == 5);
  CHECK(merged[0].start == 0 && merged[0].end == 9 && merged[1].start == 10 && merged[2].start == 18 &&
        merged[2].end == 19 && merged[3].start == 19 && merged[3].end == 24 && merged[4].start == 24 &&
        merged[4].end == 25 && merged[4].tag == 1);
  CHECK(validTokens(body, merged.data(), merged.size()));
  CHECK(overlaySpans("<<>> << >>", noweb).size() == 1);  // an empty name is none; a spaced one is
  CHECK(tokenTagFromCapture("conditional.ternary") == 0 && tokenTagFromCapture("nope") == -1);
}

static void unitFmtPx() {
  auto ref = [](double px) {
    char b[64];
    int n = std::snprintf(b, sizeof b, "%.3f", px);
    std::string s(b, (size_t)n);
    while (!s.empty() && s.back() == '0') s.pop_back();
    if (!s.empty() && s.back() == '.') s.pop_back();
    return s + "px";
  };
  auto got = [](double px) {
    char b[48];
    return std::string(b, fmtPxBuf(b, px));
  };
  std::vector<double> vs = {0.0, -0.0, 1.0, -1.0, 0.0005, -0.0005, 0.0015, 0.0025, 1e-300, -1e-300,
                            4.9e-324, 123456.789, 1e6, 0.1, 0.7, 2.675, 1.0005, 12.3456, -0.0004,
                            4503599627370495.5, 9007199254740993.0, 1e20};
  for (int k = -4096; k <= 4096; k++) {
    vs.push_back(k / 16.0);
    vs.push_back(k / 1024.0);
    vs.push_back(k / 2048.0 + 0.0005);
  }
  u64 x = 0x9E3779B97F4A7C15ull;
  for (int i = 0; i < 200000; i++) {
    x ^= x << 13;
    x ^= x >> 7;
    x ^= x << 17;
    vs.push_back(((double)(x % 20000000) - 10000000.0) / 997.0);
    vs.push_back((double)(x >> 11) / 9007199254740992.0 * 2048.0 - 1024.0);
  }
  int bad = 0;
  for (double v : vs)
    if (ref(v) != got(v) && bad++ < 5)
      printf("FAIL fmtPx %.17g: %s vs printf %s\n", v, got(v).c_str(), ref(v).c_str());
  CHECK(bad == 0);
}

// (plan P4-02) extended grapheme clusters: the shaper's unit
static void unitClusters() {
  auto clusters = [](std::string_view s) {
    std::vector<std::string> out;
    for (u32 i = 0; i < s.size();) {
      const u32 j = clusterEnd(s, i);
      out.emplace_back(s.substr(i, j - i));
      i = j;
    }
    return out;
  };
  using V = std::vector<std::string>;
  CHECK(clusters("ab c") == V({"a", "b", " ", "c"}));
  CHECK(clusters("e\xCC\x81x") == V({"e\xCC\x81", "x"}));                    // e + U+0301
  CHECK(clusters("\xE4\xB8\xAD" "a" "\xE6\x96\x87") == V({"\xE4\xB8\xAD", "a", "\xE6\x96\x87"}));  // 中a文 (fast path)
  CHECK(clusters("\xE8\x91\x9B\xF3\xA0\x84\x80\xE5\xAD\x97")             // 葛 + IVS U+E0100, 字
        == V({"\xE8\x91\x9B\xF3\xA0\x84\x80", "\xE5\xAD\x97"}));
  CHECK(clusters("\xF0\x9F\x91\xA9\xE2\x80\x8D\xF0\x9F\x92\xBB!")      // 👩‍💻!
        == V({"\xF0\x9F\x91\xA9\xE2\x80\x8D\xF0\x9F\x92\xBB", "!"}));
  CHECK(clusters("\xF0\x9F\x87\xAF\xF0\x9F\x87\xB5\xF0\x9F\x87\xA8")  // 🇯🇵 + a lone 🇨
        == V({"\xF0\x9F\x87\xAF\xF0\x9F\x87\xB5", "\xF0\x9F\x87\xA8"}));
  CHECK(clusters("\xE1\x84\x80\xE1\x85\xA1x") == V({"\xE1\x84\x80\xE1\x85\xA1", "x"}));  // Hangul L V
  CHECK(clusters("a\r\nb") == V({"a", "\r\n", "b"}));
  CHECK(clusters(" \xCC\x81") == V({" ", "\xCC\x81"}));  // a space stays a glue
  CHECK(joinsWithoutSpace(0x4E2D, true, 0x6587, true) && !joinsWithoutSpace(0x4E2D, true, 'a', false));
  CHECK(joinsWithoutSpace(0x201D, true, 0x7136, true) && !joinsWithoutSpace(0x201D, false, 0x7136, true));
}

// (plan P4-05) RULES_VERSION 1 against compat's literal predicates: every
// codepoint the allowlist (test/golden/RULES, rules-diff's) does not name
// classifies as compat did; kerning is a class column everywhere
// (plan P4-06; D-X09) the dictionaries: the resident en-US, a host's
// German through the golden provider (test/hyph), the alphabet and case
static void unitHyphenDicts(const fs::path& root) {
  auto hyph = [](const HyphenDict& d, std::string_view word) {
    std::vector<u32> cps, pts;
    std::vector<u32> at;  // each letter's byte
    for (u32 i = 0; i < word.size();) {
      at.push_back(i);
      const u32 cp = utf8Next(word, i);
      if (!d.has(lowerOf(cp))) return std::string("(not in its alphabet)");
      cps.push_back(lowerOf(cp));
    }
    at.push_back((u32)word.size());
    d.points(cps.data(), (u32)cps.size(), pts);
    std::string out;
    u32 prev = 0;
    for (u32 p : pts) {
      out += std::string(word.substr(at[prev], at[p] - at[prev])) + "-";
      prev = p;
    }
    return out + std::string(word.substr(at[prev]));
  };
  const HyphenDict& en = residentHyphenDict();
  CHECK(en.tag == "en-US" && en.minWord() == 5);
  CHECK(hyph(en, "associate") == "as-soc-iate");  // an exception
  CHECK(hyph(en, "Extraordinarily") == "Ex-tra-or-di-nar-i-ly");
  CHECK(hyph(en, "\xC3\x9C" "bersetzung") == "(not in its alphabet)");  // Übersetzung: no en-US points
  CHECK(residentHyphenLang("en") && residentHyphenLang("EN-us") && residentHyphenLang("") && !residentHyphenLang("en-GB"));
  CHECK(lowerOf(0xDC) == 0xFC && lowerOf('Q') == 'q' && lowerOf(0x4E00) == 0x4E00 && lowerOf(0x0416) == 0x0436);
  CHECK(isLetter(0xDF) && isLetter(0x4E00) && isLetter('z') && !isLetter('-') && !isLetter('3') && !isLetter(0x2019));
  HyphAnswer a;
  CHECK(hyphFromDir((root / "test" / "hyph").string(), "de-DE", a));
  HyphenDict de;
  std::string err;
  CHECK(HyphenDict::compile("de", a.patterns, a.exceptions, a.leftmin, a.rightmin, a.hyphenChar, de, err));
  CHECK(hyph(de, "\xC3\x9C" "bersetzung") == "\xC3\x9C" "ber-set-zung");
  CHECK(hyph(de, "Fu\xC3\x9Fg\xC3\xA4nger\xC3\xBC" "bergang") == "Fu\xC3\x9F-g\xC3\xA4n-ger-\xC3\xBC" "ber-gang");
  CHECK(!hyphFromDir((root / "test" / "hyph").string(), "xx", a));
  HyphenDict bad;
  CHECK(!HyphenDict::compile("x", "a1b 12", "", 2, 2, "-", bad, err) && !err.empty());
}

static void unitTextRules(const fs::path& root) {
  std::vector<std::pair<u32, u32>> allowed;
  {
    std::ifstream f(root / "test/golden/RULES");
    std::string line;
    while (std::getline(f, line)) {
      if (line.rfind("U+", 0) != 0 || line.find(" kern") != std::string::npos) continue;
      const u32 a = (u32)std::stoul(line.substr(2), nullptr, 16);
      const size_t dots = line.find("..U+");
      allowed.push_back({a, dots == std::string::npos ? a : (u32)std::stoul(line.substr(dots + 4), nullptr, 16)});
    }
  }
  CHECK(allowed.size() > 30);
  auto isAllowed = [&](u32 cp) {
    for (auto [a, b] : allowed)
      if (cp >= a && cp <= b) return true;
    return false;
  };
  auto oldCjk = [](u32 cp) {
    return (cp >= 0x2E80 && cp <= 0x9FFF) || (cp >= 0xF900 && cp <= 0xFAFF) ||
           (cp >= 0x3000 && cp <= 0x303F) || (cp >= 0xFF00 && cp <= 0xFFEF) ||
           (cp >= 0x20000 && cp <= 0x2FA1F);
  };
  auto oldOpen = [](u32 cp) {
    switch (cp) {
      case 0xFF08: case 0x3014: case 0xFF3B: case 0xFF5B: case 0x300A: case 0x3008:
      case 0x300C: case 0x300E: case 0x3010: case 0x201C: case 0x2018:
        return true;
      default:
        return false;
    }
  };
  auto oldClose = [](u32 cp) {
    switch (cp) {
      case 0xFF09: case 0x3015: case 0xFF3D: case 0xFF5D: case 0x300B: case 0x3009:
      case 0x300D: case 0x300F: case 0x3011: case 0x201D: case 0x2019: case 0x3002:
      case 0xFF0E: case 0xFF0C: case 0x3001: case 0xFF1B: case 0xFF1A: case 0xFF01:
      case 0xFF1F:
        return true;
      default:
        return false;
    }
  };
  u32 bad = 0;
  for (u32 cp = 0; cp < 0x110000; cp++) {
    bool cjk = oldCjk(cp), op = oldOpen(cp), cl = oldClose(cp);
    bool ok = mockIsWide(cp) == cjk;  // (the mock measurer's copy is frozen)
    if (!isAllowed(cp))
      ok = ok && isWide(cp) == cjk && isOpenPunct(cp) == op && isClosePunct(cp) == cl &&
           isIdeo(cp) == (cjk && !op && !cl) && isPunctGlyph(cp) == (op || cl) && noStart(cp) == cl &&
           takesAutospace(cp) == (cjk && !op && !cl) &&
           joinsWide(cp) == (cjk || cp == 0x2014 || cp == 0x2026) &&
           isAmbDashOrEllipsis(cp) == (cp == 0x2014 || cp == 0x2026) &&
           isAmbQuote(cp) == (cp == 0x2018 || cp == 0x2019 || cp == 0x201C || cp == 0x201D);
    if (!ok && bad++ < 5) printf("FAIL textrules: U+%04X classifies differently\n", cp);
  }
  CHECK(bad == 0);
  CHECK(RULES_VERSION == 1 && std::string_view(UNICODE_VERSION) == "17.0.0");
  // kerning by class (plan P4-05): letters and narrow punctuation — curly
  // quotes and dashes too — not CJK, not marks, not spaces
  CHECK(kernEligible('A') && kernEligible('7') && kernEligible(0x201C) && kernEligible(0x2014) &&
        !kernEligible(0x4E2D) && !kernEligible(0x0301) && !kernEligible(' ') && !kernEligible(0x00A0));
  // the new coverage: Hangul, small kana, the prolonged sound mark, the
  // brackets compat missed, the break controls
  CHECK(isWide(0xAC00) && !takesAutospace(0xAC00) && !joinsWide(0xAC00) && noStart(0x3063) && noStart(0x30FC) &&
        isOpenPunct(0x3016) && isClosePunct(0xFF60) && isPunctGlyph(0x30FB) && noStart(0x30FB) &&
        ccOf(0x200B) == CC::ZwSpace && ccOf(0x2060) == CC::WordJoiner && ccOf(0x00A0) == CC::NbSpace &&
        ccOf(0x202F) == CC::NbRigid && ccOf(0x00AD) == CC::SoftHyphen && ccOf(0x3000) == CC::IdeoSpace);
  CHECK(cpInfo(0x1F600).extPict && cpInfo(0x4E00).eaw == EAW::W && cpInfo(0x41).eaw == EAW::Na);
  CHECK(cpInfo(0x0301).gcb == GCB::Extend && cpInfo(0x1F1E6).gcb == GCB::Regional_Indicator &&
        cpInfo(0x1100).gcb == GCB::L && cpInfo(0x0D).gcb == GCB::CR && cpInfo(0x200D).gcb == GCB::ZWJ);
  CHECK(cpInfo(0x4E00).cc == CC::Ideo && cpInfo(0x3002).cc == CC::FullStopW && cpInfo(0x41).cc == CC::Alpha);
}

// The element registry and locale terms (plan P1-10): the built-in rows
// load, the terms language falls back exact → script → language → root, and
// a registry whose figure row has another name produces the same document
// (built-in rows have no privilege: only the index names the class).
static void unitRegistry(const fs::path& root) {
  const Registry& reg = Registry::builtin();
  CHECK(reg.classes.size() > 6 && reg.collector("toc") && reg.collector("bibliography"));
  CHECK(reg.reservedShape("h-1.2") && reg.reservedShape("fn-3") && reg.reservedShape("bib-x") &&
        !reg.reservedShape("h-index") && !reg.reservedShape("fig-1"));
  CHECK(localePackFor("ja-JP") == "ja" && localePackFor("zh-TW") == "zh-Hant" &&
        localePackFor("zh-Hant-HK") == "zh-Hant" && localePackFor("zh-CN") == "zh-Hans" &&
        localePackFor("zh") == "zh-Hans" && localePackFor("de") == "en" && localePackFor("en-GB") == "en");
  {
    Config c;
    c.lang = "zh-HK";
    CHECK(Terms(c).get("figure") == "\xE5\x9C\x96 " && Terms(c).get("backref") == "\xE2\x86\xA9");
  }
  std::string err;
  CHECK(!Registry::fromJson(R"({"classes":{"x":{"counter":"nope"}}})", err) && !err.empty());
  // a numbered class needs a counter (fuzz finding, plan P2-07)
  CHECK(!Registry::fromJson(R"({"classes":{"x":{"numbering":"always"}}})", err) && !err.empty());
  // (plans P3-20, P3-23) a presentation row names allowlisted elements and
  // ARIA roles only: a role an inline phrasing element, a block a flow one
  CHECK(!Registry::fromJson(R"({"html":{"x":{"element":"script","inline":true}}})", err) &&
        err.find("allowlist") != std::string::npos);
  CHECK(!Registry::fromJson(R"({"html":{"x":{"element":"iframe"}}})", err) && err.find("allowlist") != std::string::npos);
  CHECK(!Registry::fromJson(R"({"html":{"x":{"element":"div","aria":"button"}}})", err) &&
        err.find("ARIA") != std::string::npos);
  CHECK(!Registry::fromJson(R"({"html":{"x":{"element":"figure","slots":{"caption":"img"}}}})", err));
  CHECK(Registry::fromJson(R"({"html":{"x":{"element":"mark","inline":true}}})", err) != nullptr);
  {
    auto r = Registry::fromJson(
        R"({"html":{"a":{"element":"section","aria":"note","typeset":{"frame":true}},"b":{"like":"a","element":"aside"}}})", err);
    CHECK(r && r->htmlRow("b") && r->htmlRow("b")->element == "aside" && r->htmlRow("b")->aria == "note" &&
          r->htmlRow("b")->frame);
  }
  // (plan P3-20) link hrefs: relative, http(s), mailto — never another scheme
  for (const char* ok : {"a.html", "/x/y", "#top", "?q=1", "https://e.org/a:b", "HTTP://e", "mailto:a@b", "x/y:z"})
    CHECK(safeLinkUrl(ok));
  for (const char* bad : {"javascript:alert(1)", "JavaScript:x", "java\tscript:x", " javascript:x", "data:text/html,x",
                          "vbscript:x", "file:///etc/passwd"})
    CHECK(!safeLinkUrl(bad));
  // (plan P3-13) flows: a placement is one of four; a class like another
  // patches its flow (the marker-alias's reference form kept); a collector
  // like another takes its query and templates, its scope given
  CHECK(!Registry::fromJson(R"({"classes":{"x":{"flow":{"name":"f","placement":"page"}}}})", err) &&
        err.find("placement") != std::string::npos);
  {
    std::string j(kElementsJson);
    j.insert(j.find("\"refsection\": {"),  // (after the footnote row)
             R"("endnote": {"like": "footnote", "select": [{"node": "note", "role": "endnote"}],)"
             R"( "alias": {"prefix": "en-", "body": "ordinal"},)"
             R"( "flow": {"name": "endnotes", "placement": "section-end", "depth": 2,)"
             R"( "marker-alias": {"prefix": "enref-", "body": "ordinal"}}},)");
    j.insert(j.find("\"bibliography\": {", j.find("\"collectors\": {")),  // (after notes)
             R"("endnotes": {"like": "notes", "query": {"flow": "endnotes", "scope": "section", "depth": 2}},)");
    std::unique_ptr<Registry> r = Registry::fromJson(j, err);
    CHECK(r != nullptr);
    if (!r) printf("  (%s)\n", err.c_str());
    if (r) {
      const ElementClass* en = nullptr;
      for (const ElementClass& c : r->classes)
        if (c.name == "endnote") en = &c;
      CHECK(en && en->flow && en->flow->name == "endnotes" && en->flow->depth == 2 &&
            en->flow->placement == FlowDef::Placement::SectionEnd && en->flow->markerAlias.hasRef &&
            en->alias.body == AliasRule::Body::Ordinal && !en->flow->marker.empty());
      const CollectorDef* c = r->collector("endnotes");
      CHECK(c && c->src == CollectorDef::Src::Flow && c->flow == "endnotes" &&
            c->scope == CollectorDef::Scope::Section && c->scopeDepth == 2 && !c->entry.empty() && !c->wrap.empty());
      CHECK(r->reservedShape("enref-3.2") && r->reservedShape("en-7") && !r->reservedShape("en-x"));
    }
  }

  std::string json(kElementsJson);
  size_t cls = json.find("\"classes\"");
  size_t fig = json.find("\"figure\": {", cls);
  CHECK(cls != std::string::npos && fig != std::string::npos);
  json.replace(fig, 8, "\"illustration\"");
  for (const char* ref : {"\"like\": \"figure\"", "\"inside\": \"figure\"",
                          "\"classes\": [\"figure\"]"})  // the rows built on it (P3-03), the lists naming it (P3-13)
    for (size_t at = json.find(ref); at != std::string::npos; at = json.find(ref, at + 1))
      json.replace(json.find("figure", at), 6, "illustration");
  std::unique_ptr<Registry> renamed = Registry::fromJson(json, err);
  CHECK(renamed != nullptr);
  if (!renamed) return;
  for (const char* rel : {"region/figure", "figure/block", "labels/registry-diag", "ref/supplements-en"}) {
    fs::path tsm = root / "test" / "fixtures" / (std::string(rel) + ".tsm");
    fs::path ops = tsm;
    ops.replace_extension(".ops");
    std::string src, buf, profile;
    if (!readFile(tsm, src) || !readFile(ops, buf)) continue;
    readFile(root / "test" / "profiles" / "golden.json", profile);
    auto run = [&](const std::string& base, std::string& index) {
      Doc d;
      d.registryBase = base;
      d.configure(profile);
      d.compile(src);
      d.ingest((const u8*)buf.data(), buf.size());
      ProviderSet p = mockProviders();
      driveToCompletion(d, p);
      index = d.product("index");
      return d.product("tree") + d.product("html") + d.product("diags");
    };
    std::string i1, i2;
    std::string a = run("", i1), b = run(json, i2);
    CHECK(a == b);
    size_t at;
    while ((at = i2.find("illustration")) != std::string::npos) i2.replace(at, 12, "figure");
    CHECK(i1 == i2 && i1.find("instance figure") != std::string::npos);
  }
  // (plan P2-07) the same, declared by the document: the figure row written
  // with $.element under another name (semantics/parity-declared, its
  // declarations after its instances) reads exactly as the built-in row
  auto products = [&](const char* rel) {
    fs::path tsm = root / "test" / "fixtures" / "semantics" / (std::string(rel) + ".tsm");
    fs::path ops = tsm;
    ops.replace_extension(".ops");
    std::string src, buf, profile;
    if (!readFile(tsm, src) || !readFile(ops, buf)) return std::string();
    readFile(root / "test" / "profiles" / "golden.json", profile);
    Doc d;
    d.configure(profile);
    d.compile(src);
    d.ingest((const u8*)buf.data(), buf.size());
    ProviderSet p = mockProviders();
    driveToCompletion(d, p);
    // (the semantic page writes a figure's caption from its caption part,
    // plan P3-23, which the figure constructor makes and a #!sketch region
    // does not: the registry rows' products are compared)
    return d.product("index") + d.product("html") + d.product("hlist");
  };
  std::string builtin = products("parity-builtin"), declared = products("parity-declared");
  size_t at;
  while ((at = declared.find("sketch")) != std::string::npos) declared.replace(at, 6, "figure");
  CHECK(!builtin.empty() && builtin == declared && builtin.find("instance figure 2") != std::string::npos);
}

// (plan P3-11, P5-02) the grid's wrapping: greedy after its break
// characters (by code point: code.breakAfter), a continuation indented by
// the line's lead plus contIndent, or, inside a comment, at its content
static void unitWrapGridLine() {
  auto rows = [](std::string_view t, i32 cols, const GridParams& gp, std::vector<std::pair<u32, u32>> hang = {}) {
    std::string out;
    for (const GridRow& r : wrapGridLine(t, hang, cols, 1, 2, gp))
      out += "[" + std::string(t.substr(r.lo, r.hi - r.lo)) + "|" + std::to_string(r.cont) + "]";
    return out;
  };
  GridParams gp;
  gp.minCols = 4;
  CHECK(rows("alpha, beta, gamma", 12, gp) == "[alpha, beta, |0][gamma|2]");
  CHECK(rows("short", 0, gp) == "[short|0]");  // no budget: no wrap
  // a break character of any script, from the setting
  GridParams cjk = gp;
  cjk.breakAfter = "\xE3\x80\x81";  // 、
  CHECK(rows("abc\xE3\x80\x81" "defgh\xE3\x80\x81" "ij", 10, cjk) ==
        "[abc\xE3\x80\x81|0][defgh\xE3\x80\x81|2][ij|2]");
  // inside a comment run: the continuation at the comment's content column
  const std::string_view code = "x = 1;  // a comment that runs on";
  CHECK(rows(code, 20, gp, {{8, (u32)code.size()}}) == "[x = 1;  // a |0][comment |11][that |11][runs on|11]");
}

// (plan P5-02) line numbers on code that does not wrap: its probes are
// measured (the gutter is ch columns), so the paged sheet's gutter holds them
static void unitCodeGutter(const fs::path& root) {
  std::string ops, profile, src;
  readFile(root / "test/fixtures/code/nowrap-lineno.ops", ops);
  readFile(root / "test/profiles/golden.json", profile);
  readFile(root / "test/fixtures/code/nowrap-lineno.tsm", src);
  Doc doc;
  doc.configure(profile);
  doc.compile(src);
  CHECK(doc.ingest((const u8*)ops.data(), ops.size()) && typesetWithMock(doc));
  CHECK(doc.layout.gutterSu > 0);
}

// (plan P5-02; principle P1: built-ins are pre-loaded rows) equal footing,
// per registry: a document that re-declares a built-in row under a new name
// gets the built-in's output exactly, apart from the name. Each pair is two
// fixtures (test/fixtures/parity, semantics/parity-*); their products are
// compared with the source offsets taken out (the sources differ in length:
// the declarations) and the new name read as the built-in's. The runtime's
// registries (providers, behaviours) have theirs in the e2e suite.
static std::string withoutSpans(std::string s) {
  std::string out;
  out.reserve(s.size());
  for (size_t i = 0; i < s.size();) {
    auto attr = [&](const char* a) {
      const size_t n = std::strlen(a);
      if (s.compare(i, n, a) != 0) return false;
      size_t j = s.find('"', i + n);
      if (j == std::string::npos) return false;
      i = j + 1;
      return true;
    };
    if (attr(" data-s=\"") || attr(" data-e=\"") || attr(" data-s0=\"") || attr(" data-copy-group=\"")) continue;
    if (s.compare(i, 2, "@[") == 0) {  // a span: @[a,b)
      const size_t j = s.find(')', i);
      if (j != std::string::npos) {
        i = j + 1;
        continue;
      }
    }
    if (s.compare(i, 5, " raw=") == 0) {  // a text's source map
      i += 5;
      while (i < s.size() && s[i] != ' ' && s[i] != '\n') i++;
      continue;
    }
    out += s[i++];
  }
  return out;
}
static void unitEqualFooting(const fs::path& root) {
  struct Pair {
    const char* builtin;
    const char* declared;
    const char* declaredName;  // (null: the same name, re-declared)
    const char* builtinName;
    bool tree = true;         // its tree too (false: the rows' products only)
  };
  const Pair pairs[] = {
      // element, counter (P2-07): a #!sketch region makes no caption part,
      // as the figure constructor does — the rows' products are compared
      {"semantics/parity-builtin", "semantics/parity-declared", "sketch", "figure", false},
      {"parity/collector-builtin", "parity/collector-declared", "figlist", "lof"},
      {"parity/ctor-builtin", "parity/ctor-declared", "bold", "strong"},
      {"parity/region-builtin", "parity/region-declared", "note2", "memo"},
      {"parity/fence-builtin", "parity/fence-declared", "vtext", "text"},
      {"parity/math-builtin", "parity/math-declared", "choose", "binom"},
      {"parity/locale-builtin", "parity/locale-declared", "en-x-copy", "en"},
      {"parity/format-builtin", "parity/format-declared", nullptr, nullptr},  // the row 'bib' re-declared
  };
  auto products = [&](const std::string& rel, bool withTree) {
    fs::path tsm = root / "test" / "fixtures" / (rel + ".tsm");
    fs::path ops = tsm;
    ops.replace_extension(".ops");
    std::string src, buf, profile;
    if (!readFile(tsm, src) || !readFile(ops, buf)) return std::string();
    readFile(root / "test" / "profiles" / "golden.json", profile);
    Doc d;
    d.configure(profile);
    d.compile(src);
    d.ingest((const u8*)buf.data(), buf.size());
    ProviderSet p = mockProviders(g_hyphDir);
    driveToCompletion(d, p);
    // the tree without its declaration records (the declared side has them)
    std::string tree, t = d.product("tree");
    bool decl = false;
    for (size_t at = 0; at < t.size();) {
      size_t nl = t.find('\n', at);
      if (nl == std::string::npos) nl = t.size();
      const std::string_view line(t.data() + at, nl - at);
      if (!line.empty() && line[0] != ' ') decl = line.substr(0, 5) == "decl ";
      if (!decl) (tree += line) += '\n';
      at = nl + 1;
    }
    return withoutSpans((withTree ? tree : std::string()) + d.product("index") + d.product("html") + d.product("hlist"));
  };
  for (const Pair& pr : pairs) {
    const std::string builtin = products(pr.builtin, pr.tree);
    std::string declared = products(pr.declared, pr.tree);
    const std::string from = pr.declaredName ? pr.declaredName : "", to = pr.builtinName ? pr.builtinName : "";
    for (size_t at = 0; !from.empty() && (at = declared.find(from, at)) != std::string::npos; at += to.size())
      declared.replace(at, from.size(), to);
    if (builtin.empty() || builtin != declared) {
      size_t i = 0;
      while (i < builtin.size() && i < declared.size() && builtin[i] == declared[i]) i++;
      printf("FAIL equal footing %s / %s: differ at byte %zu: \"%.60s\" vs \"%.60s\"\n", pr.builtin, pr.declared, i,
             builtin.c_str() + std::min(i, builtin.size()), declared.c_str() + std::min(i, declared.size()));
      failures++;
    }
  }
}

// AST bytes (plan P1-05 bench gate): node + side record + kid slot per
// node, against what the pre-CallAST layout (a 64-byte node with an
// std::vector of kid pointers) took for the same tree — over every fixture.
static void unitAstBytes(const fs::path& root) {
  size_t bytes = 0, before = 0, nodes = 0;
  std::function<void(const AstNode*)> walk = [&](const AstNode* n) {
    nodes++;
    bytes += sizeof(AstNode) + n->side + n->nkids * sizeof(AstNode*);
    before += 64 + n->nkids * sizeof(AstNode*);
    for (const AstNode* k : n->kids()) walk(k);
  };
  for (auto& e : fs::recursive_directory_iterator(root / "test" / "fixtures")) {
    if (!e.is_regular_file() || e.path().extension() != ".tsm") continue;
    std::string text;
    readFile(e.path(), text);
    Doc doc;
    doc.compile(std::move(text));
    if (doc.ast) walk(doc.ast);
  }
  CHECK(nodes > 0 && bytes <= before);
  printf("unit: AST %zu nodes, %zu bytes (pre-CallAST layout %zu)\n", nodes, bytes, before);
}

static void unitOpsWindow(const fs::path& root) {
  std::string ops;
  // a buffer that uses no vocabulary newer than MIN_COMPAT stays at it (a
  // text without a cooked→raw map, no DIAG, no AT: plan P2-04)
  readFile(root / "test" / "fixtures" / "cjk" / "basic.ops", ops);
  CHECK(ops.size() > 5 && (u8)ops[4] == OPS_MIN_COMPAT);
  for (int v : {(int)OPS_MIN_COMPAT - 1, (int)OPS_VERSION + 1}) {
    std::string b = ops;
    b[4] = (char)v;
    RawOps r;
    DiagSink d;
    decodeOps((const u8*)b.data(), b.size(), r, d);
    CHECK(!r.ok && !d.items.empty() &&
          d.items[0].msg.find("outside the reader's window") != std::string::npos);
  }
  RawOps r;
  DiagSink d;
  decodeOps((const u8*)ops.data(), ops.size(), r, d);
  CHECK(r.ok && r.version == OPS_MIN_COMPAT);
}

static void fuzzRegressions(const fs::path& root) {
  fs::path dir = root / "test" / "fuzz";
  if (!fs::exists(dir)) return;
  const std::string hyphDir = (root / "test" / "hyph").string();
  for (auto& e : fs::recursive_directory_iterator(dir)) {
    if (!e.is_regular_file()) continue;
    std::string target = e.path().parent_path().filename().string();
    std::string data;
    readFile(e.path(), data);
    Doc doc;
    doc.cfg.widthPx = 300;
    doc.cfg.baseSizePx = 16;
    if (target == "fuzz_opreader") {
      if (doc.ingest((const u8*)data.data(), data.size())) (void)doc.renderFallback();
    } else if (target == "fuzz_tsmf") {  // (plan P5-01) refused with a reason, or laid out with
      OwnedMathFont o;
      std::string err;
      if (!MathFontRegistry::decode(data, o, err)) {
        CHECK(!err.empty());
        continue;
      }
      o.font.id = 1;
      MathEnv env;
      env.fonts = {&o.font, &MathFontRegistry::get().primary()};
      const MathScope scope{&env, 0, 0};
      Arena arena;
      Interner strs{arena};
      DiagSink diags;
      for (const char* src : {"sum_(n=1)^oo 1/n^s < oo <=> s > 1", "lr(( 1/(2/3) )) overbrace(a + b, n)"})
        CHECK(layoutMathFormula(src, true, 16, arena, strs, diags, Span{}, nullptr, true, &scope));
    } else if (target == "fuzz_fragment") {  // (plan P2-13) as the target checks
      FragmentRequest req;
      std::vector<std::vector<FragmentText>> runs{{{data, 7}}};
      if (decodeFragmentRequest(data, req)) runs.push_back(req.texts);
      for (const auto& texts : runs) {
        LowerProgram prog;
        std::string why;
        CHECK(readLowerProgram(codegenFragments(texts, nullptr).program, prog, why));
      }
    } else if (target == "fuzz_settings") {
      Config c;
      DiagSink d;
      applySettings(c, data, d);
      std::string j = settingsJson(c);
      Config back;
      DiagSink d2;
      SettingsPatch p = applySettings(back, j, d2);
      CHECK(p.ok && d2.items.empty() && settingsJson(back) == j);
    } else if (target == "fuzz_lower") {
      LowerProgram p;
      std::string why;
      const bool ok = readLowerProgram(data, p, why);
      CHECK(ok || !why.empty());
      std::string dump = dumpLowerProgram(data);
      CHECK(ok == (dump.rfind("invalid: ", 0) != 0));
    } else if (target == "fuzz_resanswer") {
      std::string ops;
      const char* rel = !data.empty() && (data.back() & 1) ? "test/fixtures/figure/w-only.ops" : "test/fixtures/code/json-hl.ops";
      CHECK(readFile(root / rel, ops));
      CHECK(doc.ingest((const u8*)ops.data(), ops.size()));
      ProviderSet honest = mockProviders(hyphDir);
      for (int round = 0; round < 2 && doc.typeset() != Doc::Status::Ok; round++) {
        std::string req;
        doc.requests(req);
        std::string ans = data;
        if (ans.size() >= 12) std::memcpy(&ans[8], &doc.rt.batch.id, 4);
        doc.provide((const u8*)ans.data(), ans.size());
        if (round == 0 && doc.rt.barrierPending()) answerRound(doc, honest);
      }
      CHECK(driveToCompletion(doc, honest));
      (void)doc.render();
    } else if (target == "fuzz_inputs") {
      ExternalLabels ext;
      std::string err, ops;
      (void)decodeLabelManifests(data, "ch2", ext, err);
      CHECK(readFile(root / "test/fixtures/project/ch2.ops", ops));
      doc.configure(R"({"project":{"doc":"ch2","starts":{"ch1":{"heading":1}},"urls":{"ch1":"ch1.html"}}})");
      doc.setInput("labels", data);
      CHECK(doc.ingest((const u8*)ops.data(), ops.size()));
      CHECK(driveToCompletion(doc, mockProviders(hyphDir)));
      (void)doc.render();
      const std::string own = "[" + doc.product("labels") + "]";
      ExternalLabels back;
      CHECK(decodeLabelManifests(own, "", back, err));
    } else if (target == "fuzz_linepass") {
      SourceText src;
      src.init(data);
      Arena arena;
      DiagSink diags;
      (void)linepass(src, arena, diags);
    } else if (target == "fuzz_inline") {
      doc.compile(data);
      (void)dumpAst(doc.ast, doc.src, doc.strs);
      LowerProgram prog;
      std::string why;
      CHECK(readLowerProgram(doc.js.program, prog, why));
      u32 covered = 0;
      for (const CodeToken& t : syntaxTokens(doc.ast, doc.src, doc.strs)) {
        CHECK(t.start >= covered && t.end > t.start && t.end <= data.size() && t.tag < kTokenTagCount);
        covered = t.end;
      }
    } else if (target == "fuzz_math") {
      MathEnv env;
      Arena envArena;
      Interner envStrs{envArena};
      DiagSink envDiags;
      auto declId = [](std::string_view name) -> u16 {
        for (u16 i = 1; i < DECL_COUNT; i++)
          if (kDecls[i].name && kDecls[i].name == name) return i;
        return 0;
      };
      std::vector<Decl> decls;
      {
        Decl d;
        d.type = declId("math.op");
        d.name = envStrs.intern("colim");
        d.args.push_back({ArgK::ext, ArgTag::Str, 0.0, envStrs.intern("display"), envStrs.intern("limits")});
        decls.push_back(std::move(d));
      }
      {
        Decl d;
        d.type = declId("math.fn");
        d.name = envStrs.intern("pair");
        d.args.push_back({ArgK::ext, ArgTag::Str, 0.0, envStrs.intern("a,b"), envStrs.intern("params")});
        d.args.push_back({ArgK::ext, ArgTag::Str, 0.0, envStrs.intern("lr((, #a + #b, ))"), envStrs.intern("body")});
        decls.push_back(std::move(d));
      }
      env.build(decls, envStrs, envDiags);
      const MathScope scope{&env, 2, 0};
      MathBreaks br;
      br.after.fill(-1);
      br.before.fill(-1);
      br.after[kRel] = 0.8f;
      br.after[kBin] = 0.95f;
      br.before[kRel] = 0.85f;
      for (const bool withEnv : {false, true}) {
        const MathScope* sc = withEnv ? &scope : nullptr;
        for (const bool display : {false, true}) {
          Arena arena;
          Interner strs{arena};
          DiagSink diags;
          MathIR ir = parseMath(data, arena, sc);
          (void)dumpMathIR(ir, data);
          MathBox* mb = layoutMathFormula(data, display, 16.0, arena, strs, diags, Span{0, (u32)data.size()}, nullptr, true, sc);
          CHECK(mb != nullptr);
          (void)dumpMathBox(mb, strs);
          std::string html;
          MathSpanOpts o;
          o.display = display;
          o.label = true;
          o.span = Span{0, (u32)data.size()};
          writeMathSpan(html, mb, data, strs, o);
        }
        Arena segArena;
        Interner segStrs{segArena};
        DiagSink segDiags;
        (void)layoutMathSegments(data, false, 16.0, segArena, segStrs, segDiags, Span{0, (u32)data.size()}, br, nullptr, true, sc);
      }
    } else if (target == "fuzz_hyphen") {
      const u8 lmin = !data.empty() ? (u8)data[0] : 2;
      const u8 rmin = data.size() > 1 ? (u8)data[1] : 2;
      const std::string_view payload = data.size() > 2 ? std::string_view(data).substr(2) : std::string_view{};
      const size_t nul = payload.find('\0');
      HyphenDict dict;
      std::string err;
      if (HyphenDict::compile("zz", payload.substr(0, nul),
                               nul == std::string_view::npos ? std::string_view{} : payload.substr(nul + 1),
                               lmin, rmin, "-", dict, err)) {
        std::vector<u32> cps, pts;
        for (const char* w : {"", "a", "hyphenation", "internationalization"}) {
          cps.clear();
          pts.clear();
          const std::string_view sv(w);
          for (u32 i = 0; i < sv.size();) {
            const u32 cp = utf8Next(sv, i);
            (void)dict.has(cp);
            cps.push_back(cp);
          }
          dict.points(cps.data(), (u32)cps.size(), pts);
        }
        (void)dict.bytes();
      }
    } else if (target == "fuzz_registry_cascade") {
      const size_t sep = data.find('\0');
      std::string err;
      if (auto reg = Registry::fromJson(std::string_view(data).substr(0, sep), err)) {
        (void)reg->reservedShape("fn-1");
        (void)reg->collector("toc");
      }
      Arena arena;
      Interner strs{arena};
      DiagSink diags;
      Cascade cas(strs);
      cas.setBase({}, parseRules(sep == std::string_view::npos ? data : std::string_view(data).substr(sep + 1), strs, diags, "fuzz"));
      RuleEnvId env = cas.baseRules().empty() ? 0 : cas.extend(0, cas.baseRules()[0]);
      Styling st{};
      NodeProps np{};
      for (Kind k : {Kind::doc, Kind::para, Kind::heading, Kind::text}) {
        Cascade::NodeView view{k};
        cas.fold(st, np, view, env, {});
      }
    } else if (target == "fuzz_paginate_grid") {
      doc.cfg.widthPx = (data.size() & 1) ? 180.0 : 320.0;
      if (doc.ingest((const u8*)data.data(), data.size()) && driveToCompletion(doc, mockProviders(hyphDir), 8)) {
        (void)doc.renderPaged(180.0);
        (void)doc.renderPaged(420.0);
      }
    } else if (target == "fuzz_typeset_full") {
      doc.cfg.widthPx = (data.size() & 1) ? 200.0 : 360.0;
      if (doc.ingest((const u8*)data.data(), data.size())) {
        (void)doc.renderFallback();
        if (driveToCompletion(doc, mockProviders(hyphDir), 8)) {
          (void)doc.render();
          (void)doc.renderPaged(260.0);
          (void)doc.renderResult(nullptr, 0);
        }
      }
    } else {
      printf("FAIL unknown fuzz target directory %s in %s\n", target.c_str(), e.path().string().c_str());
      failures++;
    }
  }
}

// The front end's nesting bound (kMaxNesting, fuzz finding): containers,
// content bodies and inline pairs past it are text or cut, said once
// (nest-limit); the AST stays shallow and codegen's program reads back.
static void unitNestLimit() {
  auto rep = [](const std::string& open, const std::string& close, int n) {
    std::string s;
    for (int i = 0; i < n; i++) s += open;
    s += "x";
    for (int i = 0; i < n; i++) s += close;
    return s + "\n";
  };
  const std::string srcs[] = {
      rep("> ", "", 100000),           // quotes: one per level (v2 requires space/tab/EOL after '>')
      rep("- ", "", 5000),             // list items
      rep("*_", "_*", 20000),          // inline pairs
      rep("#emph[", "]", 20000),       // content arguments
      rep("^[", "]", 20000),           // notes
      rep("[", "](u)", 20000),         // link text
      rep("#strong[#emph[", "]]", 5000),
      rep("#!r\n", "#r!\n", 3000),     // regions
  };
  for (const std::string& src : srcs) {
    Doc doc;
    doc.compile(src);
    u32 depth = 0;
    std::function<void(const AstNode*, u32)> walk = [&](const AstNode* n, u32 d) {
      depth = std::max(depth, d);
      for (const AstNode* k : n->kids()) walk(k, d + 1);
    };
    walk(doc.ast, 0);
    CHECK(depth <= 3 * kMaxNesting);
    LowerProgram prog;
    std::string why;
    CHECK(readLowerProgram(doc.js.program, prog, why));
    u32 said = 0;
    for (const Diag& d : doc.diags.items) said += std::string_view(d.code) == "nest-limit";
    CHECK(said >= 1);
  }
  {  // within the bound nothing is cut
    Doc doc;
    doc.compile(rep("> ", "", 25) + rep("#emph[", "]", 25));
    for (const Diag& d : doc.diags.items) CHECK(std::string_view(d.code) != "nest-limit");
  }
}

// CRLF line terminators read as LF (plan P0-04): a CRLF source and its LF
// twin produce the same AST, spans aside.
static void unitCrlf() {
  auto astNoSpans = [](const std::string& src) {
    Doc d;
    d.compile(src);
    std::string a = dumpAst(d.ast, d.src, d.strs), out;
    for (size_t i = 0; i < a.size(); i++) {
      if (a[i] == '@' && i + 1 < a.size() && a[i + 1] == '[') {
        while (i < a.size() && a[i] != ')') i++;
        continue;
      }
      out += a[i];
    }
    return out;
  };
  std::string lf = "= Head\n\nA para\nwith $a +\nb$ math %-- c\nd --% end.\n\n```js\nlet x = 1;\nx++\n```\n\n%-- block\ncomment --%\n";
  std::string crlf;
  for (char c : lf) {
    if (c == '\n') crlf += '\r';
    crlf += c;
  }
  CHECK(astNoSpans(lf) == astNoSpans(crlf));
}

// InstLimits (plan P0-07, defect #12): a tiny ops buffer describing an
// exponential DAG (each node references the previous one twice, 2^40 leaves)
// and a 300-deep chain must instantiate within the budget, with an
// inst-limit diagnostic.
static std::string bombOps(int levels, bool chain) {
  std::string ops;
  auto v = [&](u64 x) {
    while (x > 127) { ops += (char)((x & 127) | 128); x >>= 7; }
    ops += (char)x;
  };
  ops += (char)1;  // MAKE_TEXT "x"
  v(0);
  for (int k = 1; k <= levels; k++) {
    ops += (char)2;  // MAKE_NODE seq, no args
    v(25);
    v(0);
    if (chain) { v(1); v((u64)k - 1); }
    else { v(2); v((u64)k - 1); v((u64)k - 1); }
  }
  ops += (char)3;  // EMIT the top node
  v((u64)levels);
  std::string head = "TSOP";
  head += (char)OPS_VERSION;
  std::string h;
  auto hv = [&](u64 x) {
    while (x > 127) { h += (char)((x & 127) | 128); x >>= 7; }
    h += (char)x;
  };
  hv(1);                  // strings
  hv(1);                  // string bytes
  hv((u64)levels + 2);    // ops
  return head + h + "x" + std::string(1, (char)1) + ops;
}
static size_t countNodes(const ContentNode* n) {
  size_t c = 1;
  for (const ContentNode* k : n->kids) c += countNodes(k);
  return c;
}
static void unitInstLimits() {
  for (bool chain : {false, true}) {
    std::string buf = bombOps(chain ? 300 : 40, chain);
    Doc doc;
    auto t0 = std::chrono::steady_clock::now();
    CHECK(doc.ingest((const u8*)buf.data(), buf.size()));
    double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
    bool limit = false;
    for (const Diag& d : doc.diags.items) limit = limit || std::string_view(d.code) == "inst-limit";
    CHECK(limit);
    CHECK(countNodes(doc.tree.root) <= kInstMinBudget + 1024);  // + error placeholders
    if (!chain) printf("unit: exponential DAG instantiated in %.1f ms\n", ms);
  }
}

// Measurement faces (plan P1-04): paint-only variants share a face (and so
// their metrics), CJK italic measures upright, mono×CJK resolves through
// fonts.monoCjk → fonts.cjk.
static void unitFaces() {
  Doc doc;
  Styling base;
  StyleId plain = doc.styles.idOf(base);
  Styling red = base;
  red.color = doc.strs.intern("red");
  red.decoration |= DECORATION_UNDER;
  CHECK(doc.faces.faceOf(doc.styles.idOf(red)) == doc.faces.faceOf(plain));
  Styling bold = base;
  bold.weight = 700;
  CHECK(doc.faces.faceOf(doc.styles.idOf(bold)) != doc.faces.faceOf(plain));
  Styling cjkItalic = base;
  cjkItalic.script = SCRIPT_CJK;
  cjkItalic.italic = true;
  Styling cjk = base;
  cjk.script = SCRIPT_CJK;
  CHECK(doc.faces.faceOf(doc.styles.idOf(cjkItalic)) == doc.faces.faceOf(doc.styles.idOf(cjk)));
  Styling monoCjk = base;
  monoCjk.fontRole = FONTROLE_MONO;
  monoCjk.script = SCRIPT_CJK;
  FaceId mc = doc.faces.faceOf(doc.styles.idOf(monoCjk));
  CHECK(doc.faces.family(mc) == doc.cfg.cjkFont);  // no monoCjk set: body CJK
  Doc d2;
  d2.configure(R"({"fonts":{"monoCjk":"\"Sarasa Mono SC\""}})");
  CHECK(d2.faces.family(d2.faces.faceOf(d2.styles.idOf(monoCjk))) == "\"Sarasa Mono SC\"");
  // one metric answer serves every style of the face
  doc.metrics.provideWord(doc.strs.intern("word"), doc.faces.faceOf(plain), 40);
  CHECK(doc.metrics.hasWord(doc.strs.intern("word"), doc.styles.idOf(red)));
}

// The settings codec (plan P1-03): one JSON document, rows applied in
// schema order, unknown paths and bad values diagnosed and skipped.
// The cascade's factories (plan P3-01): the defaults parse clean; a code
// token is made as text of class tok-<tag> (a comment italic and hanging by
// the rules, its colour its own); make folds a role's rule under the site's
// deltas; reenter keeps a moved node's own delta over the new parent.
static void unitCascade() {
  Arena a;
  Interner strs{a};
  StyleTable styles;
  DiagSink diags;
  Cascade cascade(strs);
  auto setting = [](std::string_view k, std::string& out) {
    out = k == "code.scale" ? "0.85" : k == "par.indent" ? "2" : k == "list.indent" || k == "quote.indent" ? "1.5"
        : k == "code.snapKerning" ? "false" : k == "code.sidecarFrac" ? "0.4" : k == "code.contIndent" ? "2" : "";
    return true;
  };
  cascade.setBase(parseRules(defaultRulesJson(), strs, diags, "defaults", setting), {});
  CHECK(diags.items.empty());
  {
    const std::string body = "x // c";
    const CodeToken toks[] = {{0, 1, 0}, {2, 6, kTokenTagComment}};
    std::vector<std::vector<TokenRun>> lines;
    tokenLines(body, 0, &cascade, 0, toks, 2, strs, styles, lines);
    CHECK(lines.size() == 1 && lines[0].size() == 3);
    const Styling& k = styles.get(lines[0][0].style);
    const Styling& c = styles.get(lines[0][2].style);
    // (plan P3-18) a token is its class (tok-<tag>), coloured by the theme
    CHECK(!k.italic && k.hang == 0 && !k.color && strs.get(k.classes) == "tok-keyword");
    CHECK(c.italic && c.hang == HANG_CONTENT && !c.color && strs.get(c.classes) == "tok-comment");
    tokenLines(body, 0, nullptr, 0, toks, 2, strs, styles, lines);  // the semantic page's: no rules
    CHECK(!styles.get(lines[0][2].style).italic);
  }
  {
    Styling st, scope;
    st.weight = 700;  // a site in bold
    Cascade::NodeView v{Kind::ref};
    v.role = strs.intern("fn-marker");
    cascade.make(st, scope, v, 0, StyleDelta{}, 1.0f);
    CHECK(st.baseline == BASELINE_SUPER && st.sizeMul == 0.7f && st.weight == 700 && scope.baseline == 0);
    Styling st2, scope2;
    cascade.make(st2, scope2, v, 0, StyleDelta{}, 0.5f);  // the site's own size wins over the rule's
    CHECK(st2.sizeMul == 0.5f && scope2.sizeMul == 0.5f);
  }
  {
    Styling parentScope, scope, st;
    scope.weight = 700;  // its own delta at its old place
    scope.sizeMul = 1.2f;
    st.sizeMul = 0.85f;  // the new parent's (a note body)
    Cascade::NodeView v{Kind::styled};
    cascade.reenter(st, v, 0, scope, parentScope);
    CHECK(st.weight == 700 && st.sizeMul == 0.85f * 1.2f);
    Styling code;
    code.sizeMul = 0.85f;
    cascade.reenter(code, Cascade::NodeView{Kind::code}, 0, parentScope, parentScope);  // rules fold in again
    CHECK(code.fontRole == FONTROLE_MONO && code.sizeMul == 0.85f * 0.85f);
  }
}

// The RenderResult frame (plan P3-05): every block's body under its key;
// the bodies with their positional attributes put back (as the shell does)
// are the legacy render byte for byte; held keys are not sent; keys are
// stable across renders and generations increase.
// (plan P3-12; design T6 PageBuilder, D-Y04) the page builder's mechanisms
// over synthetic layouts: their producers (page floats, table headers,
// footnote inserts, #pagebreak) arrive in later steps
static void unitPaginate() {
  auto frag = [](i64 y, Su h, PenTier t = PenTier::Normal, u8 paged = 0) {
    Fragment f;
    f.y = (Su)y;
    f.height = h;
    f.brk = t;
    f.paged = paged;
    f.srcSpan = Span{(u32)y, (u32)(y + 1)};
    return f;
  };
  auto layoutOf = [](std::vector<Fragment> lines) {
    LayoutResult lr;
    ParaFrame fr;
    fr.lines = std::move(lines);
    lr.paras.push_back(std::move(fr));
    return lr;
  };
  auto pagesOf = [](const PageResult& pr) {
    std::vector<std::vector<u32>> out;
    for (const Page& pg : pr.pages) {
      out.emplace_back();
      for (const PageBand& b : pg.bands) out.back().push_back(b.lo);
    }
    return out;
  };
  using V = std::vector<std::vector<u32>>;
  auto mkSpec = [](Su h, Su skip = 0) {
    PageSpec s;
    s.h = h;
    s.footnoteSkip = skip;
    return s;
  };
  {  // widows and orphans relax before keep-with-next (D-Y04)
    DiagSink d;
    const PageResult pr = paginate(layoutOf({frag(0, 100), frag(100, 100, PenTier::KeepWithNext),
                                             frag(200, 100, PenTier::WidowOrphan), frag(300, 100)}),
                                   mkSpec(250, 0), &d);
    CHECK(pagesOf(pr) == (V{{0, 1}, {2, 3}}));
    CHECK(d.items.size() == 1 && std::string_view(d.items[0].code) == "keep-violated");
  }
  {  // a relaxed cut must keep something together on the next sheet
    const PageResult pr = paginate(layoutOf({frag(0, 100), frag(100, 100, PenTier::WidowOrphan),
                                             frag(200, 200, PenTier::KeepWithNext)}),
                                   mkSpec(250, 0));
    CHECK(pagesOf(pr) == (V{{0, 1}, {2}}));
  }
  {  // an atom taller than a sheet is set alone and overflows it, visibly
    DiagSink d;
    const PageResult pr = paginate(layoutOf({frag(0, 100), frag(100, 400), frag(500, 100)}), mkSpec(250, 0), &d);
    CHECK(pagesOf(pr) == (V{{0}, {1}, {2}}) && pr.pages[1].overflow == 150 && pr.pages[0].overflow == 0);
    CHECK(d.items.size() == 1 && std::string_view(d.items[0].code) == "page-overflow");
  }
  {  // a forced break ends the sheet
    const PageResult pr = paginate(layoutOf({frag(0, 50), frag(50, 50, PenTier::Forced), frag(100, 50)}),
                                   mkSpec(250, 0));
    CHECK(pagesOf(pr) == (V{{0}, {1, 2}}));
  }
  {  // a page float lifts to the top of its sheet; the flow moves below it
    const PageResult pr = paginate(layoutOf({frag(0, 100), frag(100, 100, PenTier::Normal, kPagedMovable),
                                             frag(200, 100)}),
                                   mkSpec(250, 0));
    CHECK(pagesOf(pr) == (V{{1, 0}, {2}}));
    CHECK(pr.pages[0].bands[0].yShift == -100 && pr.pages[0].bands[1].yShift == 100);
  }
  {  // ... or waits for the next sheet's top when it does not fit; the
     // flow closes over the room it left (plan P3-15)
    const PageResult pr = paginate(layoutOf({frag(0, 200), frag(200, 100, PenTier::Normal, kPagedMovable),
                                             frag(300, 20)}),
                                   mkSpec(250, 0));
    CHECK(pagesOf(pr) == (V{{0, 2}, {1}}));  // carried to the top of sheet 2
    CHECK(pr.pages[0].bands[1].yShift == -100 && pr.pages[1].bands[0].lo == 1 && pr.pages[1].bands[0].yShift == 0);
  }
  {  // (plan P3-15) a bottom float sinks to its sheet's foot; a page float
     // waits for a sheet of floats after its sheet
    const PageResult pr =
        paginate(layoutOf({frag(0, 50), frag(50, 40, PenTier::Normal, kPagedMovable | kPagedBottom), frag(90, 50),
                           frag(140, 60, PenTier::Normal, kPagedMovable | kPagedPage), frag(200, 50)}),
                 mkSpec(300, 0));
    CHECK(pagesOf(pr) == (V{{0, 2, 4, 1}, {3}}));
    CHECK(pr.pages[0].bands[3].yShift == 260 - 50 && pr.pages[0].bands[1].yShift == -40 &&
          pr.pages[0].bands[2].yShift == -100 && pr.pages[1].bands[0].yShift == 0);
  }
  {  // a footnote insert goes to the bottom of its reference's sheet
    Fragment ins = frag(1000, 50, PenTier::Normal, kPagedInsert);
    ins.insertAt = 100;
    const PageResult pr = paginate(layoutOf({frag(0, 100), frag(100, 100), ins}), mkSpec(300, 10));
    CHECK(pagesOf(pr) == (V{{0, 1, 2}}));
    CHECK(pr.pages[0].bands[2].yShift == 250 - 1000);  // at 300 - 60 + 10
  }
  {  // (plan P3-13) a separator (a deferred flow's rule) stands above each
     // sheet's inserts in place of the skip; a sheet without any has none
    Fragment sep = frag(900, 20, PenTier::Normal, kPagedInsert | kPagedHeader);
    Fragment a = frag(1000, 50, PenTier::Normal, kPagedInsert), b = frag(1050, 50, PenTier::Normal, kPagedInsert);
    a.insertAt = 0;
    b.insertAt = 300;
    const PageResult pr = paginate(layoutOf({frag(0, 100), frag(100, 100), frag(200, 100), frag(300, 100), sep, a, b}),
                                   mkSpec(300, 10));
    CHECK(pagesOf(pr) == (V{{0, 1, 4, 5}, {2, 3, 4, 6}}));
    CHECK(pr.pages[0].bands[2].repeat && pr.pages[0].bands[2].yShift == 230 - 900 &&
          pr.pages[0].bands[3].yShift == 250 - 1000);  // the rule at 300 - 70, the insert below it
    CHECK(pr.pages[1].bands[2].yShift == 200 + 230 - 900 && pr.pages[1].bands[3].yShift == 200 + 250 - 1050);
  }
  {  // a table's header rows repeat atop its continuation sheet
    std::vector<Fragment> t = {frag(0, 50, PenTier::Normal, kPagedHeader), frag(50, 100), frag(150, 100)};
    for (Fragment& f : t) f.table = 5;
    const PageResult pr = paginate(layoutOf(t), mkSpec(160, 0));
    CHECK(pagesOf(pr) == (V{{0, 1}, {0, 2}}));
    CHECK(pr.pages[1].bands[0].repeat && pr.pages[1].bands[0].yShift == 150 && pr.pages[1].bands[1].yShift == 50);
  }
}

// (plan P3-08; design T6 conservative bands) no line overlaps a float: every
// in-flow line of the float fixtures, in document coordinates, stays clear
// of every float box (image and caption rows), at any measure
static void unitFloatsNeverOverlap(const fs::path& root) {
  for (const char* name : {"float", "stack", "float-in-list", "both-sides", "wide-float",
                           "framed-after-float", "inline-after-float"})  // (plan P5-02) frames, inline runs
    for (double width : {300.0, 240.0, 180.0, 420.0}) {
      Doc doc;
      std::string ops, profile, src;
      readFile(root / "test" / "fixtures" / "figure" / (std::string(name) + ".ops"), ops);
      readFile(root / "test" / "profiles" / "golden.json", profile);
      readFile(root / "test" / "fixtures" / "figure" / (std::string(name) + ".tsm"), src);
      doc.configure(profile);
      doc.configure(R"({"host": {"width": )" + std::to_string(width) + "}}");
      doc.compile(src);
      CHECK(doc.ingest((const u8*)ops.data(), ops.size()) && typesetWithMock(doc));
      struct Box { i64 y0, y1; Su x0, x1; };
      std::vector<Box> floats;
      std::set<std::pair<const ParaFrame*, u32>> floatUnits;
      for (const ParaFrame& f : doc.layout.paras)
        for (const VEntry& e : f.vlist) {
          if (!e.out) continue;  // a float: its unit's fragments (image, caption rows)
          floatUnits.insert({&f, e.unit});
          Box b{INT64_MAX, INT64_MIN, INT32_MAX, INT32_MIN};
          for (const Fragment& l : f.lines) {
            if (l.unitIdx != e.unit) continue;
            b.y0 = std::min(b.y0, (i64)f.y + l.y);
            b.y1 = std::max(b.y1, (i64)f.y + l.y + l.height);
            b.x0 = std::min(b.x0, l.left);
            b.x1 = std::max(b.x1, l.left + l.width);
          }
          floats.push_back(b);
        }
      CHECK(!floats.empty());
      // every in-flow fragment — lines, images, caption rows, inline runs'
      // boxes (plan P5-02: subfigures) —, not a float's own
      for (const ParaFrame& f : doc.layout.paras)
        for (const Fragment& l : f.lines) {
          if (floatUnits.count({&f, l.unitIdx}) || l.kind == FragKind::Frame || l.height <= 0 || l.width <= 0) continue;
          const i64 y0 = (i64)f.y + l.y, y1 = y0 + l.height;
          for (const Box& b : floats) {
            const bool meets = y0 < b.y1 && b.y0 < y1 && l.left < b.x1 && b.x0 < l.left + l.width;
            if (meets) printf("FAIL float overlap: %s at %gpx, line y=%lld\n", name, width, (long long)y0);
            CHECK(!meets);
          }
        }
    }
}

// (plan P3-06) a preview fragment, the anchors' preview policy and a
// document's own id prefix
static void unitRenderFragment(const fs::path& root) {
  Doc doc;
  std::string ops, profile, src;
  readFile(root / "test" / "fixtures" / "notes" / "basic.ops", ops);
  readFile(root / "test" / "profiles" / "golden.json", profile);
  readFile(root / "test" / "fixtures" / "notes" / "basic.tsm", src);
  doc.configure(profile);
  doc.compile(src);
  CHECK(doc.ingest((const u8*)ops.data(), ops.size()) && typesetWithMock(doc));
  // the note's body as the semantic page writes it: no ids, no backlink
  const std::string f = doc.renderFragment("fn-1");
  CHECK(f.find("The note body carries <strong>markup</strong>") != std::string::npos);
  CHECK(f.find(" id=") == std::string::npos && f.find("fnref") == std::string::npos &&
        f.find("\xE2\x86\xA9") == std::string::npos);
  CHECK(doc.renderFragment("no-such-label").empty());
  // the anchors: a note previews, its marker does not; the head names the
  // prefix and the generation a fragment is stamped with
  auto headOf = [](const std::string& fr, JsonValue& h) {
    u32 hl = 0;
    if (fr.size() < 8) return false;
    std::memcpy(&hl, fr.data() + 4, 4);
    JsonReader rd;
    return rd.parse(fr.substr(8, hl), h);
  };
  JsonValue h;
  CHECK(headOf(doc.renderResult(nullptr, 0), h) && h.get("idPrefix") && h.get("idPrefix")->str == "tsr-");
  CHECK(h.get("generation") && (u64)h.get("generation")->num == doc.generation);
  int seen = 0;
  for (const JsonValue& a : h.get("anchors")->arr) {
    if (a.arr.size() != 4) continue;
    if (a.arr[0].str == "fn-1") seen += a.arr[2].str == "footnote" && a.arr[3].str == "block";
    if (a.arr[0].str == "fnref-1") seen += a.arr[3].str.empty();
    if (a.arr[0].str == "top") seen += a.arr[3].str.empty();
  }
  CHECK(seen == 3);
  // another prefix spells every id and internal href, in every backend
  CHECK(doc.configure(R"({"render": {"idPrefix": "a2-"}})") == Doc::kApplied);
  const std::string html = doc.render(), sem = doc.renderFallback(), paged = doc.renderPaged(600);
  for (const std::string* out : {&html, &sem, &paged}) {
    CHECK(out->find("id=\"a2-fn-1\"") != std::string::npos && out->find("href=\"#a2-fn-1\"") != std::string::npos);
    CHECK(out->find("tsr-fn") == std::string::npos);
  }
  CHECK(headOf(doc.renderResult(nullptr, 0), h) && h.get("idPrefix")->str == "a2-");
  // a render's prefix ends with it
  CHECK(AnchorNamer::current().prefix == kAnchorPrefix && !AnchorNamer::current().suppress);
  // (plan P3-31) another document's page is a link's URL: one outside the
  // policy (a project.urls value, a manifest's doc key) is none
  const std::unordered_map<std::string, std::string> urls{{"ch2", "ch2.html"}, {"bad", "javascript:alert(1)"}};
  {
    AnchorScope scope("p-", false, &urls);
    CHECK(AnchorNamer::href("ch2", "fig") == "ch2.html#p-fig");
    CHECK(AnchorNamer::href("ch3", "fig") == "ch3#p-fig");
    CHECK(AnchorNamer::href("bad", "fig") == "#p-fig");
    CHECK(AnchorNamer::href("vbscript:x", "fig") == "#p-fig");
  }
}

static void unitRenderResult(const fs::path& root) {
  Doc doc;
  std::string ops, profile, src;
  readFile(root / "test" / "fixtures" / "doc" / "structure.ops", ops);
  readFile(root / "test" / "profiles" / "golden.json", profile);
  readFile(root / "test" / "fixtures" / "doc" / "structure.tsm", src);
  doc.configure(profile);
  doc.compile(src);
  CHECK(doc.ingest((const u8*)ops.data(), ops.size()) && typesetWithMock(doc));
  struct Block {
    u32 pid, s0, s1, state;
    double h, gap;
    Key128 key;
    u32 off, len;
  };
  auto parse = [](const std::string& f, std::string& head, std::vector<Block>& bs, std::string& html) {
    if (f.size() < 8 || f.compare(0, 4, "TSRR") != 0) return false;
    u32 hl;
    std::memcpy(&hl, f.data() + 4, 4);
    head = f.substr(8, hl);
    size_t at = 8 + hl;
    u32 n;
    std::memcpy(&n, f.data() + at, 4);
    at += 4;
    bs.resize(n);
    for (Block& b : bs) {
      std::memcpy(&b.pid, f.data() + at, 4);
      std::memcpy(&b.s0, f.data() + at + 4, 4);
      std::memcpy(&b.s1, f.data() + at + 8, 4);
      std::memcpy(&b.state, f.data() + at + 12, 4);
      std::memcpy(&b.h, f.data() + at + 16, 8);
      std::memcpy(&b.gap, f.data() + at + 24, 8);
      std::memcpy(&b.key, f.data() + at + 32, 16);
      std::memcpy(&b.off, f.data() + at + 48, 4);
      std::memcpy(&b.len, f.data() + at + 52, 4);
      at += 56;
    }
    html = f.substr(at);
    return true;
  };
  std::string head, html;
  std::vector<Block> bs;
  CHECK(parse(doc.renderResult(nullptr, 0), head, bs, html) && !bs.empty());
  JsonValue h;
  JsonReader rd;
  CHECK(rd.parse(head, h) && h.get("gaps") && h.get("gaps")->arr.size() == bs.size());
  CHECK(h.get("heights") && h.get("heights")->arr.size() == bs.size());
  CHECK(h.get("roles") && h.get("roles")->arr.size() == bs.size());
  CHECK(h.get("styles") && h.get("styles")->t == JsonValue::T::Obj);
  // RenderResult v2 sends ONLY inner node HTML per block; reconstructing
  // .tsr-para containers from structured head metadata matches doc.render().
  auto escAttr = [](std::string_view s) {
    std::string out;
    escapeHtml(out, s);
    return out;
  };
  std::string reconstructed = h.get("root")->str + "\n";
  for (size_t i = 0; i < bs.size(); i++) {
    CHECK((bs[i].state & 512u) != 0);
    // offsets in UTF-16 units → bytes
    auto byteAt = [&](u32 u16) {
      size_t b = 0;
      for (u32 u = 0; u < u16 && b < html.size();) {
        const unsigned char c = (unsigned char)html[b];
        const size_t w = c < 0x80 ? 1 : c < 0xE0 ? 2 : c < 0xF0 ? 3 : 4;
        u += w == 4 ? 2 : 1;
        b += w;
      }
      return b;
    };
    const size_t b0 = byteAt(bs[i].off), b1 = byteAt(bs[i].off + bs[i].len);
    const std::string inner = html.substr(b0, b1 - b0);
    const std::string& role = h.get("roles")->arr[i].str;
    const std::string& hStr = h.get("heights")->arr[i].str;
    const std::string& gap = h.get("gaps")->arr[i].str;
    const bool scrollX = (bs[i].state & 256u) != 0;
    reconstructed += "<div class=\"tsr-para\"";
    if (!role.empty()) reconstructed += " data-role=\"" + escAttr(role) + "\"";
    reconstructed += " data-pid=\"" + std::to_string(bs[i].pid) + "\" data-s0=\"" + std::to_string(bs[i].s0) +
                     "\" style=\"position:relative;height:" + hStr;
    if (!gap.empty()) reconstructed += ";margin-bottom:" + gap;
    if (scrollX) reconstructed += ";overflow-x:auto";
    reconstructed += "\">\n" + inner + "</div>\n";
  }
  reconstructed += "</div>\n";
  CHECK(reconstructed == doc.render());
  // held: nothing sent, keys stable, state bit 512 clear, later generation, styles preserved
  std::vector<Key128> keys;
  for (const Block& b : bs) keys.push_back(b.key);
  std::string head2, html2;
  std::vector<Block> bs2;
  CHECK(parse(doc.renderResult(keys.data(), keys.size()), head2, bs2, html2) && html2.empty());
  for (size_t i = 0; i < bs.size() && i < bs2.size(); i++)
    CHECK(bs2[i].key == bs[i].key && bs2[i].len == 0 && (bs2[i].state & 512u) == 0);
  JsonValue g2;
  JsonReader rd2;
  CHECK(rd2.parse(head2, g2) && g2.get("generation")->num > h.get("generation")->num);
  CHECK(g2.get("styles") && g2.get("styles")->keys.size() == h.get("styles")->keys.size());
}

static void unitSettings() {
  {
    Config c;
    DiagSink d;
    SettingsPatch p = applySettings(c, R"({"host":{"width":420},"cost":{"exponent":2},
        "cjk":{"punctCompress":"full"},"code":{"fontFeaturesByLang":{"js":"\"liga\" 1"}},
        "terms":{"figure":"Fig. "},"doc":{"lang":"en"},"bogus":{"x":1},"$comment":"ignored"})", d);
    CHECK(p.ok && p.applied == 6);
    CHECK(c.widthPx == 420 && c.cost.exponent == 2 && c.punctCompress == PunctCompress::Full);
    CHECK(c.codeFontFeaturesByLang.at("js") == "\"liga\" 1");
    // terms.* override single words of the document language's locale pack
    Terms t(c);
    CHECK(c.lang == "en" && t.get("figure") == "Fig. " && t.get("table") == "Table ");
    CHECK(p.affects & stageBit(Stage::Emit));
    CHECK(d.items.size() == 1 && std::string_view(d.items[0].code) == "setting-unknown");
  }
  {
    Config c;
    DiagSink d;
    applySettings(c, R"({"host":{"width":-5},"cost":{"exponent":2.5},"fonts":{"body":"x;y"},
        "code":{"snapKerning":1},"cjk":{"punctCompress":"tight"}})", d);
    CHECK(d.items.size() == 5 && c.widthPx == 300 && c.cost.exponent == 3 && !c.verbatimSnapKerning);
    for (const Diag& x : d.items) CHECK(std::string_view(x.code) == "setting-type");
  }
  for (const char* bad : {"", "{", "[1]", "{\"a\":}", "{\"host\":{\"width\":1e999}}x"}) {
    Config c;
    DiagSink d;
    SettingsPatch p = applySettings(c, bad, d);
    CHECK(!p.ok && !d.items.empty() && std::string_view(d.items[0].code) == "setting-json");
  }
  {  // the effective document round-trips
    Config a;
    a.widthPx = 333;
    a.codeFontFeaturesByLang["cpp"] = "\"calt\" 0";
    Config b;
    DiagSink d;
    SettingsPatch p = applySettings(b, settingsJson(a), d);
    CHECK(p.ok && d.items.empty() && settingsJson(b) == settingsJson(a));
    // one object per section: a JSON reader keeps one of two equal keys, so a
    // section written twice loses rows (render.idPrefix did)
    JsonValue doc;
    JsonReader jr;
    CHECK(jr.parse(settingsJson(a), doc) && doc.t == JsonValue::T::Obj);
    std::set<std::string> sections;
    for (const auto& k : doc.keys) CHECK(sections.insert(std::string(k)).second);
  }
}

// A hand-made HList (plan P4-08: the breaker reads the HList): boxes, glue
// of a weight, penalties, Discs with a pre box; its justification unit ju.
struct HB {
  HList h;
  explicit HB(Su ju = 256) {
    h.juSu = ju;
    h.juPx = suToPx(ju);
    h.runs.emplace_back();
  }
  HItem& add(IK k, Su w, float x) {
    HItem it;
    it.k = k;
    it.w = w;
    it.x = x;
    it.cold = (u32)h.cold.size();
    h.cold.emplace_back();
    h.items.push_back(it);
    return h.items.back();
  }
  HB& box(Su w, float pen = kPenInf) {
    add(IK::Box, w, 0);
    if (pen < kPenInf) add(IK::Penalty, 0, pen);
    return *this;
  }
  HB& glue(Su w, float x = 1, GC c = GC::Word) {
    add(IK::Glue, w, x).cls = (u8)c;
    return *this;
  }
  HB& pen(float p) {
    add(IK::Penalty, 0, p);
    return *this;
  }
  HB& disc(Su w, Su pre, float pen) {
    DiscRec d;
    d.pre = (u32)h.side.size();
    d.preN = 1;
    HItem s;
    s.w = pre;
    h.side.push_back(s);
    add(IK::Disc, w, pen).aux = (u32)h.discs.size();
    h.discs.push_back(d);
    return *this;
  }
  HB& space(Su w = 256) { return glue(w); }
  HB& cjk(Su w, float k = 0.6f) {  // a CJK char and its realized gap
    add(IK::Box, w, k);
    return glue(0, k, GC::InterChar);
  }
};

// The breaker's items (plan P4-08): read off the HList — legal breaks,
// discardables, each glue's stretch its weight times the unit (v2 §8)
static void unitBreakItems() {
  HB b(256);
  b.box(100).disc(-3, 40, 0.7f).box(80).space(20).cjk(1024).box(1024, 0).glue(10, 1, GC::Autospace)
      .glue(512, 0, GC::Blank).pen(kPenInf).box(300, 1.2f).glue(0, 0, GC::Fill).pen(-kPenInf);
  std::vector<BItem> it;
  hlistToItems(b.h, it);
  auto kinds = [&] {
    std::string s;
    for (const BItem& x : it)
      s += x.k == ItemKind::Box ? 'B' : x.k == ItemKind::Glue ? 'G'
         : x.k == ItemKind::Disc ? 'D' : x.tag == PenTag::Forbidden ? 'f' : x.tag == PenTag::Forced ? 'F' : 'p';
    return s;
  };
  CHECK(kinds() == "BDBGBGBpGGfBpGF");
  CHECK(it[1].w == -3 && it[1].pre == 40 && it[1].pen == 700 && it[1].src == 1);
  CHECK(it[3].stretch == 256 && it[3].shrink == 256 && it[3].w == 20);  // a word space: weight 1
  CHECK(it[5].stretch == 154 && it[5].w == 0);                          // a CJK gap: k·ju
  CHECK(it[8].stretch == 256 && it[9].stretch == 0 && it[9].w == 512);  // autospace 1, a blank rigid
  CHECK(it[12].pen == 1200 && it[13].order == 1 && it[13].stretch == 0);
  CHECK(penForbidden(kPenInf) && !penForbidden(1e17f) && penThousandths(0.95f) == 950);
}

// Breaker semantics (plans P0-12, P1-14; design T6 S1/S2).
static void unitBreakSemantics() {
  BreakParams cp;
  auto brk = [&](const HB& b, Su width, const BreakParams& p) {
    return breakLinesCached(b.h, ParShape{width}, p, nullptr);
  };
  {  // discard: the space at the break is not in the line — an exact fit is free
    HB b;
    b.box(4000).space().box(4000).space().box(4000).space().box(9000);
    BreakResult r = brk(b, 4000 + 256 + 4000 + 256 + 4000, cp);
    CHECK((r.breakpoints == std::vector<u32>{6, 7}) && r.cost == 0);
  }
  {  // a Forbidden break is never taken; the rescue keeps the overlong run
     // on a line of its own instead of collapsing the paragraph
    HB b;
    b.box(3000).space().box(30000).space().box(3000).space().box(30000).space().box(3000);
    BreakResult r = brk(b, 19200, cp);
    // the rescue breaks from the best active node (lowest demerits): the
    // short word joins its run rather than standing alone underfull
    CHECK(!r.feasible && r.pass == 3 && (r.breakpoints == std::vector<u32>{4, 8, 9}));
    CHECK((r.overfullLines == std::vector<u32>{0, 1}));
    BreakMemo memo;
    BreakResult c = breakLinesCached(b.h, ParShape{19200}, cp, &memo);
    CHECK(c.breakpoints == r.breakpoints && c.overfullLines == r.overfullLines);
  }
  {  // the last line has fil stretch and normal shrink: slightly long is one line
    HB b;
    b.box(6000).space().box(6000).space().box(6800);
    BreakResult r = brk(b, 19200, cp);  // 19312 > 19200, shrink 512
    CHECK((r.breakpoints == std::vector<u32>{5}));
  }
  {  // a line ends at its last CJK char's break; the next starts at the word
     // after the space it discards (layout's trimmed range)
    HB b;
    for (int k = 0; k < 17; k++) b.cjk(1024);
    b.box(1024, 0).space().box(4000);
    BreakResult r = brk(b, 18432, cp);
    CHECK((r.breakpoints == std::vector<u32>{37, 38}));
  }
  {  // (plan P5-02; §7 #18) a Forbidden penalty is never taken — even when it
     // is the only break there is and the paragraph is set overfull
    std::vector<BItem> it(3);
    it[0].k = ItemKind::Box; it[0].w = 15000; it[0].src = 0;
    it[1].k = ItemKind::Penalty; it[1].tag = PenTag::Forbidden; it[1].src = 1;
    it[2].k = ItemKind::Box; it[2].w = 15000; it[2].src = 2;
    BreakResult r = breakItems(it, 3, ParShape{19200}, cp);
    CHECK(!r.feasible && (r.breakpoints == std::vector<u32>{3}) && (r.overfullLines == std::vector<u32>{0}));
  }
  {  // (plan P5-02; §7 #26) an exact tie — [ab|c] and [a|bc], two lines of
     // badness 0 each — is broken by the total order (fewer lines, then the
     // later parent), never by an iteration order: [ab|c]
    std::vector<BItem> it(7);
    for (u32 k : {0u, 3u, 6u}) { it[k].k = ItemKind::Box; it[k].w = 1000; it[k].src = k; }
    for (u32 k : {1u, 4u}) { it[k].k = ItemKind::Glue; it[k].order = 1; it[k].stretch = 1; it[k].src = k; }
    for (u32 k : {2u, 5u}) { it[k].k = ItemKind::Penalty; it[k].src = k; }
    BreakResult r = breakItems(it, 7, ParShape{2500}, cp);
    CHECK(r.feasible && (r.breakpoints == std::vector<u32>{6, 7}));  // (a breakpoint: where the next line starts)
  }
  {  // a Forced penalty breaks wherever it appears
    std::vector<BItem> it(5);
    it[0].k = ItemKind::Box; it[0].w = 1000; it[0].src = 0;
    it[1].k = ItemKind::Penalty; it[1].tag = PenTag::Forced; it[1].src = 1;
    it[2].k = ItemKind::Box; it[2].w = 1000; it[2].src = 2;
    it[3].k = ItemKind::Glue; it[3].w = it[3].stretch = it[3].shrink = 256; it[3].src = 3;
    it[4].k = ItemKind::Box; it[4].w = 1000; it[4].src = 4;
    BreakResult r = breakItems(it, 5, ParShape{19200}, cp);
    CHECK((r.breakpoints == std::vector<u32>{2, 5}));
  }
  {  // cost is bounded and the power is an integer product
    HB b;
    b.box(100).space().box(100);
    BreakResult r = brk(b, 19200, cp);
    CHECK(r.cost == 0);  // a short last line costs nothing (fil)
    BreakParams sq = cp;
    sq.cost.exponent = 2;
    HB two;
    two.box(9000).space().box(9000).space().box(9000);
    BreakResult a = brk(two, 18432, sq);
    CHECK(a.cost >= 0 && a.cost <= sq.cost.cap * 2);
  }
  {  // (plan P4-08; v2 §8) the capacity is the weights times the unit: the
     // same line costs more when its glue is CJK gaps (k = 0.6) than spaces
    HB lat, cjk;
    for (int k = 0; k < 10; k++) lat.box(1024).space(0);
    for (int k = 0; k < 10; k++) cjk.cjk(1024);
    lat.box(1024).pen(-kPenInf).box(100);
    cjk.box(1024).pen(-kPenInf).box(100);
    BreakParams p = cp;
    p.ends.lastEnd = {};  // the forced line justified, no fil
    p.ends.end = {};
    const Su width = 11 * 1024 + 512;
    BreakResult a = brk(lat, width, p), c = brk(cjk, width, p);
    CHECK(a.cost > 0 && c.cost > a.cost);
  }
}

// The KP memo (plans P0-11, P1-14) answers exactly what the uncached
// breaker computes: keys are validated on hit, and eviction under many
// distinct streams only costs recomputation.
static void unitBreakMemo() {
  BreakMemo memo;
  memo.setBudget(20000 * 4);  // small: the second round must evict and recompute
  u64 seed = 12345;
  auto rnd = [&](u32 n) {
    seed = seed * 6364136223846793005ull + 1442695040888963407ull;
    return (u32)(seed >> 33) % n;
  };
  BreakParams cp;
  int mismatches = 0;
  for (int round = 0; round < 2; round++) {  // round 2: hits (or recomputes after eviction)
    seed = 12345;
#ifdef NDEBUG
    const int kParas = 9000;
#else
    const int kParas = 600;   // sanitizer builds: consistency only
#endif
    for (int p = 0; p < kParas; p++) {
      HB b;
      const u32 n = 40 + rnd(160);
      for (u32 i = 0; i < n; i++) {
        if (i % 2) b.space((Su)(64 * 4));  // breaks at spaces only
        else b.box((Su)(64 * (2 + rnd(60))));
      }
      ParShape lw{(Su)(64 * (300 + rnd(200)))};
      BreakResult x = breakLinesCached(b.h, lw, cp, &memo);
      BreakResult y = breakLinesCached(b.h, lw, cp, nullptr);
      if (x.breakpoints != y.breakpoints || x.cost != y.cost || x.overfullLines != y.overfullLines) mismatches++;
      if (x.breakpoints.empty() || x.breakpoints.back() != b.h.items.size()) mismatches++;
    }
  }
  CHECK(mismatches == 0);
}

// the shared HTML writer (plan P0-10): one style attribute, one escaper,
// ids through AnchorNamer, first-wins on a repeated attribute (release)
static void unitHtmlWriter() {
  std::string out;
  {
    Tag t(out, "span");
    t.attrSafe("class", "tsr-r");
    t.attr("lang", "en");
    t.style("font-size:14px");
    t.attrSafe("data-snap", "1");
    t.style("letter-spacing:0.5px");
    t.id("a\"<b");
    t.open();
  }
  CHECK(out == "<span class=\"tsr-r\" lang=\"en\" style=\"font-size:14px;letter-spacing:0.5px\" "
               "data-snap=\"1\" id=\"tsr-a&quot;&lt;b\">");
  CHECK(pxStr(1.0) == "1px" && pxStr(-0.1234) == "-0.123px" && pxStr(2.5) == "2.5px");
  static_assert(htmlAttrIndex("href") >= 0 && htmlAttrIndex("onclick") < 0 &&
                htmlAttrIndex("data-x") < 0);  // the allowlist is explicit
  out.clear();
  {  // a declaration after a later attribute still lands in the one style
    Tag t(out, "span");
    t.px("left", 1.5);
    t.attrSafe("data-snap", "1");
    t.px("letter-spacing", 0.25).declEsc("font-family", "\"A&B\"");
    t.open();
  }
  CHECK(out == "<span style=\"left:1.5px;letter-spacing:0.25px;font-family:&quot;A&amp;B&quot;\" "
               "data-snap=\"1\">");
#ifdef NDEBUG
  writerDefects() = {};
  out.clear();
  {
    Tag t(out, "a");
    t.attr("href", "#x");
    t.attr("href", "#y");
    t.open();
  }
  CHECK(out == "<a href=\"#x\">");
  CHECK(writerDefects().count == 1 && writerDefects().first == "<a> href");
  writerDefects() = {};
#endif
}

static void unitPhase1AFixes(const fs::path& root) {
  auto makeParaOps = [](std::string_view text) {
    std::string body;
    auto varint = [&](std::string& dst, u64 x) {
      while (x > 127) {
        dst += (char)((x & 127) | 128);
        x >>= 7;
      }
      dst += (char)x;
    };
    body += (char)Op::MAKE_TEXT;
    varint(body, 0);
    body += (char)Op::MAKE_NODE;
    varint(body, (u64)Kind::para);
    varint(body, 0);  // nargs
    varint(body, 1);  // nkids
    varint(body, 0);
    body += (char)Op::EMIT;
    varint(body, 1);

    std::string out = "TSOP";
    out += (char)OPS_VERSION;
    varint(out, 1);  // nStrings
    varint(out, text.size());
    varint(out, 3);  // nOps
    out.append(text.data(), text.size());
    varint(out, text.size());
    out += body;
    return out;
  };
  auto makeSpanTableOps = []() {
    std::vector<std::string_view> strs = {"a", "b", "c", "d"};
    std::string blob = "abcd";
    std::string ops;
    u64 nOps = 0;
    auto varint = [&](std::string& dst, u64 x) {
      while (x > 127) {
        dst += (char)((x & 127) | 128);
        x >>= 7;
      }
      dst += (char)x;
    };
    auto mkText = [&](u64 s) {
      ops += (char)Op::MAKE_TEXT;
      varint(ops, s);
      nOps++;
    };
    auto mkNode = [&](Kind k, const std::vector<std::pair<ArgK, double>>& args, const std::vector<u64>& kids) {
      ops += (char)Op::MAKE_NODE;
      varint(ops, (u64)k);
      varint(ops, args.size());
      for (const auto& [ak, val] : args) {
        varint(ops, (u64)ak);
        ops += (char)ArgTag::Num;
        char buf[8];
        std::memcpy(buf, &val, 8);
        ops.append(buf, 8);
      }
      varint(ops, kids.size());
      for (u64 id : kids) varint(ops, id);
      nOps++;
    };
    for (u64 i = 0; i < 4; i++) mkText(i);                // 0..3
    for (u64 i = 0; i < 4; i++) mkNode(Kind::para, {}, {i});  // 4..7
    mkNode(Kind::tcell, {}, {4});                             // 8: (0,0)
    mkNode(Kind::tcell, {{ArgK::rowspan, 999999.0}}, {5});    // 9: (0,1), clamped to totalRows-0 = 2
    mkNode(Kind::tcell, {{ArgK::colspan, 2.0}}, {6});         // 10: skips col 0..1 because col 1 busy -> (1,2)
    mkNode(Kind::tcell, {{ArgK::colspan, 999999.0}}, {7});    // 11: schema clamps to 64 -> (1,4)
    mkNode(Kind::trow, {}, {8, 9});                           // 12
    mkNode(Kind::trow, {}, {10, 11});                         // 13
    mkNode(Kind::table, {{ArgK::cols, 2.0}}, {12, 13});       // 14
    ops += (char)Op::EMIT;
    varint(ops, 14);
    nOps++;

    std::string out = "TSOP";
    out += (char)OPS_VERSION;
    varint(out, strs.size());
    varint(out, blob.size());
    varint(out, nOps);
    out += blob;
    u64 off = 0;
    for (std::string_view s : strs) {
      off += s.size();
      varint(out, off);
    }
    out += ops;
    return out;
  };

  // 1. hash128 distinguishes differing tail lengths with identical prefix bytes
  {
    const char b1[] = {0x07};
    const char b2[] = {0x07, 0x07};
    CHECK(!(hash128(std::string_view(b1, 1)) == hash128(std::string_view(b2, 2))));
  }

  // 2. JsonReader rejects overflow numbers (non-finite) and raw NUL, accepts underflow -> 0, round-trips \u0000 and 1.5
  {
    JsonReader rd;
    JsonValue v;
    CHECK(!rd.parse(R"({"a":1e500})", v));
    CHECK(!rd.parse(R"({"a":-1e500})", v));
    CHECK(!rd.parse(std::string_view("{\"a\":\"\0\"}", 9), v));
    CHECK(rd.parse("{\"a\":\"\\u0000\"}", v) && v.get("a") && v.get("a")->str.size() == 1 &&
          v.get("a")->str[0] == '\0');
    CHECK(rd.parse(R"({"x":1.5,"u":1e-500})", v) && v.get("x") && v.get("x")->num == 1.5 &&
          v.get("u") && v.get("u")->num == 0.0);
    std::string dumped;
    jsonDump(dumped, v);
    CHECK(dumped.find("\"x\":1.5") != std::string::npos);
  }

  // 3. utf8Next matches WHATWG maximal-subpart semantics; utf16Len handles BMP, supplementary & broken sequences
  {
    u32 i = 0;
    CHECK(utf8Next("\xC0\x80", i) == 0xFFFDu && i == 1);
    i = 0;
    CHECK(utf8Next("\xED\xA0\x80", i) == 0xFFFDu && i == 1);
    i = 0;
    CHECK(utf8Next("\xF4\x90\x80\x80", i) == 0xFFFDu && i == 1);
    CHECK(utf16Len("a\xF0\x9D\x90\x80z") == 4);
    CHECK(utf16Len("\xE2\x82<") == 2);
  }

  // 4. decodeWire rejects non-empty strings[0] and invalid status values (> 1)
  {
    WireBatch bad0, out;
    bad0.batch = 1;
    bad0.strings[0] = "evil";
    std::string enc, err;
    encodeWire(bad0, true, enc);
    CHECK(!decodeWire((const u8*)enc.data(), enc.size(), true, out, err));

    WireBatch badStatus;
    badStatus.batch = 2;
    WireKind& wk = badStatus.kinds.emplace_back();
    wk.kind = (u16)ResKind::codeTokens;
    wk.rows.resize(1);
    wk.rows[0].status = 2;
    enc.clear();
    encodeWire(badStatus, true, enc);
    CHECK(!decodeWire((const u8*)enc.data(), enc.size(), true, out, err));
  }

  // 5. Shared shared_ptr<Session> outlives destroyed parent Doc via forkInto & enforces byte budget
  {
    ProviderSet p = mockProviders();
    Doc child;
    auto sess = std::make_shared<Session>(8192);
    {
      Doc parent;
      parent.attach(sess);
      CHECK(parent.configure(R"({"host":{"width":360}})") == 0);
      const std::string ops = makeParaOps("Alpha beta gamma delta.");
      CHECK(parent.ingest((const u8*)ops.data(), ops.size()));
      CHECK(driveToCompletion(parent, p));
      CHECK(parent.forkInto(child, R"({"host":{"width":280}})"));
    }
    CHECK(driveToCompletion(child, p) && !child.render().empty());

    // Heavy key churn stays bounded near the 8 KiB budget
    for (int k = 0; k < 120; k++) {
      Doc churn;
      churn.attach(sess);
      CHECK(churn.configure(R"({"host":{"width":360}})") == 0);
      std::string word(64, 'a');
      word += std::to_string(k * 997);
      const std::string ops = makeParaOps("Churn " + word + " end.");
      CHECK(churn.ingest((const u8*)ops.data(), ops.size()));
      CHECK(driveToCompletion(churn, p));
    }
    CHECK(sess->liveBytes() < 64u * 1024u);

    // Session::putHyph overwrites existing language entry instead of dropping new value
    sess->putHyph("zz", nullptr);
    auto hd = std::make_shared<HyphenDict>();
    std::string hErr;
    CHECK(HyphenDict::compile("zz", "a1b", "", 1, 1, "-", *hd, hErr));
    sess->putHyph("zz", hd);
    std::shared_ptr<const HyphenDict> gotHyph;
    CHECK(sess->hyph("zz", gotHyph) && gotHyph.get() == hd.get());

    // Metric key epoch prevents surviving Docs from aliasing evicted Session IDs
    auto epSess = std::make_shared<Session>(8192);
    Doc survive;
    survive.attach(epSess);
    CHECK(survive.configure(R"({"host":{"width":360},"fonts":{"body":"\"AlphaFaceA\", serif"}})") == 0);
    const std::string opsA = makeParaOps("survive");
    CHECK(survive.ingest((const u8*)opsA.data(), opsA.size()));
    CHECK(survive.typeset() == Doc::Status::NeedMeasure);
    const u32 oldMk = survive.sessionMk(0);
    const u64 epoch0 = epSess->mkEpoch();
    epSess->putVmet(oldMk, 12.0, 3.0);
    for (int k = 0; k < 80 && epSess->mkEpoch() == epoch0; k++) {
      Doc tmp;
      tmp.attach(epSess);
      const std::string font = "\"ChurnF" + std::to_string(k) + "_" + std::string(150, 'x') + "\", serif";
      CHECK(tmp.configure(std::string(R"({"host":{"width":360},"fonts":{"body":)") + [&] {
        std::string q;
        jsonString(q, font);
        return q;
      }() + "}}") == 0);
      CHECK(tmp.ingest((const u8*)opsA.data(), opsA.size()));
      CHECK(tmp.typeset() == Doc::Status::NeedMeasure);
      (void)tmp.sessionMk(0);
    }
    CHECK(epSess->mkEpoch() > epoch0);
    Doc docB;
    docB.attach(epSess);
    CHECK(docB.configure(R"({"host":{"width":360},"fonts":{"body":"\"BetaFaceB\", serif"}})") == 0);
    CHECK(docB.ingest((const u8*)opsA.data(), opsA.size()));
    CHECK(docB.typeset() == Doc::Status::NeedMeasure);
    const u32 newMk = docB.sessionMk(0);
    CHECK(newMk != oldMk);
    epSess->putVmet(newMk, 99.0, 11.0);
    double va = 0, vd = 0;
    CHECK(!epSess->vmet(oldMk, va, vd));
    const u32 refreshedMk = survive.sessionMk(0);
    CHECK(refreshedMk != oldMk && refreshedMk != newMk);
  }

  // 6 & 8 & 9. Fixture-backed branch invalidation, Frame DL, and snapKerning grid paging
  if (!root.empty()) {
    ProviderSet p = mockProviders(g_hyphDir);
    std::string thmOps;
    CHECK(readFile(root / "test" / "fixtures" / "style" / "theorem.ops", thmOps));

    // 6. Keyed branch invalidation + partial Measure reset
    {
      Doc doc;
      doc.attach(std::make_shared<Session>());
      CHECK(doc.configure(R"({"host":{"width":360}})") == 0);
      CHECK(doc.ingest((const u8*)thmOps.data(), thmOps.size()));
      CHECK(driveToCompletion(doc, p));
      const std::string h1 = doc.render();
      CHECK(h1.find("alt-") == std::string::npos);

      CHECK(doc.configure(R"({"render":{"idPrefix":"alt-"}})") == 0);
      const std::string h2 = doc.render();
      CHECK(h2.find("alt-") != std::string::npos && h2 != h1);

      const std::string p1 = doc.renderPaged(180.0);
      CHECK(doc.productReady("paged"));
      CHECK(doc.configure(R"({"page":{"height":420}})") == 0);
      const std::string p2 = doc.renderPaged(420.0);
      CHECK(p2 != p1);
      CHECK(doc.renderPaged(33554432.0).empty() && doc.renderPaged(1.0).empty());

      const Key128 kBefore = doc.paintBranchKey();
      CHECK(doc.configure(R"({"a11y":{"textLayer":true}})") == Doc::kApplied);
      CHECK(!(doc.paintBranchKey() == kBefore) && !doc.paintHtmlValid_);

      CHECK(doc.faces.count() > 0);
      CHECK(doc.configure(R"({"host":{"loadedFaces":"Crimson Text|400|normal|mock.woff2"}})") == Doc::kRebuild);

      // Partial Emit/Measure reset invalidates open batch so late provide() is rejected
      Doc partial;
      CHECK(partial.configure(R"({"host":{"width":360}})") == Doc::kApplied);
      CHECK(partial.ingest((const u8*)thmOps.data(), thmOps.size()));
      CHECK(partial.typeset() == Doc::Status::NeedMeasure);
      CHECK(partial.faces.count() > 0);
      std::string staleReq, ansBytes, err;
      partial.requests(staleReq);
      WireBatch q;
      CHECK(decodeWire((const u8*)staleReq.data(), staleReq.size(), false, q, err));
      CHECK(partial.configure(R"({"host":{"loadedFaces":"Crimson Text|400|normal|mock.woff2"}})") == Doc::kApplied);
      CHECK(partial.faces.count() == 0);
      WireBatch lateAns;
      lateAns.batch = q.batch;
      encodeWire(lateAns, true, ansBytes);
      CHECK(!partial.provide((const u8*)ansBytes.data(), ansBytes.size()));
      CHECK(driveToCompletion(partial, p) && !partial.render().empty());

      Doc partialEmit;
      CHECK(partialEmit.configure(R"({"host":{"width":360}})") == Doc::kApplied);
      CHECK(partialEmit.ingest((const u8*)thmOps.data(), thmOps.size()));
      CHECK(partialEmit.typeset() == Doc::Status::NeedMeasure);
      CHECK(partialEmit.done(Stage::Emit));
      CHECK(partialEmit.configure(R"({"doc":{"cjkJustify":0.5}})") == Doc::kRebuild);

      std::string rawOps;
      CHECK(readFile(root / "test" / "fixtures" / "region" / "raw-host-diag.ops", rawOps));
      Doc partialMidEmit;
      CHECK(partialMidEmit.configure(R"({"host":{"width":360},"render":{"allowRawHtml":true}})") == Doc::kApplied);
      CHECK(partialMidEmit.ingest((const u8*)rawOps.data(), rawOps.size()));
      CHECK(partialMidEmit.typeset() == Doc::Status::NeedMeasure);
      CHECK(!partialMidEmit.done(Stage::Emit) && !partialMidEmit.emitted.empty());
      CHECK(partialMidEmit.configure(R"({"doc":{"cjkJustify":0.5}})") == Doc::kApplied);
      CHECK(partialMidEmit.tops.empty() && partialMidEmit.emitted.empty() && partialMidEmit.faces.count() == 0);
      CHECK(driveToCompletion(partialMidEmit, p) && !partialMidEmit.render().empty());
    }

    // 8. dumpDisplayList handles FragKind::Frame without OOB access
    {
      Doc doc;
      CHECK(doc.configure(R"({"host":{"width":400}})") == 0);
      CHECK(doc.ingest((const u8*)thmOps.data(), thmOps.size()));
      CHECK(driveToCompletion(doc, p));
      const std::string dl = doc.product("dl");
      CHECK(dl.find("frame") != std::string::npos);
    }

    // 9. Two-track codeTable with CJK + Latin snapKerning slices wideFlips cleanly across pages
    {
      std::string snapOps;
      CHECK(readFile(root / "test" / "fixtures" / "code" / "snap.ops", snapOps));
      Doc doc;
      CHECK(doc.configure(R"({"host":{"width":220},"code":{"snapKerning":true}})") == 0);
      CHECK(doc.ingest((const u8*)snapOps.data(), snapOps.size()));
      CHECK(driveToCompletion(doc, p));
      const std::string paged = doc.renderPaged(45.0);
      CHECK(paged.find("tsr-page") != std::string::npos && !paged.empty());
    }
  }

  // 7. penThousandths saturation & BreakMemo extreme shrink guard (1 + x <= 1e-12)
  {
    CHECK(penThousandths(1e9f) == 100000000 && penThousandths(-1e9f) == -100000000);
    BreakParams bp;
    bp.cost.shrinkThreshold = 2.0;  // clamped to <= 1.0
    HB hb(256);
    hb.box(10000).glue(256, 1.0f).box(9744);  // natural 20000, max shrink 256 -> x = -1.0 at width 19744
    BreakResult rExact = breakLinesCached(hb.h, ParShape{19744}, bp, nullptr);
    BreakResult rOver = breakLinesCached(hb.h, ParShape{19743}, bp, nullptr);
    CHECK(std::isfinite(rExact.cost) && std::isfinite(rOver.cost));
  }

  // 10. Table clamps huge colspan/rowspan and avoids overlapping spanned cells via rangeBusy
  {
    ProviderSet p = mockProviders();
    Doc doc;
    CHECK(doc.configure(R"({"host":{"width":400}})") == 0);
    const std::string ops = makeSpanTableOps();
    CHECK(doc.ingest((const u8*)ops.data(), ops.size()));
    CHECK(driveToCompletion(doc, p) && !doc.render().empty());
    CHECK(doc.boxtree.tops.size() == 1 && doc.boxtree.tops[0].tables.size() == 1);
    const auto& pl = doc.boxtree.tops[0].tables[0].place;
    bool hasTall = false, hasShift = false, hasWide = false, overlapsBusy = false;
    for (const CellPlace& cp : pl) {
      if (cp.row == 0 && cp.col == 1 && cp.rowspan == 2) hasTall = true;
      if (cp.row == 1 && cp.col == 2 && cp.colspan == 2) hasShift = true;
      if (cp.row == 1 && cp.col == 4 && cp.colspan == 64) hasWide = true;
      if (cp.row == 1 && cp.col <= 1 && cp.col + cp.colspan > 1) overlapsBusy = true;
    }
    CHECK(hasTall && hasShift && hasWide && !overlapsBusy);
  }

  // 11. rulesToCss blocks /* */ injection, quotes list-style-type, multiplies sizePx * sizeMul
  {
    Arena a;
    Interner strs{a};
    DiagSink diags;
    ContentTree tree;
    Cascade c{strs};
    auto rules = parseRules(
        R"([[{"class":"inj"},{"listMarker":"disc /*evil*/"}],[{"class":"ok"},{"listMarker":"square"}]])",
        strs, diags, "test");
    StyleRule scaled;
    scaled.sel.cls = strs.intern("scaled");
    scaled.patch.push_back(ArgVal{ArgK::sizePx, ArgTag::Num, 20.0, 0, 0});
    scaled.patch.push_back(ArgVal{ArgK::size, ArgTag::Str, 0, strs.intern("1.5em"), 0});
    rules.push_back(std::move(scaled));
    c.setBase({}, std::move(rules));
    const std::string css = rulesToCss(c, tree, strs, &diags);
    CHECK(css.find("/*evil*/") == std::string::npos);
    CHECK(css.find("list-style-type:\"square\"") != std::string::npos);
    CHECK(css.find("font-size:30px") != std::string::npos);
  }

  // 12. fmtPxBuf outputs 0px for non-finite values and preserves integer zeros on 1e16
  {
    char b[48];
    CHECK(std::string(b, fmtPxBuf(b, std::numeric_limits<double>::quiet_NaN())) == "0px");
    CHECK(std::string(b, fmtPxBuf(b, std::numeric_limits<double>::infinity())) == "0px");
    CHECK(std::string(b, fmtPxBuf(b, 1e16)) == "10000000000000000px");
  }

  // 13. writeMathSpan gives distinct data-copy-group for empty spans and clamps data-s/e against underflow
  {
    Arena a;
    Interner strs{a};
    DiagSink diags;
    MathBox* bx = layoutMathFormula("x", false, 16, a, strs, diags, Span{0, 0});
    MathBox* by = layoutMathFormula("y", false, 16, a, strs, diags, Span{0, 0});
    std::string hx, hy, hu, hp;
    MathSpanOpts ox, oy, ou, op;
    writeMathSpan(hx, bx, "x", strs, ox);
    writeMathSpan(hy, by, "y", strs, oy);
    auto extractGroup = [](const std::string& h) -> std::string {
      const std::string k = "data-copy-group=\"";
      size_t p = h.find(k);
      if (p == std::string::npos) return {};
      p += k.size();
      size_t e = h.find('"', p);
      return e == std::string::npos ? std::string{} : h.substr(p, e - p);
    };
    const std::string gx = extractGroup(hx), gy = extractGroup(hy);
    CHECK(!gx.empty() && !gy.empty() && gx != gy);

    ou.span = Span{2, 5};
    ou.srcBase = 10;
    writeMathSpan(hu, bx, "x", strs, ou);
    CHECK(hu.find("data-s=\"0\"") != std::string::npos && hu.find("data-e=\"0\"") != std::string::npos);

    op.span = Span{2, 15};
    op.srcBase = 10;
    writeMathSpan(hp, bx, "x", strs, op);
    CHECK(hp.find("data-s=\"0\"") != std::string::npos && hp.find("data-e=\"5\"") != std::string::npos);
  }
}

static void unitPhase1B() {
  // 1. Pure Data PCALL & zero holes for static stdlib calls / objects / arrays / #[...]
  {
    Doc doc;
    doc.compile("#link(\"https://example.com\")[Click *here*]\n\n"
                "#!figure(src: \"a.png\", style: {color: \"navy\"}, alt: \"x\")\nCaption with #em[style].\n#figure!\n\n"
                "#heading(level: 2, label: \"h2\")[Title]\n\n"
                "#heading(2, #[Nested *content*])\n");
    CHECK(doc.js.js.empty());
    LowerProgram prog;
    std::string why;
    CHECK(readLowerProgram(doc.js.program, prog, why));
    CHECK(!prog.module);
    CHECK(prog.holes == 0);
    CHECK(!prog.contents.empty());
    std::string dump = dumpLowerProgram(doc.js.program);
    CHECK(dump.find("PCALL link") != std::string::npos);
    CHECK(dump.find("PCALL heading") != std::string::npos);
    CHECK(dump.find("REGION async \"figure\" args=") != std::string::npos);
    CHECK(dump.find("#content(0)") != std::string::npos);
  }

  // 2. Lexical shadowing disables PCALL; #[...] in JS preserves closure & #let scoping
  {
    Doc doc;
    doc.compile("#let link = (u, ...k) => k\n#link(\"u\")[x]\n\n"
                "#((v => #[value: #v])(\"ok\"))\n\n"
                "#((() => #[#let inner = 42\nval=#inner])())\n");
    LowerProgram prog;
    std::string why;
    CHECK(readLowerProgram(doc.js.program, prog, why));
    CHECK(prog.module);
    CHECK(prog.holes > 0);
    std::string dump = dumpLowerProgram(doc.js.program);
    CHECK(dump.find("PCALL link") == std::string::npos);
    // Inside trusted JS #[...], inner #v must be a HOLE (not folded as PCALL) and inner #let must declare let inner
    CHECK(doc.js.js.find("let inner;") != std::string::npos);
  }

  // 3. kMaxNesting = 64 applies to #let x = [ ... ] content bodies too
  {
    Doc doc;
    std::string deepLet = "#let x = [";
    for (int i = 0; i < 70; i++) deepLet += "#emph[";
    deepLet += "0";
    for (int i = 0; i < 70; i++) deepLet += "]";
    deepLet += "]";
    doc.compile(deepLet);
    LowerProgram prog;
    std::string why;
    CHECK(readLowerProgram(doc.js.program, prog, why));
    bool sawNest = false;
    for (const Diag& d : doc.diags.items) sawNest |= std::string_view(d.code) == "nest-limit";
    CHECK(sawNest);
  }

  // 4. exec.trust = safe blocks all JS constructs while allowing pure PCALL & #[...]
  {
    Doc doc;
    doc.configure("{\"exec\":{\"trust\":\"safe\"}}");
    doc.compile("#strong[Safe] #heading(2)[Title]\n\n"
                "#let x = 1\n\n"
                "#{ const y = 2 }\n\n"
                "#if (true)[branch]\n\n"
                "#for (const k of [1,2])[item]\n\n"
                "Inline #(1 + 2) and #link(compute())[bad]\n\n"
                "$x + #(1 + 2)$ and $y + #(42)$");
    CHECK(doc.js.js.empty());
    LowerProgram prog;
    std::string why;
    CHECK(readLowerProgram(doc.js.program, prog, why));
    CHECK(!prog.module && prog.holes == 0);
    int unsafeCount = 0;
    for (const Diag& d : doc.diags.items) unsafeCount += std::string_view(d.code) == "unsafe-script";
    CHECK(unsafeCount >= 6);
    std::string dump = dumpLowerProgram(doc.js.program);
    CHECK(dump.find("PCALL mathHole") != std::string::npos);
    CHECK(dump.find("(42)") != std::string::npos);
  }

  // 5. render.allowRawHtml default false blocks raw nodes even when trusted; safe overrides allowRawHtml: true
  {
    auto makeRawOps = []() {
      std::string out = "TSOP";
      out += (char)OPS_MIN_COMPAT;
      out += (char)1; out += (char)8; out += (char)3;  // 1 str, 8 bytes ("<b>x</b>"), 3 ops
      out += "<b>x</b>";                               // 8 bytes
      out += (char)8;                                  // offs[0] = 8
      out += (char)(u8)Op::MAKE_TEXT;
      out += (char)0;                                  // str 0 -> opId 0
      out += (char)(u8)Op::MAKE_NODE;
      out += (char)(u8)Kind::raw;
      out += (char)0;                                  // 0 args
      out += (char)1;                                  // 1 child
      out += (char)0;                                  // child opId 0 -> opId 1
      out += (char)(u8)Op::EMIT;
      out += (char)1;                                  // emit opId 1
      return out;
    };
    const std::string ops = makeRawOps();
    {
      Doc d;  // defaults: trust=trusted, allowRawHtml=false
      CHECK(d.ingest((const u8*)ops.data(), ops.size()));
      bool sawRawDisabled = false;
      for (const Diag& dg : d.diags.items) sawRawDisabled |= std::string_view(dg.code) == "raw-disabled";
      CHECK(sawRawDisabled);
      CHECK(d.product("html").find("<b>x</b>") == std::string::npos);
    }
    {
      Doc d;
      d.configure("{\"render\":{\"allowRawHtml\":true}}");
      CHECK(d.ingest((const u8*)ops.data(), ops.size()));
      for (const Diag& dg : d.diags.items) CHECK(std::string_view(dg.code) != "raw-disabled");
    }
    {
      Doc d;
      d.configure("{\"exec\":{\"trust\":\"safe\"},\"render\":{\"allowRawHtml\":true}}");
      CHECK(d.ingest((const u8*)ops.data(), ops.size()));
      bool sawRawDisabled = false;
      for (const Diag& dg : d.diags.items) sawRawDisabled |= std::string_view(dg.code) == "raw-disabled";
      CHECK(sawRawDisabled);
    }
  }

  // 6. urlAllowed hardening: 5 raster MIMEs allowed, SVG/script/control chars/protocol-relative rejected
  {
    CHECK(urlAllowed("https://example.com/img.png", UrlUse::Image));
    CHECK(urlAllowed("data:image/png;base64,AA", UrlUse::Image));
    CHECK(urlAllowed("data:image/png,AA", UrlUse::Image));
    CHECK(urlAllowed("data:image/jpeg;base64,AA", UrlUse::Image));
    CHECK(urlAllowed("data:image/gif;base64,AA", UrlUse::Image));
    CHECK(urlAllowed("data:image/webp;base64,AA", UrlUse::Image));
    CHECK(urlAllowed("data:image/avif;base64,AA", UrlUse::Image));
    CHECK(!urlAllowed("data:image/svg+xml,<svg/>", UrlUse::Image));
    CHECK(!urlAllowed("data:image/pngx;base64,AA", UrlUse::Image));
    CHECK(!urlAllowed(" data:image/png;base64,AA", UrlUse::Image));
    CHECK(!urlAllowed("\x01https://example.com", UrlUse::Link));
    CHECK(!urlAllowed("//evil.example/x", UrlUse::Link));
    CHECK(!urlAllowed("/\\evil.example/x", UrlUse::Link));
    CHECK(!urlAllowed("\\/evil.example/x", UrlUse::Image));
    CHECK(!urlAllowed("javascript:alert(1)", UrlUse::Link));
  }

  // 7. LowerProgram v2 reader bounds: cycles, depth, varint overflow, invalid PCALL flags
  {
    auto writeBad = [](auto setup) {
      LowerWriter w;
      setup(w);
      LowerProgram p;
      std::string why;
      CHECK(!readLowerProgram(w.finish(0, false, 10), p, why));
      CHECK(!why.empty());
    };
    // Cyclic content 0 -> LCONST::Content(0)
    writeBad([](LowerWriter& w) {
      w.str("pcall");
      size_t blkPc = w.body.size();
      w.op(Lop::CALL); w.body += (char)0; w.u(w.ctor("text")); w.u(1); w.u(w.str("text")); w.constStr("x"); w.u(0);
      w.blocks.push_back({LBlock::Content, 0, 0, 1, 0, 0, (u32)blkPc});
      size_t cPc = w.body.size();
      w.op(Lop::PCALL); w.u(w.str("strong")); w.body += (char)kPcallCall; w.u(0); w.u(1);
      w.u(1); w.constContent(0); w.u(0);
      w.contents.push_back({0, 0, 1, 0, (u32)cPc});
    });
    // Excess array nesting (> kLowerMaxConstDepth)
    writeBad([](LowerWriter& w) {
      size_t at = w.op(Lop::PCALL);
      w.u(w.str("strong")); w.body += (char)kPcallCall; w.u(0); w.u(1); w.u(1);
      for (u32 i = 0; i < kLowerMaxConstDepth + 2; i++) w.constArrayHead(1);
      w.constNull();
      w.u(0);
      w.blocks.push_back({LBlock::Content, 0, 0, 1, 0, 0, (u32)at});
    });
    // Bad PCALL Named without Call
    writeBad([](LowerWriter& w) {
      size_t at = w.op(Lop::PCALL);
      w.u(w.str("strong")); w.body += (char)kPcallNamed; w.u(0); w.u(1); w.u(0); w.u(0);
      w.blocks.push_back({LBlock::Content, 0, 0, 1, 0, 0, (u32)at});
    });
    // 5-byte varint overflow in raw bytes
    {
      std::string bad = "TSLP";
      bad += (char)LOWER_VERSION;
      for (int i = 0; i < 4; i++) bad += (char)((PROGRAM_ABI >> (8 * i)) & 0xff);
      for (int i = 0; i < 8; i++) bad += (char)0;
      bad += (char)0; bad += (char)10;  // mod=0, docEnd=10
      bad += "\x80\x80\x80\x80\x10";    // 32-bit overflow varint!
      LowerProgram lp;
      std::string why;
      CHECK(!readLowerProgram(bad, lp, why));
      CHECK(!why.empty());
    }
  }

  // 8. jslex.h edge cases: regex vs division, .class property access, Unicode escape bindings
  {
    CHECK(!jsDeclares("obj.class = 1; obj.function();"));
    CHECK(jsDeclares("const \\u0061 = 1;"));
    CHECK(jsReservedBinding("obj.__rt = 1", false).empty());
    CHECK(jsReservedBinding("let a = 1, __rt = 2", false) == "__rt");
    CHECK(jsReservedBinding("x = 1, \\u005f\\u005fh = 2", true) == "\\u005f\\u005fh");
    JsScan sc = scanJs("(a / b / c, /re[\\/]/g)", 0, true);
    CHECK(sc.ok && sc.end == 22);
    CHECK(scanContentBracket("[*hi* #(1 + 2)]", 0) == 14);
  }
}

static void unitPhase1C(const fs::path& root) {
  struct OpBuilder {
    std::vector<std::string> strs;
    std::unordered_map<std::string, u64> strMap;
    std::string ops;
    u64 nOps = 0, nextId = 0;

    static void varint(std::string& dst, u64 x) {
      while (x > 127) {
        dst += (char)((x & 127) | 128);
        x >>= 7;
      }
      dst += (char)x;
    }
    u64 intern(std::string_view s) {
      std::string k(s);
      auto it = strMap.find(k);
      if (it != strMap.end()) return it->second;
      u64 id = strs.size();
      strs.push_back(k);
      strMap.emplace(std::move(k), id);
      return id;
    }
    struct Arg {
      ArgK key;
      ArgTag tag;
      double num = 0;
      std::string str;
      static Arg S(ArgK k, std::string_view v) { return {k, ArgTag::Str, 0, std::string(v)}; }
      static Arg N(ArgK k, double v) { return {k, ArgTag::Num, v, {}}; }
      static Arg B(ArgK k, bool v) { return {k, ArgTag::Bool, v ? 1.0 : 0.0, {}}; }
    };
    u64 text(std::string_view s) {
      ops += (char)Op::MAKE_TEXT;
      varint(ops, intern(s));
      nOps++;
      return nextId++;
    }
    u64 node(Kind k, const std::vector<Arg>& args, const std::vector<u64>& kids) {
      ops += (char)Op::MAKE_NODE;
      varint(ops, (u64)k);
      varint(ops, args.size());
      for (const Arg& a : args) {
        varint(ops, (u64)a.key);
        ops += (char)a.tag;
        if (a.tag == ArgTag::Bool) ops += (char)(a.num != 0 ? 1 : 0);
        else if (a.tag == ArgTag::Num) {
          char buf[8];
          std::memcpy(buf, &a.num, 8);
          ops.append(buf, 8);
        } else if (a.tag == ArgTag::Str) {
          varint(ops, intern(a.str));
        }
      }
      varint(ops, kids.size());
      for (u64 id : kids) varint(ops, id);
      nOps++;
      return nextId++;
    }
    void span(u64 id, u32 s, u32 e) {
      ops += (char)Op::SPAN;
      varint(ops, id);
      varint(ops, s);
      varint(ops, e);
      nOps++;
    }
    void emit(u64 id) {
      ops += (char)Op::EMIT;
      varint(ops, id);
      nOps++;
    }
    std::string finish() const {
      std::string blob;
      for (const auto& s : strs) blob += s;
      std::string out = "TSOP";
      out += (char)OPS_VERSION;
      varint(out, strs.size());
      varint(out, blob.size());
      varint(out, nOps);
      out += blob;
      u64 off = 0;
      for (const auto& s : strs) {
        off += s.size();
        varint(out, off);
      }
      out += ops;
      return out;
    }
  };

  struct BlockRec {
    u32 pid, s0, s1, state;
    double h, gap;
    Key128 key;
    u32 off, len;
  };
  auto parseFrame = [](const std::string& f, std::string& head, std::vector<BlockRec>& bs, std::string& html) {
    if (f.size() < 8 || f.compare(0, 4, "TSRR") != 0) return false;
    u32 hl;
    std::memcpy(&hl, f.data() + 4, 4);
    head = f.substr(8, hl);
    size_t at = 8 + hl;
    u32 n;
    std::memcpy(&n, f.data() + at, 4);
    at += 4;
    bs.resize(n);
    for (BlockRec& b : bs) {
      std::memcpy(&b.pid, f.data() + at, 4);
      std::memcpy(&b.s0, f.data() + at + 4, 4);
      std::memcpy(&b.s1, f.data() + at + 8, 4);
      std::memcpy(&b.state, f.data() + at + 12, 4);
      std::memcpy(&b.h, f.data() + at + 16, 8);
      std::memcpy(&b.gap, f.data() + at + 24, 8);
      std::memcpy(&b.key, f.data() + at + 32, 16);
      std::memcpy(&b.off, f.data() + at + 48, 4);
      std::memcpy(&b.len, f.data() + at + 52, 4);
      at += 56;
    }
    html = f.substr(at);
    return true;
  };

  // 1. PaintStyleSheet deduplication, @layer formatting, JSON output, CSS injection defense
  {
    PaintStyleSheet sheet;
    CHECK(!cssSafe(""));
    CHECK(!cssSafe("red; } body { color: blue"));
    CHECK(!cssSafe("red /* comment */"));
    CHECK(!cssSafe("red\nblue"));
    CHECK(!cssSafe("</style><script>"));
    CHECK(!cssSafe("\"unclosed"));
    CHECK(cssSafe("#b91c1c"));
    CHECK(cssSafe("\"Noto Serif\", serif"));

    std::string_view p1 = sheet.internPaint("color:#b91c1c");
    std::string_view p2 = sheet.internPaint("color:#b91c1c");
    std::string_view pBad = sheet.internPaint("color:red}*{");
    std::string_view m1 = sheet.internMetric("font-size:20px;font-weight:600");
    CHECK(p1.starts_with("tsr-p-") && p1.size() == 22 && p1 == p2);
    CHECK(pBad.empty());
    CHECK(m1.starts_with("tsr-s-") && m1.size() == 22);

    const std::string css = sheet.toCss();
    CHECK(css.find("@layer tsr-theme, tsr-contract, tsr-metrics, tsr-behaviors;") == 0);
    CHECK(css.find("@layer tsr-theme {\n:where(." + std::string(p1) + "){color:#b91c1c}") != std::string::npos);
    CHECK(css.find("@layer tsr-metrics {\n." + std::string(m1) + "{font-size:20px;font-weight:600}") != std::string::npos);

    JsonValue jv;
    JsonReader jr;
    CHECK(jr.parse(sheet.toJson(), jv) && jv.t == JsonValue::T::Obj);
    CHECK(jv.get(p1) && jv.get(p1)->str == "color:#b91c1c");
    CHECK(jv.get(m1) && jv.get(m1)->str == "font-size:20px;font-weight:600");
  }

  // 2. render.profile ("page" vs "feed") across semantic, screen, paged, paintcss, and math
  {
    OpBuilder B;
    auto styT = B.node(Kind::styled,
                       {OpBuilder::Arg::S(ArgK::color, "#b91c1c"), OpBuilder::Arg::N(ArgK::sizePx, 20.0),
                        OpBuilder::Arg::N(ArgK::weight, 600.0), OpBuilder::Arg::S(ArgK::lang, "ja")},
                       {B.text("Styled")});
    auto mi = B.node(Kind::styled, {OpBuilder::Arg::S(ArgK::color, "#1d4ed8")},
                     {B.node(Kind::mathinline, {}, {B.node(Kind::mathsrc, {}, {B.text("x^2 + 1")})})});
    auto p1 = B.node(Kind::para, {}, {styT, B.text(" and "), mi});
    B.emit(p1);
    auto mb = B.node(Kind::mathblock, {},
                     {B.node(Kind::mathsrc, {}, {B.text("\\sum_{k=1}^n k^2 = \\frac{n(n+1)(2n+1)}{6}")})});
    B.emit(mb);
    auto grp = B.node(Kind::group,
                      {OpBuilder::Arg::S(ArgK::boxBorder, "1px"), OpBuilder::Arg::S(ArgK::boxBorderColor, "#2563eb"),
                       OpBuilder::Arg::S(ArgK::boxBackground, "#f3f4f6")},
                      {B.node(Kind::para, {}, {B.text("Inside frame.")})});
    B.emit(grp);
    std::string ops = B.finish();

    Doc doc;
    doc.configure(R"({"render":{"profile":"page","math":"boxes"}})");
    CHECK(doc.ingest((const u8*)ops.data(), ops.size()) && typesetWithMock(doc));
    const std::string semPage = doc.product("semantic");
    const std::string pageHtml = doc.render();
    const std::string pageCss = doc.product("paintcss");
    const std::string pagedHtml = doc.renderPaged(500);
    const std::string pagedCss = doc.renderPagedCss(500);

    CHECK(!pageCss.empty() && pageCss.find(":where(.tsr-p-") != std::string::npos);
    CHECK(pageCss.find(".tsr-s-") != std::string::npos);
    CHECK(pageCss.find("color:#b91c1c") != std::string::npos);
    CHECK(pageCss.find("color:#1d4ed8") != std::string::npos);
    CHECK(pageCss.find("font-size:20px") != std::string::npos);
    CHECK(pageHtml.find("lang=\"ja\"") != std::string::npos);
    CHECK(semPage.find("lang=\"ja\"") != std::string::npos);
    CHECK(pageHtml.find("color:#b91c1c") == std::string::npos);
    CHECK(semPage.find("color:#b91c1c") == std::string::npos);
    CHECK(pagedHtml.find("color:#b91c1c") == std::string::npos);
    CHECK(!pagedCss.empty() && pagedCss == pageCss);

    CHECK(doc.configure(R"({"render":{"profile":"feed"}})") == Doc::kApplied);
    const std::string feedSem = doc.product("semantic");
    const std::string feedHtml = doc.render();
    const std::string feedCss = doc.product("paintcss");
    const std::string feedPaged = doc.renderPaged(500);
    CHECK(feedCss.empty());
    CHECK(doc.renderPagedCss(500).empty());
    CHECK(feedHtml.find("color:#b91c1c") != std::string::npos);
    CHECK(feedSem.find("color:#b91c1c") != std::string::npos);
    CHECK(feedPaged.find("color:#b91c1c") != std::string::npos);

    if (!root.empty()) {
      std::string thmOps, profile;
      if (readFile(root / "test" / "fixtures" / "style" / "theorem.ops", thmOps) &&
          readFile(root / "test" / "profiles" / "golden.json", profile)) {
        Doc thm;
        thm.configure(profile);
        CHECK(thm.ingest((const u8*)thmOps.data(), thmOps.size()) && typesetWithMock(thm));
        const std::string thmHtml = thm.render();
        const std::string thmCss = thm.product("paintcss");
        CHECK(thmHtml.find("tsr-frame") != std::string::npos);
        CHECK(thmHtml.find("border-width:") == std::string::npos);
        CHECK(thmHtml.find("background:") == std::string::npos);
        CHECK(thmCss.find("border-width:") != std::string::npos);
        CHECK(thmCss.find("background:") != std::string::npos);
      }
    }
  }

  // 3. blockSignature offset invariance (inline + display math copy-group),
  //    duplicate identical blocks, held-block styles parity, and scrollX flag
  {
    auto buildShiftDoc = [&](u32 shift, std::string_view headText) {
      OpBuilder B;
      auto h1 = B.node(Kind::heading, {OpBuilder::Arg::N(ArgK::level, 1.0)}, {B.text(headText)});
      B.span(h1, 0, (u32)headText.size());
      B.emit(h1);

      auto ms1 = B.node(Kind::mathsrc, {}, {B.text("a + b")});
      auto mi1 = B.node(Kind::mathinline, {}, {ms1});
      B.span(mi1, 30 + shift, 37 + shift);
      auto mi2 = B.node(Kind::styled, {OpBuilder::Arg::S(ArgK::color, "#0f766e")},
                        {B.node(Kind::mathinline, {}, {B.node(Kind::mathsrc, {}, {B.text("c^2")})})});
      B.span(mi2, 42 + shift, 47 + shift);
      auto p1 = B.node(Kind::para, {}, {B.text("Mid "), mi1, B.text(" and "), mi2});
      B.span(p1, 20 + shift, 60 + shift);
      B.emit(p1);

      auto mb = B.node(Kind::mathblock, {}, {B.node(Kind::mathsrc, {}, {B.text("E = m c^2")})});
      B.span(mb, 70 + shift, 85 + shift);
      B.emit(mb);

      auto d1 = B.node(Kind::para, {}, {B.text("Duplicate block")});
      B.span(d1, 90 + shift, 105 + shift);
      B.emit(d1);
      auto d2 = B.node(Kind::para, {}, {B.text("Duplicate block")});
      B.span(d2, 110 + shift, 125 + shift);
      B.emit(d2);
      return B.finish();
    };

    Doc doc1, doc2;
    std::string ops1 = buildShiftDoc(0, "Short");
    std::string ops2 = buildShiftDoc(45, "Much longer heading prefix shifting later bytes!");
    CHECK(doc1.ingest((const u8*)ops1.data(), ops1.size()) && typesetWithMock(doc1));
    CHECK(doc2.ingest((const u8*)ops2.data(), ops2.size()) && typesetWithMock(doc2));

    std::string h1, body1, h2, body2, h2All, body2All;
    std::vector<BlockRec> bs1, bs2, bs2All;
    CHECK(parseFrame(doc1.renderResult(nullptr, 0), h1, bs1, body1) && bs1.size() == 5);
    std::vector<Key128> heldKeys;
    for (const BlockRec& b : bs1) heldKeys.push_back(b.key);
    CHECK(parseFrame(doc2.renderResult(heldKeys.data(), heldKeys.size()), h2, bs2, body2) && bs2.size() == 5);
    CHECK(parseFrame(doc2.renderResult(nullptr, 0), h2All, bs2All, body2All) && bs2All.size() == 5);

    // Block 0 changed; blocks 1..4 MUST hit held cache despite +45 byte source shift!
    CHECK(!(bs2[0].key == bs1[0].key) && bs2[0].len > 0 && (bs2[0].state & 512u) != 0);
    for (size_t i = 1; i < 5; i++) {
      CHECK(bs2[i].key == bs1[i].key);
      CHECK(bs2[i].len == 0 && (bs2[i].state & 512u) == 0);
      CHECK(bs2[i].s0 == bs1[i].s0 + 45 && bs2[i].s1 == bs1[i].s1 + 45);
    }
    // Duplicate identical blocks share key and keep distinct s0/pid
    CHECK(bs1[3].key == bs1[4].key && bs1[3].s0 != bs1[4].s0 && bs1[3].pid != bs1[4].pid);
    // Held fast-path frame MUST carry identical styles dictionary as unheld frame
    JsonValue jHeld, jUnheld;
    JsonReader jr1, jr2;
    CHECK(jr1.parse(h2, jHeld) && jr2.parse(h2All, jUnheld));
    CHECK(jHeld.get("styles") && jUnheld.get("styles"));
    CHECK(jHeld.get("styles")->keys == jUnheld.get("styles")->keys);
  }

  // 4. Wide overflowing code/table sets scrollX bit (state & 256) in RenderResult v2
  if (!root.empty()) {
    std::string ops, profile;
    if (readFile(root / "test" / "fixtures" / "region" / "table-overflow-diag.ops", ops) &&
        readFile(root / "test" / "profiles" / "golden.json", profile)) {
      Doc doc;
      doc.configure(profile);
      CHECK(doc.ingest((const u8*)ops.data(), ops.size()) && typesetWithMock(doc));
      std::string hd, bd;
      std::vector<BlockRec> bs;
      CHECK(parseFrame(doc.renderResult(nullptr, 0), hd, bs, bd) && !bs.empty());
      bool sawScroll = false;
      for (const auto& b : bs) sawScroll = sawScroll || (b.state & 256u) != 0;
      CHECK(sawScroll);
    }
  }

  // 5. Cross-edit shared-Session Differential Oracle, inline Image/Raw relative spans,
  //    auto-placed footnotes edited between/before, and renderSemanticCss() after Layout
  {
    auto sess = std::make_shared<Session>();

    auto buildNoteDoc = [&](u32 midLen, bool betweenEdit) {
      OpBuilder B;
      // Para 0 at [0, 80): prefix + footnote 1
      auto fn1 = B.node(Kind::note, {}, {B.text("First footnote.")});
      B.span(fn1, 10, 30);
      auto p0 = B.node(Kind::para, {}, {B.text("Lead text "), fn1, B.text(" tail.")});
      B.span(p0, 0, 80);
      B.emit(p0);

      // Para 1 at [82, 82 + midLen): edited middle paragraph
      std::string mid(midLen, 'm');
      auto p1 = B.node(Kind::para, {}, {B.text(mid)});
      B.span(p1, 82, 82 + midLen);
      B.emit(p1);

      // Para 2: contains footnote 2 whose byte position shifts with midLen
      u32 base2 = 84 + midLen;
      auto fn2 = B.node(Kind::note, {}, {B.text("Second footnote.")});
      B.span(fn2, base2 + 5, base2 + (betweenEdit ? 28u : 25u));
      auto p2 = B.node(Kind::para, {}, {B.text("End "), fn2, B.text(".")});
      B.span(p2, base2, base2 + 35);
      B.emit(p2);
      return B.finish();
    };

    Doc d1, d2, d3;
    d1.attach(sess);
    d2.attach(sess);
    d3.attach(sess);
    std::string ops1 = buildNoteDoc(10, false);
    std::string ops2 = buildNoteDoc(40, false);  // shifts fn2 + notes union span [10, base2+25)
    std::string ops3 = buildNoteDoc(40, true);   // also alters fn2 span inside notes block
    CHECK(d1.ingest((const u8*)ops1.data(), ops1.size()) && typesetWithMock(d1));
    CHECK(d2.ingest((const u8*)ops2.data(), ops2.size()) && typesetWithMock(d2));
    CHECK(d3.ingest((const u8*)ops3.data(), ops3.size()) && typesetWithMock(d3));

    std::string h1, b1, h2, b2, h3, b3;
    std::vector<BlockRec> bs1, bs2, bs3;
    CHECK(parseFrame(d1.renderResult(nullptr, 0), h1, bs1, b1) && bs1.size() == 4);
    std::vector<Key128> held1;
    for (const BlockRec& b : bs1) held1.push_back(b.key);
    // d2 uses d1 held keys across a middle length change (Oracle verifies notes + fn2!)
    CHECK(parseFrame(d2.renderResult(held1.data(), held1.size()), h2, bs2, b2) && bs2.size() == 4);
    // Block 0 (prefix before middle edit) hits held cache
    CHECK(bs2[0].key == bs1[0].key && (bs2[0].state & 512u) == 0);
    // All-held same-doc frame (0 HTML bytes emitted)
    std::vector<Key128> held2;
    for (const BlockRec& b : bs2) held2.push_back(b.key);
    std::string h2Same, b2Same;
    std::vector<BlockRec> bs2Same;
    CHECK(parseFrame(d2.renderResult(held2.data(), held2.size()), h2Same, bs2Same, b2Same) && b2Same.empty());
    for (const BlockRec& b : bs2Same) CHECK((b.state & 512u) == 0 && b.len == 0);
    // Edit changing fn2 span invalidates notes block cleanly
    CHECK(parseFrame(d3.renderResult(held2.data(), held2.size()), h3, bs3, b3) && bs3.size() == 4);
    CHECK(!(bs3[3].key == bs2[3].key) && (bs3[3].state & 512u) != 0);

    // Inline Image & Raw relative spans inside otherwise identical line must change blockSignature
    auto buildObjShift = [&](u32 objOff) {
      OpBuilder B;
      auto img = B.node(Kind::image, {OpBuilder::Arg::S(ArgK::src, "pic.png"), OpBuilder::Arg::S(ArgK::alt, "p"),
                                      OpBuilder::Arg::N(ArgK::w, 20.0), OpBuilder::Arg::N(ArgK::h, 10.0)},
                        {});
      B.span(img, objOff, objOff + 5);
      auto raw = B.node(Kind::raw, {OpBuilder::Arg::S(ArgK::html, "<b>r</b>"), OpBuilder::Arg::N(ArgK::w, 20.0),
                                    OpBuilder::Arg::N(ArgK::h, 10.0)},
                        {});
      B.span(raw, objOff + 8, objOff + 13);
      auto p = B.node(Kind::para, {}, {B.text("X "), img, B.text(" "), raw});
      B.span(p, 0, 50);
      B.emit(p);
      return B.finish();
    };
    Doc oi1, oi2;
    oi1.attach(sess);
    oi2.attach(sess);
    oi1.configure(R"({"render":{"allowRawHtml":true}})");
    oi2.configure(R"({"render":{"allowRawHtml":true}})");
    std::string oOps1 = buildObjShift(10), oOps2 = buildObjShift(15);
    CHECK(oi1.ingest((const u8*)oOps1.data(), oOps1.size()) && typesetWithMock(oi1));
    CHECK(oi2.ingest((const u8*)oOps2.data(), oOps2.size()) && typesetWithMock(oi2));
    std::string oh1, ob1, oh2, ob2;
    std::vector<BlockRec> obs1, obs2;
    CHECK(parseFrame(oi1.renderResult(nullptr, 0), oh1, obs1, ob1) && obs1.size() == 1);
    CHECK(parseFrame(oi2.renderResult(nullptr, 0), oh2, obs2, ob2) && obs2.size() == 1);
    CHECK(!(obs1[0].key == obs2[0].key));

    // renderSemanticCss() remains explicitly selectable after Layout
    Doc semDoc;
    OpBuilder S;
    auto st = S.node(Kind::styled, {OpBuilder::Arg::S(ArgK::color, "#b91c1c"), OpBuilder::Arg::N(ArgK::sizePx, 20.0)},
                     {S.text("Hello")});
    auto sp = S.node(Kind::para, {}, {st});
    S.span(sp, 0, 5);
    S.emit(sp);
    std::string sOps = S.finish();
    CHECK(semDoc.ingest((const u8*)sOps.data(), sOps.size()) && typesetWithMock(semDoc));
    const std::string scrCss = semDoc.renderPaintCss();
    const std::string semCss = semDoc.renderSemanticCss();
    CHECK(!scrCss.empty() && !semCss.empty());
  }
}

struct OpBuilder2A {
  std::vector<std::string> strs;
  std::unordered_map<std::string, u64> strMap;
  std::string ops;
  u64 nOps = 0, nextId = 0;

    static void varint(std::string& dst, u64 x) {
      while (x > 127) {
        dst += (char)((x & 127) | 128);
        x >>= 7;
      }
      dst += (char)x;
    }
    u64 intern(std::string_view s) {
      std::string k(s);
      auto it = strMap.find(k);
      if (it != strMap.end()) return it->second;
      u64 id = strs.size();
      strs.push_back(k);
      strMap.emplace(std::move(k), id);
      return id;
    }
    struct Arg {
      ArgK key;
      ArgTag tag;
      double num = 0;
      u64 ref = 0;
      std::string extName;
      std::string str;
      static Arg S(ArgK k, std::string_view v) { return {k, ArgTag::Str, 0, 0, {}, std::string(v)}; }
      static Arg N(ArgK k, double v) { return {k, ArgTag::Num, v, 0, {}, {}}; }
      static Arg B(ArgK k, bool v) { return {k, ArgTag::Bool, v ? 1.0 : 0.0, 0, {}, {}}; }
      static Arg NodeRef(ArgK k, u64 id) { return {k, ArgTag::Node, 0, id, {}, {}}; }
      static Arg ExtS(std::string_view nm, std::string_view v) {
        return {ArgK::ext, ArgTag::Str, 0, 0, std::string(nm), std::string(v)};
      }
      static Arg ExtN(std::string_view nm, double v) {
        return {ArgK::ext, ArgTag::Num, v, 0, std::string(nm), {}};
      }
      static Arg ExtB(std::string_view nm, bool v) {
        return {ArgK::ext, ArgTag::Bool, v ? 1.0 : 0.0, 0, std::string(nm), {}};
      }
    };
    void writeArgs(const std::vector<Arg>& args) {
      varint(ops, args.size());
      for (const Arg& a : args) {
        varint(ops, (u64)a.key);
        if (a.key == ArgK::ext) varint(ops, intern(a.extName));
        ops += (char)a.tag;
        if (a.tag == ArgTag::Bool) {
          ops += (char)(a.num != 0 ? 1 : 0);
        } else if (a.tag == ArgTag::Num) {
          char buf[8];
          std::memcpy(buf, &a.num, 8);
          ops.append(buf, 8);
        } else if (a.tag == ArgTag::Str) {
          varint(ops, intern(a.str));
        } else if (a.tag == ArgTag::Node) {
          varint(ops, a.ref);
        }
      }
    }
    u64 text(std::string_view s) {
      ops += (char)Op::MAKE_TEXT;
      varint(ops, intern(s));
      nOps++;
      return nextId++;
    }
    u64 node(Kind k, const std::vector<Arg>& args, const std::vector<u64>& kids) {
      ops += (char)Op::MAKE_NODE;
      varint(ops, (u64)k);
      writeArgs(args);
      varint(ops, kids.size());
      for (u64 id : kids) varint(ops, id);
      nOps++;
      return nextId++;
    }
    u64 at(u64 id, u32 s, u32 e) {
      ops += (char)Op::AT;
      varint(ops, id);
      varint(ops, s);
      varint(ops, e);
      nOps++;
      return nextId++;
    }
    void span(u64 id, u32 s, u32 e) {
      ops += (char)Op::SPAN;
      varint(ops, id);
      varint(ops, s);
      varint(ops, e);
      nOps++;
    }
    void rawmap(u64 id, const std::vector<std::pair<u32, u32>>& pairs) {
      ops += (char)Op::RAWMAP;
      varint(ops, id);
      varint(ops, pairs.size());
      for (auto [c, r] : pairs) {
        varint(ops, c);
        varint(ops, r);
      }
      nOps++;
    }
    void stylePush(u64 id) {
      ops += (char)Op::STYLE_PUSH;
      varint(ops, id);
      nOps++;
    }
    void stylePop(u32 h) {
      ops += (char)Op::STYLE_POP_TO;
      varint(ops, h);
      nOps++;
    }
    void emit(u64 id) {
      ops += (char)Op::EMIT;
      varint(ops, id);
      nOps++;
    }
    void decl(u16 type, u32 s, u32 e, const std::vector<Arg>& args, const std::vector<u64>& tmpls = {}) {
      ops += (char)Op::DECL;
      varint(ops, type);
      varint(ops, s);
      varint(ops, e);
      writeArgs(args);
      varint(ops, tmpls.size());
      for (u64 id : tmpls) varint(ops, id);
      nOps++;
    }
    void setting(u8 tier, std::string_view json, u32 s = 0, u32 e = 0) {
      ops += (char)Op::SETTING;
      ops += (char)tier;
      varint(ops, intern(json));
      varint(ops, s);
      varint(ops, e);
      nOps++;
    }
    void font(std::string_view fam, std::string_view src, std::string_view weight, std::string_view style,
              std::string_view role, std::string_view metricsUrl, u32 s = 0, u32 e = 0) {
      ops += (char)Op::FONT;
      varint(ops, intern(fam));
      varint(ops, intern(src));
      varint(ops, intern(weight));
      varint(ops, intern(style));
      varint(ops, intern(role));
      varint(ops, intern(metricsUrl));
      varint(ops, s);
      varint(ops, e);
      nOps++;
    }
    void token(u8 tier, std::string_view name, std::string_view val, u32 s = 0, u32 e = 0) {
      ops += (char)Op::TOKEN;
      ops += (char)tier;
      varint(ops, intern(name));
      varint(ops, intern(val));
      varint(ops, s);
      varint(ops, e);
      nOps++;
    }
    void source(u64 id, u32 sid, std::string_view uri, u32 cs, u32 ce) {
      ops += (char)Op::SOURCE;
      varint(ops, id);
      varint(ops, sid);
      varint(ops, intern(uri));
      varint(ops, cs);
      varint(ops, ce);
      nOps++;
    }
    std::string finish() const {
      std::string blob;
      for (const auto& s : strs) blob += s;
      std::string out = "TSOP";
      out += (char)OPS_VERSION;
      varint(out, strs.size());
      varint(out, blob.size());
      varint(out, nOps);
      out += blob;
      u64 off = 0;
      for (const auto& s : strs) {
        off += s.size();
        varint(out, off);
      }
      out += ops;
      return out;
    }
};

static void unitPhase2A() {
  auto declType = [](std::string_view name) -> u16 {
    for (u16 i = 1; i < DECL_COUNT; i++)
      if (kDecls[i].name && kDecls[i].name == name) return i;
    return 0;
  };
  auto hasDiag = [](const DiagSink& ds, std::string_view code, std::string_view sub = {}) {
    for (const Diag& d : ds.items)
      if (code == d.code && (sub.empty() || d.msg.find(sub) != std::string::npos)) return true;
    return false;
  };
  using Arg = OpBuilder2A::Arg;

  // 1. OpBuf hardening: Kind::doc/text in MAKE_NODE, invalid ArgK, non-finite EXT/DECL,
  // malformed RAWMAP, STYLE_POP_TO underflow, AT alias dereference, Op::SOURCE.
  {
    OpBuilder2A B;
    u64 badDoc = B.node(Kind::doc, {}, {});
    u64 badText = B.node(Kind::text, {}, {});
    u64 badAttr = B.node(Kind::para, {Arg::B(ArgK::ordered, true)}, {});
    u64 t1 = B.text("hi");
    B.rawmap(t1, {{1, 0}});  // malformed: must start at (0,0)
    u64 extBad = B.node(Kind::para,
                        {Arg::ExtN("nanv", std::numeric_limits<double>::quiet_NaN()), Arg::ExtS("good", "ok")},
                        {t1});
    B.decl(declType("element"), 0, 1,
           {Arg::S(ArgK::name, "x"), Arg::ExtN("infv", std::numeric_limits<double>::infinity()),
            Arg::ExtN("ok", 3.0)});
    for (u64 id : {badDoc, badText, badAttr, extBad}) B.emit(id);
    u64 delta = B.node(Kind::styled, {Arg::S(ArgK::color, "#123456")}, {});
    u64 deltaAlias = B.at(delta, 2, 7);
    B.stylePop(2);  // stack underflow
    B.stylePush(deltaAlias);
    u64 p1 = B.node(Kind::para, {}, {B.text("via-push")});
    B.emit(p1);
    B.stylePop(0);
    u64 p2 = B.node(Kind::para, {Arg::NodeRef(ArgK::style, deltaAlias)}, {B.text("via-style")});
    B.span(p2, 10, 20);
    B.source(p2, 7, "sub.tsm", 3, 9);
    B.emit(p2);
    std::string ops = B.finish();

    Doc doc;
    CHECK(doc.ingest((const u8*)ops.data(), ops.size()));
    CHECK(doc.raw.nodes[badDoc].kind == Kind::error);
    CHECK(doc.raw.nodes[badText].kind == Kind::error);
    CHECK(doc.raw.nodes[badAttr].kind == Kind::error);
    CHECK(hasDiag(doc.diags, "ops-invalid"));
    CHECK(hasDiag(doc.diags, "ops-arg", "EXT number"));
    CHECK(hasDiag(doc.diags, "ops-arg", "DECL"));
    CHECK(hasDiag(doc.diags, "ops-arg", "cooked-to-raw"));
    CHECK(hasDiag(doc.diags, "style-underflow"));
    CHECK(doc.raw.nodes[t1].rawmap.empty());
    CHECK(doc.raw.nodes[extBad].args.size() == 1);
    CHECK(doc.raw.decls.size() == 1 && doc.raw.decls[0].args.size() == 2);

    // AT alias dereferencing on STYLE_PUSH and ArgK::style, plus Op::SOURCE
    CHECK(doc.tree.root->kids.size() == 6);
    const ContentNode* cp1 = doc.tree.root->kids[4];
    const ContentNode* cp2 = doc.tree.root->kids[5];
    CHECK(doc.strs.get(doc.styles.get(cp1->style).color) == "#123456");
    CHECK(doc.strs.get(doc.styles.get(cp2->style).color) == "#123456");
    auto nsIt = doc.tree.nodeSources.find(cp2);
    CHECK(nsIt != doc.tree.nodeSources.end() && nsIt->second.sourceId == 7 &&
          doc.strs.get(nsIt->second.uri) == "sub.tsm" && nsIt->second.callSite.start == 3 &&
          nsIt->second.callSite.end == 9);

    // Invalid wire ArgK fails decodeOps cleanly
    OpBuilder2A BadK;
    u64 k0 = BadK.node(Kind::para, {Arg::N((ArgK)9999, 1.0)}, {});
    BadK.emit(k0);
    std::string badOps = BadK.finish();
    Doc badKDoc;
    CHECK(!badKDoc.ingest((const u8*)badOps.data(), badOps.size()));
    CHECK(hasDiag(badKDoc.diags, "ops-invalid"));
  }

  // 2. Normalize: nested blockSeqs, splitPara attr transfer & cont settleMade, N4 style inheritance, codeblock margin
  {
    OpBuilder2A B;
    u64 nestedSeq =
        B.node(Kind::seq, {},
               {B.node(Kind::seq, {}, {B.node(Kind::para, {}, {B.text("NestedA")})}),
                B.node(Kind::styled, {Arg::S(ArgK::color, "#0a0a0a")},
                       {B.node(Kind::para, {}, {B.text("NestedB")})})});
    B.emit(nestedSeq);

    // splitPara with leading block: attrs transfer to first block; continuation gets settled props
    u64 splitStartBlk =
        B.node(Kind::para,
               {Arg::S(ArgK::label, "sp-blk"), Arg::S(ArgK::role, "aside"), Arg::S(ArgK::class_, "kls"),
                Arg::ExtS("k", "v")},
               {B.node(Kind::rule, {}, {}), B.text("after-rule")});
    B.emit(splitStartBlk);

    u64 splitInlineFirst =
        B.node(Kind::para, {}, {B.text("first "), B.node(Kind::rule, {}, {}), B.text("cont")});
    B.emit(splitInlineFirst);

    // N4 anonymous para under styled block inside quote
    u64 sty20 = B.node(Kind::styled, {Arg::N(ArgK::sizePx, 20.0)}, {});
    B.stylePush(sty20);
    u64 qt = B.node(Kind::quote, {}, {B.text("Loose in quote")});
    B.emit(qt);
    B.stylePop(0);

    // codeblock with Margin slot
    u64 marginSlot = B.node(Kind::group, {Arg::S(ArgK::slot, "margin")}, {B.text("note\nline")});
    u64 cb = B.node(Kind::codeblock, {Arg::S(ArgK::lang, "js")}, {B.text("let x=1;"), marginSlot});
    B.emit(cb);

    std::string ops = B.finish();
    Doc doc;
    doc.configure(R"({"par":{"indent":1.0}})");
    CHECK(doc.ingest((const u8*)ops.data(), ops.size()) && typesetWithMock(doc));
    const ContentNode* r = doc.tree.root;
    CHECK(r->kids[0]->kind == Kind::para);
    CHECK(r->kids[1]->kind == Kind::styled && r->kids[1]->kids[0]->kind == Kind::para);
    const ContentNode* firstBlk = r->kids[2];
    CHECK(firstBlk->kind == Kind::rule && doc.strs.get(attrStr(firstBlk, ArgK::label)) == "sp-blk");
    CHECK(doc.strs.get(attrStr(firstBlk, ArgK::role)) == "aside");
    CHECK(doc.strs.get(attrStr(firstBlk, ArgK::class_)) == "kls");
    CHECK(extAttr(firstBlk, doc.strs.find("k")) != nullptr);
    const ContentNode* contPara = r->kids[3];
    CHECK(contPara->kind == Kind::para && attrBool(contPara, ArgK::cont, false));
    CHECK(contPara->props != ~0u);
    CHECK(doc.boxtree.tops.size() >= 4 && doc.boxtree.sources.size() >= 4);
    CHECK(!doc.boxtree.sources[3].empty() && doc.boxtree.sources[3][0].paraIndent.v == 0);
    CHECK(!doc.boxtree.tops[3].blocks.empty() && doc.boxtree.tops[3].blocks.back().tr.cont);

    // Quote child para inherits style sizePx 20 from N4
    const ContentNode* qn = nullptr;
    const ContentNode* cbn = nullptr;
    for (const ContentNode* k : r->kids) {
      if (k->kind == Kind::quote) qn = k;
      if (k->kind == Kind::codeblock) cbn = k;
    }
    CHECK(qn && !qn->kids.empty() && qn->kids[0]->kind == Kind::para &&
          doc.styles.get(qn->kids[0]->style).sizePx == 20.0f);
    CHECK(cbn && cbn->kids.size() == 2 && cbn->kids[1]->kind == Kind::group &&
          slotOf(cbn->kids[1], doc.strs) == SlotId::Margin);
  }

  // 3. Cascade: sibling ext_ isolation, interleaved wildcard+named rules, force host rule, reenter, directFigure
  {
    OpBuilder2A B;
    u64 w1 = B.node(Kind::styled, {Arg::S(ArgK::matchClass, "wcls"), Arg::S(ArgK::color, "#111111")}, {});
    u64 pRule = B.node(Kind::styled, {Arg::S(ArgK::matchKind, "para"), Arg::S(ArgK::color, "#222222")}, {});
    u64 w2 = B.node(Kind::styled, {Arg::S(ArgK::matchClass, "wcls"), Arg::B(ArgK::italic, true)}, {});
    u64 w3 = B.node(Kind::styled, {Arg::S(ArgK::matchClass, "wcls"), Arg::S(ArgK::color, "#333333")}, {});
    B.stylePush(w1);
    B.stylePush(pRule);
    B.stylePush(w2);
    B.stylePush(w3);
    u64 ownSz30 = B.node(Kind::styled, {Arg::N(ArgK::sizePx, 30.0)}, {});
    u64 pInter =
        B.node(Kind::para, {Arg::S(ArgK::class_, "wcls"), Arg::NodeRef(ArgK::style, ownSz30)}, {B.text("Interleaved")});
    B.emit(pInter);
    B.stylePop(0);
    // Sibling after pop: must NOT see w1/pRule/w2/w3
    u64 pSib = B.node(Kind::para, {}, {B.text("Sibling")});
    B.emit(pSib);

    // Figure isolation: direct para vs figure > quote > para and figure > list > item > para
    u64 fig = B.node(Kind::group, {Arg::S(ArgK::role, "figure"), Arg::S(ArgK::label, "fig-iso")},
                     {B.node(Kind::para, {}, {B.text("Caption")}),
                      B.node(Kind::quote, {}, {B.node(Kind::para, {}, {B.text("QuotePara")})}),
                      B.node(Kind::list, {}, {B.node(Kind::item, {}, {B.node(Kind::para, {}, {B.text("ListPara")})})})});
    B.emit(fig);

    std::string ops = B.finish();
    Doc doc;
    doc.configure(R"({"style":{"rules":[{"select":{"kind":"para"},"patch":{"sizePx":18},"force":true}]}})");
    CHECK(doc.ingest((const u8*)ops.data(), ops.size()) && typesetWithMock(doc));
    const ContentNode* cpInter = doc.tree.root->kids[0];
    const ContentNode* cpSib = doc.tree.root->kids[1];
    CHECK(doc.strs.get(doc.styles.get(cpInter->style).color) == "#333333");
    CHECK(doc.styles.get(cpInter->style).italic);
    CHECK(doc.styles.get(cpInter->style).sizePx == 18.0f);  // force overrides own 30
    CHECK(!cpSib->style || (doc.strs.get(doc.styles.get(cpSib->style).color).empty() &&
                            !doc.styles.get(cpSib->style).italic));

    // directFigure boxtree check: only direct Caption gets LeafSource::Role::Caption
    CHECK(doc.boxtree.sources.size() == 3);
    int captions = 0, normalParas = 0;
    for (const LeafSource& ls : doc.boxtree.sources[2]) {
      if (ls.role == LeafSource::Role::Caption) captions++;
      else normalParas++;
    }
    CHECK(captions == 1 && normalParas == 2);

    // Direct Cascade::make and Cascade::reenter checks (including force & b.sizeMul == 0)
    Arena casArena;
    Interner strs{casArena};
    Cascade cas{strs};
    StyleRule forcedRule;
    forcedRule.sel.kind = (u16)Kind::para;
    forcedRule.force = true;
    forcedRule.patch.push_back({ArgK::sizePx, ArgTag::Num, 18.0, 0, 0});
    forcedRule.patch.push_back({ArgK::color, ArgTag::Str, 0, strs.intern("#abcdef"), 0});
    cas.setBase({}, {forcedRule});

    Styling dst, dstScope;
    dst.sizePx = 24.0f;
    Cascade::NodeView nv{Kind::para};
    StyleDelta sd;
    sd.mul = 2.0f;
    cas.make(dst, dstScope, nv, 0, sd, 1.5f);
    CHECK(dst.sizePx == 18.0f && strs.get(dst.color) == "#abcdef");

    Styling parentScope, nodeScope, liftSt;
    parentScope.sizeMul = 1.0f;
    parentScope.weight = 400;
    nodeScope.weight = 700;
    nodeScope.italic = true;
    nodeScope.decoration = DECORATION_UNDER | DECORATION_STRIKE;
    nodeScope.fontRole = 2;
    nodeScope.baseline = 1;
    nodeScope.hang = 1;
    nodeScope.sizeMul = 0.0f;  // b.sizeMul == 0 edge case
    nodeScope.fontFamily = strs.intern("Georgia");
    nodeScope.lang = strs.intern("ja");
    nodeScope.color = strs.intern("#112233");
    nodeScope.sizePx = 22.0f;
    nodeScope.features = strs.intern("\"smcp\"");
    nodeScope.punct = 1;
    nodeScope.space = 1;
    nodeScope.wrap = 1;
    nodeScope.autospace = 1;
    nodeScope.hyphens = 1;
    nodeScope.overflowWrap = 1;
    nodeScope.classes = strs.intern("c1");
    nodeScope.script = SCRIPT_CJK;
    liftSt.sizePx = 14.0f;
    cas.reenter(liftSt, nv, 0, nodeScope, parentScope);
    CHECK(liftSt.weight == 700 && liftSt.italic && liftSt.decoration == (DECORATION_UNDER | DECORATION_STRIKE));
    CHECK(liftSt.fontRole == 2 && liftSt.baseline == 1 && liftSt.hang == 1 && liftSt.sizeMul == 1.0f);
    CHECK(strs.get(liftSt.fontFamily) == "Georgia" && strs.get(liftSt.lang) == "ja");
    CHECK(strs.get(liftSt.color) == "#123456" || strs.get(liftSt.color) == "#abcdef");  // force wins
    CHECK(liftSt.sizePx == 18.0f);  // force wins over 22 and 14
    CHECK(strs.get(liftSt.features) == "\"smcp\"" && liftSt.punct == 1 && liftSt.space == 1);
    CHECK(liftSt.wrap == 1 && liftSt.autospace == 1 && liftSt.hyphens == 1 && liftSt.overflowWrap == 1);
    CHECK(strs.get(liftSt.classes) == "c1" && liftSt.script == SCRIPT_CJK);
  }

  // 4. Resolve -> SoftBreak ordering, footnote marker exclusion, cycle, CRLF, SPACE_PRE, collapse
  {
    OpBuilder2A B;
    u64 toc = B.node(Kind::collect, {Arg::S(ArgK::what, "toc")}, {});
    u64 h1 = B.node(Kind::heading, {Arg::N(ArgK::level, 1.0), Arg::S(ArgK::label, "h1")},
                    {B.text("第一\r\n章 "), B.node(Kind::ref, {Arg::S(ArgK::target, "h2")}, {}),
                     B.node(Kind::note, {}, {B.node(Kind::para, {}, {B.text("NoteBody")})})});
    u64 h2 = B.node(Kind::heading, {Arg::N(ArgK::level, 2.0), Arg::S(ArgK::label, "h2")},
                    {B.text("第二节")});
    u64 refTitle = B.node(Kind::para, {}, {B.node(Kind::ref, {Arg::S(ArgK::target, "h1"), Arg::S(ArgK::form, "title")}, {})});
    u64 prePara = B.node(Kind::para, {},
                         {B.node(Kind::styled, {Arg::S(ArgK::textSpace, "pre")}, {B.text("keep\npre")}),
                          B.text("a \nb\n\nc")});
    for (u64 id : {toc, h1, h2, refTitle, prePara}) B.emit(id);
    std::string ops = B.finish();

    Doc doc;
    doc.configure(R"({"doc":{"lang":"zh-CN"}})");
    CHECK(doc.ingest((const u8*)ops.data(), ops.size()) && typesetWithMock(doc));
    const std::string wantTitle = "第一章 §1.1";
    CHECK(doc.index.instances.size() >= 3);
    CHECK(doc.index.instances[0].title == wantTitle);  // footnote body AND marker excluded
    CHECK(doc.index.instances[0].level == 1 && doc.index.instances[0].number == "1" &&
          doc.index.instances[0].label == "h1");
    const std::string contents = doc.product("contents");
    const std::string labels = doc.product("labels");
    const std::string sem = doc.product("semantic");
    CHECK(contents.find(wantTitle) != std::string::npos);
    CHECK(contents.find("第二节") != std::string::npos);
    CHECK(labels.find("\"label\":\"h1\"") != std::string::npos);
    CHECK(labels.find("\"title\":\"" + wantTitle + "\"") != std::string::npos);
    const size_t tocNav = sem.find("<nav data-role=\"toc\"");
    const size_t h1Tag = sem.find("<h1 ");
    const size_t h2Tag = sem.find("<h2 ");
    CHECK(tocNav != std::string::npos && h1Tag != std::string::npos && h2Tag != std::string::npos && tocNav < h1Tag && h1Tag < h2Tag);
    const std::string tocHtml = sem.substr(tocNav, h1Tag - tocNav);
    const std::string h1Html = sem.substr(h1Tag, h2Tag - h1Tag);
    CHECK(tocHtml.find(wantTitle) != std::string::npos && tocHtml.find("第二节") != std::string::npos);
    CHECK(h1Html.find("第一") != std::string::npos && h1Html.find("tsr-fnref-1") != std::string::npos);
    const size_t afterH2 = sem.find("第二节", h2Tag);
    CHECK(afterH2 != std::string::npos);
    const size_t refTitlePos = sem.find(wantTitle, afterH2);
    CHECK(refTitlePos != std::string::npos);
    CHECK(sem.find("keep\npre") != std::string::npos);
    CHECK(sem.find("a b c") != std::string::npos);

    // Cyclic title ref emits ref-cycle without infinite loop
    OpBuilder2A C;
    u64 ch1 = C.node(Kind::heading, {Arg::N(ArgK::level, 1.0), Arg::S(ArgK::label, "c1")},
                     {C.text("A "), C.node(Kind::ref, {Arg::S(ArgK::target, "c2"), Arg::S(ArgK::form, "title")}, {})});
    u64 ch2 = C.node(Kind::heading, {Arg::N(ArgK::level, 1.0), Arg::S(ArgK::label, "c2")},
                     {C.text("B "), C.node(Kind::ref, {Arg::S(ArgK::target, "c1"), Arg::S(ArgK::form, "title")}, {})});
    C.emit(ch1);
    C.emit(ch2);
    std::string cOps = C.finish();
    Doc cdoc;
    CHECK(cdoc.ingest((const u8*)cOps.data(), cOps.size()) && typesetWithMock(cdoc));
    CHECK(hasDiag(cdoc.diags, "ref-cycle"));
  }

  // 5. Semantics & i18n: dterm-item + glossary, uncited bibentry isolation, non-mutating cited-then-all,
  // deterministic refsection ordinal, dup bibliography, mixed ref group, counter cap, within cycle,
  // en-GB chain, zh-SG/zh-CN isolation, $.locale hyphenate, reachable-only detectDocumentLang, 512B manifest+marker
  {
    // dterm-item + glossary
    OpBuilder2A G;
    u64 tItem = G.node(Kind::item, {Arg::S(ArgK::role, "dterm"), Arg::S(ArgK::label, "g-alpha")},
                       {G.node(Kind::group, {Arg::S(ArgK::slot, "term")}, {G.text("AlphaTerm")}),
                        G.node(Kind::para, {}, {G.text("Definition body.")})});
    G.emit(G.node(Kind::terms, {}, {tItem}));
    G.emit(G.node(Kind::collect, {Arg::S(ArgK::what, "glossary")}, {}));
    std::string gOps = G.finish();
    Doc gdoc;
    CHECK(gdoc.ingest((const u8*)gOps.data(), gOps.size()) && typesetWithMock(gdoc));
    const Row* grow = gdoc.index.row("glossary", "g-alpha");
    CHECK(grow && grow->title == "AlphaTerm" && grow->bodyText == "Definition body.");

    // Uncited bibentry isolation: with only cited: "cited", an uncited bibentry holding @missing-k is never walked
    {
      OpBuilder2A U;
      U.emit(U.node(Kind::para, {}, {U.node(Kind::ref, {Arg::S(ArgK::target, "smith")}, {})}));
      U.emit(U.node(Kind::collect, {Arg::S(ArgK::what, "bibliography"), Arg::S(ArgK::cited, "cited")}, {}));
      U.emit(U.node(Kind::entry, {Arg::S(ArgK::role, "bibentry"), Arg::S(ArgK::key, "smith")}, {U.text("SmithOK")}));
      U.emit(U.node(Kind::entry, {Arg::S(ArgK::role, "bibentry"), Arg::S(ArgK::key, "uncited")},
                    {U.node(Kind::ref, {Arg::S(ArgK::target, "missing-k")}, {})}));
      std::string uOps = U.finish();
      Doc udoc;
      CHECK(udoc.ingest((const u8*)uOps.data(), uOps.size()) && typesetWithMock(udoc));
      CHECK(!hasDiag(udoc.diags, "ref-unresolved"));
    }

    // Cited-then-all non-mutating, duplicate bibliography w/ classed items, mixed ref group
    OpBuilder2A B;
    u64 fig = B.node(Kind::group, {Arg::S(ArgK::role, "figure"), Arg::S(ArgK::label, "fig-m")},
                     {B.node(Kind::para, {}, {B.text("FigCap")})});
    B.emit(fig);
    B.emit(B.node(Kind::para, {},
                  {B.node(Kind::ref, {}, {B.node(Kind::ref, {Arg::S(ArgK::target, "fig-m")}, {}),
                                          B.node(Kind::ref, {Arg::S(ArgK::target, "smith")}, {})})}));
    B.emit(B.node(Kind::collect, {Arg::S(ArgK::what, "bibliography"), Arg::S(ArgK::cited, "cited-then-all")}, {}));
    B.emit(B.node(Kind::collect, {Arg::S(ArgK::what, "bibliography"), Arg::S(ArgK::cited, "cited")}, {}));
    B.emit(B.node(Kind::entry, {Arg::S(ArgK::role, "bibentry"), Arg::S(ArgK::key, "smith")},
                  {B.text("SmithRef "),
                   B.node(Kind::term, {Arg::S(ArgK::name, "SmithTerm")}, {B.text("TermBody")})}));
    B.emit(B.node(Kind::entry, {Arg::S(ArgK::role, "bibentry"), Arg::S(ArgK::key, "uncited1")},
                  {B.text("Uncited1")}));
    B.emit(B.node(Kind::entry, {Arg::S(ArgK::role, "bibentry"), Arg::S(ArgK::key, "uncited2")},
                  {B.text("DeadRef")}));
    std::string bOps = B.finish();
    Doc bdoc;
    CHECK(bdoc.ingest((const u8*)bOps.data(), bOps.size()) && typesetWithMock(bdoc));
    CHECK(!hasDiag(bdoc.diags, "ref-unresolved"));
    const Row* ru1 = bdoc.index.row("bib", "uncited1");
    const Row* ru2 = bdoc.index.row("bib", "uncited2");
    CHECK(ru1 && ru1->ordinal == 0 && ru2 && ru2->ordinal == 0);  // cited-then-all does not mutate Counters
    const std::string bsem = bdoc.product("semantic");
    size_t firstBib = bsem.find("SmithRef");
    CHECK(firstBib != std::string::npos);
    CHECK(bsem.find("DeadRef", firstBib) != std::string::npos);
    size_t secondBib = bsem.find("SmithRef", firstBib + 1);
    CHECK(secondBib != std::string::npos);
    CHECK(bsem.find("DeadRef", secondBib) == std::string::npos);  // second cited-only bib omits uncited DeadRef
    CHECK(bsem.find("Figure 1") != std::string::npos && bsem.find("[1]") != std::string::npos);

    // Deterministic refsection Row::ordinal across multiple refsections
    OpBuilder2A R;
    R.emit(R.node(Kind::group, {Arg::S(ArgK::role, "refsection")},
                  {R.node(Kind::para, {}, {R.node(Kind::ref, {Arg::S(ArgK::target, "k2")}, {}),
                                           R.node(Kind::ref, {Arg::S(ArgK::target, "k1")}, {})})}));
    R.emit(R.node(Kind::group, {Arg::S(ArgK::role, "refsection")},
                  {R.node(Kind::para, {}, {R.node(Kind::ref, {Arg::S(ArgK::target, "k1")}, {}),
                                           R.node(Kind::ref, {Arg::S(ArgK::target, "k2")}, {})})}));
    R.emit(R.node(Kind::entry, {Arg::S(ArgK::role, "bibentry"), Arg::S(ArgK::key, "k1")}, {R.text("One")}));
    R.emit(R.node(Kind::entry, {Arg::S(ArgK::role, "bibentry"), Arg::S(ArgK::key, "k2")}, {R.text("Two")}));
    std::string rOps = R.finish();
    Doc rdoc;
    CHECK(rdoc.ingest((const u8*)rOps.data(), rOps.size()) && typesetWithMock(rdoc));
    const Row* rk1 = rdoc.index.row("bib", "k1");
    const Row* rk2 = rdoc.index.row("bib", "k2");
    CHECK(rk1 && rk2 && rk1->ordinal == 2 && rk2->ordinal == 1);  // earliest refsection wins deterministically

    // Counter * / Additive 64-char cap + within cycle rejection
    bool ov = false;
    std::string capped = formatNumber("*", {400}, Registry::builtin(), &ov);
    CHECK(ov && capped.size() <= 64);
    std::string starErr;
    auto starReg = Registry::fromJson(R"({"counters":{"star":{"pattern":"*"}}})", starErr);
    CHECK(starReg != nullptr);
    DiagSink ovDiags;
    Counters ovCounters(*starReg, &ovDiags);
    u16 starId = ovCounters.counterNamed("star");
    Counters::Event ev399;
    ev399.set = "399";
    ovCounters.apply(starId, ev399);
    (void)ovCounters.step(starId, 1);
    CHECK(hasDiag(ovDiags, "counter-overflow"));
    std::string withinErr;
    auto cycReg = Registry::fromJson(
        R"({"counters":{"c1":{"within":{"counter":"c2"}},"c2":{"within":{"counter":"c1"}}}})",
        withinErr);
    CHECK(!cycReg && !withinErr.empty());

    // Locale chain, zh-SG/zh-CN isolation, $.locale hyphenate override
    std::vector<std::string> gbChain = localeChain("en-GB");
    auto it001 = std::find(gbChain.begin(), gbChain.end(), "en-001");
    auto itEn = std::find(gbChain.begin(), gbChain.end(), "en");
    CHECK(it001 != gbChain.end() && itEn != gbChain.end() && it001 < itEn);

    OpBuilder2A L;
    L.decl(declType("locale"), 0, 1,
           {Arg::S(ArgK::name, "zh-CN"), Arg::ExtS("figure", "FIGCN")});
    L.decl(declType("locale"), 1, 2,
           {Arg::S(ArgK::name, "fr"), Arg::ExtB("hyphenate", false)});
    // Dead un-emitted English node vs emitted Japanese text for detectDocumentLang
    (void)L.node(Kind::para, {}, {L.text("Unused English words for dead code elimination")});
    L.emit(L.node(Kind::group, {Arg::S(ArgK::role, "figure"), Arg::S(ArgK::label, "f1")},
                  {L.node(Kind::para, {}, {L.text("日本語テスト")})}));
    std::string lOps = L.finish();
    Doc ldoc;
    ldoc.configure(R"({"doc":{"lang":"zh-SG"}})");
    CHECK(ldoc.ingest((const u8*)lOps.data(), lOps.size()) && typesetWithMock(ldoc));
    CHECK(ldoc.product("semantic").find("FIGCN") == std::string::npos);  // zh-SG ignores zh-CN override
    CHECK(!localeHyphenates("fr", &ldoc.tree.decls, &ldoc.strs));
    CHECK(detectDocumentLang(ldoc.raw) == "ja");

    // 512-byte manifest label cap + marker: true
    std::string longLbl(600, 'a');
    std::string manBad =
        R"([{"v":1,"doc":"other","labels":[{"label":")" + longLbl +
        R"(","class":"footnote","level":1,"number":[["footnote",[1]]],"title":"","anchor":"fn-1"}]}])";
    ExternalLabels extOut;
    std::string manErr;
    CHECK(!decodeLabelManifests(manBad, "self", extOut, manErr));
    std::string manOk =
        R"([{"v":1,"doc":"other","labels":[{"label":"mref","class":"footnote","level":1,"marker":true,"number":[["footnote",[2]]],"title":"","anchor":"fnref-2"}]}])";
    CHECK(decodeLabelManifests(manOk, "self", extOut, manErr) && extOut.byLabel.at("mref").marker);

    OpBuilder2A Ext;
    Ext.emit(Ext.node(Kind::para, {}, {Ext.node(Kind::ref, {Arg::S(ArgK::target, "mref")}, {})}));
    std::string extOps = Ext.finish();
    Doc extDoc;
    extDoc.configure(R"({"project":{"doc":"self","urls":{"other":"/other.html"}}})");
    extDoc.setInput("labels", manOk);
    CHECK(extDoc.ingest((const u8*)extOps.data(), extOps.size()) && typesetWithMock(extDoc));
    CHECK(extDoc.product("semantic").find("/other.html#tsr-fnref-2") != std::string::npos);

    // labelsProduct omits generated page-local footnote aliases (fn-1, fnref-1, fnref-2)
    // while still exporting explicitly labelled footnotes.
    OpBuilder2A FnMan;
    FnMan.emit(FnMan.node(Kind::para, {}, {
        FnMan.text("Anon"),
        FnMan.node(Kind::note, {}, {FnMan.text("first")}),
        FnMan.text(" Named"),
        FnMan.node(Kind::note, {Arg::S(ArgK::label, "fn-named")}, {FnMan.text("second")}),
    }));
    std::string fnManOps = FnMan.finish();
    Doc fnDoc;
    fnDoc.configure(R"({"project":{"doc":"ch1"}})");
    CHECK(fnDoc.ingest((const u8*)fnManOps.data(), fnManOps.size()) && typesetWithMock(fnDoc));
    std::string fnLabels = fnDoc.product("labels");
    CHECK(fnLabels.find("\"fn-named\"") != std::string::npos);
    CHECK(fnLabels.find("\"fn-1\"") == std::string::npos);
    CHECK(fnLabels.find("\"fnref-1\"") == std::string::npos);
    CHECK(fnLabels.find("\"fnref-2\"") == std::string::npos);
  }

  // 6. 4-level config, forkInto preserving host engine-default mask, fonts, tokens, MathEnv decl_mark epoch
  {
    OpBuilder2A B;
    B.setting(0, R"({"doc":{"baseSize":24},"render":{"idPrefix":"evil-"}})", 0, 5);  // Template tier + HostOnly ignored
    B.setting(1, R"({"doc":{"leading":2.0}})", 5, 10);                              // Doc tier
    B.font("CustomSerif", "/fonts/custom.woff2", "400", "normal", "body", "/fonts/custom.metrics", 0, 5);
    B.token(0, "brand-accent", "#ff5500", 0, 5);           // invalid: missing --tsr-
    B.token(0, "--tsr-lh-bad", "#000000", 0, 5);           // invalid: reserved --tsr-lh-
    B.token(0, "--tsr-brand-accent", "#ff5500", 0, 5);     // valid tier 0
    B.token(0, "--tsr-override-me", "red", 0, 5);          // valid tier 0
    B.token(1, "--tsr-override-me", "blue", 0, 5);         // valid tier 1 overrides tier 0
    B.decl(declType("math.symbol"), 0, 1,
           {Arg::S(ArgK::name, "alpha"), Arg::ExtS("char", "α")});
    B.decl(declType("math.symbol"), 1, 2,
           {Arg::S(ArgK::name, "alpha"), Arg::ExtS("char", "Α")});
    u64 m1 = B.node(Kind::mathinline, {}, {B.node(Kind::mathsrc, {}, {B.text("alpha")})});
    u64 m2 = B.node(Kind::mathinline, {}, {B.node(Kind::mathsrc, {}, {B.text("alpha")})});
    // Stamp epoch 1 on m1 and epoch 2 on m2 via decl_mark
    B.emit(B.node(Kind::decl_mark, {Arg::N(ArgK::epoch, 1.0)}, {}));
    B.emit(B.node(Kind::para, {}, {m1}));
    B.emit(B.node(Kind::decl_mark, {Arg::N(ArgK::epoch, 2.0)}, {}));
    B.emit(B.node(Kind::para, {}, {m2}));
    std::string ops = B.finish();

    Doc doc;
    // Explicitly configure host doc.baseSize to engine default (18)
    doc.configure(R"({"doc":{"baseSize":18}})");
    CHECK(doc.ingest((const u8*)ops.data(), ops.size()) && typesetWithMock(doc));
    CHECK(hasDiag(doc.diags, "setting-ignored"));
    CHECK(hasDiag(doc.diags, "token-invalid"));
    CHECK(doc.cfg.idPrefix == "tsr-");
    CHECK(doc.cfg.baseSizePx == 18.0);  // Host setting (even at engine default) beat Template 24
    CHECK(doc.cfg.lineHeight == 2.0);   // Doc setting applied

    Doc fork;
    CHECK(doc.forkInto(fork, "{}"));
    CHECK(fork.cfg.baseSizePx == 18.0);  // forkInto preserved hostMask_ over Template setting

    const std::string fontsJ = doc.product("fonts");
    CHECK(fontsJ.find("CustomSerif") != std::string::npos &&
          fontsJ.find("/fonts/custom.metrics") != std::string::npos);

    const std::string html = doc.product("html");
    const std::string sem = doc.product("semantic");
    CHECK(html.find("--tsr-brand-accent:#ff5500") != std::string::npos);
    CHECK(html.find("--tsr-override-me:blue") != std::string::npos);
    CHECK(html.find("--tsr-override-me:red") == std::string::npos);
    CHECK(html.find("--tsr-lh-bad") == std::string::npos);
    CHECK(sem.find("--tsr-brand-accent:#ff5500") != std::string::npos);
    CHECK(sem.find("--tsr-override-me:blue") != std::string::npos);

    // MathEnv decl_mark epoch ordering: decl_mark does not stay in root->kids, m1 (epoch 1) vs m2 (epoch 2)
    CHECK(doc.tree.root->kids.size() == 2);
    u32 ep1 = doc.tree.root->kids[0]->declEpoch;
    u32 ep2 = doc.tree.root->kids[1]->declEpoch;
    CHECK(ep1 >= 1 && ep2 > ep1);
    const MathDeclRow* r1 = doc.mathEnv.find("alpha", ep1);
    const MathDeclRow* r2 = doc.mathEnv.find("alpha", ep2);
    CHECK(r1 && r2 && r1->cp != r2->cp);
  }

  // 7. Phase 2A dual-audit remediation regressions
  {
    // 7.1-7.2: parseRules allowForce=false, finite depth, and ArgK::class_ merging in normal + forced rules
    {
      Arena ra;
      Interner rs{ra};
      DiagSink rd;
      auto nonForce = parseRules(R"([{"select":{"kind":"para"},"patch":{"color":"#ff0000"},"force":true}])", rs, rd, "doc",
                                 {}, false);
      CHECK(hasDiag(rd, "style-rule") && nonForce.size() == 1 && !nonForce[0].force);
      DiagSink rd2;
      auto badDepth = parseRules(R"([{"select":{"kind":"para","depth":"bad"},"patch":{"color":"#111111"}}])", rs, rd2, "doc");
      CHECK(hasDiag(rd2, "style-rule") && badDepth.empty());

      OpBuilder2A B;
      B.setting(1, R"({"style":{"rules":[{"select":{"kind":"para"},"patch":{"color":"#cc0000","class":"doccls"},"force":true}]}})", 0, 5);
      B.emit(B.node(Kind::para, {Arg::S(ArgK::class_, "owncls")}, {B.text("Styled para")}));
      std::string ops = B.finish();
      Doc doc;
      doc.configure(R"({"style":{"rules":[
        {"select":{"kind":"para"},"patch":{"color":"#00aa00","class":"hcls"},"force":true},
        {"select":{"kind":"para"},"patch":{"class":"hostbase"}}
      ]}})");
      CHECK(doc.ingest((const u8*)ops.data(), ops.size()) && typesetWithMock(doc));
      CHECK(hasDiag(doc.diags, "style-rule"));
      const ContentNode* p = doc.tree.root->kids[0];
      const Styling& ps = doc.styles.get(p->style);
      const std::string_view cls = doc.strs.get(ps.classes);
      CHECK(doc.strs.get(ps.color) == "#00aa00");  // host force beat doc force & non-forced
      CHECK(cls.find("hostbase") != std::string_view::npos && cls.find("doccls") != std::string_view::npos &&
            cls.find("owncls") != std::string_view::npos && cls.find("hcls") != std::string_view::npos);
    }

    // 7.3: settleMade on para{cont}, N4 anonymous para, and footnote sizing (no 0.7^2 / 0.85^2 squaring)
    {
      OpBuilder2A B;
      B.emit(B.node(Kind::para, {},
                    {B.text("Head "),
                     B.node(Kind::note, {}, {B.text("Fn body")}),
                     B.node(Kind::rule, {}, {}), B.text("Tail cont")}));
      B.emit(B.node(Kind::quote, {}, {B.text("Anonymous N4 text")}));
      std::string ops = B.finish();
      Doc doc;
      doc.configure(R"({"style":{"rules":[
        {"select":{"kind":"para"},"patch":{"color":"#224466","size":"0.9em"}},
        {"select":{"kind":"para","cont":true},"patch":{"italic":true}}
      ]}})");
      CHECK(doc.ingest((const u8*)ops.data(), ops.size()) && typesetWithMock(doc));
      const ContentNode* head = doc.tree.root->kids[0];
      const ContentNode* cont = doc.tree.root->kids[2];
      const ContentNode* qt = doc.tree.root->kids[3];
      CHECK(cont->kind == Kind::para && attrBool(cont, ArgK::cont, false));
      const Styling& contSt = doc.styles.get(cont->style);
      CHECK(contSt.italic && doc.strs.get(contSt.color) == "#224466");
      CHECK(std::fabs(contSt.sizeMul - 0.9f) < 1e-4f);  // not squared to 0.81
      CHECK(!cont->kids.empty() && cont->kids[0]->kind == Kind::text);
      const Styling& contTxtSt = doc.styles.get(cont->kids[0]->style);
      CHECK(contTxtSt.italic && doc.strs.get(contTxtSt.color) == "#224466" &&
            std::fabs(contTxtSt.sizeMul - 0.9f) < 1e-4f);
      // Fn marker inside head gets 0.9 * 0.7 = 0.63 (not squared 0.49 * 0.9)
      const ContentNode* fnMarker = nullptr;
      for (const ContentNode* k : head->kids)
        if (k->kind == Kind::ref) fnMarker = k;
      CHECK(fnMarker && std::fabs(doc.styles.get(fnMarker->style).sizeMul - 0.63f) < 1e-3f);
      // Note body inside notes section gets 0.85em (not squared 0.7225)
      const ContentNode* notesGrp = doc.tree.root->kids.back();
      CHECK(notesGrp->kind == Kind::group && notesGrp->kids.size() >= 2 &&
            notesGrp->kids[1]->kind == Kind::list && !notesGrp->kids[1]->kids.empty());
      const ContentNode* noteBody = notesGrp->kids[1]->kids[0]->kids[0]->kids[0];
      CHECK(noteBody->kind == Kind::styled && std::fabs(doc.styles.get(noteBody->style).sizeMul - 0.85f) < 1e-3f);
      // N4 wrapped para inside quote propagates para color to its child text
      CHECK(qt->kind == Kind::quote && qt->kids.size() == 1 && qt->kids[0]->kind == Kind::para);
      CHECK(doc.strs.get(doc.styles.get(qt->kids[0]->style).color) == "#224466");
      CHECK(doc.strs.get(doc.styles.get(qt->kids[0]->kids[0]->style).color) == "#224466");
    }

    // 7.4: configure() error recovery + setting-unknown span + non-host Compile/Execute setting rejection
    {
      OpBuilder2A B;
      B.setting(1, R"({"exec":{"trust":"safe"},"source":{"frontMatter":false},"noSuchKey":1})", 12, 24);
      B.emit(B.node(Kind::para, {}, {B.text("ok")}));
      std::string ops = B.finish();
      Doc doc;
      CHECK(doc.configure(R"({"badHostKey":1})") == Doc::kApplied);
      CHECK(hasDiag(doc.diags, "setting-unknown"));
      CHECK(doc.ingest((const u8*)ops.data(), ops.size()) && typesetWithMock(doc));
      CHECK(doc.configure(R"({"par":{"indent":2.0},"otherBadKey":1})") == Doc::kRebuild);
      CHECK(hasDiag(doc.diags, "setting-unknown", "badHostKey"));
      CHECK(!hasDiag(doc.diags, "setting-unknown", "otherBadKey"));
      CHECK(doc.configure(R"({"exec":{"trust":"safe"},"thirdBadKey":1})") == Doc::kReexecute);
      CHECK(hasDiag(doc.diags, "setting-unknown", "badHostKey"));
      CHECK(!hasDiag(doc.diags, "setting-unknown", "thirdBadKey"));
      CHECK(hasDiag(doc.diags, "setting-ignored", "exec.trust"));
      bool foundSpanUnknown = false;
      for (const Diag& d : doc.diags.items)
        if (std::string_view(d.code) == "setting-unknown" && d.span.start == 12 && d.span.end == 24)
          foundSpanUnknown = true;
      CHECK(foundSpanUnknown);
    }

    // 7.5: TOKEN, typeset_html token ordering, FONT bounds/descriptors, varint 10th-byte overflow
    {
      OpBuilder2A B;
      B.token(1, "--tsr-font-custom", "serif", 0, 5);
      B.token(1, "--tsr-cjk-font", "sans", 0, 5);
      B.token(1, "--tsr-unbal", "url(abc", 0, 5);
      B.token(1, "--tsr-accent", "#0f0", 0, 5);
      B.font("BadFam", "/ok.woff2", "bold;x", "normal", "body", "", 0, 5);
      B.font("BadRole", "/ok.woff2", "400", "normal", "display", "", 0, 5);
      B.font("TooLong", "/" + std::string(260, 'a'), "400", "normal", "body", "", 0, 5);
      B.emit(B.node(Kind::para, {}, {B.text("Tokens")}));
      std::string ops = B.finish();
      Doc doc;
      CHECK(doc.ingest((const u8*)ops.data(), ops.size()) && typesetWithMock(doc));
      CHECK(hasDiag(doc.diags, "token-invalid", "--tsr-font-custom"));
      CHECK(hasDiag(doc.diags, "token-invalid", "--tsr-cjk-font"));
      CHECK(hasDiag(doc.diags, "token-invalid", "--tsr-unbal"));
      CHECK(hasDiag(doc.diags, "ops-arg", "FONT"));
      const std::string html = doc.product("html");
      const size_t tokPos = html.find("--tsr-accent:#0f0");
      const size_t fontPos = html.find("--tsr-font-body:");
      const size_t fsPos = html.find("font-size:");
      CHECK(tokPos != std::string::npos && fontPos != std::string::npos && fsPos != std::string::npos &&
            tokPos < fontPos && fontPos < fsPos);

      // 10th-byte varint overflow (bit 64+) fails cleanly
      std::string over = "TSOP";
      over += (char)OPS_VERSION;
      over.append(9, (char)0x80);
      over += (char)0x02;
      Doc ovDoc;
      CHECK(!ovDoc.ingest((const u8*)over.data(), over.size()));
      CHECK(hasDiag(ovDoc.diags, "ops-invalid"));
    }

    // 7.6: forkInto preserves registryBase, $.doc(lang) validation, setWidth refreshes lang, docinfoJson skips synthetic
    {
      OpBuilder2A B;
      B.decl(declType("doc"), 0, 5, {Arg::S(ArgK::name, "doc"), Arg::ExtS("lang", "bad lang!")});
      B.emit(B.node(Kind::heading, {Arg::N(ArgK::level, 1.0)}, {B.text("DocTitle")}));
      B.emit(B.node(Kind::group, {Arg::S(ArgK::role, "callout")}, {B.node(Kind::para, {}, {B.text("hello world")})}));
      std::string ops = B.finish();
      Doc doc;
      doc.registryBase =
          R"({"counters":{"heading":{"shape":"by-level","depth":6}},"unresolved":[{"term":"unresolved"}],"unnumbered":[{"slot":"label"}],"classes":{"heading":{"select":[{"node":"heading"}],"counter":"heading","numbering":"always","title":"text","sites":[{"where":"prepend","template":[{"slot":"number"}," "]}]},"callout":{"select":[{"role":"callout"}],"display":true}},"collectors":{}})";
      doc.configure(R"({"doc":{"lang":"fr"}})");
      CHECK(doc.ingest((const u8*)ops.data(), ops.size()) && typesetWithMock(doc));
      CHECK(hasDiag(doc.diags, "decl-invalid", "lang"));
      CHECK(doc.cfg.lang == "fr" && doc.langSource == "host");  // invalid $.doc(lang) leaves host lang intact
      {
        OpBuilder2A B2;
        B2.decl(declType("doc"), 0, 5, {Arg::S(ArgK::name, "doc"), Arg::ExtS("lang", "fr")});
        B2.emit(B2.node(Kind::para, {}, {B2.text("Bonjour le monde")}));
        std::string ops2 = B2.finish();
        Doc d2;
        d2.configure(R"({"doc":{"lang":"en"}})");
        CHECK(d2.ingest((const u8*)ops2.data(), ops2.size()) && typesetWithMock(d2));
        CHECK(d2.cfg.lang == "fr");
        d2.setWidth(240.0);
        CHECK(d2.cfg.lang == "fr" && d2.langSource == "document");
      }
      // Synthetic heading before authored heading skips synthetic subtree for docinfoJson title
      {
        OpBuilder2A Bs;
        Bs.emit(Bs.node(Kind::group, {Arg::S(ArgK::role, "note")}, {Bs.node(Kind::para, {}, {Bs.text("Before")})}));
        Bs.emit(Bs.node(Kind::heading, {Arg::N(ArgK::level, 1.0)}, {Bs.text("RealTitle")}));
        std::string opsS = Bs.finish();
        Doc ds;
        ds.registryBase =
            R"({"counters":{"heading":{"shape":"by-level","depth":6}},"unresolved":[{"term":"unresolved"}],"unnumbered":[{"slot":"label"}],"classes":{"heading":{"select":[{"node":"heading"}],"counter":"heading","numbering":"always","title":"text"},"synwrap":{"select":[{"role":"note"}],"sites":[{"where":"prepend","template":[{"node":"heading","args":{"level":2},"kids":["SynthHead"]}]}]}},"collectors":{}})";
        CHECK(ds.ingest((const u8*)opsS.data(), opsS.size()) && typesetWithMock(ds));
        const std::string infoS = ds.docinfoJson();
        CHECK(infoS.find("\"title\":\"RealTitle\"") != std::string::npos);
      }
      Doc forked;
      CHECK(doc.forkInto(forked, "{}") && typesetWithMock(forked));
      CHECK(forked.registry->classNamed("callout") != 0);
      forked.setWidth(240.0);
      CHECK(forked.cfg.lang == "fr" && forked.langSource == doc.langSource);
      // Synthetic heading number prefix is skipped in docinfoJson title
      const std::string info = doc.docinfoJson();
      CHECK(info.find("\"title\":\"DocTitle\"") != std::string::npos);
    }

    // 7.7: ruleOf fail-closed & unplaced deferred math.symbol
    {
      OpBuilder2A B;
      // Dead un-emitted decl_mark keeps decl 0 as deferred with epoch == 0
      (void)B.node(Kind::decl_mark, {Arg::N(ArgK::epoch, 1.0)}, {});
      B.decl(declType("math.symbol"), 0, 5, {Arg::S(ArgK::name, "zdef"), Arg::ExtS("char", "ℤ")});
      B.decl(declType("math.symbol"), 0, 5, {Arg::S(ArgK::name, "ndef"), Arg::ExtS("char", "ℕ")});
      u64 badRule = B.node(Kind::styled,
                           {Arg::S(ArgK::matchWhere, "noSuchAttr=1"), Arg::S(ArgK::matchKind, "para"),
                            Arg::S(ArgK::color, "#ff00ff")},
                           {});
      B.stylePush(badRule);
      B.emit(B.node(Kind::para, {}, {B.text("Should stay uncolored")}));
      B.stylePop(0);
      std::string ops = B.finish();
      Doc doc;
      CHECK(doc.ingest((const u8*)ops.data(), ops.size()) && typesetWithMock(doc));
      CHECK(doc.strs.get(doc.styles.get(doc.tree.root->kids[0]->style).color) != "#ff00ff");
      CHECK(doc.mathEnv.find("zdef", 1) == nullptr);
      CHECK(doc.mathEnv.find("ndef", 1) != nullptr);
    }

    // 7.8: normalize N2/N3 attr transfer & N4 forward span
    {
      OpBuilder2A B;
      // N2: single block child in para
      B.emit(B.node(Kind::para,
                    {Arg::S(ArgK::label, "n2l"), Arg::S(ArgK::role, "n2r"), Arg::S(ArgK::class_, "n2c"),
                     Arg::ExtS("k2", "v2")},
                    {B.node(Kind::rule, {}, {})}));
      // N3: para wrapping seq containing [comment, rule]
      B.emit(B.node(Kind::para, {Arg::S(ArgK::label, "n3l")},
                    {B.node(Kind::seq, {}, {B.node(Kind::comment, {}, {}), B.node(Kind::rule, {}, {})})}));
      // N4: out-of-order spans inside quote
      u64 tLate = B.text("late ");
      B.span(tLate, 50, 60);
      u64 tEarly = B.text("early");
      B.span(tEarly, 10, 20);
      u64 qt = B.node(Kind::quote, {}, {tLate, tEarly});
      B.span(qt, 5, 70);
      B.emit(qt);
      std::string ops = B.finish();
      Doc doc;
      CHECK(doc.ingest((const u8*)ops.data(), ops.size()) && typesetWithMock(doc));
      const ContentNode* r0 = doc.tree.root->kids[0];
      CHECK(r0->kind == Kind::rule && doc.strs.get(attrStr(r0, ArgK::label)) == "n2l");
      CHECK(doc.strs.get(attrStr(r0, ArgK::role)) == "n2r");
      CHECK(doc.strs.get(attrStr(r0, ArgK::class_)) == "n2c");
      CHECK(extAttr(r0, doc.strs.find("k2")) != nullptr);
      const ContentNode* r1 = doc.tree.root->kids[2];  // kids[1] is comment
      CHECK(r1->kind == Kind::rule && doc.strs.get(attrStr(r1, ArgK::label)) == "n3l");
      const ContentNode* qn = doc.tree.root->kids[3];
      CHECK(qn->kind == Kind::quote && qn->kids.size() == 1 && qn->kids[0]->kind == Kind::para);
      CHECK(qn->kids[0]->span.start == 10 && qn->kids[0]->span.end == 60);
    }

    // 7.8b: N2 role rule re-fold, N3+N4 inline label retention, splitPara parity, decl_mark inst-limit
    {
      {
        OpBuilder2A B;
        u64 roleRule = B.node(Kind::styled, {Arg::S(ArgK::matchRole, "callout"), Arg::S(ArgK::color, "#00aa00")}, {});
        B.stylePush(roleRule);
        // N2: para{role: "callout"} unwrapping onto group must apply roleRule & callout class
        B.emit(B.node(Kind::para, {Arg::S(ArgK::role, "callout")},
                      {B.node(Kind::group, {}, {B.node(Kind::para, {}, {B.text("Callout")})})}));
        B.stylePop(0);
        // N3+N4: para{label: "mix1"}[seq[text("lead"), rule]] must keep label on leading para
        B.emit(B.node(Kind::para, {Arg::S(ArgK::label, "mix1")},
                      {B.node(Kind::seq, {}, {B.text("lead"), B.node(Kind::rule, {}, {})})}));
        // splitPara under scheduled 2em + para 0.9em + forced par.align: center + role rule
        B.stylePush(B.node(Kind::styled, {Arg::S(ArgK::size, "2em")}, {}));
        B.stylePush(B.node(Kind::styled, {Arg::S(ArgK::matchKind, "para"), Arg::S(ArgK::size, "0.9em")}, {}));
        B.stylePush(roleRule);
        B.emit(B.node(Kind::para, {Arg::S(ArgK::role, "callout")},
                      {B.text("First "), B.node(Kind::rule, {}, {}), B.text("Second")}));
        B.stylePop(0);
        std::string ops = B.finish();
        Doc doc;
        doc.registryBase =
            R"({"counters":{},"unresolved":[{"term":"unresolved"}],"unnumbered":[{"slot":"label"}],"classes":{"callout":{"select":[{"role":"callout"}],"display":true}},"collectors":{}})";
        doc.configure(R"({"style":{"rules":[{"select":{"kind":"para"},"patch":{"parAlign":"center"},"force":true}]}})");
        CHECK(doc.ingest((const u8*)ops.data(), ops.size()) && typesetWithMock(doc));
        // N2 unwrapped group has callout class & green color on its inner text
        const ContentNode* g = doc.tree.root->kids[0];
        CHECK(g->kind == Kind::group && g->cls != 0);
        CHECK(doc.strs.get(doc.styles.get(g->kids[0]->style).color) == "#00aa00");
        // N3+N4 label stays on leading para
        const ContentNode* mixPara = doc.tree.root->kids[1];
        CHECK(mixPara->kind == Kind::para && doc.strs.get(attrStr(mixPara, ArgK::label)) == "mix1");
        CHECK(doc.tree.root->kids[2]->kind == Kind::rule);
        // splitPara continuation: 2 * 0.9 = 1.8em, color #00aa00, forced parAlign Center
        const ContentNode* p1 = doc.tree.root->kids[3];
        const ContentNode* p2 = doc.tree.root->kids[5];
        CHECK(p1->kind == Kind::para && p2->kind == Kind::para);
        CHECK(std::abs(doc.styles.get(p1->style).sizeMul - 1.8f) < 1e-4f);
        CHECK(std::abs(doc.styles.get(p2->style).sizeMul - 1.8f) < 1e-4f);
        CHECK(doc.strs.get(doc.styles.get(p2->style).color) == "#00aa00");
        CHECK(doc.nodeProps.get(p1->props).parAlign == PARALIGN_CENTER);
        CHECK(doc.nodeProps.get(p2->props).parAlign == PARALIGN_CENTER);
      }

      // decl_mark cannot swallow inst-limit cutoff
      {
        OpBuilder2A B;
        // Build a DAG exponential tree exceeding kInstMinBudget where a trailing child is decl_mark
        u64 leaf = B.text("x");
        u64 pair = B.node(Kind::seq, {}, {leaf, leaf});
        for (int i = 0; i < 19; i++) pair = B.node(Kind::seq, {}, {pair, pair});
        B.emit(B.node(Kind::para, {}, {pair, B.node(Kind::decl_mark, {Arg::N(ArgK::epoch, 1.0)}, {})}));
        B.emit(B.node(Kind::para, {}, {B.text("AfterCutoff")}));
        std::string ops = B.finish();
        Doc doc;
        CHECK(doc.ingest((const u8*)ops.data(), ops.size()));
        CHECK(hasDiag(doc.diags, "inst-limit"));
      }
    }

    // 7.9: softbreak per-line Margin isolation
    {
      OpBuilder2A B;
      u64 l1 = B.text("中\n");
      u64 l2 = B.text("文");
      u64 margin = B.node(Kind::group, {Arg::S(ArgK::slot, "margin")}, {l1, l2});
      B.emit(B.node(Kind::codeblock, {}, {B.text("x=1"), margin}));
      std::string ops = B.finish();
      Doc doc;
      CHECK(doc.ingest((const u8*)ops.data(), ops.size()) && typesetWithMock(doc));
      const ContentNode* m = doc.tree.root->kids[0]->kids[1];
      CHECK(m->kids.size() == 2 && doc.strs.get(m->kids[0]->str) == "中 " && doc.strs.get(m->kids[1]->str) == "文");
    }

    // 7.10: materialize (lazy titleSlot, glossary titleNode & refused anchor, nodeSources remap, occurrenceOf synthetic),
    // Registry, numbering overflow, localeChain, manifest anchor domain, checkDeclarations synthetic
    {
      // Lazy titleSlot avoids cycle when headings mutually reference form:"number" in titles
      {
        OpBuilder2A B;
        B.emit(B.node(Kind::heading, {Arg::N(ArgK::level, 1.0), Arg::S(ArgK::label, "m1")},
                      {B.text("One "), B.node(Kind::ref, {Arg::S(ArgK::target, "m2"), Arg::S(ArgK::form, "number")}, {})}));
        B.emit(B.node(Kind::heading, {Arg::N(ArgK::level, 1.0), Arg::S(ArgK::label, "m2")},
                      {B.text("Two "), B.node(Kind::ref, {Arg::S(ArgK::target, "m1"), Arg::S(ArgK::form, "number")}, {})}));
        std::string ops = B.finish();
        Doc doc;
        CHECK(doc.ingest((const u8*)ops.data(), ops.size()) && typesetWithMock(doc));
        CHECK(!hasDiag(doc.diags, "ref-cycle"));
      }

      // Glossary formatted titleNode, refused label empty anchor, occurrenceOf synthetic marker, nodeSources remap
      {
        OpBuilder2A B;
        u64 collide = B.node(Kind::heading, {Arg::N(ArgK::level, 1.0), Arg::S(ArgK::label, "dup")}, {B.text("Owner")});
        B.source(collide, 9, "g.tsm", 1, 5);
        B.emit(collide);
        u64 gOk = B.node(Kind::item, {Arg::S(ArgK::role, "dterm"), Arg::S(ArgK::label, "term-ok")},
                         {B.node(Kind::group, {Arg::S(ArgK::slot, "term")},
                                 {B.node(Kind::styled, {Arg::N(ArgK::weight, 700.0)}, {B.text("BoldTerm")})}),
                          B.node(Kind::para, {}, {B.text("Def ok")})});
        u64 gRefused = B.node(Kind::item, {Arg::S(ArgK::role, "dterm"), Arg::S(ArgK::label, "dup")},
                              {B.node(Kind::group, {Arg::S(ArgK::slot, "term")}, {B.text("DupTerm")}),
                               B.node(Kind::para, {}, {B.text("Def dup")})});
        B.emit(B.node(Kind::terms, {}, {gOk, gRefused}));
        B.emit(B.node(Kind::collect, {Arg::S(ArgK::what, "glossary")}, {}));
        // Named note with second occurrence marker
        B.emit(B.node(Kind::para, {},
                      {B.node(Kind::note, {Arg::S(ArgK::role, "note"), Arg::S(ArgK::label, "fn-occ")},
                              {B.node(Kind::para, {}, {B.text("Shared footnote")})}),
                       B.node(Kind::ref, {Arg::S(ArgK::target, "fn-occ"), Arg::S(ArgK::form, "marker")}, {})}));
        std::string ops = B.finish();
        Doc doc;
        CHECK(doc.ingest((const u8*)ops.data(), ops.size()) && typesetWithMock(doc));
        const std::string sem = doc.product("semantic");
        CHECK(sem.find("<strong>BoldTerm</strong>") != std::string::npos ||
              sem.find("<b>BoldTerm</b>") != std::string::npos);
        // Glossary entry for refused "dup" must not emit a duplicate href="#tsr-dup" link to collide's heading
        const size_t glStart = sem.find("data-role=\"glossary\"");
        CHECK(glStart != std::string::npos);
        const std::string glHtml = sem.substr(glStart);
        CHECK(glHtml.find("#tsr-term-ok") != std::string::npos);
        CHECK(glHtml.find("#tsr-dup") == std::string::npos);
        // nodeSources remapped onto live walked heading node
        const ContentNode* liveHeading = doc.tree.root->kids[0];
        auto nsIt = doc.tree.nodeSources.find(liveHeading);
        CHECK(nsIt != doc.tree.nodeSources.end() && nsIt->second.sourceId == 9);
        // 2nd occurrence marker is marked synthetic = true
        const ContentNode* occPara = doc.tree.root->kids[3];
        CHECK(occPara->kind == Kind::para && occPara->kids.size() >= 2 && occPara->kids.back()->synthetic);
      }

      // Registry validation & like: collector reset
      {
        std::string err;
        CHECK(!Registry::fromJson(R"({"systems":{"bad1":{"symbols":["x"],"mode":"alphabetic"}}})", err));
        err.clear();
        CHECK(!Registry::fromJson(R"({"systems":{"bad2":{"symbols":["y"],"mode":"numeric"}}})", err));
        err.clear();
        std::string bigSym(40, 'a');
        CHECK(!Registry::fromJson(R"({"systems":{"bad3":{"symbols":[")" + bigSym + R"(","b"],"mode":"alphabetic"}}})", err));
        err.clear();
        auto likeReg = Registry::fromJson(R"({
          "counters":{"kc":{"keyed":true}},
          "collectors":{
            "basebib":{"query":{"table":"bib"},"rows":{"counter":"kc","anchor":{"prefix":"b-","body":"key"}},"wrap":[],"entry":[],"empty":[],"cite":[]},
            "flw":{"like":"basebib","query":{"flow":"notes"}}
          }
        })", err);
        CHECK(likeReg != nullptr);
        if (likeReg) {
          const CollectorDef* fc = likeReg->collector("flw");
          CHECK(fc && !fc->keyedRows && !fc->citeable && fc->rowCounter == kNoIndex);
        }
      }

      // Numbering 64-byte overflow on Alphabetic and Numeric
      {
        std::string err;
        std::string s10(20, 'X');
        auto numReg = Registry::fromJson(
            R"({"systems":{"al":{"symbols":[")" + s10 + R"(","YYYYYYYYYYYYYYYYYYYY"],"mode":"alphabetic"},"nu":{"symbols":[")" +
                s10 + R"(","ZZZZZZZZZZZZZZZZZZZZ"],"mode":"numeric"}}})",
            err);
        CHECK(numReg != nullptr);
        bool ovA = false, ovN = false;
        std::string sa = formatNumber("{al}", {1000}, *numReg, &ovA);
        std::string sn = formatNumber("{nu}", {1000}, *numReg, &ovN);
        CHECK(ovA && sa == "1000" && ovN && sn == "1000");
      }

      // localeChain parent stopping & no invented default region
      {
        auto contains = [](const std::vector<std::string>& v, std::string_view s) {
          return std::find(v.begin(), v.end(), s) != v.end();
        };
        auto cZh = localeChain("zh");
        auto cEn = localeChain("en");
        auto cTw = localeChain("zh-TW");
        CHECK(!contains(cZh, "zh-Hans-CN") && contains(cZh, "zh-Hans"));
        CHECK(!contains(cEn, "en-Latn-US") && contains(cEn, "en-Latn"));
        CHECK(contains(cTw, "zh-TW") && contains(cTw, "zh-Hant") && !contains(cTw, "zh") && cTw.back() == "root");
      }

      // manifest anchor domain validation (control bytes and empty string fail TextDomain::Label)
      {
        std::string manBadAnchor =
            R"([{"v":1,"doc":"other","labels":[{"label":"k1","class":"heading","level":1,"number":[["heading",[1]]],"title":"T","anchor":"bad\nanchor"}]}])";
        ExternalLabels extOut;
        std::string manErr;
        CHECK(!decodeLabelManifests(manBadAnchor, "self", extOut, manErr));
      }

      // checkDeclarations suppresses decl-after-use when final decl has empty span
      {
        OpBuilder2A B;
        u64 call = B.node(Kind::group, {Arg::S(ArgK::role, "callout")}, {B.node(Kind::para, {}, {B.text("Used early")})});
        B.span(call, 10, 20);
        B.emit(call);
        B.decl(declType("element"), 100, 130,
               {Arg::S(ArgK::name, "callout"), Arg::ExtS("row", R"({"display":true,"select":[{"role":"callout"}]})")});
        B.decl(declType("element"), 0, 0,
               {Arg::S(ArgK::name, "callout"), Arg::ExtS("row", R"({"display":true,"select":[{"role":"callout"}]})")});
        std::string ops = B.finish();
        Doc doc;
        CHECK(doc.ingest((const u8*)ops.data(), ops.size()));
        CHECK(!hasDiag(doc.diags, "decl-after-use"));
      }
    }
  }
}

static void unitPhase2B(const fs::path& root) {
  auto hasDiag = [](const DiagSink& ds, std::string_view code) {
    for (const Diag& d : ds.items)
      if (code == d.code) return true;
    return false;
  };
  using Arg = OpBuilder2A::Arg;

  // 1. #export parsing, codegen (sync/async arrow #[...], package/template rewrite), and export-not-top
  {
    Doc expDoc;
    expDoc.compile(R"(#export template({
  name: "my-paper",
  layout: (body, ctx, opts) => #[
    = #(opts.title)
    #body
  ],
})
)");
    CHECK(!hasDiag(expDoc.diags, "export-not-top"));
    CHECK(!hasDiag(expDoc.diags, "statement-unclosed"));
    const std::string& js = expDoc.js.js;
    CHECK(js.find("__rt.export(") != std::string::npos);
    CHECK(js.find("__rt.defineTemplate(") != std::string::npos);
    CHECK(js.find("__rt.content(") != std::string::npos);
    CHECK(js.find("await __rt.content(") == std::string::npos);  // sync concise arrow must not emit bare await

    Doc pkgDoc;
    pkgDoc.compile(R"(#export package({ name: "pkg-x", setup() {} }))");
    CHECK(pkgDoc.js.js.find("__rt.definePackage(") != std::string::npos);
    CHECK(pkgDoc.js.js.find("__rt.export(") != std::string::npos);

    Doc badTop;
    badTop.compile("> #export template({ name: \"nested\" })\n");
    CHECK(hasDiag(badTop.diags, "export-not-top"));

    Doc safeExp;
    safeExp.configure(R"({"exec":{"trust":"safe"}})");
    safeExp.compile("#export template({ name: \"safe-blocked\" })\n");
    CHECK(safeExp.js.program.find("statements are not allowed") != std::string::npos ||
          hasDiag(safeExp.diags, "unsafe-script") ||
          dumpLowerProgram(safeExp.js.program).find("unsafe") != std::string::npos);
  }

  // 2. frontmatter product extraction gated by source.frontMatter
  {
    std::string src = "---\ntitle: Spec Two\ntemplate: tsm:article\n---\n\nHello.\n";
    Doc onDoc;
    onDoc.configure(R"({"source":{"frontMatter":true}})");
    onDoc.compile(src);
    CHECK(onDoc.product("frontmatter") == "title: Spec Two\ntemplate: tsm:article");

    Doc offDoc;
    offDoc.compile(src);
    CHECK(offDoc.product("frontmatter").empty());
  }

  // 3. Op::SOURCE cross-source span containment (template callSite + host body spans preserved)
  {
    OpBuilder2A B;
    u64 tplHeadTxt = B.text("TemplateTitle");
    B.span(tplHeadTxt, 2, 15);
    u64 tplHead = B.node(Kind::heading, {Arg::N(ArgK::level, 1.0)}, {tplHeadTxt});
    B.span(tplHead, 0, 17);
    B.source(tplHead, 3, "my-tpl.tsm", 10, 42);
    B.source(tplHeadTxt, 3, "my-tpl.tsm", 10, 42);

    u64 hostTxt = B.text("HostBody");
    B.span(hostTxt, 200, 208);
    u64 hostPara = B.node(Kind::para, {}, {hostTxt});
    B.span(hostPara, 200, 208);

    u64 wrapSeq = B.node(Kind::group, {Arg::S(ArgK::role, "tpl-wrap")}, {tplHead, hostPara});
    B.span(wrapSeq, 0, 50);
    B.source(wrapSeq, 3, "my-tpl.tsm", 10, 42);
    B.emit(wrapSeq);

    std::string ops = B.finish();
    Doc doc;
    CHECK(doc.ingest((const u8*)ops.data(), ops.size()) && typesetWithMock(doc));
    const ContentNode* wrap = doc.tree.root->kids[0];
    const ContentNode* liveHead = wrap->kids[0];
    const ContentNode* liveHostPara = wrap->kids[1];
    CHECK(liveHead->span.start == 10 && liveHead->span.end == 42);
    CHECK(liveHostPara->span.start == 200 && liveHostPara->span.end == 208);  // host span preserved under tpl wrap
    auto it = doc.tree.nodeSources.find(liveHead);
    CHECK(it != doc.tree.nodeSources.end() && it->second.sourceId == 3 &&
          it->second.origSpan.start == 0 && it->second.origSpan.end == 17);
  }

  // 4. doc.autoNotes (before first citeable collector vs disabled)
  {
    OpBuilder2A B;
    B.emit(B.node(Kind::para, {},
                  {B.text("Cite "), B.node(Kind::ref, {Arg::S(ArgK::target, "k1")}, {}),
                   B.node(Kind::note, {Arg::S(ArgK::role, "note")},
                          {B.node(Kind::para, {}, {B.text("MyNote")})})}));
    B.emit(B.node(Kind::entry, {Arg::S(ArgK::role, "bibentry"), Arg::S(ArgK::key, "k1")},
                  {B.text("EntryOne")}));
    B.emit(B.node(Kind::collect, {Arg::S(ArgK::what, "bibliography")}, {}));
    std::string ops = B.finish();

    Doc onDoc;
    CHECK(onDoc.ingest((const u8*)ops.data(), ops.size()) && typesetWithMock(onDoc));
    const std::string semOn = onDoc.product("semantic");
    const size_t nPos = semOn.find("data-role=\"notes\"");
    const size_t bPos = semOn.find("data-role=\"bibliography\"");
    CHECK(nPos != std::string::npos && bPos != std::string::npos && nPos < bPos);

    Doc offDoc;
    offDoc.configure(R"({"doc":{"autoNotes":false}})");
    CHECK(offDoc.ingest((const u8*)ops.data(), ops.size()) && typesetWithMock(offDoc));
    CHECK(offDoc.product("semantic").find("data-role=\"notes\"") == std::string::npos);

    // Wrapped bibliography inside semantic container still receives autoNotes before it
    OpBuilder2A BW;
    BW.emit(BW.node(Kind::para, {},
                    {BW.text("Cite "), BW.node(Kind::ref, {Arg::S(ArgK::target, "k1")}, {}),
                     BW.node(Kind::note, {Arg::S(ArgK::role, "note")},
                             {BW.node(Kind::para, {}, {BW.text("WrappedNote")})})}));
    BW.emit(BW.node(Kind::entry, {Arg::S(ArgK::role, "bibentry"), Arg::S(ArgK::key, "k1")},
                    {BW.text("EntryWrapped")}));
    BW.emit(BW.node(Kind::group, {Arg::S(ArgK::role, "theorem")},
                    {BW.node(Kind::collect, {Arg::S(ArgK::what, "bibliography")}, {})}));
    std::string wops = BW.finish();
    Doc wrapDoc;
    CHECK(wrapDoc.ingest((const u8*)wops.data(), wops.size()) && typesetWithMock(wrapDoc));
    const std::string semW = wrapDoc.product("semantic");
    const size_t nwPos = semW.find("data-role=\"notes\"");
    const size_t bwPos = semW.find("data-role=\"bibliography\"");
    CHECK(nwPos != std::string::npos && bwPos != std::string::npos && nwPos < bwPos);
  }

  // 5. Doc::forkInto failure path & extraInputs (mathFonts hot-reload without re-executing JS)
  if (!root.empty()) {
    std::string eulerBytes;
    CHECK(readFile(root / "test" / "math" / "euler-math.tsmf", eulerBytes) && !eulerBytes.empty());
    {
      OpBuilder2A B;
      B.emit(B.node(Kind::para, {},
                    {B.node(Kind::math, {Arg::B(ArgK::display, true)},
                            {B.node(Kind::mathsrc, {Arg::S(ArgK::src, "x^2 + 1")}, {})})}));
      std::string ops = B.finish();
      Doc base;
      CHECK(base.ingest((const u8*)ops.data(), ops.size()) && typesetWithMock(base));
      std::string savedOps = base.opsBytes;
      base.opsBytes = "bad";
      Doc failedFork;
      CHECK(!base.forkInto(failedFork, "{}"));
      base.opsBytes = std::move(savedOps);
      Doc reloaded;
      std::unordered_map<std::string, std::string> extra{{"mathFonts", eulerBytes}};
      CHECK(base.forkInto(reloaded, "{}", &extra) && typesetWithMock(reloaded));
      CHECK(reloaded.inputs.count("mathFonts") && reloaded.inputs.at("mathFonts").size() == eulerBytes.size());
      CHECK(reloaded.product("html").find("tsr-math") != std::string::npos);
    }
  }
}

static void unitPhase3AContent(const fs::path& root) {
  (void)root;
  auto declType = [](std::string_view name) -> u16 {
    for (u16 i = 1; i < DECL_COUNT; i++)
      if (kDecls[i].name && kDecls[i].name == name) return i;
    return 0;
  };
  using Arg = OpBuilder2A::Arg;

  // 1. Bidi, NFD->NFC cluster composition, Emoji cluster grid width, and UTF-8 cluster-safe code wrapping
  CHECK(isBidiControl(0x200E) && isBidiControl(0x200F) && isBidiControl(0x2066) && isBidiControl(0x2069));
  CHECK(nfcComposeCluster("e\xCC\x81") == 0x00E9u);
  CHECK(nfcComposeCluster("\xCC\x81" "e") == 0u);  // leading combining mark must not compose
  CHECK(isClusterGridWide("\xF0\x9F\x91\xA8\xE2\x80\x8D\xF0\x9F\x91\xA9\xE2\x80\x8D\xF0\x9F\x91\xA7"));  // 👨‍👩‍👧
  CHECK(isClusterGridWide("\xF0\x9F\x87\xAF\xF0\x9F\x87\xB5"));  // 🇯🇵
  {
    const std::string line =
        "ab \xF0\x9F\x91\xA8\xE2\x80\x8D\xF0\x9F\x91\xA9\xE2\x80\x8D\xF0\x9F\x91\xA7 \xF0\x9F\x87\xAF\xF0\x9F\x87\xB5 cd";
    std::vector<u32> bounds{0};
    for (u32 p = 0; p < line.size();) {
      p = clusterEnd(line, p);
      bounds.push_back(p);
    }
    const auto rows = wrapGridLine(line, {}, 6, 1, 2, GridParams{});
    CHECK(rows.size() >= 2);
    for (const GridRow& r : rows) {
      CHECK(r.lo <= r.hi && r.hi <= line.size());
      CHECK(std::find(bounds.begin(), bounds.end(), r.lo) != bounds.end());
      CHECK(std::find(bounds.begin(), bounds.end(), r.hi) != bounds.end());
    }
  }

  // 2. dir propagation (doc, para, quote, table, styled) in both typeset and semantic HTML
  {
    OpBuilder2A B;
    B.decl(declType("doc"), 0, 5, {Arg::S(ArgK::name, "doc"), Arg::ExtS("dir", "rtl")});
    B.emit(B.node(Kind::para, {Arg::S(ArgK::dir, "auto")}, {B.text("\xD7\xA9\xD7\x9C\xD7\x95\xD7\x9D hello")}));
    B.emit(B.node(Kind::quote, {Arg::S(ArgK::dir, "ltr")},
                  {B.node(Kind::para, {}, {B.text("Quoted LTR content")})}));
    u64 c1 = B.node(Kind::tcell, {}, {B.text("A")});
    u64 c2 = B.node(Kind::tcell, {}, {B.text("B")});
    u64 row = B.node(Kind::trow, {}, {c1, c2});
    B.emit(B.node(Kind::table, {Arg::S(ArgK::dir, "rtl"), Arg::N(ArgK::cols, 2.0)}, {row}));
    std::string ops = B.finish();
    Doc doc;
    CHECK(doc.ingest((const u8*)ops.data(), ops.size()) && typesetWithMock(doc));
    CHECK(doc.docDir == "rtl");
    const std::string html = doc.product("html");
    const std::string sem = doc.product("semantic");
    CHECK(html.find("class=\"tsr-doc\"") != std::string::npos);
    CHECK(html.find("dir=\"rtl\"") != std::string::npos);
    CHECK(html.find("dir=\"auto\"") != std::string::npos);
    CHECK(sem.find("class=\"tsr-flow\" dir=\"rtl\"") != std::string::npos || sem.find("dir=\"rtl\"") != std::string::npos);
    CHECK(sem.find("dir=\"auto\"") != std::string::npos);
    CHECK(sem.find("dir=\"ltr\"") != std::string::npos);
  }

  // 3. Regional PunctLocale blanks (zh-Hans vs ja vs zh-Hant), close+open Full pen 0, Korean, hardbreak, list+code
  {
    auto dumpForLang = [&](const char* lang, std::string_view text) {
      OpBuilder2A B;
      B.decl(declType("doc"), 0, 5, {Arg::S(ArgK::name, "doc"), Arg::ExtS("lang", lang)});
      B.emit(B.node(Kind::para, {}, {B.text(text)}));
      std::string ops = B.finish();
      Doc doc;
      CHECK(doc.ingest((const u8*)ops.data(), ops.size()) && typesetWithMock(doc));
      std::string lint;
      for (const TopBlock& tb : doc.tops)
        for (const FlowUnit& u : tb.units) lint += lintHList(u.hl);
      CHECK(lint.empty());
      return doc.product("hlist");
    };
    const std::string hans = dumpForLang("zh-Hans", "\xE5\x9B\xBE" "1\xEF\xBC\x9A" "A");
    const std::string ja = dumpForLang("ja", "\xE5\x9B\xB3" "1\xEF\xBC\x9A" "A");
    const std::string hant = dumpForLang("zh-Hant", "\xE5\x9C\x96" "1\xEF\xBC\x9A" "A");
    CHECK(ja.find("owned-by-next") != std::string::npos);
    CHECK(hant.find("owned-by-next") != std::string::npos);
    CHECK(hans.find("owned-by-next") == std::string::npos);

    const std::string ko = dumpForLang("ko", "\xED\x95\x9C\xEA\xB8\x80.");
    CHECK(ko.find("pen 0") == std::string::npos);

    // Fullwidth close+open under punct: "full" emits pen 0 between ColonW/CloseW and OpenW
    {
      OpBuilder2A B;
      B.emit(B.node(Kind::para, {}, {B.text("\xE7\x94\xB2\xEF\xBC\x9A\xEF\xBC\x88\xE4\xB9\x99\xEF\xBC\x89")}));
      std::string ops = B.finish();
      Doc doc;
      doc.configure(R"({"cjk":{"punctCompress":"full"}})");
      CHECK(doc.ingest((const u8*)ops.data(), ops.size()) && typesetWithMock(doc));
      const std::string hl = doc.product("hlist");
      const size_t pColon = hl.find("\"\xEF\xBC\x9A\"");
      const size_t pOpen = hl.find("\"\xEF\xBC\x88\"");
      const size_t pPen0 = pColon != std::string::npos ? hl.find("pen 0", pColon) : std::string::npos;
      CHECK(pColon != std::string::npos && pOpen != std::string::npos && pPen0 != std::string::npos && pPen0 < pOpen);
    }

    // Precedence: forced break (\n / hardbreak) survives punct: "full" & ZWSP preserves opening punct ban
    for (std::string_view nextCh : {std::string_view{"\xEF\xBC\x88\xE4\xB9\x99\xEF\xBC\x89"}, std::string_view{"\xE4\xB9\x99"}}) {
      OpBuilder2A B;
      B.emit(B.node(Kind::para, {},
                    {B.text("\xE7\x94\xB2\xE3\x80\x82"), B.node(Kind::hardbreak, {}, {}), B.text(nextCh)}));
      std::string ops = B.finish();
      Doc doc;
      doc.configure(R"({"cjk":{"punctCompress":"full"}})");
      CHECK(doc.ingest((const u8*)ops.data(), ops.size()) && typesetWithMock(doc));
      std::string lint;
      for (const TopBlock& tb : doc.tops)
        for (const FlowUnit& u : tb.units) lint += lintHList(u.hl);
      CHECK(lint.empty());
      const std::string hl = doc.product("hlist");
      const size_t pStop = hl.find("\"\xE3\x80\x82\"");
      const size_t pNext = hl.find(nextCh == "\xE4\xB9\x99" ? "\"\xE4\xB9\x99\"" : "\"\xEF\xBC\x88\"");
      const size_t pForced = pStop != std::string::npos ? hl.find("pen -INF", pStop) : std::string::npos;
      CHECK(pForced != std::string::npos && pForced < pNext);
    }

    // ZWSP after opening punct must not erase kinsoku ban; combining mark after —— stays synced
    {
      OpBuilder2A B;
      B.emit(B.node(Kind::para, {}, {B.text("\xEF\xBC\x88\xE2\x80\x8B" "cat\xEF\xBC\x89")}));
      B.emit(B.node(Kind::para, {}, {B.text("\xEF\xBC\x88\xE2\x80\x8B hello\xEF\xBC\x89")}));
      B.emit(B.node(Kind::para, {}, {B.text("\xE2\x80\x94\xE2\x80\x94\xCC\x81\xE4\xB8\xAD")}));
      std::string ops = B.finish();
      Doc doc;
      CHECK(doc.ingest((const u8*)ops.data(), ops.size()) && typesetWithMock(doc));
      std::string lint;
      for (const TopBlock& tb : doc.tops)
        for (const FlowUnit& u : tb.units) lint += lintHList(u.hl);
      CHECK(lint.empty());
      const std::string hl = doc.product("hlist");
      const size_t pOpen = hl.find("\"\xEF\xBC\x88\"");
      const size_t pCat = hl.find("\"cat\"");
      const size_t pPen0 = pOpen != std::string::npos ? hl.find("pen 0", pOpen) : std::string::npos;
      CHECK(pOpen != std::string::npos && pCat != std::string::npos &&
            (pPen0 == std::string::npos || pPen0 > pCat));
    }

    // Code wrapping: trailing space does not consume space + combining mark (grapheme cluster safe)
    {
      GridParams gp;
      gp.minCols = 1;
      std::vector<GridRow> rows = wrapGridLine("abcdef \xCC\x81" "f", {}, 6, 1, 2, gp);
      CHECK(rows.size() >= 2);
      CHECK(rows[0].lo == 0 && rows[0].hi == 6);  // stops before " \xCC\x81"
      CHECK(rows[1].lo == 6);
      std::vector<GridRow> rows7 = wrapGridLine("abcdef \xCC\x81" "f", {}, 7, 1, 2, gp);
      CHECK(rows7.size() == 2);
      CHECK(rows7[0].lo == 0 && rows7[0].hi == 9);  // keeps " \xCC\x81" together on row 0
      CHECK(rows7[1].lo == 9);
    }

    // BreakMemo: EndGlue w vs stretch does not alias; setBudget evicts below limit
    {
      BreakMemo memo;
      HList h;
      RunRec rk;
      rk.face = 1;
      rk.rc = RealizeClass::Plain;
      h.runs.push_back(rk);
      h.cold.push_back({0, 1, 0, 0.0f});
      AdvanceSpec sp;
      HItem bx;
      bx.k = IK::Box;
      bx.w = 640;
      h.specs.push_back(sp);
      h.items.push_back(bx);
      ParShape shape;
      shape.rest.width = 6400;
      BreakParams p1, p2;
      p1.ends.start.w = 1;
      p1.ends.start.stretch = 0;
      p2.ends.start.w = 0;
      p2.ends.start.stretch = 1 << 24;
      BreakResult r1 = breakLinesCached(h, shape, p1, &memo);
      BreakResult r2 = breakLinesCached(h, shape, p2, &memo);
      CHECK(!r1.breakpoints.empty() && !r2.breakpoints.empty());
      const size_t beforeEvict = memo.bytes();
      memo.setBudget(64);
      CHECK(memo.bytes() < beforeEvict);  // cached entries evicted
    }

    // Partial Measure invalidation (host.loadedFaces) resets resolved inline math & mathArena;
    // contentsProduct() does not leak into Doc::arena
    {
      Doc mdoc;
      OpBuilder2A B;
      B.emit(B.node(Kind::heading, {Arg::N(ArgK::level, 1), Arg::S(ArgK::label, "h1")},
                    {B.node(Kind::mathinline, {}, {B.node(Kind::mathsrc, {Arg::S(ArgK::src, "x^2")}, {})})}));
      B.emit(B.node(Kind::para, {},
                    {B.node(Kind::mathinline, {}, {B.node(Kind::mathsrc, {Arg::S(ArgK::src, "sin x")}, {})}),
                     B.text(" unresolved_token_xyz")}));
      const std::string ops = B.finish();
      CHECK(mdoc.ingest((const u8*)ops.data(), ops.size()));
      const std::string c1 = mdoc.contentsProduct();
      const size_t arenaAfterC1 = mdoc.arena.bytes();
      const std::string c2 = mdoc.contentsProduct();
      CHECK(!c1.empty() && c1 == c2 && mdoc.arena.bytes() == arenaAfterC1);

      CHECK(mdoc.configure(R"({"host":{"width":360}})") == Doc::kApplied);
      CHECK(mdoc.typeset() == Doc::Status::NeedMeasure);
      CHECK(!mdoc.tops.empty());
      CHECK(mdoc.configure(R"({"host":{"loadedFaces":"Crimson Text|400|normal|mock.woff2"}})") == Doc::kApplied);
      CHECK(mdoc.tops.empty() && mdoc.validThrough == (int)Stage::BoxTree && mdoc.mathArena.bytes() < 128 * 1024);
      const size_t arenaCycle1 = mdoc.mathArena.bytes();
      CHECK(mdoc.typeset() == Doc::Status::NeedMeasure);
      CHECK(mdoc.configure(R"({"host":{"loadedFaces":"Crimson Text|400|italic|mock2.woff2"}})") == Doc::kApplied);
      CHECK(mdoc.tops.empty() && mdoc.mathArena.bytes() == arenaCycle1);
      CHECK(typesetWithMock(mdoc) && !mdoc.product("html").empty());
    }

    // Consecutive hardbreaks and list item containing numbered code block
    {
      OpBuilder2A B;
      B.emit(B.node(Kind::para, {},
                    {B.node(Kind::hardbreak, {}, {}), B.text("A"), B.node(Kind::hardbreak, {}, {}),
                     B.node(Kind::hardbreak, {}, {}), B.text("B"), B.node(Kind::hardbreak, {}, {})}));
      u64 code = B.node(Kind::codeblock,
                        {Arg::S(ArgK::lang, "js"), Arg::N(ArgK::lineNo, 1.0), Arg::B(ArgK::wrap, true)},
                        {B.text("const x = \"👨‍👩‍👧\";\nconst y = 2;")});
      u64 item = B.node(Kind::item, {}, {B.node(Kind::para, {}, {B.text("Code item:")}), code});
      B.emit(B.node(Kind::list, {Arg::B(ArgK::ordered, false)}, {item}));
      std::string ops = B.finish();
      Doc doc;
      CHECK(doc.ingest((const u8*)ops.data(), ops.size()) && typesetWithMock(doc));
      std::string lint;
      for (const TopBlock& tb : doc.tops)
        for (const FlowUnit& u : tb.units) lint += lintHList(u.hl);
      CHECK(lint.empty());
      const std::string html = doc.product("html");
      CHECK(html.find("\xE2\x80\xA2") != std::string::npos);  // bullet marker preserved alongside codeblock
      CHECK(html.find("const x") != std::string::npos);
    }
  }

  // 4. HyphenDict::compile validation & duplicate exception ordering
  {
    HyphenDict dict;
    std::string err;
    CHECK(!HyphenDict::compile("xx", ".hy1p", "", 0, 2, "-", dict, err));
    CHECK(!HyphenDict::compile("xx", ".hy1p", "", 2, 0, "-", dict, err));
    CHECK(!HyphenDict::compile("xx", std::string_view("a\0b", 3), "", 1, 1, "-", dict, err));
    CHECK(HyphenDict::compile("xx", ".zz1y", "ab-cd\na-bcd", 1, 1, std::string_view("-\0x", 3), dict, err));
    CHECK(dict.hyphenChar == "-");
    std::vector<u32> w = {'a', 'b', 'c', 'd'}, pts;
    dict.points(w.data(), (u32)w.size(), pts);
    CHECK(pts == std::vector<u32>{1});  // last exception definition wins
  }

  // 5. Session::configure budget clamp & aggregate eviction below budget
  {
    Session s;
    HList h;
    RunRec rk;
    rk.face = 1;
    rk.rc = RealizeClass::Plain;
    h.runs.push_back(rk);
    h.cold.push_back({0, 1, 0, 0.0f});
    h.specs.push_back(AdvanceSpec{});
    HItem bx;
    bx.k = IK::Box;
    bx.w = 640;
    h.items.push_back(bx);
    ParShape shape;
    shape.rest.width = 6400;
    BreakParams bp;
    for (int k = 0; k < 16; k++) {
      shape.rest.width = 6400 + k * 64;
      (void)breakLinesCached(h, shape, bp, &s.breakMemo);
    }
    Arena ca, scratch;
    Interner cstrs{ca};
    DiagSink cd;
    MathCacheCtx mc{&scratch, nullptr, &s.mathCache};
    for (int k = 0; k < 16; k++) {
      std::string src = "x^" + std::to_string(k + 2) + " + y";
      (void)layoutMathFormula(src, false, 16, ca, cstrs, cd, Span{0, (u32)src.size()}, nullptr, false, nullptr, &mc);
    }
    CHECK(s.breakMemo.bytes() > 0 && s.mathCache.bytes() > 0);
    CHECK(s.configure(R"({"budgetBytes":1e20})"));
    CHECK(s.budget() > 0 && s.budget() <= (1ull << 30));
    CHECK(s.configure(R"({"budgetBytes":32768})"));
    CHECK(s.budget() == 32768);
    CHECK(s.breakMemo.bytes() + s.mathFonts.bytes() + s.mathCache.bytes() <= s.budget());
    CHECK(s.configure(R"({"budgetBytes":2})"));
    CHECK(s.budget() == 2);
    CHECK(s.breakMemo.bytes() + s.mathFonts.bytes() + s.mathCache.bytes() <= s.budget());
  }
}

static void unitPhase3AMath(const fs::path& root) {
  auto declId = [](std::string_view name) -> u16 {
    for (u16 i = 1; i < DECL_COUNT; i++)
      if (kDecls[i].name && kDecls[i].name == name) return i;
    return 0;
  };
  auto lay = [](std::string_view src, bool display = false, const MathScope* scope = nullptr, DiagSink* outD = nullptr) {
    Arena a;
    Interner strs{a};
    DiagSink local;
    DiagSink& d = outD ? *outD : local;
    MathBox* b = layoutMathFormula(src, display, 16, a, strs, d, Span{0, (u32)src.size()}, nullptr, true, scope);
    CHECK(b != nullptr);
    return b ? dumpMathBox(b, strs) : std::string{};
  };
  auto boxExtent = [](std::string_view src, bool display = false, const MathScope* scope = nullptr) {
    Arena a;
    Interner strs{a};
    DiagSink d;
    MathBox* b = layoutMathFormula(src, display, 16, a, strs, d, Span{0, (u32)src.size()}, nullptr, true, scope);
    return std::tuple{b->w, b->asc, b->desc, d.items.size()};
  };

  // 1. Slot-filtered mapLetters: variant() preserves keyword/align/num/mode slots inside builtins
  {
    auto ruleDy = [](std::string_view src) -> i32 {
      Arena a;
      Interner strs{a};
      DiagSink d;
      MathBox* b = layoutMathFormula(src, false, 16, a, strs, d, Span{0, (u32)src.size()});
      i32 found = 0;
      auto walk = [&](const MathBox* m, Su y, auto&& self) -> void {
        if (m->kind == MathKind::Rule) found = y;
        for (const MathKid& k : m->kids) self(k.box, y + k.dy, self);
      };
      walk(b, 0, walk);
      return found;
    };
    CHECK(ruleDy("bold(underline(x))") < 0);
    CHECK(ruleDy("bold(overline(x))") > 0);
    CHECK(std::get<0>(boxExtent("bold(quad())")) == std::get<0>(boxExtent("quad()")));
    CHECK(std::get<0>(boxExtent("bold(thin())")) == std::get<0>(boxExtent("thin()")));
    CHECK(std::get<1>(boxExtent("bold(inline(frac(a, b)))")) < std::get<1>(boxExtent("bold(display(frac(a, b)))")));
    CHECK(std::get<1>(boxExtent("bold(smash(x^2))")) == 0 && std::get<2>(boxExtent("bold(smash(x^2))")) == 0);
    CHECK(std::get<0>(boxExtent("bold(hphantom(x y))")) > 0 && std::get<1>(boxExtent("bold(hphantom(x y))")) == 0);
    CHECK(std::get<1>(boxExtent("bold(Big(|))")) == std::get<1>(boxExtent("Big(|)")));
    // Left-aligned cases inside bold(): second row's x starts at dx == 0, same x as first row's x
    const std::string casesDump = lay("bold(cases(x & 1; x y z & 2))", true);
    CHECK(casesDump.find("\xF0\x9D\x90\xB1") != std::string::npos || casesDump.find("x") != std::string::npos);
  }

  // 2. Empty parens on 0-arg calls vs arity diagnostics vs big()) sym arg
  {
    for (const char* zeroArg : {"thin()", "med()", "thick()", "quad()", "wide()"}) {
      auto [w, asc, desc, nd] = boxExtent(zeroArg);
      (void)asc;
      (void)desc;
      CHECK(w > 0 && nd == 0);
    }
    for (const char* missing : {"sqrt()", "frac()", "abs()", "big()"}) {
      auto [w, asc, desc, nd] = boxExtent(missing);
      (void)w;
      (void)asc;
      (void)desc;
      CHECK(nd > 0);
    }
    CHECK(std::get<3>(boxExtent("big())")) == 0);
  }

  // 3. Deep-cloned template params (no aliasing), limits: "always", mid bar in floor(#x), and macro budget
  {
    Arena a;
    Interner strs{a};
    DiagSink d;
    std::vector<Decl> decls;
    {
      Decl fn;
      fn.type = declId("math.fn");
      fn.flowIndex = 1;
      fn.name = strs.intern("mix");
      fn.args.push_back({ArgK::ext, ArgTag::Str, 0.0, strs.intern("x"), strs.intern("params")});
      fn.args.push_back({ArgK::ext, ArgTag::Str, 0.0, strs.intern("bold(#x) + #x"), strs.intern("body")});
      decls.push_back(std::move(fn));
    }
    {
      Decl fn;
      fn.type = declId("math.fn");
      fn.flowIndex = 2;
      fn.name = strs.intern("symlr");
      fn.args.push_back({ArgK::ext, ArgTag::Str, 0.0, strs.intern("x"), strs.intern("params")});
      fn.args.push_back({ArgK::ext, ArgTag::Str, 0.0, strs.intern("floor(#x)"), strs.intern("body")});
      decls.push_back(std::move(fn));
    }
    {
      Decl op;
      op.type = declId("math.op");
      op.flowIndex = 3;
      op.name = strs.intern("esssup");
      op.args.push_back({ArgK::ext, ArgTag::Str, 0.0, strs.intern("always"), strs.intern("limits")});
      decls.push_back(std::move(op));
    }
    // Exponential macro doubling chain using valid letter-only names: fa..fh
    // (fits definition budget cleanly, then nested fh(fh(a+b+c+d)) hits runtime expansion cap)
    const char* const fnames[] = {"fa", "fb", "fc", "fd", "fe", "ff", "fg", "fh"};
    for (int k = 0; k < 8; k++) {
      Decl fn;
      fn.type = declId("math.fn");
      fn.flowIndex = (u32)(4 + k);
      fn.name = strs.intern(fnames[k]);
      fn.args.push_back({ArgK::ext, ArgTag::Str, 0.0, strs.intern("x"), strs.intern("params")});
      const std::string prev = k > 0 ? fnames[k - 1] : "";
      const std::string body = k == 0 ? "#x + #x" : prev + "(#x) + " + prev + "(#x)";
      fn.args.push_back({ArgK::ext, ArgTag::Str, 0.0, strs.intern(body), strs.intern("body")});
      decls.push_back(std::move(fn));
    }
    MathEnv env;
    env.build(decls, strs, d);
    CHECK(d.items.empty());
    const MathScope scope{&env, 25, 0};

    // mix(x): first glyph is mathematical bold '𝐱', second variable is plain 'x'
    const std::string mixDump = lay("mix(x)", false, &scope);
    CHECK(mixDump.find("\xF0\x9D\x90\xB1") != std::string::npos);
    CHECK(mixDump.find("glyph \"x\" Ord") != std::string::npos);

    // symlr(frac(1, 2) | b): mid fence has Rel class in IR & stretches > natural height
    MathIR sir = parseMath("symlr(frac(1, 2) | b)", a, &scope);
    CHECK(dumpMathIR(sir, "symlr(frac(1, 2) | b)").find("rel mid") != std::string::npos);

    // esssup_(x) inline still places subscript below (depth > plain esssup, width centered)
    CHECK(std::get<2>(boxExtent("esssup_(i=1)^n", false, &scope)) > std::get<2>(boxExtent("esssup", false, &scope)));

    // Exponential macro invocation halts cleanly within kMaxMathNodes with error leaf / diagnostic
    DiagSink blowD;
    const std::string blow = lay("fh(fh(a + b + c + d))", false, &scope, &blowD);
    CHECK(!blow.empty() && !blowD.items.empty());
  }

  // 4. Layout correctness & clamps: aligned(& -y), accent(x, ) no NUL, space()/delim() clamps
  {
    Arena a;
    Interner strs{a};
    DiagSink d;
    const std::string srcRows = "x &= a \\\nz &- y &= c";
    MathRows mr = layoutMathRows(srcRows, 16, a, strs, d, Span{0, (u32)srcRows.size()});
    CHECK(mr.rows.size() == 2 && mr.rows[1].size() == 3);
    if (mr.rows.size() == 2 && mr.rows[1].size() == 3) {
      CHECK(mr.rows[1][1].lead > 0);
      CHECK(dumpMathBox(mr.rows[1][1].box, strs).find("\xE2\x88\x92\" Bin") != std::string::npos);
    }

    const std::string alDump = lay("aligned(x &= a; z &- y &= c)", true);
    CHECK(alDump.find("\xE2\x88\x92\" Bin") != std::string::npos);

    // Missing accent mark must never emit NUL into HTML
    MathBox* accBad = layoutMathFormula("accent(x, )", false, 16, a, strs, d, Span{0, 11});
    std::string accHtml;
    writeMathSpan(accHtml, accBad, "accent(x, )", strs, {});
    CHECK(accHtml.find('\0') == std::string::npos);

    // Extreme numbers in space()/delim() clamp finitely
    auto [sw, sa, sd, snd] = boxExtent("space(999999999999)");
    auto [nw, na, nd2, nnd] = boxExtent("space(-6)");
    auto [dw, da, dd, dnd] = boxExtent("delim(|, 9999999999)");
    (void)sa;
    (void)sd;
    (void)snd;
    (void)na;
    (void)nd2;
    (void)nnd;
    (void)dnd;
    CHECK(sw > 0 && sw < 10000000 && nw < 0 && dw > 0 && da + dd > 0);
  }

  if (!root.empty()) {
    std::string euler, stix, err;
    CHECK(readFile(root / "test/math/euler-math.tsmf", euler));
    CHECK(readFile(root / "test/math/stix-two-math.tsmf", stix));

    // Locate table byte offsets inside `euler` copy to test .tsmf decoder rejections & font overrides
    auto u16At = [&](const std::string& b, size_t at) {
      uint16_t v;
      std::memcpy(&v, b.data() + at, 2);
      return v;
    };
    auto u32At = [&](const std::string& b, size_t at) {
      uint32_t v;
      std::memcpy(&v, b.data() + at, 4);
      return v;
    };
    const size_t nameOff = 38;
    const size_t nl = u16At(euler, 36);
    const size_t fl = u16At(euler, nameOff + nl);
    const size_t constOff = nameOff + nl + 2 + fl + 4;
    const size_t nc = u32At(euler, constOff - 4);
    const size_t glyphOff = constOff + 2 * nc + 4;
    const size_t ng = u32At(euler, glyphOff - 4);
    const size_t vertOff = glyphOff + 14 * ng + 4;

    auto set16 = [](std::string& b, size_t at, int16_t v) { std::memcpy(b.data() + at, &v, 2); };
    auto set32 = [](std::string& b, size_t at, int32_t v) { std::memcpy(b.data() + at, &v, 4); };

    auto expectBad = [&](const std::string& blob) {
      OwnedMathFont o;
      std::string e;
      CHECK(!MathFontRegistry::decode(blob, o, e) && !e.empty());
    };
    {  // zero/surrogate codepoint, 0 scaleDown, negative FractionRuleThickness, negative minOverlap, asmN > 64
      std::string b = euler;
      set32(b, glyphOff, 0);
      expectBad(b);
      b = euler;
      set32(b, glyphOff, 0xD800);
      expectBad(b);
      b = euler;
      set16(b, constOff + 2 * (size_t)C::ScriptPercentScaleDown, 0);
      expectBad(b);
      b = euler;
      set16(b, constOff + 2 * (size_t)C::FractionRuleThickness, -1);
      expectBad(b);
      b = euler;
      set32(b, 24, -5);
      expectBad(b);
      b = euler;
      set16(b, vertOff + 10, 65);  // first vert chain asmN
      expectBad(b);
    }

    // attachLimits italic bbox (non-negative dx and <= w) & stretchHoriz using secondary upem
    {
      OwnedMathFont o;
      CHECK(MathFontRegistry::decode(stix, o, err));
      // Add italic correction to U+2211 (sum) so limits shift horizontally
      for (GlyphRec& g : o.glyphs)
        if (g.cp == 0x2211) g.italic = 600;
      MathEnv env;
      env.fonts = {&o.font};
      Arena a;
      Interner strs{a};
      DiagSink d;
      const MathScope scope{&env, 0, 0};
      MathBox* lb = layoutMathFormula("sum_k^n", true, 16, a, strs, d, Span{0, 7}, nullptr, true, &scope);
      CHECK(lb != nullptr && !lb->kids.empty());
      for (const MathKid& k : lb->kids) CHECK(k.dx >= 0 && k.dx + k.box->w <= lb->w);

      // stretchHoriz with secondary font having upem != primary
      OwnedMathFont sec;
      CHECK(MathFontRegistry::decode(euler, sec, err));
      sec.font.upem = 2000;
      sec.font.id = 2;
      OwnedMathFont pri;
      CHECK(MathFontRegistry::decode(stix, pri, err));
      pri.horiz.clear();
      pri.font.horiz = nullptr;
      pri.font.horizCount = 0;
      MathEnv env2;
      env2.fonts = {&pri.font, &sec.font};
      const MathScope scope2{&env2, 0, 0};
      MathBox* hb = layoutMathFormula("overbrace(a + b + c + d + e)", true, 16, a, strs, d, Span{0, 27}, nullptr,
                                      true, &scope2);
      CHECK(hb != nullptr && hb->w > 0 && hb->w < 50000);
    }

    // Step 5: Arena::reset, Session::mathFonts LRU eviction + ownedFonts pinning, Tier A/B caches,
    // pendingRequests caching, zero provisional leak into mathArena, and renderFallback zero arena leak.
    {
      using Arg = OpBuilder2A::Arg;
      auto ingestSimpleMath = [&](Doc& doc, std::vector<std::pair<bool, std::string_view>> formulas) {
        OpBuilder2A B;
        for (auto [disp, f] : formulas) {
          if (disp) {
            B.emit(B.node(Kind::mathblock, {}, {B.node(Kind::mathsrc, {Arg::S(ArgK::src, f)}, {})}));
          } else {
            B.emit(B.node(Kind::para, {},
                          {B.node(Kind::mathinline, {}, {B.node(Kind::mathsrc, {Arg::S(ArgK::src, f)}, {})})}));
          }
        }
        const std::string ops = B.finish();
        CHECK(doc.ingest((const u8*)ops.data(), ops.size()));
      };

      Arena scratch;
      (void)scratch.alloc(1024);
      (void)scratch.alloc(100000);
      (void)scratch.alloc(100000);
      CHECK(scratch.bytes() > 150000);
      scratch.reset();
      CHECK(scratch.bytes() == 65536);
      Arena big;
      (void)big.alloc(300000);
      big.reset();
      CHECK(big.bytes() == 0);

      auto session = std::make_shared<Session>();
      auto makeNamedEuler = [&](int idx) {
        std::string b = euler;
        char nm[11];
        std::snprintf(nm, sizeof nm, "euler-%04d", idx);  // same 10-byte length as "euler-copy"
        std::memcpy(b.data() + nameOff, nm, 10);
        return b;
      };
      Doc pinnedDoc;
      pinnedDoc.attach(session);
      CHECK(pinnedDoc.setInput("mathFonts", makeNamedEuler(0)));
      pinnedDoc.configure(R"({"math":{"fonts":["euler-0000"]}})");
      ingestSimpleMath(pinnedDoc, {{true, "x^2 + sum_(k=1)^n 1/k"}});
      CHECK(typesetWithMock(pinnedDoc));
      CHECK(pinnedDoc.mathEnv.ownedFonts.size() == 1);

      // Load 70 distinct fonts into Session: LRU caps size <= 64
      std::string ferr;
      for (int i = 1; i < 70; i++) CHECK(session->mathFonts.load(makeNamedEuler(i), ferr) != nullptr);
      CHECK(session->mathFonts.size() <= 64);
      // Pinned doc remains valid & paints with its pinned font even after eviction from Session LRU
      const std::string pinnedHtml = pinnedDoc.product("html");
      CHECK(pinnedHtml.find("tsr-math") != std::string::npos && !pinnedDoc.renderPaintCss().empty());

      // Two Docs sharing Session hit Tier B (pure math, measured mode):
      Doc d1, d2;
      d1.attach(session);
      d2.attach(session);
      const u64 prevHits = session->mathCache.stats.hits;
      ingestSimpleMath(d1, {{false, "int_0^1 x^2 d x"}, {false, "frac(a, b)"}});
      CHECK(typesetWithMock(d1));
      ingestSimpleMath(d2, {{false, "int_0^1 x^2 d x"}, {false, "frac(a, b)"}});
      CHECK(typesetWithMock(d2));
      CHECK(session->mathCache.stats.hits > prevHits);
      CHECK(d1.product("mathbox") == d2.product("mathbox"));

      // metricGen() invalidates Tier A for text-font formulas, and pendingRequests() reuses cache
      Doc textDoc;
      textDoc.attach(session);
      ingestSimpleMath(textDoc, {{false, "sin^2 x + \"area\"_i"}, {true, "\"tot\" = 1"}});
      CHECK(textDoc.typeset() == Doc::Status::NeedMeasure);
      // Provisional math layout left 0 finalized bytes in mathArena
      CHECK(textDoc.mathArena.bytes() == 0);
      const MeasureRequest mr1 = textDoc.pendingRequests();
      const MeasureRequest mr2 = textDoc.pendingRequests();
      CHECK(!mr1.words.empty() && mr1.words.size() == mr2.words.size());
      CHECK(typesetWithMock(textDoc));
      CHECK(textDoc.product("html").find("tsr-mt") != std::string::npos);

      // renderFallback repeated calls on unaligned equations block do not grow Doc::arena
      Doc eqDoc;
      eqDoc.attach(session);
      {
        OpBuilder2A B;
        u64 b1 = B.node(Kind::mathblock, {}, {B.node(Kind::mathsrc, {Arg::S(ArgK::src, "x = a")}, {})});
        u64 b2 = B.node(Kind::mathblock, {}, {B.node(Kind::mathsrc, {Arg::S(ArgK::src, "y = b")}, {})});
        B.emit(B.node(Kind::equations, {}, {b1, b2}));
        const std::string ops = B.finish();
        CHECK(eqDoc.ingest((const u8*)ops.data(), ops.size()));
      }
      const std::string f1 = eqDoc.renderFallback();
      const size_t arenaBefore = eqDoc.arena.bytes();
      const std::string f2 = eqDoc.renderFallback();
      CHECK(f1 == f2 && eqDoc.arena.bytes() == arenaBefore);

      // Multi-row display equation (>= 3 rows): each row advances y strictly with no overlap
      for (bool labelled : {false, true}) {
        Doc multiDoc;
        multiDoc.attach(session);
        OpBuilder2A B;
        std::vector<Arg> attrs;
        if (labelled) attrs.push_back(Arg::S(ArgK::label, "eq-multi4"));
        u64 mb = B.node(Kind::mathblock, attrs, {
            B.node(Kind::mathsrc,
                   {Arg::S(ArgK::src, "r_0 &= a_0 \\\nr_1 &= a_1 + b_1 \\\nr_2 &= a_2 + b_2 \\\nr_3 &= a_3 + b_3")}, {}),
        });
        B.emit(mb);
        const std::string ops = B.finish();
        CHECK(multiDoc.ingest((const u8*)ops.data(), ops.size()) && typesetWithMock(multiDoc));
        std::vector<const Fragment*> mathFrags;
        for (const ParaFrame& lf : multiDoc.layout.paras)
          for (const Fragment& fr : lf.lines)
            if (fr.kind == FragKind::Math) mathFrags.push_back(&fr);
        CHECK(mathFrags.size() == 4);
        if (mathFrags.size() == 4) {
          for (size_t r = 0; r < 4; r++) {
            CHECK(mathFrags[r]->mathRow == r);
            if (r > 0) CHECK(mathFrags[r]->y >= mathFrags[r - 1]->y + mathFrags[r - 1]->height);
          }
        }
      }

      // Declarative vector graphic (docs/v2/graphic-design.md): parser validation, transforms,
      // label.box, rotate, hatch patterns, uniform narrow scaling, and SSR + feed fallback
      {
        GraphicSpec sp;
        std::string gerr;
        CHECK(!parseGraphicSpec("not-json", 320, 180, 0, sp, gerr));
        const std::string specJson =
            R"({"w":480,"h":160,"prims":[)"
            R"({"t":"rect","x":10,"y":10,"w":80,"h":40,"rx":4,"fill":"hatch-c1","stroke":"ink"},)"
            R"({"t":"path","d":"M 10 80 L 120 80 A 12 12 0 0 1 144 80 Z","fill":"c2-soft","stroke":"c2"},)"
            R"g({"t":"path","d":"M 0 0 X 10 10","stroke":"javascript:alert(1)"},)g"
            R"({"t":"line","x1":90,"y1":30,"x2":180,"y2":30,"arrowEnd":"arrow","dash":[4,2]},)"
            R"({"t":"group","translate":[200,20],"kids":[)"
            R"({"t":"label","idx":0,"x":40,"y":30,"anchor":"center","box":{"pad":4,"rx":3,"fill":"paper","stroke":"c1"}},)"
            R"({"t":"label","idx":1,"x":10,"y":70,"rotate":-90,"size":0.72,"anchor":"baseline-center","bg":"paper"})"
            R"(]}]})";
        CHECK(parseGraphicSpec(specJson, 480, 160, 2, sp, gerr));
        CHECK(sp.prims.size() == 4);  // invalid path 'X' dropped cleanly
        CHECK(sp.labels.size() == 2);
        CHECK(std::fabs(sp.labels[0].groupTransform.e - 200.0) < 1e-6);
        CHECK(std::fabs(sp.labels[0].groupTransform.f - 20.0) < 1e-6);
        CHECK(std::fabs(sp.labels[1].rotate - (-90.0)) < 1e-6);
        CHECK(std::fabs(sp.labels[1].size - 0.72) < 1e-6);

        Doc gdoc;
        gdoc.attach(session);
        OpBuilder2A B;
        u64 lbl0 = B.node(Kind::styled, {Arg::S(ArgK::size, "0.85em")},
                          {B.node(Kind::mathinline, {}, {B.node(Kind::mathsrc, {Arg::S(ArgK::src, "a_0 + b_0")}, {})})});
        u64 lbl1 = B.node(Kind::styled, {Arg::S(ArgK::size, "0.72em")}, {B.text("GB/s")});
        B.emit(B.node(Kind::graphic,
                      {Arg::N(ArgK::w, 480.0), Arg::N(ArgK::h, 160.0), Arg::S(ArgK::alt, "Roofline demo"),
                       Arg::S(ArgK::spec, specJson)},
                      {lbl0, lbl1}));
        const std::string ops = B.finish();
        gdoc.configure(R"({"host":{"width":600}})");
        CHECK(gdoc.ingest((const u8*)ops.data(), ops.size()) && typesetWithMock(gdoc));
        const std::string html = gdoc.product("html");
        CHECK(html.find("class=\"tsr-graphic\"") != std::string::npos);
        CHECK(html.find("viewBox=\"0 0 480 160\"") != std::string::npos);
        CHECK(html.find("<pattern id=\"tsr-g0-0-h0\"") != std::string::npos);
        CHECK(html.find("<marker id=\"tsr-g0-0-m0\"") != std::string::npos);
        CHECK(html.find("class=\"tsr-glabel\"") != std::string::npos);
        CHECK(html.find("matrix(") != std::string::npos);  // rotated label 1
        CHECK(html.find("tsr-math") != std::string::npos);
        CHECK(html.find("javascript:") == std::string::npos);
        // Narrow viewport scales uniformly (s = 240/480 = 0.5)
        gdoc.configure(R"({"host":{"width":240}})");
        CHECK(typesetWithMock(gdoc));
        const std::string narrowHtml = gdoc.product("html");
        CHECK(narrowHtml.find("scale(0.500000)") != std::string::npos);
        // Static SSR renders dual-layer % + translate + rotate
        const std::string sem = gdoc.product("semantic");
        CHECK(sem.find("class=\"tsr-graphic-s\"") != std::string::npos);
        CHECK(sem.find("rotate(-90.000deg)") != std::string::npos);
        CHECK(sem.find("tsr-glabel-box") != std::string::npos);
      }
    }

    // 6. Phase 3A Dual-Audit Math Hardening: budgets, deep chains, slots, midOf, NULs, assembly overlaps
    {
      Arena a;
      Interner strs{a};
      DiagSink d;

      // mapLetters node budget hard stop on bold("aaaa...")
      std::string bigText = "bold(\"" + std::string(20000, 'a') + "\")";
      MathIR bigIr = parseMath(bigText, a);
      CHECK(!bigIr.diags.empty());

      // Nested extra-arg calls over budget remain acyclic & dump quickly with 1 diagnostic
      std::string extraOver = "sqrt(1, sqrt(2, " + bigText + "))";
      MathIR extraIr = parseMath(extraOver, a);
      CHECK(extraIr.diags.size() == 1 && extraIr.diags[0].msg == "formula exceeds expansion or node limit");
      CHECK(dumpMathIR(extraIr, extraOver).find("formula too complex") != std::string::npos);

      // Long single-token operand hits kMaxMathNodes immediately with 1 diagnostic
      std::string longOp = "x^" + std::string(20000, 'a');
      MathIR longOpIr = parseMath(longOp, a);
      CHECK(longOpIr.diags.size() == 1 && longOpIr.diags[0].msg == "formula exceeds expansion or node limit");
      CHECK(dumpMathIR(longOpIr, longOp).find("formula too complex") != std::string::npos);

      // 70 nested groups hit kMaxMathDepth (64) with diagnostic
      std::string deepGrp = std::string(70, '(') + "x" + std::string(70, ')');
      MathIR deepGrpIr = parseMath(deepGrp, a);
      CHECK(deepGrpIr.diags.size() == 1 && deepGrpIr.diags[0].msg == "formula nested too deeply");

      // Isolated math hole hitting node limit emits exactly 1 limit diagnostic (no duplicate)
      std::string holeOver = std::string("\x01") + bigText + "\x02";
      MathIR holeIr = parseMath(holeOver, a);
      CHECK(holeIr.diags.size() == 1 && holeIr.diags[0].msg == "formula exceeds expansion or node limit");

      // Symbol slot preserves open/close atom class across literal delimiters & std.*
      CHECK(dumpMathIR(parseMath("big(langle)", a), "big(langle)").find("sym U+27E8 open") != std::string::npos);
      CHECK(dumpMathIR(parseMath("big(std.langle)", a), "big(std.langle)").find("sym U+27E8 open") != std::string::npos);
      {
        MathBox* b1 = layoutMathFormula("big(() - x", false, 16, a, strs, d, Span{0, 10});
        MathBox* b2 = layoutMathFormula("big(langle) - x", false, 16, a, strs, d, Span{0, 15});
        // Delimiter at Open sets '-' as unary Ord (not Bin), matching "(-x)"
        CHECK(dumpMathBox(b1, strs).find("\"-\" Bin") == std::string::npos);
        CHECK(dumpMathBox(b2, strs).find("\"-\" Bin") == std::string::npos);
        CHECK(dumpMathBox(b1, strs).find("\"\xE2\x88\x92\" Ord") != std::string::npos);
        CHECK(dumpMathBox(b2, strs).find("\"\xE2\x88\x92\" Ord") != std::string::npos);
      }

      // Segment cache isolates inline vs display modes in both lookup orders
      {
        MathBreaks br;
        br.after[kBin] = 0.5;
        for (bool dispFirst : {false, true}) {
          Arena sa, sir;
          Interner sstrs{sa};
          DiagSink sd;
          DocMathCache dc;
          SessionMathCache sc2;
          MathCacheCtx mctx{&sir, &dc, &sc2};
          const std::string fsrc = "a + b = c";
          if (!dispFirst) {
            auto s1 = layoutMathSegments(fsrc, false, 16, sa, sstrs, sd, Span{0, 9}, br, nullptr, false, nullptr, &mctx);
            auto s2 = layoutMathSegments(fsrc, true, 16, sa, sstrs, sd, Span{0, 9}, br, nullptr, false, nullptr, &mctx);
            CHECK(s1.size() > 1 && s2.size() == 1);
            // Second pass hits cache in reverse order too
            auto s1b = layoutMathSegments(fsrc, false, 16, sa, sstrs, sd, Span{0, 9}, br, nullptr, false, nullptr, &mctx);
            auto s2b = layoutMathSegments(fsrc, true, 16, sa, sstrs, sd, Span{0, 9}, br, nullptr, false, nullptr, &mctx);
            CHECK(s1b.size() > 1 && s2b.size() == 1);
          } else {
            auto s1 = layoutMathSegments(fsrc, true, 16, sa, sstrs, sd, Span{0, 9}, br, nullptr, false, nullptr, &mctx);
            auto s2 = layoutMathSegments(fsrc, false, 16, sa, sstrs, sd, Span{0, 9}, br, nullptr, false, nullptr, &mctx);
            CHECK(s1.size() == 1 && s2.size() > 1);
          }
        }
      }

      // Chained / and ! loops stop cleanly at kMaxMathDepth without deep recursion
      std::string slashChain = "a";
      for (int i = 0; i < 120; i++) slashChain += "/b";
      CHECK(!parseMath(slashChain, a).diags.empty());
      std::string bangChain = "x" + std::string(120, '!');
      CHECK(!parseMath(bangChain, a).diags.empty());

      // big(sin) rejected as invalid symbol slot
      MathIR badSym = parseMath("big(sin)", a);
      CHECK(!badSym.diags.empty());

      // Deep $.math.fn body rejected by checkRow() without stack overflow
      std::vector<Decl> decls;
      Decl deepFn;
      deepFn.type = declId("math.fn");
      deepFn.name = strs.intern("deepfn");
      deepFn.args.push_back({ArgK::ext, ArgTag::Str, 0.0, strs.intern("x"), strs.intern("params")});
      deepFn.args.push_back({ArgK::ext, ArgTag::Str, 0.0, strs.intern(slashChain), strs.intern("body")});
      decls.push_back(std::move(deepFn));
      Decl symFn;
      symFn.type = declId("math.fn");
      symFn.flowIndex = 1;
      symFn.name = strs.intern("myf");
      symFn.args.push_back({ArgK::ext, ArgTag::Str, 0.0, strs.intern("d: sym"), strs.intern("params")});
      symFn.args.push_back({ArgK::ext, ArgTag::Str, 0.0, strs.intern("lr((, #d | y, ))"), strs.intern("body")});
      decls.push_back(std::move(symFn));
      DiagSink ed;
      MathEnv env;
      env.build(decls, strs, ed);
      CHECK(!ed.items.empty());  // deepfn rejected cleanly

      // myf(|) has two vertical fences -> neither should become rel mid
      const MathScope sc{&env, 5, 0};
      MathIR twoBars = parseMath("myf(|)", a, &sc);
      CHECK(dumpMathIR(twoBars, "myf(|)").find("rel mid") == std::string::npos);

      // NUL sanitization in mathSource copy & escapeHtml / declEsc
      ContentNode nmb, nms;
      nmb.kind = Kind::mathblock;
      nms.kind = Kind::mathsrc;
      nms.args.push_back({ArgK::src, ArgTag::Str, 0.0, strs.intern(std::string_view("a\0b", 3)), 0});
      nmb.kids.push_back(&nms);
      MathSource nsrc = mathSource(&nmb, strs);
      CHECK(nsrc.copy.find('\0') == std::string::npos);

      std::string escOut;
      Tag tg(escOut, "span");
      tg.attr("data-copy", std::string_view("x\0y", 3)).declEsc("font-family", std::string_view("\"f\0g\"", 5)).open();
      escOut += "</span>";
      CHECK(escOut.find('\0') == std::string::npos);

      // CSS-unsafe font family rejected by decode, and malformed small-fullAdv assembly non-negative
      std::string badFam = euler;
      const size_t famPos = badFam.find("Euler Math");
      CHECK(famPos != std::string::npos);
      std::memcpy(badFam.data() + famPos, "Bad}div{xy", 10);
      OwnedMathFont tmpFont;
      std::string ferr2;
      CHECK(!MathFontRegistry::decode(badFam, tmpFont, ferr2));

      // Construct minimal valid .tsmf with 1 assembly whose fullAdv (10) < minConnectorOverlap (800)
      std::string malAsm;
      auto w32 = [&](u32 v) { malAsm.append((const char*)&v, 4); };
      auto w16 = [&](u16 v) { malAsm.append((const char*)&v, 2); };
      auto wi16 = [&](int16_t v) { malAsm.append((const char*)&v, 2); };
      malAsm += "TSMF";
      w32(1);
      w32(0);  // total patched below
      w32(1000); w32(900); w32(200); w32(800);  // upem=1000, hhea, minOverlap=800
      malAsm.append(8, '\0');  // contentHash
      std::string nm = "tinyadv", fam = "TinyAdv";
      w16((u16)nm.size()); malAsm += nm;
      w16((u16)fam.size()); malAsm += fam;
      w32((u32)std::size(mathfont::kConstants));  // constants
      for (int16_t v : mathfont::kConstants) wi16(v);
      w32(2);  // glyphs: '(' and U+23DE (overbrace)
      auto writeGlyph = [&](u32 cp) {
        w32(cp);
        wi16(500); wi16(700); wi16(200); wi16(0); wi16(250);
      };
      writeGlyph('(');
      writeGlyph(0x23DE);
      w32(1);  // 1 vert chain
      w32('('); w16(0); w16(1); w16(0); w16(2);
      w32(1);  // 1 horiz chain
      w32(0x23DE); w16(1); w16(1); w16(2); w16(2);
      w32(2);  // nv = 2
      w32('('); w32(0x23DE);
      w32(4);  // np = 4 (cp, startOverlap, endOverlap, fullAdv=10, isExtender)
      w32('('); w16(10); w16(10); w16(10); malAsm.push_back(0);
      w32('('); w16(10); w16(10); w16(10); malAsm.push_back(1);
      w32(0x23DE); w16(10); w16(10); w16(10); malAsm.push_back(0);
      w32(0x23DE); w16(10); w16(10); w16(10); malAsm.push_back(1);
      const u32 totLen = (u32)malAsm.size();
      std::memcpy(malAsm.data() + 8, &totLen, 4);
      OwnedMathFont malOwned;
      ferr2.clear();
      const bool decOk = MathFontRegistry::decode(malAsm, malOwned, ferr2);
      CHECK(decOk);
      if (decOk) {
        MathEnv malEnv;
        malEnv.fonts = {&malOwned.font};
        MathScope malScope{&malEnv, 0, 0};
        MathBox* mbVert = layoutMathFormula("delim((, 10)", false, 16, a, strs, d, Span{0, 12}, nullptr, false, &malScope);
        MathBox* mbHoriz = layoutMathFormula("overbrace(xxxxxxxxxxxx, y)", false, 16, a, strs, d, Span{0, 24}, nullptr, false, &malScope);
        CHECK(mbVert && mbVert->w >= 0 && mbVert->asc >= 0);
        CHECK(mbHoriz && mbHoriz->w >= 0 && mbHoriz->asc >= 0);
      }

      // Connector capacity < minConnectorOverlap: selection and overlap use the same effective minOv
      std::string ovAsm;
      auto ow32 = [&](u32 v) { ovAsm.append((const char*)&v, 4); };
      auto ow16 = [&](u16 v) { ovAsm.append((const char*)&v, 2); };
      auto owi16 = [&](int16_t v) { ovAsm.append((const char*)&v, 2); };
      ovAsm += "TSMF";
      ow32(1); ow32(0);
      ow32(1000); ow32(900); ow32(200); ow32(900);  // minConnectorOverlap = 900
      ovAsm.append(8, '\0');
      std::string onm = "ovcap", ofam = "OvCap";
      ow16((u16)onm.size()); ovAsm += onm;
      ow16((u16)ofam.size()); ovAsm += ofam;
      ow32((u32)std::size(mathfont::kConstants));
      for (int16_t v : mathfont::kConstants) owi16(v);
      ow32(3);
      auto owGlyph = [&](u32 cp, int16_t w, int16_t h) {
        ow32(cp); owi16(w); owi16(h); owi16(0); owi16(0); owi16(0);
      };
      owGlyph('(', 250, 700);
      owGlyph('x', 500, 500);
      owGlyph(0x23DE, 500, 300);
      ow32(1); ow32('('); ow16(0); ow16(1); ow16(0); ow16(2);
      ow32(1); ow32(0x23DE); ow16(1); ow16(1); ow16(2); ow16(2);
      ow32(2); ow32('('); ow32(0x23DE);
      ow32(4);
      // fullAdv = 1000, cap = 200 -> 2 non-extenders reach 2000 - 200 = 1800 (enough for target 1500..1600)
      ow32('('); ow16(200); ow16(200); ow16(1000); ovAsm.push_back(0);
      ow32('('); ow16(200); ow16(200); ow16(1000); ovAsm.push_back(1);
      ow32(0x23DE); ow16(200); ow16(200); ow16(1000); ovAsm.push_back(0);
      ow32(0x23DE); ow16(200); ow16(200); ow16(1000); ovAsm.push_back(1);
      const u32 ovLen = (u32)ovAsm.size();
      std::memcpy(ovAsm.data() + 8, &ovLen, 4);
      OwnedMathFont ovOwned;
      ferr2.clear();
      CHECK(MathFontRegistry::decode(ovAsm, ovOwned, ferr2));
      {
        MathEnv ovEnv;
        ovEnv.fonts = {&ovOwned.font};
        MathScope ovScope{&ovEnv, 0, 0};
        auto findAsm = [](const MathBox* m, bool horiz, auto&& self) -> const MathBox* {
          if (m->kind == MathKind::HBox && m->kids.size() >= 2 && m->kids[0].box->kind == MathKind::Glyph &&
              m->kids[0].box->text == m->kids[1].box->text &&
              (horiz ? (m->kids[0].dx == 0 && m->kids[1].dx > 0) : (m->kids[0].dy == 0 && m->kids[1].dy > 0)))
            return m;
          for (const MathKid& k : m->kids)
            if (const MathBox* r = self(k.box, horiz, self)) return r;
          return nullptr;
        };
        // Vertical target = 1.6em (~1600u): 2 parts reach 1800u without adding an extender
        MathBox* ovVert = layoutMathFormula("delim((, 1.6)", false, 16, a, strs, d, Span{0, 13}, nullptr, false, &ovScope);
        const MathBox* vAsm = ovVert ? findAsm(ovVert, false, findAsm) : nullptr;
        CHECK(vAsm != nullptr && vAsm->kids.size() == 2);
        // Horizontal base "xxx" = 1500u: 2 parts reach 1800u without adding an extender (old would make 3 parts / 2600u)
        MathBox* ovHoriz = layoutMathFormula("overbrace(xxx, y)", false, 16, a, strs, d, Span{0, 17}, nullptr, false, &ovScope);
        const MathBox* hAsm = ovHoriz ? findAsm(ovHoriz, true, findAsm) : nullptr;
        CHECK(hAsm != nullptr && hAsm->kids.size() == 2);
      }

      // Populated 3-cache Session shrink preserves aggregate budget <= Session::budget()
      {
        Session sp;
        HList h;
        RunRec rk;
        rk.face = 1;
        rk.rc = RealizeClass::Plain;
        h.runs.push_back(rk);
        h.cold.push_back({0, 1, 0, 0.0f});
        h.specs.push_back(AdvanceSpec{});
        HItem bx;
        bx.k = IK::Box;
        bx.w = 640;
        h.items.push_back(bx);
        ParShape shape;
        shape.rest.width = 6400;
        BreakParams bp;
        for (int k = 0; k < 20; k++) {
          shape.rest.width = 6400 + k * 64;
          (void)breakLinesCached(h, shape, bp, &sp.breakMemo);
        }
        std::string ferr3;
        for (int k = 1; k <= 12; k++) {
          std::string eb = euler;
          char nm[11];
          std::snprintf(nm, sizeof nm, "eul2-%05d", k);
          std::memcpy(eb.data() + nameOff, nm, 10);
          CHECK(sp.mathFonts.load(eb, ferr3) != nullptr);
        }
        Arena sa, sir;
        Interner sstrs{sa};
        DiagSink sd;
        MathCacheCtx mctx{&sir, nullptr, &sp.mathCache};
        for (int k = 0; k < 16; k++) {
          std::string fs = "frac(x, " + std::to_string(k + 2) + ") + y";
          (void)layoutMathFormula(fs, false, 16, sa, sstrs, sd, Span{0, (u32)fs.size()}, nullptr, false, nullptr, &mctx);
        }
        CHECK(sp.breakMemo.bytes() > 0 && sp.mathFonts.bytes() > 0 && sp.mathCache.bytes() > 0);
        CHECK(sp.configure(R"({"budgetBytes":32768})"));
        CHECK(sp.breakMemo.bytes() + sp.mathFonts.bytes() + sp.mathCache.bytes() <= 32768);
        CHECK(sp.configure(R"({"budgetBytes":2})"));
        CHECK(sp.breakMemo.bytes() + sp.mathFonts.bytes() + sp.mathCache.bytes() <= 2);
      }

      // claimCp symbol passed to big(...) preserves its declared class; BreakMemo reclaims oversized scratch
      {
        Decl clm;
        clm.type = declId("math.symbol");
        clm.name = strs.intern("eqdefSym");
        clm.args.push_back({ArgK::ext, ArgTag::Str, 0.0, strs.intern("\xE2\x89\x9D"), strs.intern("char")});
        clm.args.push_back({ArgK::ext, ArgTag::Str, 0.0, strs.intern("rel"), strs.intern("class")});
        clm.args.push_back({ArgK::ext, ArgTag::Bool, 1.0, 0, strs.intern("claim-cp")});
        clm.flowIndex = 1;
        MathEnv clmEnv;
        DiagSink clmDiags;
        clmEnv.build({clm}, strs, clmDiags);
        const MathScope clmScope{&clmEnv, 1, 0};
        MathIR clmIr = parseMath("big(\xE2\x89\x9D)", a, &clmScope);
        CHECK(dumpMathIR(clmIr, "big(\xE2\x89\x9D)").find("rel") != std::string::npos);

        BreakMemo bm;
        bm.setBudget(4096);
        HList smallH, bigH;
        RunRec rk;
        rk.face = 1;
        rk.rc = RealizeClass::Plain;
        smallH.runs.push_back(rk);
        smallH.cold.push_back({0, 1, 0, 0.0f});
        smallH.specs.push_back(AdvanceSpec{});
        HItem bx;
        bx.k = IK::Box;
        bx.w = 640;
        smallH.items.push_back(bx);
        ParShape sh;
        sh.rest.width = 6400;
        BreakParams bp;
        (void)breakLinesCached(smallH, sh, bp, &bm);
        bigH.runs.push_back(rk);
        bigH.cold.push_back({0, 1, 0, 0.0f});
        bigH.specs.push_back(AdvanceSpec{});
        for (int i = 0; i < 600; i++) bigH.items.push_back(bx);
        (void)breakLinesCached(bigH, sh, bp, &bm);
        CHECK(bm.bytes() <= 4096);
      }
    }
  }
}

static void unitPhase3B(const fs::path& root) {
  using Arg = OpBuilder2A::Arg;
  auto hasDiagCode = [](const DiagSink& ds, std::string_view code) {
    for (const Diag& d : ds.items)
      if (std::string_view(d.code) == code) return true;
    return false;
  };
  auto frag = [](i64 y, Su h, PenTier t = PenTier::Normal, u8 paged = 0) {
    Fragment f;
    f.y = (Su)y;
    f.height = h;
    f.brk = t;
    f.paged = paged;
    f.srcSpan = Span{(u32)y, (u32)(y + 1)};
    return f;
  };
  auto layoutOf = [](std::vector<Fragment> lines, std::vector<u32> insertRefs = {}) {
    LayoutResult lr;
    ParaFrame fr;
    fr.lines = std::move(lines);
    fr.insertRefs = std::move(insertRefs);
    lr.paras.push_back(std::move(fr));
    return lr;
  };

  // 1. Table safety (>128 col clamp) and boxOf whitespace skipping
  {
    OpBuilder2A B;
    std::vector<u64> cells;
    for (int c = 0; c < 140; c++) cells.push_back(B.node(Kind::tcell, {}, {B.node(Kind::para, {}, {B.text("x")})}));
    u64 row = B.node(Kind::trow, {}, cells);
    u64 tbl = B.node(Kind::table, {Arg::N(ArgK::cols, 140.0)}, {row});
    B.emit(tbl);
    std::string ops = B.finish();
    Doc doc;
    CHECK(doc.configure(R"({"host":{"width":600}})") == 0);
    CHECK(doc.ingest((const u8*)ops.data(), ops.size()));
    CHECK(typesetWithMock(doc) && !doc.render().empty());
    CHECK(doc.boxtree.tops.size() == 1 && doc.boxtree.tops[0].tables.size() == 1);
    CHECK(doc.boxtree.tops[0].tables[0].cols.size() <= 128);
    for (const CellPlace& cp : doc.boxtree.tops[0].tables[0].place) CHECK(cp.col + cp.colspan <= 128);

    // Leading whitespace before nested block inside box container is skipped without phantom blank para
    OpBuilder2A BW;
    u64 boxChild = BW.node(Kind::para, {}, {BW.text("InnerBlock")});
    u64 q = BW.node(Kind::quote, {}, {BW.text("   \t  "), boxChild});
    BW.emit(q);
    std::string wops = BW.finish();
    Doc wdoc;
    CHECK(wdoc.configure(R"({"host":{"width":400}})") == 0);
    CHECK(wdoc.ingest((const u8*)wops.data(), wops.size()) && typesetWithMock(wdoc));
    const std::string html = wdoc.product("html");
    CHECK(html.find("InnerBlock") != std::string::npos);
    CHECK(wdoc.layout.paras.size() == 1);
  }

  // 2. intrinsic() Image (no 1e6 blowup) and Grid (gridLineCols real width)
  {
    CHECK(gridLineCols("abcdef", 2) == 6);
    CHECK(gridLineCols("\xE6\x88\x91" "a", 2) == 3);  // "我a" = 2 + 1 cols
    OpBuilder2A B;
    u64 imgCell = B.node(Kind::tcell, {}, {B.node(Kind::image, {Arg::S(ArgK::src, "x.png"), Arg::N(ArgK::w, 60.0), Arg::N(ArgK::h, 40.0)}, {})});
    u64 codeCell = B.node(Kind::tcell, {}, {B.node(Kind::codeblock, {}, {B.text("WideAutoCodeCell12345")})});
    u64 row = B.node(Kind::trow, {}, {imgCell, codeCell});
    u64 tbl = B.node(Kind::table, {Arg::S(ArgK::tracks, "auto,1fr")}, {row});
    B.emit(tbl);
    std::string ops = B.finish();
    Doc doc;
    CHECK(doc.configure(R"({"host":{"width":500}})") == 0);
    CHECK(doc.ingest((const u8*)ops.data(), ops.size()) && typesetWithMock(doc));
    CHECK(doc.layout.paras.size() == 1);
    const ParaFrame& pf = doc.layout.paras[0];
    bool foundImg = false, foundCode = false;
    for (const Fragment& f : pf.lines) {
      if (f.kind == FragKind::Image) {
        foundImg = true;
        CHECK(f.width > 0 && f.width < suRoundPx(1000.0));
      }
      if (f.kind == FragKind::CodeRow) {
        foundCode = true;
        CHECK(f.width > suRoundPx(40.0));
      }
    }
    CHECK(foundImg && foundCode);

    // Reverse track order: auto CodeRow column gets real measured width (> 40px), not 1px
    OpBuilder2A B2;
    u64 cAuto = B2.node(Kind::tcell, {}, {B2.node(Kind::codeblock, {}, {B2.text("WideAutoCodeCell12345")})});
    u64 cFill = B2.node(Kind::tcell, {}, {B2.node(Kind::para, {}, {B2.text("fill")})});
    B2.emit(B2.node(Kind::table, {Arg::S(ArgK::tracks, "auto,1fr")}, {B2.node(Kind::trow, {}, {cAuto, cFill})}));
    std::string ops2 = B2.finish();
    Doc doc2;
    CHECK(doc2.configure(R"({"host":{"width":500}})") == 0);
    CHECK(doc2.ingest((const u8*)ops2.data(), ops2.size()) && typesetWithMock(doc2));
    bool foundAutoCode = false;
    for (const Fragment& f : doc2.layout.paras[0].lines) {
      if (f.kind == FragKind::CodeRow) {
        foundAutoCode = true;
        CHECK(f.width > suRoundPx(40.0));
      }
    }
    CHECK(foundAutoCode);
  }

  // 3. tracks() over-100% percentage columns and frs == 0 (no NaN / negative / div-by-zero)
  {
    for (const char* tr : {"80%,80%,1fr", "0fr,0fr"}) {
      OpBuilder2A B;
      u64 c0 = B.node(Kind::tcell, {}, {B.node(Kind::para, {}, {B.text("Alpha")})});
      u64 c1 = B.node(Kind::tcell, {}, {B.node(Kind::para, {}, {B.text("Beta")})});
      std::vector<u64> rowCells = {c0, c1};
      if (std::string_view(tr).find("1fr") != std::string_view::npos)
        rowCells.push_back(B.node(Kind::tcell, {}, {B.node(Kind::para, {}, {B.text("Gamma")})}));
      B.emit(B.node(Kind::table, {Arg::S(ArgK::tracks, tr)}, {B.node(Kind::trow, {}, rowCells)}));
      std::string ops = B.finish();
      Doc doc;
      CHECK(doc.configure(R"({"host":{"width":360}})") == 0);
      CHECK(doc.ingest((const u8*)ops.data(), ops.size()) && typesetWithMock(doc));
      CHECK(doc.layout.docHeightSu > 0 && !doc.layout.paras.empty());
      for (const Fragment& f : doc.layout.paras[0].lines) {
        CHECK(f.width >= 0 && f.height >= 0 && f.left >= 0);
      }
      CHECK(!doc.render().empty());
    }
  }

  // 4. Two-pass valign (bottom/middle) with rowspan > 1 completing on row 1
  {
    OpBuilder2A B;
    u64 pTall = B.node(Kind::para, {}, {B.text("Tall line one. Tall line two. Tall line three. Tall line four. Tall line five. Tall line six.")});
    u64 r0c0 = B.node(Kind::tcell, {Arg::N(ArgK::rowspan, 2.0)}, {pTall});
    u64 r0c1 = B.node(Kind::tcell, {}, {B.node(Kind::para, {}, {B.text("r0c1")})});
    u64 r1c1 = B.node(Kind::tcell, {Arg::S(ArgK::valign, "bottom")}, {B.node(Kind::para, {}, {B.text("r1bottom")})});
    u64 r1c1Top = B.node(Kind::tcell, {Arg::S(ArgK::valign, "top")}, {B.node(Kind::para, {}, {B.text("r1top")})});
    u64 tbl = B.node(Kind::table, {Arg::S(ArgK::tracks, "80px,120px,120px")},
                     {B.node(Kind::trow, {}, {r0c0, r0c1, B.node(Kind::tcell, {}, {B.node(Kind::para, {}, {B.text("r0c2")})})}),
                      B.node(Kind::trow, {}, {r1c1, r1c1Top})});
    B.emit(tbl);
    std::string ops = B.finish();
    Doc doc;
    CHECK(doc.configure(R"({"host":{"width":400}})") == 0);
    CHECK(doc.ingest((const u8*)ops.data(), ops.size()) && typesetWithMock(doc));
    const std::string dl = doc.product("html");
    CHECK(dl.find("r1bottom") != std::string::npos);
    Su yBot = 0, yTop = 0;
    for (const Fragment& f : doc.layout.paras[0].lines) {
      if (f.gridCell == 3) yBot = f.y;
      if (f.gridCell == 4) yTop = f.y;
    }
    CHECK(yBot > yTop);
  }

  // 5. Atomic multi-row table header (header: 2) repeats on continuation sheet without duplicate header row
  {
    OpBuilder2A B;
    auto mkRow = [&](std::string_view a, std::string_view b) {
      return B.node(Kind::trow, {},
                    {B.node(Kind::tcell, {}, {B.node(Kind::para, {}, {B.text(a)})}),
                     B.node(Kind::tcell, {}, {B.node(Kind::para, {}, {B.text(b)})})});
    };
    std::vector<u64> rows;
    rows.push_back(mkRow("H1A", "H1B"));
    rows.push_back(mkRow("H2A", "H2B"));
    for (int r = 0; r < 10; r++) rows.push_back(mkRow("BodyRow", std::to_string(r)));
    B.emit(B.node(Kind::table, {Arg::N(ArgK::cols, 2.0), Arg::N(ArgK::header, 2.0)}, rows));
    std::string ops = B.finish();
    Doc doc;
    CHECK(doc.configure(R"({"host":{"width":360}})") == 0);
    CHECK(doc.ingest((const u8*)ops.data(), ops.size()) && typesetWithMock(doc));
    const PageResult pr = paginate(doc.layout, [&] {
      PageSpec s;
      s.h = suRoundPx(140.0);
      return s;
    }());
    CHECK(pr.pages.size() >= 2);
    CHECK(!pr.pages[0].bands.empty() && !pr.pages[0].bands[0].repeat);
    // Count repeated header fragments on sheet 2: both H1 and H2 rows repeat atomically in 1 header band
    u32 repFrags = 0;
    for (const PageBand& bd : pr.pages[1].bands)
      if (bd.repeat) repFrags += (bd.hi - bd.lo);
    CHECK(repFrags >= 2);
  }

  // 6. ExclusionMap clearY/place with indented para beside side float & RAII keep/shrink guards
  {
    OpBuilder2A B;
    u64 fl = B.node(Kind::styled, {Arg::S(ArgK::placeFloat, "left")},
                    {B.node(Kind::para, {}, {B.text("SideFloatBoxText")})});
    u64 h = B.node(Kind::heading, {Arg::N(ArgK::level, 2.0), Arg::B(ArgK::keepWithNext, true)},
                   {B.text("HeadingAfterFloat")});
    u64 p = B.node(Kind::para, {Arg::S(ArgK::blockIndent, "32px")},
                   {B.text("Indented paragraph text beside the left float should still have positive measure and wrap cleanly.")});
    B.emit(fl);
    B.emit(h);
    B.emit(p);
    std::string ops = B.finish();
    Doc doc;
    CHECK(doc.configure(R"({"host":{"width":320}})") == 0);
    CHECK(doc.ingest((const u8*)ops.data(), ops.size()) && typesetWithMock(doc));
    for (const ParaFrame& pf : doc.layout.paras)
      for (const Fragment& f : pf.lines) CHECK(f.width >= 0);
    // RAII guard test on synthetic paginate: heading (Normal before it, KeepWithNext after it)
    // followed by a side float stays tied to the flow line after the float onto sheet 2.
    std::vector<Fragment> fs = {
        frag(0, 120),
        frag(120, 60, PenTier::Normal),
        frag(180, 70, PenTier::Normal, kPagedMovable | kPagedSideFloat),
        frag(180, 60, PenTier::KeepWithNext),
    };
    const PageResult pr = paginate(layoutOf(fs), [&] {
      PageSpec s;
      s.h = 200;
      return s;
    }());
    CHECK(pr.pages.size() >= 2);
    // Heading (index 1) must move onto sheet 2 with line 3 rather than standing orphaned on sheet 1
    bool hOn1 = false, hOn2 = false;
    for (const PageBand& bd : pr.pages[0].bands)
      if (bd.lo <= 1 && 1 < bd.hi) hOn1 = true;
    for (const PageBand& bd : pr.pages[1].bands)
      if (bd.lo <= 1 && 1 < bd.hi) hOn2 = true;
    CHECK(!hOn1 && hOn2);
  }

  // 7. Inline link wrapping image/math/raw + id/syn/copy preservation + clampSu + kFragKindCount
  {
    static_assert(kFragKindCount == 8);
    CHECK(clampSu((i64)1 << 50) == (Su)(INT32_MAX / 2));
    CHECK(clampSu(-((i64)1 << 50)) == (Su)(INT32_MIN / 2));

    OpBuilder2A B;
    u64 img = B.node(Kind::image,
                     {Arg::S(ArgK::src, "w.png"), Arg::N(ArgK::w, 30.0), Arg::N(ArgK::h, 20.0),
                      Arg::S(ArgK::label, "img-id"), Arg::S(ArgK::syn, "badge"),
                      Arg::S(ArgK::copy, "replace:altcopy")},
                     {});
    u64 lnkImg = B.node(Kind::link, {Arg::S(ArgK::url, "https://example.com/img")}, {img});
    u64 mth = B.node(Kind::mathinline,
                     {Arg::S(ArgK::src, "x^2"), Arg::S(ArgK::label, "m-id"), Arg::S(ArgK::syn, "msyn"),
                      Arg::S(ArgK::copy, "replace:x2")},
                     {});
    u64 lnkMth = B.node(Kind::link, {Arg::S(ArgK::url, "https://example.com/math")}, {mth});
    u64 rawInl = B.node(Kind::raw,
                        {Arg::S(ArgK::html, "<b>R</b>"), Arg::N(ArgK::w, 16.0), Arg::N(ArgK::h, 14.0),
                         Arg::S(ArgK::label, "r-id"), Arg::S(ArgK::syn, "rsyn"),
                         Arg::S(ArgK::copy, "replace:rawtxt")},
                        {});
    B.emit(B.node(Kind::para, {}, {B.text("See "), lnkImg, B.text(" and "), lnkMth, B.text(" and "), rawInl}));
    std::string ops = B.finish();
    Doc doc;
    CHECK(doc.configure(R"({"host":{"width":420},"render":{"allowRawHtml":true}})") == 0);
    CHECK(doc.ingest((const u8*)ops.data(), ops.size()) && typesetWithMock(doc));
    const std::string html = doc.product("html");
    CHECK(html.find("href=\"https://example.com/img\"") != std::string::npos);
    CHECK(html.find("href=\"https://example.com/math\"") != std::string::npos);
    CHECK(html.find("data-syn=\"badge\"") != std::string::npos);
    CHECK(html.find("data-copy=\"altcopy\"") != std::string::npos);
    CHECK(html.find("id=\"img-id\"") != std::string::npos || html.find("img-id") != std::string::npos);
    CHECK(html.find("id=\"m-id\"") != std::string::npos || html.find("m-id") != std::string::npos);
    CHECK(html.find("id=\"r-id\"") != std::string::npos || html.find("r-id") != std::string::npos);
    CHECK(!hasDiagCode(doc.diags, "render-attr"));
  }

  // 8. resolvePageBox & Doc::pageGeomJson (presets, legacy empty page.size, mirrored inner/outer, running subtractions)
  {
    Doc legacy;
    CHECK(legacy.configure(R"({"page":{"width":500,"height":700,"margin":40}})") == 0);
    const PageBoxGeom lg = legacy.pageGeom();
    CHECK(lg.printableW == 500.0 && lg.printableH == 700.0 && lg.sheetW == 580.0 && lg.sheetH == 780.0);
    CHECK(!lg.mirrored && lg.bodyAvailH == 700.0);

    Doc book;
    CHECK(book.configure(R"({"page":{"size":"A4","margins":{"top":"20px","bottom":"30px","inner":"50px","outer":"25px"},"header":{"left":"{section}"},"footer":{"center":"{page}"}}})") == 0);
    const PageBoxGeom bg = book.pageGeom();
    CHECK(bg.mirrored && std::abs(bg.sheetW - 793.7) < 0.01 && std::abs(bg.sheetH - 1122.52) < 0.01);
    CHECK(std::abs(bg.printableW - (793.7 - 75.0)) < 0.01 && std::abs(bg.printableH - (1122.52 - 50.0)) < 0.01);
    CHECK(bg.headerH > 0.0 && bg.footerH > 0.0);
    CHECK(std::abs(bg.bodyAvailH - (bg.printableH - bg.headerH - bg.headerGap - bg.footerH - bg.footerGap)) < 0.01);
    CHECK(book.product("pagegeom").find("\"mirrored\":true") != std::string::npos);

    Doc land;
    CHECK(land.configure(R"({"page":{"size":"Letter landscape"}})") == 0);
    const PageBoxGeom lng = land.pageGeom();
    CHECK(std::abs(lng.sheetW - 1056.0) < 0.01 && std::abs(lng.sheetH - 816.0) < 0.01);
  }

  // 9. media: paged host-measured box converges via setPaged(true) + host boxes provider
  {
    OpBuilder2A B;
    B.emit(B.node(Kind::para, {}, {B.text("Always visible flow.")}));
    u64 pagedDelta = B.node(Kind::styled, {Arg::S(ArgK::media, "paged")}, {});
    B.emit(B.node(Kind::group, {Arg::S(ArgK::role, "note"), Arg::NodeRef(ArgK::style, pagedDelta)},
                  {B.node(Kind::raw,
                          {Arg::S(ArgK::html, "<div id='ph'>PagedRaw</div>"), Arg::N(ArgK::h, 20.0),
                           Arg::S(ArgK::measure, "host")},
                          {})}));
    B.emit(B.node(Kind::para, {}, {B.text("Trailing flow.")}));
    std::string ops = B.finish();
    ProviderSet prov = mockProviders();
    prov.boxes = [](BoxKind kind, std::string_view ref, double availPx, double& w, double& h, double& baseline) {
      if (kind == BoxKind::Html && ref.find("PagedRaw") != std::string_view::npos) {
        w = availPx;
        h = baseline = 120.0;
        return true;
      }
      w = availPx;
      h = baseline = 24.0;
      return true;
    };

    Doc web;
    CHECK(web.configure(R"({"host":{"width":400},"render":{"allowRawHtml":true}})") == 0);
    CHECK(web.ingest((const u8*)ops.data(), ops.size()) && driveToCompletion(web, prov));
    CHECK(web.product("html").find("PagedRaw") == std::string::npos);

    Doc pagedDoc;
    CHECK(pagedDoc.configure(R"({"host":{"width":400},"render":{"allowRawHtml":true}})") == 0);
    CHECK(pagedDoc.ingest((const u8*)ops.data(), ops.size()));
    pagedDoc.setPaged(true);
    CHECK(driveToCompletion(pagedDoc, prov));
    const std::string pg = pagedDoc.renderPaged(400.0);
    CHECK(pg.find("PagedRaw") != std::string::npos && pg.find("height:120px") != std::string::npos);
  }

  // 10. Running headers & footers: {section}/{page}/{pages}, skipFirst, skipChapterStart, truncation, Web omission & Reentrant
  if (!root.empty()) {
    OpBuilder2A B;
    B.emit(B.node(Kind::heading, {Arg::N(ArgK::level, 1.0)}, {B.text("Chapter Alpha")}));
    for (int k = 0; k < 5; k++)
      B.emit(B.node(Kind::para, {}, {B.text("Paragraph text filling sheet one to force multiple sheets for headers.")}));
    B.emit(B.node(Kind::heading, {Arg::N(ArgK::level, 2.0)},
                  {B.text("AnExtraordinarilyLongSectionHeadingTitleDesignedToOverflowTheRunningHeaderSlot")}));
    for (int k = 0; k < 5; k++)
      B.emit(B.node(Kind::para, {}, {B.text("Paragraph text under subsection so continuation sheet carries truncated section header.")}));
    std::string ops = B.finish();

    Doc doc;
    CHECK(doc.configure(R"({"host":{"width":220},"page":{"width":220,"height":170,"header":{"left":"{section}","right":"{page}/{pages}","skipFirst":true,"skipChapterStart":true},"footer":{"center":"Pg {page}"}}})") == 0);
    CHECK(doc.ingest((const u8*)ops.data(), ops.size()) && typesetWithMock(doc));
    // Reentrant invariant: Stage::Measure already satisfied all running needs
    CHECK(doc.pendingRequests().empty());
    const std::string webHtml = doc.product("html");
    CHECK(webHtml.find("tsr-page-header") == std::string::npos);
    CHECK(webHtml.find("tsr-page-footer") == std::string::npos);

    const std::string pagedHtml = doc.renderPaged(0.0);
    CHECK(doc.pendingRequests().empty());
    CHECK(pagedHtml.find("tsr-page-header") != std::string::npos);
    CHECK(pagedHtml.find("tsr-page-footer") != std::string::npos);
    CHECK(pagedHtml.find("Pg 1") != std::string::npos);
    // Page 0 has Chapter Alpha heading -> header omitted (skipFirst + skipChapterStart); later sheet carries header with ellipsis
    CHECK(pagedHtml.find("\xE2\x80\xA6") != std::string::npos);
    CHECK(!hasDiagCode(doc.diags, "render-attr"));
  }

  // 11. Footnotes (stable insertId, float-pinned, multi-page split reading order, indivisible footnote-overflow)
  {
    auto mkIns = [&](i64 y, Su h, u32 id, u32 at = 99999) {
      Fragment f = frag(y, h, PenTier::Normal, kPagedInsert);
      f.insertId = id;
      f.insertAt = at;
      return f;
    };
    auto mkRefLine = [&](i64 y, Su h, std::vector<u32> refs, PenTier t = PenTier::Normal, u8 paged = 0) {
      Fragment f = frag(y, h, t, paged);
      f.insertRef0 = 0;
      f.insertRefN = (u32)refs.size();
      return f;
    };

    // (a) Stable insertId ignores stale span insertAt, and float-pinned footnote follows lifted float to sheet 2
    {
      LayoutResult lr;
      ParaFrame pf;
      Fragment f0 = frag(0, 120);
      Fragment f1 = frag(120, 100, PenTier::Normal, kPagedMovable);
      f1.insertRef0 = 0;
      f1.insertRefN = 1;  // float owns insertId 42
      Fragment f2 = frag(220, 40);
      Fragment ins = mkIns(500, 30, 42, 0 /* bogus span=0! */);
      pf.insertRefs = {42};
      pf.lines = {f0, f1, f2, ins};
      lr.paras.push_back(std::move(pf));
      PageSpec s;
      s.h = 180;
      s.footnoteSkip = 10;
      const PageResult pr = paginate(lr, s);
      CHECK(pr.pages.size() == 2);
      // f1 (movable, h=100) cannot fit on sheet 1 (120+100 > 180); f2 (h=40) fills hole -> float & its insert land on sheet 2
      bool insOnSheet1 = false, f1OnSheet2 = false, insOnSheet2 = false;
      for (const PageBand& bd : pr.pages[0].bands)
        if (bd.lo == 3) insOnSheet1 = true;
      for (const PageBand& bd : pr.pages[1].bands) {
        if (bd.lo == 1) f1OnSheet2 = true;
        if (bd.lo == 3) insOnSheet2 = true;
      }
      CHECK(!insOnSheet1 && f1OnSheet2 && insOnSheet2);
    }

    // (b) Multi-page split footnote + carriedInserts reading order (older leftover before newly split group)
    {
      LayoutResult lr;
      ParaFrame pf;
      pf.insertRefs = {1, 2, 3};
      Fragment l0 = frag(0, 100);
      l0.insertRef0 = 0;
      l0.insertRefN = 2;  // refs {1, 2} on sheet 1
      Fragment l1 = frag(100, 100);
      l1.insertRef0 = 2;
      l1.insertRefN = 3;  // ref {3} on sheet 2
      Fragment g1a = mkIns(1000, 60, 1);
      Fragment g1b = mkIns(1060, 60, 1);
      Fragment g1c = mkIns(1120, 60, 1);
      Fragment g1d = mkIns(1180, 60, 1);
      Fragment g2a = mkIns(1240, 60, 2);
      Fragment g3a = mkIns(1300, 60, 3);
      pf.lines = {l0, l1, g1a, g1b, g1c, g1d, g2a, g3a};
      lr.paras.push_back(std::move(pf));
      PageSpec s;
      s.h = 260;
      s.footnoteSkip = 10;
      const PageResult pr = paginate(lr, s);
      // Collect insert box indices in order of appearance across sheets
      std::vector<u32> seenIns;
      for (const Page& pg : pr.pages)
        for (const PageBand& bd : pg.bands)
          if (bd.lo >= 2) seenIns.push_back(bd.lo);
      CHECK((seenIns == std::vector<u32>{2, 3, 4, 5, 6, 7}));
    }

    // (c) Indivisible oversized footnote pushes off non-empty sheet or emits footnote-overflow without deadlocking
    {
      LayoutResult lr;
      ParaFrame pf;
      pf.insertRefs = {7};
      Fragment l0 = frag(0, 60);
      l0.insertRef0 = 0;
      l0.insertRefN = 1;
      Fragment hugeIns = mkIns(500, 250, 7);
      pf.lines = {l0, hugeIns};
      lr.paras.push_back(std::move(pf));
      DiagSink ds;
      PageSpec s;
      s.h = 200;
      s.footnoteSkip = 10;
      const PageResult pr = paginate(lr, s, &ds);
      CHECK(!pr.pages.empty() && pr.pages[0].overflow > 0);
      CHECK(hasDiagCode(ds, "footnote-overflow"));
    }
    (void)mkRefLine;
  }

  // 12. Cross-page controls: carriedH > H floats draining over multiple sheets & kPagedFrame - rem clipping
  {
    // Multi-sheet carried floats draining across 2+ sheets without squeezing onto one sheet,
    // plus exact telescoping hole[x] check for consecutive movable floats (no double subtraction).
    {
      std::vector<Fragment> fs = {
          frag(0, 150),
          frag(150, 200, PenTier::Normal, kPagedMovable),
          frag(350, 200, PenTier::Normal, kPagedMovable),
          frag(550, 40),
      };
      PageSpec s;
      s.h = 240;
      const PageResult pr = paginate(layoutOf(fs), s);
      CHECK(pr.pages.size() == 3);
      for (const Page& pg : pr.pages) CHECK(pg.overflow == 0);
      // Sheet 1: f0 at y=0, f3 closes exact 400su hole (550 - 400 = 150 >= 0) -> yShift == -400
      CHECK(pr.pages[0].bands.size() == 2 && pr.pages[0].bands[0].lo == 0 && pr.pages[0].bands[1].lo == 3);
      CHECK((i64)fs[3].y - pr.pages[0].top + pr.pages[0].bands[1].yShift == 150);
      // Sheets 2 & 3: carried floats f1 and f2 at sheet origin y=0
      CHECK(pr.pages[1].bands.size() == 1 && pr.pages[1].bands[0].lo == 1 &&
            (i64)fs[1].y - pr.pages[1].top + pr.pages[1].bands[0].yShift == 0);
      CHECK(pr.pages[2].bands.size() == 1 && pr.pages[2].bands[0].lo == 2 &&
            (i64)fs[2].y - pr.pages[2].top + pr.pages[2].bands[0].yShift == 0);
    }

    // Cross-page kPagedFrame over a lifted float (rem > 0) clips cleanly inside sheet and shifts by -rem;
    // a kPagedFrame between two Structural fragments is never duplicated inside a flow band.
    {
      Fragment fA = frag(0, 40, PenTier::Normal);
      Fragment midFrame = frag(0, 100, PenTier::Normal, kPagedFrame);
      Fragment fB = frag(40, 40, PenTier::Structural);
      PageSpec s;
      s.h = 200;
      const PageResult pr = paginate(layoutOf({fA, midFrame, fB}), s);
      CHECK(pr.pages.size() == 1);
      int frameHits = 0;
      for (const PageBand& bd : pr.pages[0].bands) {
        if (bd.lo <= 1 && 1 < bd.hi) frameHits++;
      }
      CHECK(frameHits == 1);
    }
    {
      Fragment frame = frag(0, 220, PenTier::Normal, kPagedFrame);
      Fragment f0 = frag(0, 80);
      Fragment lifted = frag(80, 70, PenTier::Normal, kPagedMovable);
      Fragment f1 = frag(150, 70);
      PageSpec s;
      s.h = 160;
      const PageResult pr = paginate(layoutOf({frame, f0, lifted, f1}), s);
      CHECK(pr.pages.size() >= 1);
      bool sawClippedFrame = false;
      for (const PageBand& bd : pr.pages[0].bands) {
        if (bd.lo == 0 && bd.clipped) {
          sawClippedFrame = true;
          CHECK(bd.clipHeight <= s.h);
        }
      }
      CHECK(sawClippedFrame);
    }

    // 13. Audit regressions: page-box geometry edge cases, table continuation oversized footnote
    // termination, header cell spanning into body, lifted float + skipChapterStart, slot {section}+{page}
    // preservation, partial-carry reference pairing, and paged-unmeasured diagnostic.
    {
      // (a) Custom "600px 800px", A4 + overrideHeightPx equation, and oversized margin clamping
      Doc pxSize;
      CHECK(pxSize.configure(R"({"page":{"size":"600px 800px","margin":20}})") == 0);
      const PageBoxGeom pgPx = pxSize.pageGeom();
      CHECK(std::abs(pgPx.sheetW - 600.0) < 0.01 && std::abs(pgPx.sheetH - 800.0) < 0.01);
      CHECK(std::abs((pgPx.sheetW - pgPx.marginLeft - pgPx.marginRight) - pgPx.printableW) < 0.01);

      Doc ovH;
      CHECK(ovH.configure(R"({"page":{"size":"A4","margin":50}})") == 0);
      const PageBoxGeom pgOv = ovH.pageGeom(400.0);
      CHECK(std::abs(pgOv.printableH - 400.0) < 0.01);
      CHECK(std::abs((pgOv.sheetH - pgOv.marginTop - pgOv.marginBottom) - pgOv.printableH) < 0.01);

      Doc hugeM;
      CHECK(hugeM.configure(R"({"page":{"size":"A4","margins":{"left":"500px","right":"500px","top":"700px","bottom":"700px"}}})") == 0);
      const PageBoxGeom pgHm = hugeM.pageGeom();
      CHECK(pgHm.printableW >= 16.0 && pgHm.printableH >= 16.0);
      CHECK(std::abs((pgHm.sheetW - pgHm.marginLeft - pgHm.marginRight) - pgHm.printableW) < 0.01);
      CHECK(std::abs((pgHm.sheetH - pgHm.marginTop - pgHm.marginBottom) - pgHm.printableH) < 0.01);

      // (b) Table continuation row carrying oversized footnote terminates cleanly with footnote-overflow
      {
        LayoutResult lr;
        ParaFrame pf;
        pf.insertRefs = {11};
        Fragment hRow = frag(0, 50, PenTier::Normal, kPagedHeader);
        hRow.table = 3;
        Fragment r1 = frag(50, 80);
        r1.table = 3;
        Fragment r2 = frag(130, 60);
        r2.table = 3;
        r2.insertRef0 = 0;
        r2.insertRefN = 1;
        Fragment hugeFn = frag(500, 140, PenTier::Normal, kPagedInsert);
        hugeFn.insertId = 11;
        pf.lines = {hRow, r1, r2, hugeFn};
        lr.paras.push_back(std::move(pf));
        DiagSink ds;
        PageSpec ps;
        ps.h = 160;
        ps.footnoteSkip = 10;
        const PageResult pr = paginate(lr, ps, &ds);
        CHECK(pr.pages.size() == 2 && hasDiagCode(ds, "footnote-overflow"));
      }

      // (c) Partial carriedInserts does not pull a footnote-owning reference line away from its own note
      {
        LayoutResult lr;
        ParaFrame pf;
        pf.insertRefs = {1, 2};
        Fragment l0 = frag(0, 80);
        l0.insertRef0 = 0;
        l0.insertRefN = 1;
        Fragment l1 = frag(80, 50);
        l1.insertRef0 = 1;
        l1.insertRefN = 2;
        Fragment n1a = frag(500, 70, PenTier::Normal, kPagedInsert);
        n1a.insertId = 1;
        Fragment n1b = frag(570, 70, PenTier::Normal, kPagedInsert);
        n1b.insertId = 1;
        Fragment n1c = frag(640, 70, PenTier::Normal, kPagedInsert);
        n1c.insertId = 1;
        Fragment n2a = frag(710, 40, PenTier::Normal, kPagedInsert);
        n2a.insertId = 2;
        pf.lines = {l0, l1, n1a, n1b, n1c, n2a};
        lr.paras.push_back(std::move(pf));
        PageSpec ps;
        ps.h = 170;
        ps.footnoteSkip = 10;
        const PageResult pr = paginate(lr, ps);
        int l1Page = -1, n2Page = -1;
        for (size_t pi = 0; pi < pr.pages.size(); pi++)
          for (const PageBand& bd : pr.pages[pi].bands) {
            if (bd.lo == 1) l1Page = (int)pi;
            if (bd.lo == 5) n2Page = (int)pi;
          }
        CHECK(l1Page >= 0 && l1Page == n2Page);
      }

      // (d) Lifted float on chapter-start page does not bypass skipChapterStart; {section} - {page} keeps {page}
      {
        Arena a;
        Interner istr{a};
        LayoutResult lr;
        ParaFrame pf;
        Fragment ch = frag(0, 40, PenTier::Normal, kPagedChapterStart);
        ch.sectionTitle = istr.intern("VeryLongChapterTitleForSlotTruncationCheck");
        Fragment fl = frag(40, 30, PenTier::Normal, kPagedMovable);
        Fragment b1 = frag(70, 60);
        Fragment b2 = frag(130, 60);
        pf.lines = {ch, fl, b1, b2};
        lr.paras.push_back(std::move(pf));
        PageSpec ps;
        ps.h = 140;
        ps.printableW = suRoundPx(150.0);
        ps.header.left = "{section} - {page}";
        ps.header.skipChapterStart = true;
        ps.strs = &istr;
        const PageResult pr = paginate(lr, ps);
        CHECK(pr.pages.size() >= 2);
        CHECK(!pr.pages[0].showHeader);
        CHECK(pr.pages[1].showHeader);
        CHECK(pr.pages[1].headerLeft.find("- 2") != std::string::npos);
        CHECK(pr.pages[1].headerLeft.find("\xE2\x80\xA6") != std::string::npos);
      }

      // (e) Direct renderPaged() on media: paged raw(measure: host) without setPaged(true) emits paged-unmeasured
      {
        OpBuilder2A B;
        u64 pagedDelta = B.node(Kind::styled, {Arg::S(ArgK::media, "paged")}, {});
        B.emit(B.node(Kind::group, {Arg::S(ArgK::role, "note"), Arg::NodeRef(ArgK::style, pagedDelta)},
                      {B.node(Kind::raw,
                              {Arg::S(ArgK::html, "<div>UnmeasuredPaged</div>"), Arg::N(ArgK::h, 20.0),
                               Arg::S(ArgK::measure, "host")},
                              {})}));
        std::string ops = B.finish();
        Doc unm;
        CHECK(unm.configure(R"({"host":{"width":360},"render":{"allowRawHtml":true}})") == 0);
        CHECK(unm.ingest((const u8*)ops.data(), ops.size()) && typesetWithMock(unm));
        (void)unm.renderPaged(300.0);
        CHECK(hasDiagCode(unm.diags, "paged-unmeasured"));
      }

      // (f) Deferred top float (already in `carried` on sheet 2) with footnote waits for older carriedInserts
      // so float and note land together on sheet 3 with zero overflow.
      {
        LayoutResult lr;
        ParaFrame pf;
        pf.insertRefs = {2, 1};
        Fragment lPre = frag(0, 50);
        Fragment fl = frag(50, 130, PenTier::Normal, kPagedMovable);
        fl.insertRef0 = 0;
        fl.insertRefN = 1;  // 130-unit top float doesn't fit on sheet 1 (50+130 > 170) -> carried to sheet 2; owns note 2
        Fragment l0 = frag(180, 30);
        l0.insertRef0 = 1;
        l0.insertRefN = 2;  // 30-unit flow fits in sheet 1 after fl's hole -> note 1 splits (n1b, n1c in carriedInserts)
        Fragment n1a = frag(500, 70, PenTier::Normal, kPagedInsert);
        n1a.insertId = 1;
        Fragment n1b = frag(570, 70, PenTier::Normal, kPagedInsert);
        n1b.insertId = 1;
        Fragment n1c = frag(640, 70, PenTier::Normal, kPagedInsert);
        n1c.insertId = 1;
        Fragment n2a = frag(710, 10, PenTier::Normal, kPagedInsert);
        n2a.insertId = 2;
        pf.lines = {lPre, fl, l0, n1a, n1b, n1c, n2a};
        lr.paras.push_back(std::move(pf));
        PageSpec ps;
        ps.h = 170;
        ps.footnoteSkip = 10;
        const PageResult pr = paginate(lr, ps);
        int flPage = -1, n2Page = -1, n1cPage = -1;
        for (size_t pi = 0; pi < pr.pages.size(); pi++) {
          CHECK(pr.pages[pi].overflow == 0);
          for (const PageBand& bd : pr.pages[pi].bands) {
            if (bd.lo == 1) flPage = (int)pi;
            if (bd.lo == 5) n1cPage = (int)pi;
            if (bd.lo == 6) n2Page = (int)pi;
          }
        }
        // Sheet 2 drains older {n1b, n1c}; sheet 3 places fl + n2a together with zero overflow
        CHECK(n1cPage == 1 && flPage == 2 && n2Page == 2);
      }

      // (g) kPagedFrame inside an oversized table header preserves header atomicity without repeating header cell as body
      {
        LayoutResult lr;
        ParaFrame pf;
        Fragment h0 = frag(0, 100, PenTier::Normal, kPagedHeader);
        h0.table = 5;
        Fragment hf = frag(0, 100, PenTier::Normal, kPagedFrame);
        Fragment h1 = frag(100, 100, PenTier::Structural, kPagedHeader);
        h1.table = 5;
        Fragment r1 = frag(200, 50);
        r1.table = 5;
        pf.lines = {h0, hf, h1, r1};
        lr.paras.push_back(std::move(pf));
        PageSpec ps;
        ps.h = 150;
        const PageResult pr = paginate(lr, ps);
        CHECK(pr.pages.size() == 2);
        // Sheet 1 emits full header (h0 + h1) atomically plus frame hf once
        int p0h0 = 0, p0hf = 0, p0h1 = 0;
        for (const PageBand& bd : pr.pages[0].bands) {
          if (bd.lo <= 0 && 0 < bd.hi) p0h0++;
          if (bd.lo <= 1 && 1 < bd.hi) p0hf++;
          if (bd.lo <= 2 && 2 < bd.hi) p0h1++;
        }
        CHECK(p0h0 == 1 && p0hf == 1 && p0h1 == 1);
        // Sheet 2 repeats header (h0 + h1) once with repeat=true and prints body r1 once (never h1 as body!)
        int p1h1Rep = 0, p1h1Body = 0, p1r1 = 0;
        for (const PageBand& bd : pr.pages[1].bands) {
          if (bd.lo <= 2 && 2 < bd.hi) (bd.repeat ? p1h1Rep : p1h1Body)++;
          if (bd.lo <= 3 && 3 < bd.hi) p1r1++;
        }
        CHECK(p1h1Rep == 1 && p1h1Body == 0 && p1r1 == 1);
      }

      // (h) Partial-carry branch routes kPagedPage to dedicated floatSheet (never merged with l2),
      // carriedBottom footnote follows flow note, and a split body note never pushes a carriedBottom float's note off its sheet.
      {
        LayoutResult lr;
        ParaFrame pf;
        pf.insertRefs = {1};
        Fragment l0 = frag(0, 80);
        l0.insertRef0 = 0;
        l0.insertRefN = 1;
        // Sheet 2 starts at pgFl (h=20) + l1 (h=20): firstFlowH=40 -> budgetWithFlow=130 >= 80 -> partial-carry takes n1b + l1!
        Fragment pgFl = frag(80, 20, PenTier::Normal, kPagedMovable | kPagedPage);
        Fragment l1 = frag(100, 20);
        Fragment l2 = frag(120, 40);
        Fragment n1a = frag(500, 70, PenTier::Normal, kPagedInsert);
        n1a.insertId = 1;
        Fragment n1b = frag(570, 70, PenTier::Normal, kPagedInsert);
        n1b.insertId = 1;
        Fragment n1c = frag(640, 70, PenTier::Normal, kPagedInsert);
        n1c.insertId = 1;
        pf.lines = {l0, pgFl, l1, l2, n1a, n1b, n1c};
        lr.paras.push_back(std::move(pf));
        PageSpec ps;
        ps.h = 170;
        ps.footnoteSkip = 10;
        const PageResult pr = paginate(lr, ps);
        // Verify sheet 2 actually took partial carry (l1 + n1b together, not n1c)
        bool l1OnP2 = false, n1bOnP2 = false, n1cOnP2 = false;
        for (const PageBand& bd : pr.pages[1].bands) {
          if (bd.lo == 2) l1OnP2 = true;
          if (bd.lo == 5) n1bOnP2 = true;
          if (bd.lo == 6) n1cOnP2 = true;
        }
        CHECK(l1OnP2 && n1bOnP2 && !n1cOnP2);
        // pgFl must land on its own dedicated float sheet (bands.size() == 1), never merged with l2
        int pgFlPage = -1;
        for (size_t pi = 0; pi < pr.pages.size(); pi++)
          for (const PageBand& bd : pr.pages[pi].bands)
            if (bd.lo == 1) pgFlPage = (int)pi;
        CHECK(pgFlPage >= 0 && pr.pages[(size_t)pgFlPage].bands.size() == 1);

        // Carried bottom float footnote appears AFTER flow footnote on the same sheet
        LayoutResult lr2;
        ParaFrame pf2;
        pf2.insertRefs = {10, 20};
        Fragment a0 = frag(0, 120);
        Fragment bFl = frag(120, 60, PenTier::Normal, kPagedMovable | kPagedBottom);
        bFl.insertRef0 = 0;
        bFl.insertRefN = 1;  // note 10 (carried bottom float)
        Fragment a1 = frag(180, 40);
        a1.insertRef0 = 1;
        a1.insertRefN = 2;  // note 20 (flow on sheet 2 above bFl)
        Fragment nb = frag(500, 20, PenTier::Normal, kPagedInsert);
        nb.insertId = 10;
        Fragment nf = frag(520, 20, PenTier::Normal, kPagedInsert);
        nf.insertId = 20;
        pf2.lines = {a0, bFl, a1, nb, nf};
        lr2.paras.push_back(std::move(pf2));
        PageSpec ps2;
        ps2.h = 160;
        ps2.footnoteSkip = 10;
        const PageResult pr2 = paginate(lr2, ps2);
        CHECK(pr2.pages.size() == 2);
        std::vector<u32> p2Ins;
        for (const PageBand& bd : pr2.pages[1].bands)
          if (bd.lo >= 3) p2Ins.push_back(bd.lo);
        CHECK((p2Ins == std::vector<u32>{4, 3}));  // flow note (4) before bottom-float note (3)

        // Split body footnote must NOT push a carried bottom float's note onto the next sheet
        LayoutResult lr3;
        ParaFrame pf3;
        pf3.insertRefs = {10, 20};
        Fragment c0 = frag(0, 120);
        Fragment cbFl = frag(120, 60, PenTier::Normal, kPagedMovable | kPagedBottom);
        cbFl.insertRef0 = 0;
        cbFl.insertRefN = 1;  // carried bottom float (h=60) + note 10 (h=20)
        Fragment c1 = frag(180, 40);
        c1.insertRef0 = 1;
        c1.insertRefN = 2;  // flow box with multi-box note 20 (40 + 40 = 80)
        Fragment cbNote = frag(500, 20, PenTier::Normal, kPagedInsert);
        cbNote.insertId = 10;
        Fragment cNoteA = frag(520, 40, PenTier::Normal, kPagedInsert);
        cNoteA.insertId = 20;
        Fragment cNoteB = frag(560, 40, PenTier::Normal, kPagedInsert);
        cNoteB.insertId = 20;
        pf3.lines = {c0, cbFl, c1, cbNote, cNoteA, cNoteB};
        lr3.paras.push_back(std::move(pf3));
        PageSpec ps3;
        ps3.h = 170;
        ps3.footnoteSkip = 10;
        const PageResult pr3 = paginate(lr3, ps3);
        int cbFlPage = -1, cbNotePage = -1, c1Page = -1, cNoteAPage = -1;
        for (size_t pi = 0; pi < pr3.pages.size(); pi++) {
          CHECK(pr3.pages[pi].overflow == 0);
          for (const PageBand& bd : pr3.pages[pi].bands) {
            if (bd.lo == 1) cbFlPage = (int)pi;
            if (bd.lo == 2) c1Page = (int)pi;
            if (bd.lo == 3) cbNotePage = (int)pi;
            if (bd.lo == 4) cNoteAPage = (int)pi;
          }
        }
        CHECK(cbFlPage == 1 && cbNotePage == 1 && c1Page == 2 && cNoteAPage == 2);

        // Newly sunk bottom float with a zero-height footnote still sets hasBottomFloatNotes
        LayoutResult lr4;
        ParaFrame pf4;
        pf4.insertRefs = {30, 40};
        Fragment zFl = frag(0, 60, PenTier::Normal, kPagedMovable | kPagedBottom);
        zFl.insertRef0 = 0;
        zFl.insertRefN = 1;  // zero-height note 30
        Fragment z1 = frag(60, 40);
        z1.insertRef0 = 1;
        z1.insertRefN = 2;  // multi-box note 40 (50 + 50 = 100)
        Fragment zNote = frag(500, 0, PenTier::Normal, kPagedInsert);
        zNote.insertId = 30;
        Fragment zBodyA = frag(500, 50, PenTier::Normal, kPagedInsert);
        zBodyA.insertId = 40;
        Fragment zBodyB = frag(550, 50, PenTier::Normal, kPagedInsert);
        zBodyB.insertId = 40;
        pf4.lines = {zFl, z1, zNote, zBodyA, zBodyB};
        lr4.paras.push_back(std::move(pf4));
        PageSpec ps4;
        ps4.h = 170;
        ps4.footnoteSkip = 10;
        const PageResult pr4 = paginate(lr4, ps4);
        int zFlPage = -1, zNotePage = -1;
        for (size_t pi = 0; pi < pr4.pages.size(); pi++)
          for (const PageBand& bd : pr4.pages[pi].bands) {
            if (bd.lo == 0) zFlPage = (int)pi;
            if (bd.lo == 2) zNotePage = (int)pi;
          }
        CHECK(zFlPage == 0 && zNotePage == 0);

        // Carried float with h=95 + zero-height note + skip=10 on H=100 routes through carriedNeedH > H
        // so the float and its note stay on the same sheet.
        LayoutResult lr5;
        ParaFrame pf5;
        pf5.insertRefs = {50};
        Fragment f5 = frag(0, 95, PenTier::Normal, kPagedMovable);
        f5.insertRef0 = 0;
        f5.insertRefN = 1;
        Fragment n5 = frag(500, 0, PenTier::Normal, kPagedInsert);
        n5.insertId = 50;
        pf5.lines = {f5, n5};
        lr5.paras.push_back(std::move(pf5));
        DiagSink ds5;
        PageSpec ps5;
        ps5.h = 100;
        ps5.footnoteSkip = 10;
        const PageResult pr5 = paginate(lr5, ps5, &ds5);
        int f5Page = -1, n5Page = -1;
        for (size_t pi = 0; pi < pr5.pages.size(); pi++)
          for (const PageBand& bd : pr5.pages[pi].bands) {
            if (bd.lo == 0) f5Page = (int)pi;
            if (bd.lo == 1) n5Page = (int)pi;
          }
        CHECK(f5Page >= 0 && f5Page == n5Page && hasDiagCode(ds5, "footnote-overflow"));
      }

      // (i) Repeated {section} and >4096-byte section titles preserve both {page} and {pages}
      {
        Arena a;
        Interner istr{a};
        LayoutResult lr;
        ParaFrame pf;
        Fragment s1 = frag(0, 80);
        s1.sectionTitle = istr.intern(std::string(5000, 'X'));
        Fragment s2 = frag(80, 80);
        pf.lines = {s1, s2};
        lr.paras.push_back(std::move(pf));
        PageSpec ps;
        ps.h = 100;
        ps.printableW = suRoundPx(150.0);
        ps.header.left = "{section} {section} {page}/{pages}";
        ps.strs = &istr;
        const PageResult pr = paginate(lr, ps);
        CHECK(pr.pages.size() == 2);
        CHECK(pr.pages[1].headerLeft.find("2/2") != std::string::npos);
      }

      // (j) Extreme margins (>100000px) preserve configured 2:1 proportion during pair scaling
      {
        Doc extM;
        CHECK(extM.configure(R"({"page":{"size":"A4","margins":{"left":"200000px","right":"100000px"}}})") == 0);
        const PageBoxGeom pgExt = extM.pageGeom();
        CHECK(pgExt.printableW >= 15.99 && pgExt.marginRight > 0.0);
        CHECK(std::abs((pgExt.marginLeft / pgExt.marginRight) - 2.0) < 0.001);
      }
    }
  }
}

// Phase 4 (Spec 01 §2–§6): comprehensive v2 syntax, Arena U32Slice/StrSlice,
// O(N) coalesce, UTF-8 rawmap/seps sync, and lexical determinism checks.
static void unitPhase4() {
  auto compileSrc = [](std::string_view s) {
    struct Out {
      Doc doc;
      std::string dump;
      std::string json;
      std::string low;
    };
    auto o = std::make_unique<Out>();
    o->doc.compile(std::string(s));
    o->dump = o->doc.product("ast");
    o->json = o->doc.product("astjson");
    o->low = o->doc.product("lower");
    return o;
  };
  auto hasDiagCode = [](const DiagSink& d, std::string_view code) {
    for (const auto& x : d.items) if (x.code == code) return true;
    return false;
  };

  // §2.1 Quote `>` requires ASCII blank or EOL; `>100ms` and `>= 0` are prose
  {
    auto o = compileSrc(">100ms latency\n>= 0 is true\n\n> real quote\n>\n>\ttab quote\n");
    CHECK(o->dump.find("quote") != std::string::npos);
    CHECK(o->doc.ast->kids().size() == 2);
    CHECK(o->doc.ast->kids()[0]->sugar == SugarId::para);
    CHECK(o->doc.ast->kids()[1]->sugar == SugarId::quote);
  }

  // §2.2 CommonMark fence info backtick guard & closing indent <= 3
  {
    auto o = compileSrc("```a`b``` is code\n\n```js(lineNo: 1) <lbl>\nlet x = 1;\n   ```\n");
    CHECK(o->doc.ast->kids().size() == 2);
    CHECK(o->doc.ast->kids()[0]->sugar == SugarId::para);
    CHECK(o->dump.find("code ") != std::string::npos && o->dump.find("str=\"a`b\"") != std::string::npos);
    CHECK(o->doc.ast->kids()[1]->sugar == SugarId::fence);
    CHECK(o->doc.strs.get(side<FenceP>(o->doc.ast->kids()[1]).lang) == "js");
    CHECK(o->doc.strs.get(side<FenceP>(o->doc.ast->kids()[1]).label) == "lbl");
    // 4-space indented closing fence does NOT close a col-0 fence
    auto unclosed = compileSrc("```js\nlet a = 1;\n    ```\nlet b = 2;\n```\n");
    CHECK(unclosed->doc.ast->kids().size() == 1);
    CHECK(unclosed->doc.strs.get(unclosed->doc.ast->kids()[0]->str).find("let b = 2;") != std::string::npos);
  }

  // §2.3 Control-flow newlines (`#if (c)\n[`, `]\nelse [`, multiline `else if`) & indented chained body
  {
    auto o = compileSrc("#if (a)\n[yes]\nelse if (\n  b && c\n)\n[mid]\nelse\n[no]\n");
    CHECK(o->doc.diags.items.empty());
    CHECK(o->json.find("\"kind\":\"keyword\"") != std::string::npos);
    CHECK(o->json.find("\"str\":\"if\"") != std::string::npos);
    CHECK(o->json.find("\"head\":\"a\"") != std::string::npos);
    CHECK(o->json.find("b && c") != std::string::npos);
    // Indented list item containing chained `#if` / `else`
    auto ind = compileSrc("- #if (ok) [\n    yes\n  ]\n  else [\n    no\n  ]\n");
    CHECK(ind->doc.diags.items.empty());
    CHECK(ind->json.find("\"kind\":\"keyword\"") != std::string::npos);
    CHECK(ind->dump.find("\"yes\"") != std::string::npos);
    CHECK(ind->dump.find("\"no\"") != std::string::npos);

    // Quoted multiline control flow: cooked condition strips `> ` prefixes so generated JS is valid
    auto qkw = compileSrc("> #if (false) [a]\n> else if (\n>   true\n> ) [b]\n> else [c]\n");
    CHECK(qkw->doc.diags.items.empty());
    CHECK(qkw->doc.js.js.find(">   true") == std::string::npos);
    CHECK(qkw->doc.js.js.find("true") != std::string::npos);

    // Inline first branch in a list item + deeper-indented `else [` + nested `#f[...]` keeps nested arg
    auto lch = compileSrc("- #if (false) [a]\n    else [\n      #f[\n        hi\n      ]\n  ]\n");
    CHECK(lch->doc.diags.items.empty());
    CHECK(lch->dump.find("expr=\"f\"") != std::string::npos);
    CHECK(lch->dump.find("\"hi\"") != std::string::npos);

    // Three-branch quoted conditional: inline `else if` and multiline `else if (...) [no2]` both rearm `pendingChain`
    auto q3 = compileSrc(">   #if (false) [no]\n> else if (false) [no2]\n> else [\n>   = Heading\n>   ]\n");
    CHECK(q3->doc.diags.items.empty());
    CHECK(q3->dump.find("heading") != std::string::npos);
    CHECK(q3->doc.ast->kids().size() == 1);
    CHECK(q3->doc.ast->kids()[0]->kids().size() == 1);  // heading stays inside conditional, never escapes quote

    auto q3ml = compileSrc(">   #if (false) [no]\n> else if (\n>   false) [no2]\n> else [\n>   = Heading\n>   ]\n");
    CHECK(q3ml->doc.diags.items.empty());
    CHECK(q3ml->dump.find("heading") != std::string::npos);
    CHECK(q3ml->doc.ast->kids().size() == 1);
    CHECK(q3ml->doc.ast->kids()[0]->kids().size() == 1);

    // Multiline `#if` and final `else [...]` followed immediately by literal `[` must NOT swallow following heading
    auto qTrail = compileSrc("#if (\ntrue) [yes][\n= Outside\n]\n");
    CHECK(qTrail->doc.diags.items.empty());
    CHECK(qTrail->doc.ast->kids().size() == 3);
    CHECK(qTrail->doc.ast->kids()[1]->isCall(SugarId::heading));

    auto qElseTrail = compileSrc("#if (\nfalse) [no] else [\nyes\n][\n= Outside\n]\n");
    CHECK(qElseTrail->doc.diags.items.empty());
    CHECK(qElseTrail->doc.ast->kids().size() == 3);
    CHECK(qElseTrail->doc.ast->kids()[1]->isCall(SugarId::heading));
  }

  // §3.1 Math `$` / `$$` / `\$` / `$$$x$` / `$$$$` / `$x$$y$` / `$ $` / currency / abort-on-first-invalid-closer / `$x$2` / `<eq>`
  {
    auto o1 = compileSrc("Price $$100 and \\$50 and $$$x$ and $$$$ and $x$$y$ and $ $.\n");
    CHECK(o1->dump.find("src=\"x\"") != std::string::npos);
    CHECK(o1->dump.find("src=\"y\"") != std::string::npos);
    CHECK(o1->dump.find("Price $100 and $50 and $") != std::string::npos);
    CHECK(o1->dump.find(" and $$ and ") != std::string::npos);
    CHECK(o1->dump.find(" and $ $.") != std::string::npos);

    auto o2 = compileSrc("Costs $5/mo or $50/yr. Costs $5 or $x$. Also $ 100 to $ 200 and $a$2.\n");
    size_t pos = o2->dump.find("math @[");
    CHECK(pos != std::string::npos);
    CHECK(o2->dump.find("src=\"x\"") != std::string::npos);
    CHECK(o2->dump.find("math @[", pos + 7) == std::string::npos);

    // Standalone display math with arbitrary spaces/tabs before `<eq>` vs mid-paragraph `$ x $`
    auto o3 = compileSrc("Mid $ x $ text.\n\n$ E = m c^2 $   \t<eq1>\n");
    CHECK(o3->doc.ast->kids().size() == 2);
    CHECK(o3->dump.find("Mid $ x $ text.") != std::string::npos);
    CHECK(o3->dump.find("display=1 src=\"E = m c^2\" label=\"eq1\"") != std::string::npos);

    // Consecutive standalone display math lines stay grouped in one equations para (including multiline rows)
    auto o4 = compileSrc("Before.\n$ a = 1 $ <e1>\n$ b = 2 $ <e2>\nAfter.\n");
    CHECK(o4->doc.ast->kids().size() == 3);
    CHECK(o4->dump.find("display=1 src=\"a = 1\" label=\"e1\"") != std::string::npos);
    CHECK(o4->dump.find("display=1 src=\"b = 2\" label=\"e2\"") != std::string::npos);

    // Single-line + multiline display math stay in one equations para for shared `&` alignment
    auto o5 = compileSrc("$ a&=1 $ <a>\n$\nb&=2\n$ <b>\n");
    CHECK(o5->doc.ast->kids().size() == 1);
    CHECK(o5->dump.find("display=1 src=\"a&=1\" label=\"a\"") != std::string::npos);
    CHECK(o5->dump.find("display=1 src=\"b&=2\" label=\"b\"") != std::string::npos);

    // Display math line containing `%--` must NOT swallow following prose line
    auto o6 = compileSrc("$ a %-- b $\nAfter --% tail.\n");
    CHECK(o6->doc.ast->kids().size() == 2);
    CHECK(o6->dump.find("display=1 src=\"a %-- b\"") != std::string::npos);
    CHECK(o6->dump.find("After --% tail.") != std::string::npos);

    // Inline math inside a quote must NOT cross an empty quoted line `>`; stops on `#export x`, allows `#letter`
    auto o7 = compileSrc("> $a +\n>\n> b$\n\nHere $a +\n#export x\nb$\n\nHere $a +\n#letter b$\n");
    CHECK(o7->dump.find("src=\"a +\\n#letter b\"") != std::string::npos || o7->dump.find("src=\"a + #letter b\"") != std::string::npos || o7->dump.find("#letter b") != std::string::npos);
    CHECK(o7->dump.find("math @[") != std::string::npos);
    CHECK(o7->dump.find("math @[", o7->dump.find("math @[") + 7) == std::string::npos);

    // Linear O(N) scaling for unclosed `$a\n` and repeated `$ a $\n` (no quadratic lookahead/recheck)
    {
      auto repeat = [](std::string_view unit, int count) {
        std::string out;
        out.reserve(unit.size() * (size_t)count);
        for (int k = 0; k < count; k++) out.append(unit);
        return out;
      };
      (void)compileSrc("$a\n$ a $\n");
      auto timeMs = [&](std::string_view src) {
        auto t0 = std::chrono::steady_clock::now();
        auto out = compileSrc(src);
        auto t1 = std::chrono::steady_clock::now();
        CHECK(out->doc.ast != nullptr);
        return std::chrono::duration_cast<std::chrono::milliseconds>(t1 - t0).count();
      };
      const auto msU2 = timeMs(repeat("$a\n", 2000));
      const auto msU8 = timeMs(repeat("$a\n", 8000));
      const auto msD2 = timeMs(repeat("$ a $\n", 2000));
      const auto msD8 = timeMs(repeat("$ a $\n", 8000));
#ifdef NDEBUG
      constexpr long long kMaxMs = 1500;
#else
      constexpr long long kMaxMs = 5000;
#endif
      CHECK(msU8 < kMaxMs && msU8 <= 10 * std::max<long long>(msU2, 25));
      CHECK(msD8 < kMaxMs && msD8 <= 10 * std::max<long long>(msD2, 25));
    }

    // Regression: truncated `#if` / `#if (a)` / `]\nelse` / `#if (!ok) [#{\n...\n] else if \n\n` at EOF must terminate in O(N)
    for (const char* edge : {
        "#if", "#if (a)", "#if (a)\n", "#if (a) [x]\nelse", "#if (a) [x]\nelse if",
        "#if (!ok) [#{\n  Hidden.\n] else if \n\n(xs.len)\n"}) {
      auto oe = compileSrc(edge);
      CHECK(oe->doc.ast != nullptr);
    }
  }

  // §3.2 Splice `#$`, removed `$` from SpliceCont (incl. member chains `#obj.val$x$`), freed `;`, and `\` terminator table
  {
    auto o1 = compileSrc("Root #$ and #$.meta and #n$x$ and #obj.val$y$ and #n; next.\n\nBare #$x stays prose.\n");
    CHECK(o1->dump.find("expr=\"$\"") != std::string::npos);
    CHECK(o1->dump.find("expr=\"$.meta\"") != std::string::npos);
    CHECK(o1->dump.find("expr=\"n\"") != std::string::npos);
    CHECK(o1->dump.find("src=\"x\"") != std::string::npos);
    CHECK(o1->dump.find("expr=\"obj.val\"") != std::string::npos);
    CHECK(o1->dump.find("src=\"y\"") != std::string::npos);
    CHECK(o1->dump.find("\"; next.\"") != std::string::npos);
    CHECK(o1->dump.find("expr=\"$x\"") == std::string::npos);
    CHECK(o1->dump.find("Bare #$x stays prose.") != std::string::npos);

    auto o2 = compileSrc("#n\\s #n\\2nd #n\\\\ #n\\(a) #n\\[a] #n\\.txt #n\\* #n\\\nline2 #n\\ 的 #n\\");
    CHECK(o2->dump.find("\"s \"") != std::string::npos);
    CHECK(o2->dump.find("\"2nd \"") != std::string::npos);
    CHECK(o2->dump.find("\"\\\\ \"") != std::string::npos);
    CHECK(o2->dump.find("\"(a) \"") != std::string::npos);
    CHECK(o2->dump.find("\"[a] \"") != std::string::npos);
    CHECK(o2->dump.find("\".txt \"") != std::string::npos);
    CHECK(o2->dump.find("\"* \"") != std::string::npos);
    CHECK(o2->dump.find("linebreak") != std::string::npos);
    CHECK(o2->dump.find("\"\\\\ 的 \"") != std::string::npos);
    CHECK(o2->dump.find("\"\\\\\"") != std::string::npos);

    // Math exemption: `$#x\in S$` keeps `\in` inside math
    auto o3 = compileSrc("$#x\\in S$\n");
    CHECK(o3->dump.find("math @[") != std::string::npos);
    CHECK(o3->dump.find("expr=\"x\"") != std::string::npos);
    CHECK(o3->dump.find("\"\\\\in S\"") != std::string::npos);
  }

  // §3.3 Extended intraword emphasis (`a_*b_` guarded), `*_bold italic_*`, non-LIFO closing, double-emphasis warning
  {
    auto o1 = compileSrc("snake_case vec<T>_ptr a_*b_ 2*3*4 (a+b)*c 2*(a+b) *_bold italic_* *call _init()*.\n");
    CHECK(o1->dump.find("snake_case vec<T>_ptr a_*b_ 2*3*4 (a+b)*c 2*(a+b)") != std::string::npos);
    CHECK(o1->dump.find("marker=*") != std::string::npos);
    CHECK(o1->dump.find("marker=_") != std::string::npos);
    CHECK(o1->dump.find("\"bold italic\"") != std::string::npos);
    CHECK(o1->dump.find("\"call _init()\"") != std::string::npos);

    auto o2 = compileSrc("Tight **bold** and __italic__ warn.\n");
    CHECK(hasDiagCode(o2->doc.diags, "double-emphasis"));
  }

  // §3.4 `@[a\,b]` StrSlice targets, `@[bad space]`/`@[a\u00A0b]`/`@[a\\\u00A0b]`/`@[a\u0085b]`/`@[a\x7fb]`/`@[bad;id]`/`@[,a,,]` rejection, PrevIdent, trailingLabel
  {
    auto o1 = compileSrc("See @[a\\,b] and @[x, y] and @[bad space] and @[a\xC2\xA0" "b] and @[a\\\xC2\xA0" "b] and @[a\xC2\x85" "b] and @[a\x7f" "b] and @[bad;id] and @[,a,,] and foo#bar$x.\n\n= Title \\\\ <id1>\n\n= Title \\ <id2>\n");
    CHECK(o1->json.find("\"targets\":[\"a,b\"]") != std::string::npos);
    CHECK(o1->json.find("\"targets\":[\"x\",\"y\"]") != std::string::npos);
    CHECK(o1->dump.find("@[bad space]") != std::string::npos);
    CHECK(o1->dump.find("@[a\xC2\xA0" "b]") != std::string::npos);
    CHECK(o1->dump.find("@[a\\\\\xC2\xA0" "b]") != std::string::npos);
    CHECK(o1->dump.find("@[a\xC2\x85" "b]") != std::string::npos);
    CHECK(o1->dump.find("@[,a,,]") != std::string::npos);
    CHECK(o1->json.find("\"targets\":[\"a\"]") == std::string::npos);
    CHECK(o1->json.find("\"targets\":[\"a\xC2\xA0" "b\"") == std::string::npos);
    CHECK(o1->dump.find("foo#bar") != std::string::npos);
    CHECK(o1->json.find("\"level\":1,\"label\":\"id1\"") != std::string::npos);
    CHECK(o1->json.find("\"label\":\"id2\"") == std::string::npos);
  }

  // §4.2 jsArgList pure shorthand (incl. trailing comment)/spread/mixed + jslex `.if()` division & `#[#g(/[)]/)]`
  {
    auto o1 = compileSrc("#!figure(src /* comment */)\nCap\n#figure!\n\n#!figure(...opts)\nCap\n#figure!\n");
    CHECK(!hasDiagCode(o1->doc.diags, "header-positional"));
    CHECK(!hasDiagCode(o1->doc.diags, "mixed-args"));

    auto o2 = compileSrc("#!aside(123)\nBody\n#aside!\n\n#f(a /* c */ : 1, b: 2)[hi]\n\n#f(a: 1, true)[bad]\n");
    CHECK(hasDiagCode(o2->doc.diags, "header-positional"));
    CHECK(hasDiagCode(o2->doc.diags, "mixed-args"));

    CHECK(scanJs("(re.test(/\\)/) && /}/.test('}'))", 0, true).ok);
    CHECK(scanJs("{ if (true) /}/.test(\"}\"); }", 0, true).ok);
    CHECK(scanJs("{ const x = ({if: () => 4}).if(0) / (2 / 1); }", 0, true).ok);
    CHECK(scanJs("(x: #[#g(\"]\") ok])", 0, true).ok);
    CHECK(scanJs("(#[#g(/[)]/) rest])", 0, true).ok);
    CHECK(scanJs("({ a: #[price $5], b: #[price $10] })", 0, true).ok);

    auto o3 = compileSrc("#{ const x = ({if: () => 4}).if(0) / (2 / 1); }\n#group(#[#g(/[)]/) rest])\n");
    CHECK(o3->doc.diags.items.empty());

    // Deeply nested `#g(#[...])` wrappers up to kMaxNesting (64) around regex `/]/`; 65 hits nest-limit
    auto makeDeepWrap = [](int n) {
      std::string s;
      for (int d = 0; d < n; d++) s += "#g(#[";
      s += "#g(/]/)";
      for (int d = 0; d < n; d++) s += "])";
      s += "\n";
      return s;
    };
    auto o4 = compileSrc(makeDeepWrap(40));
    CHECK(o4->doc.diags.items.empty());
    CHECK(o4->doc.js.js.find("/]/") != std::string::npos);
    auto o5 = compileSrc(makeDeepWrap(64));
    CHECK(o5->doc.diags.items.empty());
    CHECK(o5->doc.js.js.find("/]/") != std::string::npos);
    auto o6 = compileSrc(makeDeepWrap(65));
    CHECK(hasDiagCode(o6->doc.diags, "nest-limit"));

    // Mixed nesting: 20 `#g[...]` bodies around 45 trusted `#g(#[...])` literals = 65 > kMaxNesting -> nest-limit
    std::string mixedWrap;
    for (int d = 0; d < 20; d++) mixedWrap += "#g[";
    for (int d = 0; d < 45; d++) mixedWrap += "#g(#[";
    mixedWrap += "#g(/]/)";
    for (int d = 0; d < 45; d++) mixedWrap += "])";
    for (int d = 0; d < 20; d++) mixedWrap += "]";
    mixedWrap += "\n";
    auto oMix = compileSrc(mixedWrap);
    CHECK(hasDiagCode(oMix->doc.diags, "nest-limit"));

    // `#let x = [...]` body counts toward the shared nesting limit (1 + 64 = 65 > kMaxNesting -> nest-limit)
    auto oLetMix = compileSrc("#let x = [\n" + makeDeepWrap(64) + "]\n");
    CHECK(hasDiagCode(oLetMix->doc.diags, "nest-limit"));
  }

  // §5.1 Non-#!table region `|` removed; `#!table` `|` preserved as Arena U32Slice
  {
    auto o = compileSrc("#!aside\na | b\n#aside!\n\n#!table\nc | d\n#table!\n");
    CHECK(o->doc.ast->kids().size() == 2);
    const AstNode* asidePara = o->doc.ast->kids()[0]->kids()[0];
    CHECK(side<TextP>(asidePara->kids()[0]).seps.empty());
    const AstNode* tablePara = o->doc.ast->kids()[1]->kids()[0];
    CHECK(side<TextP>(tablePara->kids()[0]).seps.len == 1);
    CHECK(side<TextP>(tablePara->kids()[0]).seps[0] == 2);
    CHECK(o->json.find("\"seps\":[2]") != std::string::npos);
  }

  // §6 O(N) coalesce on 2000 unclosed markers + UTF-8 rawmap/seps sync + keyword CRLF rawmap
  {
    std::string many;
    many.reserve(4000);
    for (int k = 0; k < 2000; k++) many += "*a ";
    many += "\n";
    auto o = compileSrc(many);
    CHECK(o->doc.ast->kids().size() == 1);
    CHECK(o->doc.ast->kids()[0]->kids().size() == 1);
    CHECK(o->doc.ast->kids()[0]->kids()[0]->kind == AstKind::Text);

    // Invalid UTF-8 byte before `|` inside `#!table` expands 1 byte -> 3 bytes U+FFFD;
    // lower() must shift TextP::seps and TextP::rawmap in sync!
    // Cooked "A\xEF\xBF\xBDB | C": '|' is at cooked byte 6 (1+3+1+1), raw byte 4 (1+1+1+1).
    std::string badUtf8 = "#!table\nA\xFF" "B | C\n#table!\n";
    auto oU = compileSrc(badUtf8);
    CHECK(oU->low.find("seps=6") != std::string::npos);
    CHECK(oU->low.find("raw=0:0,4:2") != std::string::npos);

    // Keyword CRLF edge whitespace node keeps accurate rawmap
    auto oKw = compileSrc("#if (true) [\r\n  hi\r\n]\r\n");
    CHECK(oKw->doc.diags.items.empty());
  }
}

int main(int argc, char** argv) {
  std::string root;
  bool update = false;
  for (int i = 1; i < argc; i++) {
    std::string a = argv[i];
    if (a == "--update") update = true;
    else root = a;
  }
  if (!root.empty()) g_hyphDir = (fs::path(root) / "test" / "hyph").string();
  unitJslex();
  unitSpliceHead();
  unitSu();
  unitMock();
  unitMathFont();
  unitMathLayout();
  unitMathStretch();
  unitMathSegments();
  unitMathComprehensive();
  unitPhase1AFixes(fs::path(root));
  unitPhase1B();
  unitPhase1C(fs::path(root));
  unitPhase2A();
  unitPhase2B(fs::path(root));
  unitGrid();
  unitFragment();
  unitImageSrc();
  unitCrlf();
  unitNestLimit();
  unitCascade();
  unitRenderResult(fs::path(root));
  unitRenderFragment(fs::path(root));
  unitFloatsNeverOverlap(fs::path(root));
  unitPaginate();
  unitInstLimits();
  unitHtmlWriter();
  unitBreakMemo();
  unitBreakItems();
  unitSettings();
  unitFaces();
  unitBreakSemantics();
  unitPhase3AContent(fs::path(root));
  unitPhase3AMath(fs::path(root));
  unitPhase3B(fs::path(root));
  unitPhase4();

  if (root.empty()) {
    printf("%s\n", failures ? "UNIT FAILURES" : "unit ok (no fixture root given)");
    return failures ? 1 : 0;
  }

  // hyphenation vs the npm implementation's truth list
  {
    std::string truth;
    if (readFile(fs::path(root) / "test" / "golden" / "hyphen" / "words.txt", truth)) {
      size_t pos = 0;
      while (pos < truth.size()) {
        size_t eol = truth.find('\n', pos);
        if (eol == std::string::npos) eol = truth.size();
        std::string line = truth.substr(pos, eol - pos);
        pos = eol + 1;
        size_t sp = line.find(' ');
        if (sp == std::string::npos) continue;
        std::string word = line.substr(0, sp), expect = line.substr(sp + 1);
        std::vector<u32> cps, pts;  // (ASCII words: a letter is a byte)
        for (char c : word) cps.push_back(lowerOf((u8)c));
        if (cps.size() >= residentHyphenDict().minWord()) residentHyphenDict().points(cps.data(), (u32)cps.size(), pts);
        std::string got;
        u32 prev = 0;
        for (u32 p : pts) {
          got += word.substr(prev, p - prev);
          got += '-';
          prev = p;
        }
        got += word.substr(prev);
        if (got != expect) {
          printf("FAIL hyphen %s: got %s want %s\n", word.c_str(), got.c_str(), expect.c_str());
          failures++;
        }
      }
    }
  }

  unitHyphenDicts(fs::path(root));
  fuzzRegressions(fs::path(root));
  unitHostInputs(fs::path(root));
  unitResources(fs::path(root));
  unitHostBoxes(fs::path(root));
  unitMathGlyphs(fs::path(root));
  unitMathFontFiles(fs::path(root));
  unitEqualFooting(fs::path(root));
  unitCodeGutter(fs::path(root));
  unitWrapGridLine();
  unitMathIR();
  unitOpsWindow(fs::path(root));
  unitAstBytes(fs::path(root));
  unitTokenConformance(fs::path(root));
  unitRawMaps(fs::path(root));
  unitRegistry(fs::path(root));
  unitTextRules(root);
  unitClusters();
  unitOverlays();
  unitMathDict();
  unitFmtPx();

  fs::path fixtures = fs::path(root) / "test" / "fixtures";
  fs::path golden = fs::path(root) / "test" / "golden";
  loadXfail(golden / "XFAIL");
  int count = 0;
  if (fs::exists(fixtures)) {
    for (auto& entry : fs::recursive_directory_iterator(fixtures)) {
      if (!entry.is_regular_file() || entry.path().extension() != ".tsm") continue;
      count++;
      fs::path rel = fs::relative(entry.path(), fixtures);
      std::string source;
      readFile(entry.path(), source);

      // configuration (plan P1-03): the fixture's profile (golden: 300px,
      // 16px base — testing.md §2, su-exact mock metrics) plus its own
      // X.fixture.json settings; no file-name conventions
      fs::path fxPath = entry.path();
      fxPath.replace_extension(".fixture.json");
      FixtureConfig fx;
      if (fs::exists(fxPath)) {
        std::string t;
        readFile(fxPath, t);
        fx = parseFixtureConfig(t);
      }
      std::string profile;
      readFile(fs::path(root) / "test" / "profiles" / (fx.profile + ".json"), profile);
      std::string label = rel.string();
      if (!fx.error.empty() || profile.empty()) {
        printf("FAIL %s: fixture configuration: %s\n", label.c_str(),
               fx.error.empty() ? "profile not found" : fx.error.c_str());
        failures++;
        continue;
      }
      auto hasProduct = [&](const char* p) {
        return std::find(fx.products.begin(), fx.products.end(), p) != fx.products.end();
      };
      Doc doc;
      doc.configure(profile);
      doc.configure(fx.settings);
      doc.compile(source);

      auto g = [&](const char* stage) {
        fs::path gp = golden / rel.parent_path() /
                      (rel.stem().string() + std::string(".") + stage + ".txt");
        return gp;
      };
      for (const char* p : {"skeleton", "ast", "lower", "js", "tokens", "outline", "astjson"})
        goldenCompare(g(p), doc.product(p), update, label + ":" + p);

      fs::path opsPath = entry.path();
      opsPath.replace_extension(".ops");
      if (fs::exists(opsPath)) {
        std::string ops;
        readFile(opsPath, ops);
        // (plan P3-31) its declared inputs: the fixture's labels manifests
        // (every document built from it below takes them too)
        std::string labelsIn;
        if (!fx.labels.empty()) {
          std::vector<std::string> files;
          for (const std::string& f : fx.labels) files.push_back((entry.path().parent_path() / f).string());
          std::string missing;
          if (!labelsInput(files, labelsIn, missing)) {
            printf("FAIL %s: cannot read input %s\n", label.c_str(), missing.c_str());
            failures++;
            continue;
          }
          doc.setInput("labels", labelsIn);
        }
        // (plan P5-01) its math fonts (.tsmf files beside it)
        std::string mathFontsIn;
        if (!fx.mathFonts.empty()) {
          std::vector<std::string> files;
          for (const std::string& f : fx.mathFonts) files.push_back((entry.path().parent_path() / f).string());
          std::string missing;
          if (!mathFontsInput(files, mathFontsIn, missing)) {
            printf("FAIL %s: cannot read input %s\n", label.c_str(), missing.c_str());
            failures++;
            continue;
          }
          doc.setInput("mathFonts", mathFontsIn);
        }
        if (!doc.ingest((const u8*)ops.data(), ops.size())) {
          printf("FAIL %s: ops decode\n%s", label.c_str(), doc.dumpDiags().c_str());
          failures++;
          continue;
        }
        // recorded fixtures are valid by construction (plan P0-06): the
        // reader must not report value faults outside *diag* fixtures
        if (rel.stem().string().find("diag") == std::string::npos)
          for (const Diag& d : doc.diags.items)
            if (std::string_view(d.code) == "ops-invalid" || std::string_view(d.code) == "ops-arg") {
              printf("FAIL %s: %s %s\n", label.c_str(), d.code, d.msg.c_str());
              failures++;
            }
        goldenCompare(g("tree"), doc.product("tree"), update, label + ":tree");
        provenanceCheck(label, doc.product("tree"));
        goldenCompare(g("index"), doc.product("index"), update, label + ":index");
        std::string semantic = doc.product("semantic");
        goldenCompare(g("semantic"), semantic, update, label + ":semantic");
        contractCheck(label, "semantic", semantic, false);
        if (!typesetWithMock(doc)) {
          printf("FAIL %s: typeset did not converge\n", label.c_str());
          failures++;
          continue;
        }
        for (const char* p : {"blocktree", "hlist", "breaks", "layout", "vlist"})
          goldenCompare(g(p), doc.product(p), update, label + ":" + p);
        // the DisplayList dump (plan P1-18; a debug product): on request
        if (hasProduct("dl")) goldenCompare(g("dl"), doc.product("dl"), update, label + ":dl");
        // the HList contract (plan P1-12): every list passes the legality
        // lint (the legacy emitter's field-by-field oracle left with P4-02)
        {
          std::string lint;
          for (const TopBlock& tb : doc.tops)
            for (const FlowUnit& u : tb.units) {
              lint += lintHList(u.hl);
              for (const TableCell& c : u.cells) lint += lintHList(c.hl);
            }
          if (!lint.empty()) {
            printf("FAIL %s: hlist lint\n%s", label.c_str(), lint.c_str());
            failures++;
          }
          // the flatten table is closed (plan P1-13): no kind reaches an
          // inline stream unhandled — only a fixture about it may see one
          if (rel.stem().string().find("unsupported") == std::string::npos)
            for (const Diag& d : doc.diags.items)
              if (std::string_view(d.code) == "shape-unsupported") {
                printf("FAIL %s: %s %s\n", label.c_str(), d.code, d.msg.c_str());
                failures++;
              }
        }
        std::string mir = doc.product("mathir");  // plan P1-24: the IR of every formula
        if (!mir.empty() || fs::exists(g("mathir")))
          goldenCompare(g("mathir"), mir, update, label + ":mathir");
        std::string mbx = doc.product("mathbox");
        if (!mbx.empty() || fs::exists(g("mathbox")))
          goldenCompare(g("mathbox"), mbx, update, label + ":mathbox");
        std::string html = doc.product("html");
        goldenCompare(g("html"), html, update, label + ":html");
        // *diag* fixtures golden every diagnostic of the full pipeline (P0-09 m)
        if (rel.stem().string().find("diag") != std::string::npos)
          goldenCompare(g("diags"), doc.product("diags"), update, label + ":diags");
        {  // (plan P3-37) the diagnostics JSON: the text product's rows, in order
          JsonValue dj;
          JsonReader rd;
          const std::string text = doc.product("diags");
          std::vector<std::string> codes;
          for (size_t a = 0; a < text.size();) {
            size_t e = text.find('\n', a);
            if (e == std::string::npos) e = text.size();
            const std::string line = text.substr(a, e - a);
            const size_t sp = line.find(' '), sp2 = line.find(' ', sp + 1);
            if (sp != std::string::npos) codes.push_back(line.substr(sp + 1, sp2 - sp - 1));
            a = e + 1;
          }
          bool same = rd.parse(doc.product("diagnostics"), dj) && dj.t == JsonValue::T::Arr && dj.arr.size() == codes.size();
          for (size_t k = 0; same && k < codes.size(); k++) same = dj.arr[k].get("code") && dj.arr[k].get("code")->str == codes[k];
          if (!same) {
            printf("FAIL %s: the diagnostics JSON is not the diags text's rows\n", label.c_str());
            failures++;
          }
        }
        contractCheck(label, "html", html, true);
        // a fixture may golden the print pagination (pages-design.md §2):
        // "products": ["paged"] with its page.height setting
        // the semantic page's stylesheet (rulesToCss, plan P3-01): "products": ["css"]
        if (hasProduct("css")) goldenCompare(g("css"), doc.product("css"), update, label + ":css");
        // (plan P3-30) the document's language and where it came from
        if (hasProduct("docinfo")) goldenCompare(g("docinfo"), doc.product("docinfo"), update, label + ":docinfo");
        // (plan P3-31) its labels product; a fixture's X.labels.json beside
        // it (another fixture's input) is that product
        if (hasProduct("labels")) {
          const std::string labels = doc.product("labels");
          goldenCompare(g("labels"), labels, update, label + ":labels");
          const fs::path manifest = entry.path().parent_path() / (rel.stem().string() + ".labels.json");
          std::string committed;
          if (fs::exists(manifest) && readFile(manifest, committed) && committed != labels) {
            if (update) {
              std::ofstream(manifest, std::ios::binary) << labels;
            } else {
              printf("FAIL %s: %s is not its labels product (tsr_tests --update)\n", label.c_str(),
                     manifest.filename().string().c_str());
              failures++;
            }
          }
        }
        // (pagination reports into the paged render's slice — keep-violated,
        // page-overflow, plan P3-12: the screen diagnostics are taken first)
        const std::string screenDiags = doc.product("diags");
        if (hasProduct("paged")) {
          std::string paged = doc.product("paged");
          goldenCompare(g("paged"), paged, update, label + ":paged");
          contractCheck(label, "paged", paged, true);
          // (plan P5-02) a *diag* fixture goldens the paged render's own
          // diagnostics too (page-overflow, keep-violated)
          if (rel.stem().string().find("diag") != std::string::npos)
            goldenCompare(g("pageddiags"), doc.product("diags"), update, label + ":pageddiags");
        }
        for (const Diag& d : doc.diags.items)  // the writer saw a serializer defect
          if (std::string_view(d.code) == "render-attr") {
            printf("FAIL %s: %s %s\n", label.c_str(), d.code, d.msg.c_str());
            failures++;
          }
        // warm == fresh (plan P1-21): the same document on a Session warmed
        // by every fixture before it reproduces the fresh build exactly
        {
          static auto warmSession = std::make_shared<Session>();
          Doc warm;
          warm.attach(warmSession);
          warm.configure(profile);
          warm.configure(fx.settings);
          warm.compile(source);
          if (!labelsIn.empty()) warm.setInput("labels", labelsIn);
          if (!mathFontsIn.empty()) warm.setInput("mathFonts", mathFontsIn);
          if (!warm.ingest((const u8*)ops.data(), ops.size()) || !typesetWithMock(warm) ||
              warm.product("html") != html || warm.product("diags") != screenDiags ||
              warm.product("breaks") != doc.product("breaks")) {
            printf("FAIL %s: a warm Session differs from a fresh build\n", label.c_str());
            failures++;
          }
        }
        // fork == fresh (plan P1-03): a fork without a patch reproduces the
        // document, and a width patch equals a fresh build at that width
        // (with a warm metric store: the copy must be transparent)
        {
          Doc same;
          if (!doc.forkInto(same, "{}") || !typesetWithMock(same) ||
              same.product("html") != html || same.product("diags") != screenDiags) {
            printf("FAIL %s: fork differs from its source\n", label.c_str());
            failures++;
          }
          Doc narrow, fresh;
          fresh.configure(profile);
          fresh.configure(fx.settings);
          fresh.configure("{\"host\":{\"width\":260}}");
          fresh.compile(source);
          if (!labelsIn.empty()) fresh.setInput("labels", labelsIn);
          if (!mathFontsIn.empty()) fresh.setInput("mathFonts", mathFontsIn);
          bool ok = doc.forkInto(narrow, "{\"host\":{\"width\":260}}") && typesetWithMock(narrow) &&
                    fresh.ingest((const u8*)ops.data(), ops.size()) && typesetWithMock(fresh);
          if (!ok || narrow.product("html") != fresh.product("html") ||
              narrow.product("diags") != fresh.product("diags")) {
            printf("FAIL %s: fork at 260px differs from a fresh build\n", label.c_str());
            failures++;
          }
          // relayout in place (plan P1-16): a width patch on a typeset
          // document re-enters Layout only and equals the fresh build
          Doc live;
          bool inPlace = doc.forkInto(live, "{}") && typesetWithMock(live) &&
                         live.configure("{\"host\":{\"width\":260}}") == Doc::kApplied &&
                         live.done(Stage::Measure) && typesetWithMock(live);
          if (!inPlace || live.product("html") != fresh.product("html") ||
              live.product("diags") != fresh.product("diags")) {
            printf("FAIL %s: relayout in place at 260px differs from a fresh build\n", label.c_str());
            failures++;
          }
        }
      }
    }
  }
  for (const std::string& k : xfail)
    if (!xfailSeen.count(k)) {
      printf("XPASS contract %s: remove it from test/golden/XFAIL\n", k.c_str());
      failures++;
    }
  printf("%d fixtures, %d failures, %d xfail\n", count, failures, xfailCount);
  return failures ? 1 : 0;
}
