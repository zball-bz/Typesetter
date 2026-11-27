#include "ir.h"

#include <algorithm>
#include <cassert>
#include <cstdio>
#include <functional>

#include "../../gen/math_rows.h"
#include "dict.h"
#include "env.h"

namespace tsr {

namespace {

// ---- tokenizer -------------------------------------------------------------
struct Tok {
  // Hole / TextHole / ErrorHole (plan P2-15): a formula's hole units
  enum K : u8 { End, Num, Word, Op, Chr, Sup, Sub, Slash, Open, Close, Prime, Quote, Param, Hole, TextHole,
                ErrorHole, Amp, Break } k = End;
  std::string text;                // Num/Word/Quote/Param
  const SymbolInfo* op = nullptr;  // Op (dictionary hit)
  u32 cp = 0;                      // Chr (direct char) / Open / Close
  u8 cls = kOrd;                   // Chr fallback class
  u32 pos = 0, end = 0;            // the token's bytes
  bool adjOpen = false;            // Word: '(' follows with no space (a call)
};

inline bool isLetter(char c) { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z'); }
inline bool isDigit(char c) { return c >= '0' && c <= '9'; }

struct Lexer {
  std::string_view s;
  u32 i = 0;
  bool templ = false;  // a stdlib template: #name is a parameter
  const MathScope* scope = nullptr;  // the document's declarations (plan P2-15)

  // a dotted name is one word when it names something: a declared row, or
  // a built-in reached as std.name (plan P2-15; `.` is otherwise a
  // decimal point or punctuation, D-L13)
  bool known(std::string_view name) const {
    if (name.rfind("std.", 0) == 0) {
      const std::string_view base = name.substr(4);
      return base.find('.') == std::string_view::npos && (mathRow(base) || MathDict::byName(base));
    }
    return scope && scope->env && scope->env->find(name, scope->epoch);
  }
  // the end of the delimited unit opening at i (its closer's position, or
  // the end of the source)
  u32 unitEnd(char open, char close) const {
    int depth = 0;
    for (u32 j = i; j < s.size(); j++) {
      if (s[j] == open) depth++;
      else if (s[j] == close && --depth == 0) return j;
    }
    return (u32)s.size();
  }

  Tok next() {
    Tok t = scan();
    t.end = i;
    return t;
  }
  Tok scan() {
    while (i < s.size() && (s[i] == ' ' || s[i] == '\t' || s[i] == '\n' || s[i] == '\r')) i++;
    Tok t;
    t.pos = i;
    if (i >= s.size()) return t;
    char c = s[i];
    if (isDigit(c)) {
      u32 j = i;
      while (j < s.size() && isDigit(s[j])) j++;
      if (j + 1 < s.size() && s[j] == '.' && isDigit(s[j + 1])) {
        j++;
        while (j < s.size() && isDigit(s[j])) j++;
      }
      t.k = Tok::Num;
      t.text = std::string(s.substr(i, j - i));
      i = j;
      return t;
    }
    if (c == '\x01' || c == '\x03' || c == '\x05') {  // a hole unit (plan P2-15)
      const char close = c == '\x01' ? '\x02' : c == '\x03' ? '\x04' : '\x06';
      const u32 e = unitEnd(c, close);
      t.k = c == '\x01' ? Tok::Hole : c == '\x03' ? Tok::TextHole : Tok::ErrorHole;
      t.text = std::string(s.substr(i + 1, e - (i + 1)));
      i = e < s.size() ? e + 1 : e;
      return t;
    }
    if (c == '\\') {  // (plan P3-29, D-S11) a `\` ending its line: a row break
      u32 j = i + 1;
      while (j < s.size() && (s[j] == ' ' || s[j] == '\t' || s[j] == '\r')) j++;
      if (j < s.size() && s[j] == '\n') {  // (one ending the formula is a backslash)
        i = j;
        t.k = Tok::Break;
        return t;
      }
    }
    if (c == '\\' && i + 1 < s.size() && (s[i + 1] == '$' || s[i + 1] == '#')) {  // \$ and \#: themselves
      t.k = Tok::Chr;
      t.cp = (u8)s[i + 1];
      t.cls = kOrd;
      i += 2;
      return t;
    }
    if (isLetter(c)) {
      u32 j = i;
      while (j < s.size() && isLetter(s[j])) j++;
      // a dotted name (std.frac, a declared arrow.long): the longest that names something
      for (u32 k = j, best = j; k < s.size() && s[k] == '.' && k + 1 < s.size() && isLetter(s[k + 1]);) {
        k++;
        while (k < s.size() && isLetter(s[k])) k++;
        if (known(s.substr(i, k - i))) best = k;
        j = best;
      }
      t.k = Tok::Word;
      t.text = std::string(s.substr(i, j - i));
      t.adjOpen = j < s.size() && s[j] == '(';
      i = j;
      // (plan P3-24) a name of an opening or closing delimiter (langle,
      // rceil) opens or closes a group as its character does — unless the
      // document's declarations or a row of that name say otherwise
      // (a stdlib template parses while the rows are being built: no row is a delimiter's name)
      if (!(scope && scope->env && scope->env->find(t.text, scope->epoch)) && (templ || !mathRow(t.text)))
        if (const SymbolInfo* e = MathDict::byName(t.text); e && (e->cls == kOpen || e->cls == kClose)) {
          t.k = e->cls == kOpen ? Tok::Open : Tok::Close;
          t.cp = e->cp;
        }
      return t;
    }
    if (templ && c == '#' && i + 1 < s.size() && isLetter(s[i + 1])) {
      u32 j = i + 1;
      while (j < s.size() && isLetter(s[j])) j++;
      t.k = Tok::Param;
      t.text = std::string(s.substr(i + 1, j - i - 1));
      i = j;
      return t;
    }
    if (c == '"') {  // "quoted text": an upright text-font run (Ord)
      u32 j = i + 1;
      while (j < s.size() && s[j] != '"') j++;
      t.k = Tok::Quote;
      t.text = std::string(s.substr(i + 1, j - (i + 1)));
      i = j < s.size() ? j + 1 : j;
      return t;
    }
    switch (c) {
      case '^': i++; t.k = Tok::Sup; return t;
      case '&': i++; t.k = Tok::Amp; return t;  // (plan P3-29) an alignment point, never a symbol
      case '/': i++; t.k = Tok::Slash; return t;
      case '\'': i++; t.k = Tok::Prime; return t;
      case '(': case '[': case '{':
        i++;
        t.k = Tok::Open;
        t.cp = (u8)c;
        return t;
      case ')': case ']': case '}':
        i++;
        t.k = Tok::Close;
        t.cp = (u8)c;
        return t;
      default:
        break;
    }
    if (c == '_') {
      i++;
      t.k = Tok::Sub;
      return t;
    }
    // (a `!` is a character: before a relation the parser negates it, plan
    // P3-24 — != is ≠, !in is ∉ — else it is a factorial)
    if (MathDict::isOpChar(c)) {
      // maximal munch over the operator-key trie (operator characters only)
      u32 len = 0;
      if (const SymbolInfo* e = MathDict::matchOp(s, i, len)) {
        i += len;
        t.k = Tok::Op;
        t.op = e;
        return t;
      }
      i++;
      t.k = Tok::Chr;
      t.cp = (u8)c;
      return t;
    }
    // a direct Unicode character: a declaration that claims it (plan
    // P2-15), else its default dictionary row — the same symbol as its name
    // (plan P3-24: ∑ is sum, ≤ a relation, ⟨ an opening delimiter)
    u32 cp = utf8Next(s, i);
    t.k = Tok::Chr;
    t.cp = cp;
    t.cls = MathDict::classOfCp(cp);
    if (scope && scope->env)
      if (const MathDeclRow* r = scope->env->claimed(cp, scope->epoch)) {
        t.cls = r->cls;
        return t;
      }
    if (const SymbolInfo* e = MathDict::byCp(cp)) {
      if (e->cls == kOpen || e->cls == kClose) {
        t.k = e->cls == kOpen ? Tok::Open : Tok::Close;
      } else {
        t.k = Tok::Op;
        t.op = e;
      }
    }
    return t;
  }
};

// ---- parser ----------------------------------------------------------------
struct Parser {
  static constexpr int kMaxMathDepth = 64;
  static constexpr int kMaxMathNodes = 16384;

  Lexer lex;
  Arena& arena;
  Tok tok;
  std::vector<MathDiag>* diags;
  const std::vector<SlotSpec>* params = nullptr;  // a template's (Param leaves)
  const std::vector<MathRow>* rows = nullptr;     // the registry being built, else the registry
  const MathScope* scope = nullptr;               // the document's declarations (plan P2-15)
  int depth = 0;
  int nodeCount = 0;
  bool limitWarned = false;
  MNode* limitErr = nullptr;

  bool budgetExceeded() const { return nodeCount >= kMaxMathNodes; }
  bool takeNode(u32 lo, u32 hi) {
    if (budgetExceeded() || ++nodeCount >= kMaxMathNodes) {
      noteLimit(lo, hi);
      return false;
    }
    return true;
  }
  void noteLimit(u32 lo, u32 hi) {
    if (!limitWarned) {
      err(lo, hi, "formula exceeds expansion or node limit");
      limitWarned = true;
    }
    while (tok.k != Tok::End) advance();
  }
  MNode* limitLeaf(u32 lo, u32 hi) {
    noteLimit(lo, hi);
    if (!limitErr) {
      limitErr = arena.make<MNode>();
      limitErr->k = MNode::Error;
      limitErr->lo = lo;
      limitErr->hi = hi;
      limitErr->cls = kOrd;
      limitErr->txt = "formula too complex";
      limitErr->textFont = true;
    }
    return limitErr;
  }

  // a declared row of a name in force (std.-qualified names skip them)
  const MathDeclRow* declared(std::string_view name) const {
    if (!scope || !scope->env || name.rfind("std.", 0) == 0) return nullptr;
    return scope->env->find(name, scope->epoch);
  }
  // a built-in's spelling: std.name is name
  static std::string_view builtin(std::string_view name) {
    return name.rfind("std.", 0) == 0 ? name.substr(4) : name;
  }
  const MathRow* rowOf(std::string_view name) const {
    if (const MathDeclRow* d = declared(name)) return d->k == MathDeclRow::Fn ? &d->row : nullptr;
    name = builtin(name);
    if (!rows) return mathRow(name);
    for (const MathRow& r : *rows)
      if (r.name == name) return &r;
    return nullptr;
  }
  // a symbol name: a declared symbol, else the dictionary's
  bool symbolOf(std::string_view name, u32& cp, u8& cls, u8* flags = nullptr) const {
    if (flags) *flags = 0;
    if (const MathDeclRow* d = declared(name)) {
      if (d->k != MathDeclRow::Symbol) return false;
      cp = d->cp;
      cls = d->cls;
      return true;
    }
    if (const SymbolInfo* e = MathDict::byName(builtin(name))) {
      cp = e->cp;
      cls = e->cls;
      if (flags) *flags = e->flags;
      return true;
    }
    return false;
  }

  // a hole's math value (plan P2-15): the source between its delimiters,
  // parsed on its own — its brackets and names cannot reach the formula
  MNode* isolated(u32 a, u32 b) {
    Parser sub{Lexer{lex.s.substr(0, b), a, false, lex.scope}, arena, {}, diags, nullptr, rows, scope};
    sub.depth = depth;
    sub.nodeCount = nodeCount;
    sub.limitWarned = limitWarned;
    sub.limitErr = limitErr;
    sub.advance();
    MNode* run = sub.parseRun();
    while (sub.tok.k != Tok::End && !sub.budgetExceeded() && run != sub.limitErr) {
      const u32 at = sub.tok.pos;
      sub.err(at, at + 1, "unexpected closing bracket");
      MNode* errLeaf = sub.error(at, at + 1);
      if (errLeaf == sub.limitErr) {
        run = sub.limitErr;
        break;
      }
      run->kids.push_back(errLeaf);
      sub.advance();
      MNode* more = sub.parseRun();
      if (more == sub.limitErr || sub.budgetExceeded()) {
        run = sub.limitErr;
        break;
      }
      for (MNode* k : more->kids) run->kids.push_back(k);
    }
    nodeCount = sub.nodeCount;
    if (!limitErr) limitErr = sub.limitErr;
    if (sub.limitWarned) {
      limitWarned = true;
      while (tok.k != Tok::End) advance();
    }
    if (run == limitErr || budgetExceeded()) return limitLeaf(a, b);
    run->lo = a;
    run->hi = b;
    return run;
  }

  void advance() { tok = lex.next(); }
  void err(u32 lo, u32 hi, std::string msg, Sev sev = Sev::Error, const char* code = "math-parse") {
    if (diags && !limitWarned) diags->push_back({sev, code, lo, hi, std::move(msg)});
  }
  MNode* mk(MNode::K k, u32 lo = 0, u32 hi = 0) {
    if (!takeNode(lo, hi)) return limitLeaf(lo, hi);
    MNode* n = arena.make<MNode>();
    n->k = k;
    n->lo = lo;
    n->hi = hi;
    return n;
  }
  MNode* atom(u32 cp, u8 cls, u8 flags, u32 lo, u32 hi) {
    MNode* n = mk(MNode::Sym, lo, hi);
    if (n == limitErr) return n;
    n->cp = cp;
    n->cls = cls;
    n->flags = flags;
    return n;
  }
  // an Error leaf: the source slice [lo, hi), set as text
  MNode* error(u32 lo, u32 hi) {
    MNode* n = mk(MNode::Error, lo, hi);
    if (n == limitErr) return n;
    std::string_view v = lex.s.substr(lo, hi > lo ? hi - lo : 0);
    while (!v.empty() && (v.back() == ' ' || v.back() == '\t' || v.back() == '\n')) v.remove_suffix(1);
    n->txt = std::string(v);
    n->textFont = true;
    return n;
  }
  // a relation ahead: an operator or a typed or claimed character of class
  // Rel (plan P3-24: predicates read the symbol, not the token kind), or a
  // `!` negating one
  bool atRel() const {
    if (tok.k == Tok::Op) return tok.op->cls == kRel;
    if (tok.k != Tok::Chr) return false;
    if (tok.cls == kRel) return true;
    u32 cp = 0, end = 0;
    u8 cls = kOrd;
    return tok.cp == '!' && negatable(cp, cls, end) && cls == kRel;
  }
  // (plan P3-24; the `!` rule) the symbol a `!` touches — an operator, a
  // typed or named symbol: its code point and class; false when the next
  // token is none of these or stands apart
  bool negatable(u32& cp, u8& cls, u32& end) const {
    Lexer la = lex;
    const Tok nt = la.next();
    if (nt.pos != tok.end) return false;
    end = nt.end;
    switch (nt.k) {
      case Tok::Op:
        cp = nt.op->cp;
        cls = nt.op->cls;
        return cp != 0;
      case Tok::Chr:
        cp = nt.cp;
        cls = nt.cls;
        return true;
      case Tok::Word: return symbolOf(nt.text, cp, cls);
      case Tok::End: case Tok::Num: case Tok::Sup: case Tok::Sub: case Tok::Slash: case Tok::Open:
      case Tok::Close: case Tok::Prime: case Tok::Quote: case Tok::Param: case Tok::Hole: case Tok::TextHole:
      case Tok::ErrorHole: case Tok::Amp: case Tok::Break:
        return false;
    }
  }
  // whether the `!` at hand negates: a symbol with a negation (the UCD's,
  // | → ∤, ‖ → ∦), or a relation without one (an error)
  bool negates() const {
    u32 cp = 0, end = 0;
    u8 cls = kOrd;
    return tok.k == Tok::Chr && tok.cp == '!' && negatable(cp, cls, end) && (MathDict::negate(cp) || cls == kRel);
  }
  // a `!` that negates: the negated symbol (!= is ≠, !in ∉), an error leaf
  // when the relation has no negation
  MNode* negation() {
    u32 cp = 0, end = 0;
    u8 cls = kOrd;
    if (!negates() || !negatable(cp, cls, end)) return nullptr;
    const u32 lo = tok.pos;
    const u32 neg = MathDict::negate(cp);
    advance();  // the '!'
    advance();  // the symbol
    if (!neg) {
      err(lo, end, "'" + std::string(lex.s.substr(lo + 1, end - lo - 1)) + "' has no negation");
      return error(lo, end);
    }
    return atom(neg, MathDict::classOfCp(neg), 0, lo, end);
  }
  bool atComma() const { return tok.k == Tok::Op && tok.op->cls == kPunct && tok.op->cp == ','; }
  bool runEnds() const { return tok.k == Tok::End || tok.k == Tok::Close; }
  // error resynchronisation: skip to `,` `)` `;` a relation or the end
  u32 resync() {
    while (tok.k != Tok::End && tok.k != Tok::Close && !atComma() && !atRel() &&
           !(tok.k == Tok::Op && tok.op->cp == ';'))
      advance();
    return tok.k == Tok::End ? (u32)lex.s.size() : tok.pos;
  }

  // one full expression run; stops at End / Close (caller consumes).
  // Factors nest at most kMaxMathDepth deep: deeper source is one error leaf
  MNode* parseRun() {
    if (budgetExceeded()) return limitLeaf(tok.pos, tok.pos);
    MNode* run = mk(MNode::Run, tok.pos);
    if (run == limitErr) return run;
    while (!runEnds() && !budgetExceeded()) parseMolecule(run->kids);
    run->hi = tok.pos;
    scopes(run);
    return run;
  }
  // (plan P3-25) each large operator's scope: up to the next relation of the
  // run (a typed one too), or its end — an annotation, not a node
  static void scopes(MNode* run) {
    for (size_t i = 0; i < run->kids.size(); i++) {
      MNode* k = run->kids[i];
      MNode* op = k->k == MNode::Attach ? k->a : k;
      if (!op || op->k != MNode::Sym || !(op->flags & kFlagLarge)) continue;
      op->scopeEnd = run->hi;
      for (size_t j = i + 1; j < run->kids.size(); j++)
        if (run->kids[j]->cls == kRel) {
          op->scopeEnd = run->kids[j]->lo;
          break;
        }
    }
  }

  // factor + postfix scripts/primes + fraction chaining; visible unscripted
  // groups splice their atoms into the run (TeX: '(' is an Open atom)
  void parseMolecule(std::vector<MNode*>& items) {
    if (budgetExceeded()) {
      items.push_back(limitLeaf(tok.pos, tok.pos));
      return;
    }
    MNode* f = parseFactor(&items);
    if (!f) return;
    if (f == limitErr) {
      items.push_back(f);
      return;
    }
    f = attachPostfix(f);
    int chain = 0;
    while (tok.k == Tok::Slash && !budgetExceeded() && f != limitErr) {
      if (++chain > kMaxMathDepth) {
        f = limitLeaf(f->lo, tok.end);
        break;
      }
      const u32 slash = tok.pos;
      advance();
      MNode* rhs = parseFactor(nullptr);
      if (!rhs) {
        err(slash, slash + 1, "missing denominator");
        rhs = error(slash, slash + 1);
      }
      if (rhs != limitErr) rhs = attachPostfix(rhs);
      if (budgetExceeded() || rhs == limitErr) {
        f = limitLeaf(f->lo, tok.pos);
        break;
      }
      MNode* fr = mk(MNode::Frac, f->lo, rhs->hi);
      if (fr == limitErr) {
        f = fr;
        break;
      }
      fr->a = shed(f);
      fr->b = shed(rhs);
      fr->cls = kOrd;
      f = fr;
    }
    items.push_back(f);
  }

  // a group consumed as a script, fraction or argument operand sheds its
  // parentheses — only those (D-M01, plan P3-24): {…} and […] stay visible
  MNode* shed(MNode* f) { return f->k == MNode::Group && f->openCp == '(' && f->closeCp == ')' ? f->a : f; }

  MNode* attachPostfix(MNode* f) {
    if (!f || f == limitErr) return f;
    int chain = 0;
    for (;;) {
      if (budgetExceeded() || f == limitErr) break;
      if (tok.k == Tok::Sup || tok.k == Tok::Sub) {
        if (++chain > kMaxMathDepth) return limitLeaf(f->lo, tok.end);
        const bool isSup = tok.k == Tok::Sup;
        const u32 at = tok.pos;
        advance();
        MNode* arg = parseFactor(nullptr);
        if (!arg) {
          err(at, at + 1, "missing script argument");
          arg = error(at, at + 1);
        }
        arg = shed(arg);
        if (budgetExceeded() || arg == limitErr) return limitLeaf(f->lo, tok.pos);
        if (f->k != MNode::Attach) {
          MNode* sc = mk(MNode::Attach, f->lo);
          if (sc == limitErr) return sc;
          sc->a = f;
          sc->cls = f->cls;
          f = sc;
        }
        MNode*& slot = isSup ? f->sup : f->sub;
        if (isSup && slot && f->primeSup) {
          // primes and an explicit superscript merge: f'^2 = f^{′2}
          slot->kids.push_back(arg);
          f->primeSup = false;
        } else if (slot) {
          // a second script of the same kind: an error leaf after the base
          err(at, arg->hi > at ? arg->hi : at + 1, "double script");
          MNode* errLeaf = error(at, tok.k == Tok::End ? (u32)lex.s.size() : tok.pos);
          MNode* r = mk(MNode::Run, f->lo);
          if (r == limitErr || errLeaf == limitErr) return limitLeaf(f->lo, tok.pos);
          r->kids.push_back(f);
          r->kids.push_back(errLeaf);
          r->cls = f->cls;
          f = r;
          continue;
        } else {
          slot = arg;
          if (isSup) f->primeSup = false;
        }
        f->hi = tok.pos;
        continue;
      }
      if (tok.k == Tok::Chr && tok.cp == '!' && !negates()) {
        if (++chain > kMaxMathDepth) return limitLeaf(f->lo, tok.end);
        // postfix factorial: fold into the base so fractions/scripts see n!
        // as one atom (a `!` touching a relation negates it instead: !=)
        MNode* bang = atom('!', kOrd, 0, tok.pos, tok.end);
        advance();
        if (budgetExceeded() || bang == limitErr) return limitLeaf(f->lo, tok.pos);
        MNode* r = mk(MNode::Run, f->lo, bang->hi);
        if (r == limitErr) return r;
        r->kids.push_back(f);
        r->kids.push_back(bang);
        r->cls = kOrd;
        f = r;
        continue;
      }
      if (tok.k == Tok::Prime) {
        if (++chain > kMaxMathDepth) return limitLeaf(f->lo, tok.end);
        MNode* prime = atom(0x2032, kOrd, 0, tok.pos, tok.end);
        advance();
        if (budgetExceeded() || prime == limitErr) return limitLeaf(f->lo, tok.pos);
        if (f->k != MNode::Attach) {
          MNode* sc = mk(MNode::Attach, f->lo);
          if (sc == limitErr) return sc;
          sc->a = f;
          sc->cls = f->cls;
          f = sc;
        }
        if (!f->sup) {
          MNode* sr = mk(MNode::Run, prime->lo);
          if (sr == limitErr) return sr;
          f->sup = sr;
          f->primeSup = true;
        } else if (f->sup->k != MNode::Run) {
          MNode* r = mk(MNode::Run, f->sup->lo);
          if (r == limitErr) return r;
          r->kids.push_back(f->sup);
          f->sup = r;
        }
        f->sup->kids.push_back(prime);
        f->hi = prime->hi;
        continue;
      }
      break;
    }
    return f;
  }

  // items == nullptr: single-token context (script/fraction argument; no
  // splicing target — single-token semantics: x^ab = x^a · b)
  MNode* parseFactor(std::vector<MNode*>* items) {
    const u32 lo = tok.pos, hi = tok.end;
    // every recursion (groups, scripts, calls) passes here: the bound
    struct Depth {
      int& d;
      explicit Depth(int& x) : d(++x) {}
      ~Depth() { --d; }
    } guard(depth);
    if (depth > kMaxMathDepth && tok.k != Tok::End && tok.k != Tok::Close) {
      err(lo, (u32)lex.s.size(), "formula nested too deeply");
      limitWarned = true;
      nodeCount = kMaxMathNodes;
      while (tok.k != Tok::End) advance();
      return limitLeaf(lo, (u32)lex.s.size());
    }
    switch (tok.k) {
      case Tok::Num: {
        std::string numTxt = tok.text;
        advance();
        MNode* n = mk(MNode::Num, lo, hi);
        if (n == limitErr) return n;
        n->txt = std::move(numTxt);
        n->cls = kOrd;
        return n;
      }
      case Tok::Word:
        return parseWord(items);
      case Tok::Param: {
        std::string pTxt = tok.text;
        advance();
        MNode* n = mk(MNode::Param, lo, hi);
        if (n == limitErr) return n;
        n->txt = std::move(pTxt);
        return n;
      }
      case Tok::Quote:
      case Tok::TextHole: {  // a string hole is quoted text (plan P2-15)
        std::string qTxt = tok.text;
        advance();
        MNode* n = mk(MNode::Text, lo, hi);
        if (n == limitErr) return n;
        n->txt = std::move(qTxt);
        n->cls = kOrd;
        n->textFont = true;
        return n;
      }
      case Tok::ErrorHole: {  // a failed hole: its message, set as text
        std::string eTxt = tok.text;
        advance();
        MNode* n = mk(MNode::Error, lo, hi);
        if (n == limitErr) return n;
        n->txt = "\xE2\x9A\xA0 " + eTxt;
        n->textFont = true;
        return n;
      }
      case Tok::Hole: {
        // a math hole: one unit as an operand or a script's base; in a run
        // otherwise its atoms join the run (TeX macro semantics)
        advance();
        MNode* run = isolated(lo + 1, hi > lo + 1 ? hi - 1 : lo + 1);
        if (run == limitErr || budgetExceeded()) return limitLeaf(lo, hi);
        if (items && tok.k != Tok::Sup && tok.k != Tok::Sub && tok.k != Tok::Prime && tok.k != Tok::Slash &&
            !run->kids.empty()) {
          for (size_t i = 0; i + 1 < run->kids.size(); i++) items->push_back(run->kids[i]);
          return run->kids.back();
        }
        return run;
      }
      case Tok::Op: {
        const SymbolInfo* e = tok.op;
        advance();
        return atom(e->cp, e->cls, e->flags, lo, hi);  // (a large one too: an Op atom, plan P3-25)
      }
      case Tok::Chr: {
        if (MNode* neg = negation()) return neg;
        MNode* n = atom(tok.cp, tok.cls, 0, lo, hi);
        advance();
        return n;
      }
      case Tok::Open: {
        const u32 open = tok.cp;
        advance();
        MNode* inner = parseRun();
        if (inner == limitErr || budgetExceeded()) return limitLeaf(lo, tok.pos);
        u32 close = 0;
        if (tok.k == Tok::Close) {
          close = tok.cp;  // mixed delimiters are fine: [0, 1) intervals
          advance();
        } else {
          err(lo, lo + 1, "unclosed bracket");
        }
        midOf(inner);
        MNode* g = mk(MNode::Group, lo, tok.pos);
        if (g == limitErr) return g;
        g->a = inner;
        g->openCp = open;
        g->closeCp = close;
        g->cls = kOrd;
        return g;
      }
      case Tok::Prime:  // a stray prime with no base
        advance();
        return atom(0x2032, kOrd, 0, lo, hi);
      case Tok::Amp:  // (plan P3-29) an alignment point: rows split at it; elsewhere it sets nothing
        advance();
        return mk(MNode::Align, lo, hi);
      case Tok::Break:  // (plan P3-29) a display's row break; elsewhere it sets nothing
        advance();
        return mk(MNode::Break, lo, hi);
      case Tok::Slash:
        // a dangling / is an ordinary slash, as in TeX (formulas split across
        // sources routinely end mid-expression)
        advance();
        return atom('/', kOrd, 0, lo, hi);
      case Tok::Sup:
      case Tok::Sub: {
        // an operator without an operand: its stretch is an error leaf
        advance();
        const u32 end = resync();
        err(lo, end, "operator without operand");
        return error(lo, end);
      }
      case Tok::End: case Tok::Close: 
        return nullptr;
    }
  }

  // (plan P3-24) a fence alone in its group — one | or ‖ among its atoms —
  // is its middle: stretched with the group and spaced as a relation
  // ({x | x > 0}, P(A | B)); two of them (|x|, ‖v‖) stay as they are
  static void midOf(MNode* run) {
    MNode* lone = nullptr;
    int fences = 0;
    for (MNode* k : run->kids)
      if (k->k == MNode::Sym && (k->flags & kFlagFence)) {
        k->mid = false;
        fences++;
        lone = k;
      }
    if (fences == 1) {
      lone->mid = true;
      lone->cls = kRel;
    }
  }

  MNode* parseWord(std::vector<MNode*>* items) {
    const std::string w = tok.text;
    const u32 wpos = tok.pos, wend = tok.end;
    const bool call = tok.adjOpen;
    advance();
    // a declared symbol or operator (plan P2-15): its row, as of the epoch
    if (const MathDeclRow* d = declared(w)) {
      if (d->k == MathDeclRow::Symbol) return atom(d->cp, d->cls, 0, wpos, wend);
      if (d->k == MathDeclRow::Op) {
        MNode* n = mk(MNode::Text, wpos, wend);
        if (n == limitErr) return n;
        n->txt = w;
        n->cls = kOp;
        n->flags = d->flags;
        n->textFont = true;
        return n;
      }
    }
    const MathRow* row = rowOf(w);
    // a call binds only on an adjacent `name(` (design T8 S3)
    if (row && call) return parseCall(*row, wpos);
    if (row && row->bareCp) return atom(row->bareCp, row->bareCls, 0, wpos, wend);  // dot → ⋅
    // (plan P3-24) a row without parameters is a constant: thin, quad
    if (row && row->params.empty() && row->prim == Prim::None && row->body) {
      MNode* c = mk(MNode::Call, wpos, wend);
      if (c == limitErr) return c;
      c->txt = row->name;
      return bind(expand(*row, c));
    }
    if (const SymbolInfo* e = MathDict::byName(builtin(w))) {
      // (plan P3-25; design T8 D-M04) a relation or operator name as a
      // script (x_in) is that symbol — likely meant as letters: it says so
      if (!items && w.size() > 1 && (e->cls == kRel || e->cls == kBin) && !lex.templ)
        err(wpos, wend, "'" + w + "' as a script is a symbol, not letters (quote it for the letters)", Sev::Info,
            "math-implicit-name");
      if (e->flags & kFlagTextOp) {
        MNode* n = mk(MNode::Text, wpos, wend);
        if (n == limitErr) return n;
        n->txt = w;
        n->cls = kOp;
        n->flags = e->flags;
        n->textFont = true;
        return n;
      }
      return atom(e->cp, e->cls, e->flags, wpos, wend);
    }
    // (plan P3-25; design T8 the single-token operand rule) an unknown word
    // as an operand — a script, a fraction's numerator or denominator — is
    // its letters, never the dictionary's say: x^ab = x^{ab}, a/bc = a/(bc),
    // ab/c is italic ab over c
    if (w.size() > 1 && (!items || tok.k == Tok::Slash)) {
      MNode* run = mk(MNode::Run, wpos, wend);
      if (run == limitErr) return run;
      for (u32 i = 0; i < w.size(); i++) {
        MNode* ch = atom((u8)w[i], kOrd, 0, wpos + i, wpos + i + 1);
        if (ch == limitErr) return ch;
        run->kids.push_back(ch);
      }
      return run;
    }
    // an unknown multi-letter word (or a function name without its '(') is
    // a NAME (Typst rule): one upright text-font box with TeX's
    // \operatorname spacing (Op: thin space before an Ord, none before an
    // opening paren) — Id(A,B), Equiv, eqv, abs. Scripts bind to the whole
    // name. Single letters stay variables in the math font. (Plan P3-24,
    // D-M04: it says so, as info — a converter's slip, a function nobody
    // declared, without interrupting the writing.)
    if (w.size() > 1) {
      if (!row && !lex.templ)
        err(wpos, wend, "'" + w + "' is no known name: set upright as an operator name (declare it with $.math.op, or quote it)",
            Sev::Info, "math-implicit-name");
      MNode* n = mk(MNode::Text, wpos, wend);
      if (n == limitErr) return n;
      n->txt = w;
      n->cls = kOp;
      n->textFont = true;
      return n;
    }
    return atom((u8)w[0], kOrd, 0, wpos, wend);
  }

  bool atSemicolon() const { return tok.k == Tok::Op && tok.op->cp == ';'; }
  // (plan P3-29; design T8 Rows slots) rows to the closing `)`: `;` ends a
  // row, `&` a cell — `,` too when the slot takes cells (mat). A template's
  // #r standing alone is the rows it will be given.
  MNode* parseRows(bool cells) {
    if (budgetExceeded()) return limitLeaf(tok.pos, tok.pos);
    if (tok.k == Tok::Param) {
      Lexer la = lex;
      const Tok nt = la.next();
      if (nt.k == Tok::Close || nt.k == Tok::End) {
        std::string pTxt = tok.text;
        const u32 plo = tok.pos, phi = tok.end;
        advance();
        MNode* p = mk(MNode::Param, plo, phi);
        if (p == limitErr) return p;
        p->txt = std::move(pTxt);
        return p;
      }
    }
    MNode* rows = mk(MNode::Rows, tok.pos);
    MNode* row = mk(MNode::Run, tok.pos);
    MNode* cell = mk(MNode::Run, tok.pos);
    if (rows == limitErr || row == limitErr || cell == limitErr)
      return limitLeaf(tok.pos, tok.pos);
    auto endCell = [&] {
      if (cell == limitErr || row == limitErr) return;
      cell->hi = tok.pos;
      scopes(cell);
      row->kids.push_back(cell);
      cell = mk(MNode::Run, tok.pos);
    };
    auto endRow = [&] {
      endCell();
      if (row == limitErr || rows == limitErr) return;
      row->hi = tok.pos;
      rows->kids.push_back(row);
      row = mk(MNode::Run, tok.pos);
    };
    while (!runEnds() && !budgetExceeded()) {
      if (atSemicolon()) {
        endRow();
        if (row == limitErr || cell == limitErr || budgetExceeded()) break;
        advance();
        cell->lo = row->lo = tok.pos;
      } else if (tok.k == Tok::Amp || (cells && atComma())) {
        endCell();
        if (cell == limitErr || budgetExceeded()) break;
        advance();
        cell->lo = tok.pos;
      } else {
        parseMolecule(cell->kids);
      }
    }
    if (!budgetExceeded() && cell != limitErr && row != limitErr && rows != limitErr &&
        (!cell->kids.empty() || !row->kids.empty() || rows->kids.empty()))
      endRow();
    if (rows == limitErr || budgetExceeded()) return limitLeaf(rows->lo, tok.pos);
    rows->hi = tok.pos;
    return rows;
  }

  // one argument of a slot kind
  MNode* parseArg(SlotKind kind, bool cells = false) {
    if (kind == SlotKind::Rows) return parseRows(cells);
    if (budgetExceeded()) return limitLeaf(tok.pos, tok.pos);
    if (kind == SlotKind::Sym) {  // exactly one symbol token
      const u32 lo = tok.pos, hi = tok.end;
      MNode* n = nullptr;
      if (tok.k == Tok::Param) {  // a template's #d: the symbol it will be given (plan P3-29)
        std::string pTxt = tok.text;
        advance();
        n = mk(MNode::Param, lo, hi);
        if (n != limitErr) n->txt = std::move(pTxt);
        return n;
      }
      if (tok.k == Tok::Open || tok.k == Tok::Close || tok.k == Tok::Chr) {
        if (tok.cp != 0) {
          const SymbolInfo* e = MathDict::byCp(tok.cp);
          const u8 cls = (tok.k == Tok::Chr && tok.cls) ? tok.cls
                         : e                             ? e->cls
                         : tok.k == Tok::Open            ? kOpen
                         : tok.k == Tok::Close           ? kClose
                                                         : kOrd;
          n = atom(tok.cp, cls, e ? e->flags : 0, lo, hi);
        }
      } else if (tok.k == Tok::Op) {
        if (tok.op && tok.op->cp != 0) n = atom(tok.op->cp, tok.op->cls, tok.op->flags, lo, hi);
      } else if (tok.k == Tok::Word) {
        u32 cp;
        u8 cls, flags = 0;
        if (symbolOf(tok.text, cp, cls, &flags) && cp != 0) n = atom(cp, cls, flags, lo, hi);
      }
      if (n && n != limitErr) advance();
      return n;
    }
    if (kind == SlotKind::Ident || kind == SlotKind::Align || kind == SlotKind::Keyword) {
      if (tok.k == Tok::Word) {
        std::string wTxt = tok.text;
        const u32 lo = tok.pos, hi = tok.end;
        advance();
        MNode* n = mk(MNode::Text, lo, hi);
        if (n == limitErr) return n;
        n->txt = std::move(wTxt);
        return n;
      }
      if (tok.k == Tok::Param) {
        std::string pTxt = tok.text;
        const u32 lo = tok.pos, hi = tok.end;
        advance();
        MNode* n = mk(MNode::Param, lo, hi);
        if (n == limitErr) return n;
        n->txt = std::move(pTxt);
        return n;
      }
    }
    if (kind == SlotKind::Num) {
      if (tok.k == Tok::Param) {
        std::string pTxt = tok.text;
        const u32 lo = tok.pos, hi = tok.end;
        advance();
        MNode* n = mk(MNode::Param, lo, hi);
        if (n == limitErr) return n;
        n->txt = std::move(pTxt);
        return n;
      }
      if ((tok.k == Tok::Op && tok.op->cp == 0x2212) || (tok.k == Tok::Chr && tok.cp == '-')) {
        Lexer la = lex;
        const Tok nt = la.next();
        if (nt.k == Tok::Num) {
          MNode* arg = mk(MNode::Run, tok.pos);
          const u32 lo = tok.pos;
          advance();
          std::string numTxt = "-" + tok.text;
          const u32 hi = tok.end;
          advance();
          MNode* n = mk(MNode::Num, lo, hi);
          if (arg == limitErr || n == limitErr) return limitLeaf(lo, tok.pos);
          n->txt = std::move(numTxt);
          n->cls = kOrd;
          arg->kids.push_back(n);
          arg->hi = tok.pos;
          return arg;
        }
      }
    }
    MNode* arg = mk(MNode::Run, tok.pos);
    if (arg == limitErr) return arg;
    while (!runEnds() && !atComma() && !budgetExceeded()) parseMolecule(arg->kids);
    arg->hi = tok.pos;
    return arg;
  }

  // (plan P3-29; design T8) a named argument ahead — `name:` naming one of
  // the row's slots (any other `x:` keeps ':' as a relation): its slot
  int namedSlot(const MathRow& row) const {
    if (tok.k != Tok::Word) return -1;
    Lexer la = lex;
    const Tok nt = la.next();
    if (nt.pos >= lex.s.size() || lex.s[nt.pos] != ':' || nt.end != nt.pos + 1) return -1;
    for (size_t i = 0; i < row.params.size(); i++)
      if (row.params[i].name == tok.text) return (int)i;
    return -1;
  }

  // name(args…): arity from the row's slots, filled in order or by name
  // (`t: a`); a missing argument is an empty error leaf, extra ones one
  // error leaf after the call. The call's kids are its slots, in order (an
  // optional one not given: null).
  MNode* parseCall(const MathRow& row, u32 lo) {
    advance();  // '('
    if (budgetExceeded()) return limitLeaf(lo, tok.pos);
    MNode* call = mk(MNode::Call, lo);
    if (call == limitErr) return call;
    call->txt = row.name;
    call->prim = row.prim;
    std::vector<MNode*> args(row.params.size(), nullptr);
    size_t next = 0;  // the next positional slot
    size_t extraLo = 0;
    bool extra = false;
    bool first = true;
    for (; !budgetExceeded();) {
      if (first && tok.k == Tok::Close && tok.cp == ')') {
        if (row.params.empty() || row.params[0].kind != SlotKind::Sym) break;
        Lexer la = lex;
        const Tok nt = la.next();
        if (nt.k != Tok::Close && !(nt.k == Tok::Op && nt.op->cls == kPunct && nt.op->cp == ',')) break;
      }
      first = false;
      int slot = namedSlot(row);
      if (slot >= 0) {
        advance();  // the name
        advance();  // ':'
      } else {
        while (next < args.size() && args[next]) next++;
        if (next == args.size() && !extra) {
          extra = true;
          extraLo = tok.pos;
        }
        slot = next < args.size() ? (int)next : -1;
      }
      const u32 at = tok.pos;
      MNode* arg = slot >= 0 ? parseArg(row.params[slot].kind, row.params[slot].cells) : parseArg(SlotKind::Content);
      if (!arg) {  // a symbol slot without a symbol: skip to the next argument
        const u32 end = resync();
        err(at, end > at ? end : at + 1, "'" + row.name + "' expects a symbol here");
        arg = error(at, end);
      }
      if (arg == limitErr || budgetExceeded()) return limitLeaf(lo, tok.pos);
      if (slot >= 0 && args[slot]) {
        err(at, tok.pos > at ? tok.pos : at + 1, "'" + row.name + "': '" + row.params[slot].name + "' given twice",
            Sev::Warning, "math-arity");
      } else if (slot >= 0) {
        args[slot] = arg;
      }
      if (atComma()) {
        advance();
        continue;
      }
      break;
    }
    if (budgetExceeded()) return limitLeaf(lo, tok.pos);
    const u32 extraHi = tok.pos;
    if (tok.k == Tok::Close && tok.cp == ')') advance();
    else err(lo, tok.pos, "unclosed call '" + row.name + "'");
    call->hi = tok.pos;
    for (size_t i = 0; i < row.params.size(); i++)
      if (!args[i] && !row.params[i].optional) {
        err(lo, call->hi, "'" + row.name + "' is missing its argument '" + row.params[i].name + "'", Sev::Warning,
            "math-arity");
        args[i] = error(call->hi, call->hi);
        if (args[i] == limitErr || budgetExceeded()) return limitLeaf(lo, call->hi);
      }
    while (!args.empty() && !args.back()) args.pop_back();
    call->kids = args;
    MNode* bound = expand(row, call);
    if (!lex.templ) bound = bind(bound);  // (a template's prims bind when it is called)
    if (!extra) return bound;
    err((u32)extraLo, extraHi, "'" + row.name + "' takes " + std::to_string(row.params.size()) + " argument(s)",
        Sev::Warning, "math-arity");
    if (budgetExceeded()) return limitLeaf(lo, call->hi);
    MNode* errNode = error((u32)extraLo, extraHi);
    MNode* r = mk(MNode::Run, lo, call->hi);
    if (r == limitErr || errNode == limitErr) return limitLeaf(lo, call->hi);
    r->kids.push_back(bound);
    r->kids.push_back(errNode);
    r->cls = kOrd;
    return r;
  }

  MNode* cloneSubtree(const MNode* src, int d, u32 errLo, u32 errHi) {
    if (!src) return nullptr;
    if (d > kMaxMathDepth || !takeNode(errLo, errHi)) return limitLeaf(errLo, errHi);
    MNode* n = arena.make<MNode>();
    *n = *src;
    n->a = cloneSubtree(src->a, d + 1, errLo, errHi);
    n->sub = cloneSubtree(src->sub, d + 1, errLo, errHi);
    n->sup = cloneSubtree(src->sup, d + 1, errLo, errHi);
    n->b = cloneSubtree(src->b, d + 1, errLo, errHi);
    n->tl = cloneSubtree(src->tl, d + 1, errLo, errHi);
    n->bl = cloneSubtree(src->bl, d + 1, errLo, errHi);
    n->kids.clear();
    n->kids.reserve(src->kids.size());
    for (const MNode* k : src->kids) {
      n->kids.push_back(cloneSubtree(k, d + 1, errLo, errHi));
      if (budgetExceeded()) break;
    }
    return n;
  }

  // a template row's body with its parameters replaced (a primitive row is
  // the call itself); substituted args are deep-cloned so multi-use params
  // cannot alias across transforms (e.g. variant(bold(#x) + #x))
  MNode* expand(const MathRow& row, MNode* call) {
    if (row.prim != Prim::None || !row.body) return call;
    auto argOf = [&](const std::string& name) -> MNode* {
      for (size_t i = 0; i < row.params.size(); i++)
        if (row.params[i].name == name) return i < call->kids.size() ? call->kids[i] : nullptr;
      return nullptr;
    };
    std::function<MNode*(const MNode*, int)> copy = [&](const MNode* t, int d) -> MNode* {
      if (!t) return nullptr;
      if (d > kMaxMathDepth || budgetExceeded()) return limitLeaf(call->lo, call->hi);
      if (t->k == MNode::Param) return cloneSubtree(argOf(t->txt), d, call->lo, call->hi);
      // an argument slot holding just #x is the argument itself
      if (t->k == MNode::Run && t->kids.size() == 1 && t->kids[0]->k == MNode::Param)
        return cloneSubtree(argOf(t->kids[0]->txt), d, call->lo, call->hi);
      if (!takeNode(call->lo, call->hi)) return limitLeaf(call->lo, call->hi);
      MNode* n = arena.make<MNode>();
      *n = *t;
      n->lo = call->lo;
      n->hi = call->hi;
      n->a = copy(t->a, d + 1);
      n->sub = copy(t->sub, d + 1);
      n->sup = copy(t->sup, d + 1);
      n->b = copy(t->b, d + 1);
      n->tl = copy(t->tl, d + 1);
      n->bl = copy(t->bl, d + 1);
      n->kids.clear();
      for (const MNode* k : t->kids) {
        MNode* c = copy(k, d + 1);
        if (c || t->k == MNode::Call) n->kids.push_back(c);  // (a call's slots keep their places)
        if (budgetExceeded()) break;
      }
      if (n->k == MNode::Call)
        while (!n->kids.empty() && !n->kids.back()) n->kids.pop_back();
      return n;
    };
    MNode* out = copy(row.body, 0);
    // the template body is a run: a single item stands for itself
    if (out && out->k == MNode::Run && out->kids.size() == 1) out = out->kids[0];
    if (!out) return call;
    if (out->k == MNode::Call) out->txt += " (" + row.name + ")";  // the family it came from (dumps)
    return out;
  }

  // (plan P3-24) the bind-time rewrites over a bound call's tree: an
  // alphabet maps its letters and digits, limits/scripts set where an
  // operator's scripts go, a class sets the atom class; their argument is
  // checked here (an unknown one is an error)
  static std::string_view identOf(const MNode* n) {
    if (n && n->k == MNode::Text) return n->txt;
    if (n && n->k == MNode::Run && n->kids.size() == 1 && n->kids[0]->k == MNode::Text) return n->kids[0]->txt;
    return {};
  }
  void mapLetters(MNode* n, int alphabet, int d = 0) {
    if (!n || d > kMaxMathDepth || budgetExceeded()) return;
    switch (n->k) {
      case MNode::Sym: n->cp = MathDict::variant(alphabet, n->cp); return;
      case MNode::Num:
      case MNode::Text: {
        if (n->k == MNode::Text && (n->flags & kFlagTextOp)) return;  // sin, lim: operators keep their face
        std::vector<MNode*> kids;
        for (u32 i = 0; i < n->txt.size();) {
          if (budgetExceeded()) {
            kids.push_back(limitLeaf(n->lo, n->hi));
            break;
          }
          const u32 cp = utf8Next(n->txt, i);
          MNode* k = mk(MNode::Sym, n->lo, n->hi);
          if (k == limitErr) {
            kids.push_back(k);
            break;
          }
          k->cp = MathDict::variant(alphabet, cp);
          k->cls = MathDict::classOfCp(cp);
          kids.push_back(k);
        }
        n->k = MNode::Run;
        n->txt.clear();
        n->textFont = false;
        n->kids = std::move(kids);
        return;
      }
      case MNode::Call:
        // Only math-content and cell-row slots are rewritten; keyword/align/num/sym
        // slots retain their typed AST meaning across enclosing variant() calls.
        for (size_t i = 0; i < n->kids.size(); i++) {
          const SlotKind sk = primSlotKind(n->prim, i);
          if (sk == SlotKind::Content || sk == SlotKind::Rows) mapLetters(n->kids[i], alphabet, d + 1);
        }
        return;
      case MNode::Error:
        return;
      case MNode::Run: case MNode::Attach: case MNode::Frac: case MNode::Group:
      case MNode::Param: case MNode::Align: case MNode::Rows: case MNode::Break:
        for (MNode* k : {n->a, n->b, n->sub, n->sup, n->tl, n->bl}) mapLetters(k, alphabet, d + 1);
        for (MNode* k : n->kids) mapLetters(k, alphabet, d + 1);
        return;
    }
  }
  MNode* bind(MNode* n, int d = 0) {
    if (!n || n == limitErr || d > kMaxMathDepth || budgetExceeded()) return n;
    for (MNode** k : {&n->a, &n->b, &n->sub, &n->sup, &n->tl, &n->bl}) *k = bind(*k, d + 1);
    for (MNode*& k : n->kids) k = bind(k, d + 1);
    if (n->k != MNode::Call) return n;
    auto bad = [&](std::string_view what, std::string_view v) {
      err(n->lo, n->hi, "'" + n->txt + "': no " + std::string(what) + " '" + std::string(v) + "'");
    };
    MNode* body = n->kids.empty() ? nullptr : n->kids[0];
    switch (n->prim) {
      case Prim::Variant: {
        const std::string_view a = n->kids.size() > 1 ? identOf(n->kids[1]) : std::string_view{};
        const int alphabet = MathDict::alphabet(a);
        if (alphabet < 0) bad("alphabet", a);
        else mapLetters(body, alphabet);
        return body ? body : n;
      }
      case Prim::Limits: {
        const std::string_view m = n->kids.size() > 1 ? identOf(n->kids[1]) : std::string_view{};
        MNode* op = body && body->k == MNode::Run && body->kids.size() == 1 ? body->kids[0] : body;
        if (m != "limits" && m != "scripts") bad("mode", m);
        else if (op && op != limitErr && m == "limits") op->flags |= kFlagLimitsAlways | kFlagLimits;
        else if (op && op != limitErr) op->flags &= (u8)~(kFlagLimitsAlways | kFlagLimits);
        return body ? body : n;
      }
      case Prim::Lr:
        if (n->kids.size() > 1 && n->kids[1] && n->kids[1]->k == MNode::Run) midOf(n->kids[1]);
        return n;
      case Prim::Class: {
        static constexpr std::string_view kNames[] = {"ord", "op", "bin", "rel", "open", "close", "punct", "inner"};
        const std::string_view c = identOf(n->kids.empty() ? nullptr : n->kids[0]);
        const auto at = std::find(std::begin(kNames), std::end(kNames), c);
        if (at == std::end(kNames)) bad("class", c);
        else n->cls = (u8)(at - std::begin(kNames));
        return n;
      }
      case Prim::Style: {
        const std::string_view st = n->kids.size() > 1 ? identOf(n->kids[1]) : std::string_view{};
        if (st != "display" && st != "text" && st != "script" && st != "sscript") bad("style", st);
        return n;
      }
      case Prim::Grid: {  // (plan P3-29) an align word of l, c, r
        const std::string_view a = identOf(n->kids.empty() ? nullptr : n->kids[0]);
        if (a.empty() || a.find_first_not_of("lcr") != std::string_view::npos) bad("alignment", a);
        return n;
      }
      case Prim::Attach: {
        // (plan P3-29; design T8) the one attach: t and b where the base's
        // limits mode puts them (above and below, or its scripts), tr and
        // br its scripts — when both pairs are given, t and b go above and
        // below —, tl and bl before it
        auto slot = [&](size_t i) { return i < n->kids.size() ? n->kids[i] : nullptr; };
        MNode* base = slot(0) ? slot(0) : mk(MNode::Run, n->lo, n->lo);
        if (base == limitErr || budgetExceeded()) return limitLeaf(n->lo, n->hi);
        if (base->k == MNode::Run && base->kids.size() == 1) base = base->kids[0];  // (its limits mode is its own)
        MNode *t = slot(1), *b = slot(2), *tr = slot(5), *br = slot(6);
        MNode* at = mk(MNode::Attach, n->lo, n->hi);
        if (at == limitErr) return at;
        at->a = base;
        if ((t || b) && (tr || br)) {
          MNode* lim = mk(MNode::Attach, n->lo, n->hi);
          if (lim == limitErr) return lim;
          lim->a = base;
          lim->sup = t;
          lim->sub = b;
          lim->limits = true;
          lim->cls = base->cls;
          at->a = lim;
          at->sup = tr;
          at->sub = br;
        } else {
          at->sup = t ? t : tr;
          at->sub = b ? b : br;
        }
        at->tl = slot(3);
        at->bl = slot(4);
        at->cls = base->cls;
        return at;
      }
      case Prim::HStretch: {  // its annotations go above and below it (overbrace(x, n))
        const std::string_view side = n->kids.size() > 2 ? identOf(n->kids[2]) : std::string_view{};
        if (side != "over" && side != "under") bad("side", side);
        n->flags |= kFlagLimitsAlways;
        return n;
      }
      case Prim::Phantom: {
        const std::string_view m = n->kids.size() > 1 && n->kids[1] ? identOf(n->kids[1]) : std::string_view{"full"};
        if (m != "full" && m != "h" && m != "v" && m != "smash") bad("mode", m);
        return n;
      }
      case Prim::None: case Prim::Frac: case Prim::Stack: case Prim::Radical:
      case Prim::Accent: case Prim::Rule: case Prim::Space: case Prim::Delim:
        return n;
    }
  }

};

// ---- the row registry --------------------------------------------------------
const std::vector<SlotSpec>& primSpec(Prim p) {
  using S = SlotKind;
  static const std::vector<SlotSpec> kEmpty{};
  static const std::vector<SlotSpec> kFrac{{"num", S::Content}, {"den", S::Content}};
  static const std::vector<SlotSpec> kStack{{"top", S::Content}, {"bottom", S::Content}};
  static const std::vector<SlotSpec> kRadical{{"radicand", S::Content}, {"index", S::Content, true}};
  static const std::vector<SlotSpec> kLr{{"open", S::Sym}, {"body", S::Content}, {"close", S::Sym}};
  static const std::vector<SlotSpec> kAccent{{"base", S::Content}, {"mark", S::Sym}};
  static const std::vector<SlotSpec> kRule{{"base", S::Content}, {"side", S::Keyword}};
  static const std::vector<SlotSpec> kSpace{{"mu", S::Num}};
  static const std::vector<SlotSpec> kStyle{{"body", S::Content}, {"style", S::Keyword}};
  static const std::vector<SlotSpec> kLimits{{"body", S::Content}, {"mode", S::Keyword}};
  static const std::vector<SlotSpec> kVariant{{"body", S::Content}, {"alphabet", S::Keyword}};
  static const std::vector<SlotSpec> kClass{{"class", S::Keyword}, {"body", S::Content}};
  static const std::vector<SlotSpec> kGrid{{"align", S::Align}, {"rows", S::Rows, false, true}};
  static const std::vector<SlotSpec> kAttach{
      {"base", S::Content}, {"t", S::Content, true},  {"b", S::Content, true}, {"tl", S::Content, true},
      {"bl", S::Content, true}, {"tr", S::Content, true}, {"br", S::Content, true}};
  static const std::vector<SlotSpec> kHStretch{{"base", S::Content}, {"glyph", S::Sym}, {"side", S::Keyword}};
  static const std::vector<SlotSpec> kDelim{{"d", S::Sym}, {"size", S::Num}};
  static const std::vector<SlotSpec> kPhantom{{"body", S::Content}, {"mode", S::Keyword, true}};
  switch (p) {
    case Prim::None: return kEmpty;
    case Prim::Frac: return kFrac;
    case Prim::Stack: return kStack;
    case Prim::Radical: return kRadical;
    case Prim::Lr: return kLr;
    case Prim::Accent: return kAccent;
    case Prim::Rule: return kRule;
    case Prim::Space: return kSpace;
    case Prim::Style: return kStyle;
    case Prim::Limits: return kLimits;
    case Prim::Variant: return kVariant;
    case Prim::Class: return kClass;
    case Prim::Grid: return kGrid;
    case Prim::Attach: return kAttach;
    case Prim::HStretch: return kHStretch;
    case Prim::Delim: return kDelim;
    case Prim::Phantom: return kPhantom;
  }
  return kEmpty;
}

struct Registry {
  std::vector<MathRow> rows;
  Arena arena;
  Registry() {
    auto prim = [&](const char* name, Prim p) {
      MathRow r;
      r.name = name;
      r.prim = p;
      r.params = primSpec(p);
      rows.push_back(std::move(r));
    };
    prim("frac", Prim::Frac);
    prim("stack", Prim::Stack);
    prim("radical", Prim::Radical);
    prim("lr", Prim::Lr);
    prim("accent", Prim::Accent);
    prim("rule", Prim::Rule);
    // (plan P3-24) spacing, style and the bind-time rewrites (stdlib.tsv
    // rows name them: thin, display, limits, bb, …; class is called as is)
    prim("space", Prim::Space);
    prim("mstyle", Prim::Style);
    prim("mlimits", Prim::Limits);
    prim("variant", Prim::Variant);
    prim("class", Prim::Class);
    // (plan P3-29) grid(align, rows): its rows are cells (`,` too)
    prim("grid", Prim::Grid);
    prim("attach", Prim::Attach);
    prim("hstretch", Prim::HStretch);
    prim("delim", Prim::Delim);
    prim("phantom", Prim::Phantom);
    for (const mathrows::StdRow& sr : mathrows::kStdlib) {
      MathRow r;
      std::string_view sig = sr.signature;
      const size_t open = sig.find('(');
      r.name = std::string(sig.substr(0, open));
      std::string_view ps = sig.substr(open + 1, sig.size() - open - 2);
      while (!ps.empty()) {
        const size_t comma = ps.find(',');
        r.params.push_back(parseSlotSpec(ps.substr(0, comma)));
        ps = comma == std::string_view::npos ? std::string_view{} : ps.substr(comma + 1);
      }
      std::string_view bare = sr.bare;
      if (!bare.empty()) {
        if (const SymbolInfo* e = MathDict::byName(bare)) {
          r.bareCp = e->cp;
          r.bareCls = e->cls;
        } else {
          u32 i = 0;
          r.bareCp = utf8Next(bare, i);
          r.bareCls = MathDict::classOfCp(r.bareCp);
        }
      }
      rows.push_back(std::move(r));
    }
    // the template bodies parse once every row is known (they call rows)
    size_t t = 0;
    for (MathRow& r : rows)
      if (r.prim == Prim::None) {
        const std::string_view body = mathrows::kStdlib[t++].body;
        Parser p{Lexer{body, 0, true}, arena, {}, nullptr, &r.params, &rows};
        p.advance();
        r.body = p.parseRun();
      }
  }
};
const Registry& registry() {
  static const Registry r;
  return r;
}

void dumpNode(std::string& out, const MNode* n, int depth, const char* role = nullptr) {
  if (!n) return;
  if (depth > Parser::kMaxMathDepth) {
    out.append(2 + 2 * (size_t)depth, ' ');
    out += "...\n";
    return;
  }
  out.append(2 + 2 * (size_t)depth, ' ');
  if (role) appendf(out, "%s: ", role);
  static const char* const kCls[] = {"ord", "op", "bin", "rel", "open", "close", "punct", "inner"};
  const char* cls = n->cls < 8 ? kCls[n->cls] : "?";
  switch (n->k) {
    case MNode::Sym:
      appendf(out, "sym U+%04X %s", n->cp, cls);
      if (n->flags & kFlagLarge) appendf(out, " large%s scope→%u", (n->flags & kFlagLimits) ? " limits" : "", n->scopeEnd);
      if (n->mid) out += " mid";
      break;
    case MNode::Num: appendf(out, "num \"%s\"", n->txt.c_str()); break;
    case MNode::Text: appendf(out, "text \"%s\" %s%s", n->txt.c_str(), cls, n->textFont ? " textfont" : ""); break;
    case MNode::Run: out += "run"; break;
    case MNode::Attach: out += n->limits ? "attach limits" : "attach"; break;
    case MNode::Frac: out += "frac"; break;
    case MNode::Group: appendf(out, "group U+%04X U+%04X", n->openCp, n->closeCp); break;
    case MNode::Call: appendf(out, "call %s", n->txt.c_str()); break;
    case MNode::Param: appendf(out, "param #%s", n->txt.c_str()); break;
    case MNode::Error:
      out += "error \"" + n->txt + "\"";
      if (n->hi > n->lo) appendf(out, " [%u,%u)", n->lo, n->hi);
      out += "\n";
      return;
    case MNode::Align: out += "align"; break;
    case MNode::Break: out += "break"; break;
    case MNode::Rows: out += "rows"; break;
  }
  if (n->k != MNode::Run || n->hi > n->lo) appendf(out, " [%u,%u)", n->lo, n->hi);
  out += "\n";
  dumpNode(out, n->a, depth + 1, n->k == MNode::Frac ? "num" : n->k == MNode::Group ? nullptr : "base");
  dumpNode(out, n->sub, depth + 1, "sub");
  dumpNode(out, n->sup, depth + 1, "sup");
  dumpNode(out, n->tl, depth + 1, "tl");
  dumpNode(out, n->bl, depth + 1, "bl");
  dumpNode(out, n->b, depth + 1, "den");
  for (const MNode* k : n->kids) dumpNode(out, k, depth + 1);
}

}  // namespace

SlotKind primSlotKind(Prim p, size_t slot) {
  const auto& ps = primSpec(p);
  return slot < ps.size() ? ps[slot].kind : SlotKind::Content;
}

const std::vector<MathRow>& mathRows() { return registry().rows; }

const MathRow* mathRow(std::string_view name) {
  for (const MathRow& r : registry().rows)
    if (r.name == name) return &r;
  return nullptr;
}

SlotSpec parseSlotSpec(std::string_view p) {
  auto trim = [](std::string_view v) {
    while (!v.empty() && v.front() == ' ') v.remove_prefix(1);
    while (!v.empty() && v.back() == ' ') v.remove_suffix(1);
    return v;
  };
  SlotSpec spec;
  std::string_view kind;
  if (const size_t colon = p.find(':'); colon != std::string_view::npos) {
    kind = trim(p.substr(colon + 1));
    p = p.substr(0, colon);
  }
  p = trim(p);
  spec.optional = !p.empty() && p.back() == '?';
  if (spec.optional) p.remove_suffix(1);
  spec.name = std::string(p);
  if (kind == "rows" || kind == "cells") {
    spec.kind = SlotKind::Rows;
    spec.cells = kind == "cells";
  } else if (kind == "sym") {
    spec.kind = SlotKind::Sym;
  } else if (!kind.empty()) {
    spec.name += ":";  // an unknown kind: a name checkRow refuses
  }
  return spec;
}

bool checkRow(const MathRow& row, std::string& why) {
  for (size_t i = 0; i < row.params.size(); i++)
    if (row.params[i].kind == SlotKind::Rows && i + 1 < row.params.size()) {
      why = row.name + ": rows parameter '" + row.params[i].name + "' is not the last";
      return false;
    }
  for (size_t i = 0; i < row.params.size(); i++)
    for (size_t j = i + 1; j < row.params.size(); j++)
      if (row.params[i].name == row.params[j].name) {
        why = row.name + ": parameter '" + row.params[i].name + "' twice";
        return false;
      }
  if (row.prim != Prim::None) return true;
  if (!row.body) {
    why = row.name + ": no body";
    return false;
  }
  // the body: every parameter leaf is declared, every call is a known row
  // with its arity, nothing is an error leaf
  std::function<bool(const MNode*, int)> ok = [&](const MNode* n, int d) -> bool {
    if (!n) return true;
    if (d > Parser::kMaxMathDepth) {
      why = row.name + ": template body too deeply nested";
      return false;
    }
    if (n->k == MNode::Error) {
      why = row.name + ": the body does not parse at \"" + n->txt + "\"";
      return false;
    }
    if (n->k == MNode::Param) {
      bool known = false;
      for (const SlotSpec& p : row.params) known = known || p.name == n->txt;
      if (!known) {
        why = row.name + ": unknown parameter #" + n->txt;
        return false;
      }
    }
    return ok(n->a, d + 1) && ok(n->sub, d + 1) && ok(n->sup, d + 1) && ok(n->b, d + 1) && ok(n->tl, d + 1) &&
           ok(n->bl, d + 1) &&
           std::all_of(n->kids.begin(), n->kids.end(), [&](const MNode* k) { return ok(k, d + 1); });
  };
  return ok(row.body, 0);
}

MNode* parseTemplateBody(std::string_view body, const std::vector<SlotSpec>& params, Arena& arena,
                         const MathScope* scope, std::vector<MathDiag>* diags) {
  Parser p{Lexer{body, 0, true, scope}, arena, {}, diags, &params, nullptr, scope};
  p.advance();
  return p.parseRun();
}

MathIR parseMath(std::string_view src, Arena& arena, const MathScope* scope) {
  MathIR ir;
  Parser p{Lexer{src, 0, false, scope}, arena, {}, &ir.diags, nullptr, nullptr, scope};
  p.advance();
  ir.root = p.parseRun();
  // a stray closing bracket at the top: an error leaf, then go on
  while (p.tok.k != Tok::End && !p.budgetExceeded() && ir.root != p.limitErr) {
    const u32 at = p.tok.pos;
    p.err(at, at + 1, "unexpected closing bracket");
    MNode* errLeaf = p.error(at, at + 1);
    if (errLeaf == p.limitErr) {
      ir.root = p.limitErr;
      break;
    }
    ir.root->kids.push_back(errLeaf);
    p.advance();
    MNode* more = p.parseRun();
    if (more == p.limitErr || p.budgetExceeded()) {
      ir.root = p.limitErr;
      break;
    }
    for (MNode* k : more->kids) ir.root->kids.push_back(k);
  }
  if (ir.root == p.limitErr || p.budgetExceeded()) {
    MNode* top = arena.make<MNode>();
    top->k = MNode::Run;
    top->lo = 0;
    top->hi = (u32)src.size();
    top->kids.push_back(p.limitLeaf(0, (u32)src.size()));
    ir.root = top;
  } else {
    ir.root->lo = 0;
    ir.root->hi = (u32)src.size();
  }
  if (p.limitErr) {
    assert(p.limitErr->k == MNode::Error && p.limitErr->kids.empty() && !p.limitErr->a && !p.limitErr->b &&
           !p.limitErr->sub && !p.limitErr->sup && !p.limitErr->tl && !p.limitErr->bl);
  }
  return ir;
}

void reportMathDiags(const MathIR& ir, std::string_view src, Span span, DiagSink& diags, const std::vector<u32>* map) {
  // the source sits inside its delimiters ($…$, $ … $): map bytes into the
  // formula's span when the delimiters are the usual ones, else the span;
  // a fragmented formula (plan P2-15) maps through its fragments' spans
  const u32 extra = span.end > span.start && span.end - span.start >= (u32)src.size()
                        ? span.end - span.start - (u32)src.size() : 0;
  const bool mapped = extra > 0 && extra <= 4 && extra % 2 == 0;
  const u32 off = span.start + extra / 2;
  auto at = [&](u32 x) -> u32 {
    size_t k = 0;
    for (size_t i = 0; i + 2 < map->size(); i += 3)
      if ((*map)[i] <= x) k = i;
    const u32 p = (*map)[k + 1] + (x - (*map)[k]);
    return std::min(p, (*map)[k + 2]);
  };
  size_t n = 0;
  for (const MathDiag& d : ir.diags) {
    if (n++ == 8) {
      diags.add(Sev::Info, "math-parse", span, std::to_string(ir.diags.size() - 8) + " more problem(s) in this formula");
      break;
    }
    Span sub = span;
    if (map && !map->empty()) {
      sub = {at(d.lo), at(d.hi > d.lo ? d.hi : d.lo + 1)};
      if (sub.end <= sub.start) sub.end = sub.start + 1;
    } else if (mapped) {
      sub = {off + d.lo, off + (d.hi > d.lo ? d.hi : d.lo + 1)};
    }
    diags.add(d.sev, d.code, sub, d.msg);
  }
}

std::string dumpMathIR(const MathIR& ir, std::string_view src) {
  (void)src;
  std::string out;
  dumpNode(out, ir.root, 0);
  for (const MathDiag& d : ir.diags)
    appendf(out, "  diag %s %s [%u,%u) %s\n", d.sev == Sev::Error ? "error" : d.sev == Sev::Warning ? "warning" : "info",
            d.code, d.lo, d.hi, d.msg.c_str());
  return out;
}

}  // namespace tsr
