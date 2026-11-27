// Splice lexer: bracket-balanced scanning over standard JS (v2 Appendix A).
// Pure state machine — strings, templates (${} nesting), comments, brackets,
// regex disambiguation, and pure-data content literals (#[...]).
#pragma once
#include <algorithm>
#include <string>
#include <vector>
#include "../support/support.h"

namespace tsr {

struct JsScan {
  bool ok = false;
  u32 end = 0;                // one past the last consumed byte
  bool hitSemicolon = false;  // ToEol mode: terminated by ';' (consumed)
  const char* err = nullptr;
};

namespace jslex_detail {
enum Frame : u8 { Paren, StmtParen, Bracket, Brace, TmplHole, TmplLit };

inline bool isStmtParenKw(std::string_view w) {
  return w == "if" || w == "while" || w == "for" || w == "with";
}

inline bool isIdentStartChar(char c) {
  return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || c == '_' || c == '$';
}
inline bool isIdentContChar(char c) {
  return isIdentStartChar(c) || (c >= '0' && c <= '9');
}
inline int hexVal(char c) {
  if (c >= '0' && c <= '9') return c - '0';
  if (c >= 'a' && c <= 'f') return c - 'a' + 10;
  if (c >= 'A' && c <= 'F') return c - 'A' + 10;
  return -1;
}
inline void appendCpUtf8(std::string& out, u32 cp) {
  if (cp < 0x80) {
    out += (char)cp;
  } else if (cp < 0x800) {
    out += (char)(0xC0 | (cp >> 6));
    out += (char)(0x80 | (cp & 0x3F));
  } else if (cp < 0x10000) {
    out += (char)(0xE0 | (cp >> 12));
    out += (char)(0x80 | ((cp >> 6) & 0x3F));
    out += (char)(0x80 | (cp & 0x3F));
  } else if (cp <= 0x10FFFF) {
    out += (char)(0xF0 | (cp >> 18));
    out += (char)(0x80 | ((cp >> 12) & 0x3F));
    out += (char)(0x80 | ((cp >> 6) & 0x3F));
    out += (char)(0x80 | (cp & 0x3F));
  }
}

// Parse `\uXXXX` or `\u{XXXXX}` at s[p]; returns byte length consumed (>0) or 0.
inline u32 scanUnicodeEscape(std::string_view s, u32 p, u32& cpOut) {
  const u32 n = (u32)s.size();
  if (p + 1 >= n || s[p] != '\\' || s[p + 1] != 'u') return 0;
  if (p + 2 < n && s[p + 2] == '{') {
    u32 q = p + 3, val = 0;
    bool any = false;
    while (q < n && s[q] != '}') {
      int h = hexVal(s[q]);
      if (h < 0) return 0;
      any = true;
      val = (val << 4) | (u32)h;
      if (val > 0x10FFFF) return 0;
      q++;
    }
    if (!any || q >= n || s[q] != '}') return 0;
    cpOut = val;
    return q + 1 - p;
  }
  if (p + 5 < n) {
    u32 val = 0;
    for (u32 k = 0; k < 4; k++) {
      int h = hexVal(s[p + 2 + k]);
      if (h < 0) return 0;
      val = (val << 4) | (u32)h;
    }
    cpOut = val;
    return 6;
  }
  return 0;
}

inline bool scanJsIdent(std::string_view s, u32 pos, u32& end, std::string* decoded = nullptr) {
  const u32 n = (u32)s.size();
  if (pos >= n) return false;
  if (decoded) decoded->clear();
  u32 i = pos, cp = 0;
  if (isIdentStartChar(s[i])) {
    if (decoded) *decoded += s[i];
    i++;
  } else if (u32 esc = scanUnicodeEscape(s, i, cp)) {
    if (decoded) appendCpUtf8(*decoded, cp);
    i += esc;
  } else {
    return false;
  }
  while (i < n) {
    if (isIdentContChar(s[i])) {
      if (decoded) *decoded += s[i];
      i++;
    } else if (u32 esc = scanUnicodeEscape(s, i, cp)) {
      if (decoded) appendCpUtf8(*decoded, cp);
      i += esc;
    } else {
      break;
    }
  }
  end = i;
  return true;
}

inline bool isRegexKeyword(std::string_view w) {
  static constexpr std::string_view kKw[] = {
      "return", "throw", "case", "in", "of", "typeof", "void",
      "delete", "new",   "yield", "await", "else"};
  for (std::string_view k : kKw)
    if (w == k) return true;
  return false;
}
inline bool isRegexPunct(char c) {
  return c == '(' || c == '[' || c == '{' || c == ',' || c == ';' || c == ':' || c == '=' ||
         c == '?' || c == '!' || c == '&' || c == '|' || c == '^' || c == '~' || c == '+' ||
         c == '-' || c == '*' || c == '%' || c == '<' || c == '>';
}

// Match a `/` regex literal on a single line (`/` ... `/` flags). Returns one
// past the flags on success, or 0 if not closed on the line.
inline u32 scanJsRegex(std::string_view src, u32 slash) {
  const u32 n = (u32)src.size();
  if (slash + 1 >= n || src[slash] != '/' || src[slash + 1] == '/' || src[slash + 1] == '*') return 0;
  u32 i = slash + 1;
  bool inClass = false;
  while (i < n) {
    char c = src[i];
    if (c == '\n' || c == '\r') return 0;
    if (c == '\\') {
      if (i + 1 >= n || src[i + 1] == '\n' || src[i + 1] == '\r') return 0;
      i += 2;
      continue;
    }
    if (inClass) {
      if (c == ']') inClass = false;
      i++;
      continue;
    }
    if (c == '[') {
      inClass = true;
      i++;
      continue;
    }
    if (c == '/') {
      i++;
      while (i < n && isIdentStartChar(src[i])) i++;
      return i;
    }
    i++;
  }
  return 0;
}

inline i32 scanContentBracketMode(std::string_view src, u32 open, bool islandAware, int depthLimit = 0) {
  const u32 n = (u32)src.size();
  if (open >= n || src[open] != '[' || depthLimit > 32) return -1;
  int depth = 1;
  u32 p = open + 1;
  while (p < n && depth > 0) {
    char c = src[p];
    if (islandAware) {
      if (c == '`') {
        u32 run = 0;
        while (p + run < n && src[p + run] == '`') run++;
        u32 q = p + run;
        bool matched = false;
        while (q < n) {
          if (src[q] != '`') { q++; continue; }
          u32 r = 0;
          while (q + r < n && src[q + r] == '`') r++;
          if (r == run) { p = q + r; matched = true; break; }
          q += r;
        }
        if (matched) continue;
        p += run;
        continue;
      }
      if (c == '$') {
        if (p + 1 < n && src[p + 1] == '$') { p += 2; continue; }
        if (p + 1 < n && src[p + 1] != ' ' && src[p + 1] != '\t' && src[p + 1] != '\n' && src[p + 1] != '\r') {
          u32 q = p + 1;
          while (q < n && src[q] != '$') {
            if (src[q] == '\n' && q + 1 < n && src[q + 1] == '\n') { q = n; break; }
            if (src[q] == '\\' && q + 1 < n) q++;
            q++;
          }
          if (q < n && q > p + 1 &&
              src[q - 1] != ' ' && src[q - 1] != '\t' && src[q - 1] != '\n' && src[q - 1] != '\r' &&
              !(q + 1 < n && src[q + 1] >= '0' && src[q + 1] <= '9')) {
            p = q + 1;
            continue;
          }
        }
      }
      if (c == '%' && p + 2 < n && src[p + 1] == '-' && src[p + 2] == '-') {
        u32 q = p + 3;
        int cd = 1;
        while (q < n) {
          if (q + 2 < n && src[q] == '%' && src[q + 1] == '-' && src[q + 2] == '-') { cd++; q += 3; }
          else if (q + 2 < n && src[q] == '-' && src[q + 1] == '-' && src[q + 2] == '%') {
            q += 3;
            if (--cd == 0) break;
          } else q++;
        }
        if (cd == 0) { p = q; continue; }
      }
      // Skip JS calls inside inline splices (`#g("]")`, `#("]")`) so interior `]` stays inside JS.
      if (c == '#' && p + 1 < n && (src[p + 1] == '(' || isIdentStartChar(src[p + 1]))) {
        auto skipJsParen = [&](u32 lp) -> u32 {
          int pd = 0;
          u32 q = lp;
          bool inTmpl = false;
          while (q < n) {
            char ch = src[q];
            if (inTmpl) {
              if (ch == '\\' && q + 1 < n) { q += 2; continue; }
              if (ch == '`') { inTmpl = false; q++; continue; }
              q++;
              continue;
            }
            if (ch == '\'' || ch == '"') {
              char qt = ch;
              q++;
              while (q < n && src[q] != qt && src[q] != '\n') q += (src[q] == '\\' && q + 1 < n) ? 2 : 1;
              if (q < n) q++;
              continue;
            }
            if (ch == '`') { inTmpl = true; q++; continue; }
            if (ch == '/' && q + 1 < n && src[q + 1] == '/') { while (q < n && src[q] != '\n') q++; continue; }
            if (ch == '/' && q + 1 < n && src[q + 1] == '*') {
              q += 2;
              while (q + 1 < n && !(src[q] == '*' && src[q + 1] == '/')) q++;
              q = (q + 1 < n) ? q + 2 : n;
              continue;
            }
            if (ch == '#' && q + 1 < n && src[q + 1] == '[') {
              i32 cl = scanContentBracketMode(src, q + 1, true, depthLimit + 1);
              if (cl < 0) return 0;
              q = (u32)cl + 1;
              continue;
            }
            if (ch == '(') { pd++; q++; continue; }
            if (ch == ')') {
              q++;
              if (--pd == 0) return q;
              continue;
            }
            q++;
          }
          return 0;
        };
        u32 q = p + 1;
        if (src[q] == '(') {
          if (u32 e = skipJsParen(q)) { p = e; continue; }
        } else {
          if (src[q] == '$') q++;
          else while (q < n && isIdentContChar(src[q]) && src[q] != '$') q++;
          bool advanced = false;
          for (;;) {
            if (q + 1 < n && src[q] == '.' && isIdentStartChar(src[q + 1]) && src[q + 1] != '$') {
              q += 2;
              while (q < n && isIdentContChar(src[q]) && src[q] != '$') q++;
              continue;
            }
            if (q < n && src[q] == '(') {
              if (u32 e = skipJsParen(q)) { q = e; advanced = true; continue; }
            }
            break;
          }
          if (advanced) { p = q; continue; }
        }
      }
    }
    if (c == '\\' && p + 1 < n && src[p + 1] != '\n') {
      p += 2;
      continue;
    }
    if (c == '[') depth++;
    else if (c == ']' && --depth == 0) return (i32)p;
    p++;
  }
  return -1;
}

}  // namespace jslex_detail

// Match a `#[ ... ]` or `[ ... ]` markup content body bracket cleanly
// (island-aware first, then plain escape-aware fallback, matching BracketMatcher).
inline i32 scanContentBracket(std::string_view src, u32 open) {
  i32 c = jslex_detail::scanContentBracketMode(src, open, true);
  return c >= 0 ? c : jslex_detail::scanContentBracketMode(src, open, false);
}

// mode Balanced: src[pos] must be one of ( [ { — scans to the matching closer.
// mode ToEol: scans until '\n' or ';' at depth 0 (v2 §3 rule 4).
inline JsScan scanJs(std::string_view src, u32 pos, bool balancedMode) {
  using namespace jslex_detail;
  JsScan r;
  std::vector<u8> st;
  u32 i = pos;
  const u32 n = (u32)src.size();
  auto isOpen = [](char c) { return c == '(' || c == '[' || c == '{'; };
  if (balancedMode) {
    if (i >= n || !isOpen(src[i])) { r.err = "expected bracket"; return r; }
  }
  bool regexOk = true;
  bool prevStmtKw = false;
  while (i < n) {
    char c = src[i];
    if (!st.empty() && st.back() == TmplLit) {
      if (c == '\\') { i = std::min(n, i + 2); continue; }
      if (c == '`') { st.pop_back(); regexOk = false; prevStmtKw = false; i++; goto after; }
      if (c == '$' && i + 1 < n && src[i + 1] == '{') {
        st.push_back(TmplHole);
        regexOk = true;
        prevStmtKw = false;
        i += 2;
        continue;
      }
      i++;
      continue;
    }
    if (c == '#' && i + 1 < n && src[i + 1] == '[') {
      i32 close = scanContentBracket(src, i + 1);
      if (close < 0) { r.err = "unterminated"; r.end = n; return r; }
      i = (u32)close + 1;
      regexOk = false;
      prevStmtKw = false;
      goto after;
    }
    if (c == '\'' || c == '"') {
      char q = c;
      i++;
      while (i < n) {
        if (src[i] == '\\') { i = std::min(n, i + 2); continue; }
        if (src[i] == q) { i++; break; }
        if (src[i] == '\n') break;
        i++;
      }
      regexOk = false;
      prevStmtKw = false;
      goto after;
    }
    if (c == '`') { st.push_back(TmplLit); prevStmtKw = false; i++; continue; }
    if (c == '/' && i + 1 < n && src[i + 1] == '/') {
      while (i < n && src[i] != '\n') i++;
      continue;
    }
    if (c == '/' && i + 1 < n && src[i + 1] == '*') {
      i += 2;
      while (i + 1 < n && !(src[i] == '*' && src[i + 1] == '/')) i++;
      i = (i + 1 < n) ? i + 2 : n;
      continue;
    }
    if (c == '/' && regexOk) {
      if (u32 reEnd = scanJsRegex(src, i)) {
        i = reEnd;
        regexOk = false;
        prevStmtKw = false;
        goto after;
      }
    }
    if (c == '(') { st.push_back(prevStmtKw ? StmtParen : Paren); regexOk = true; prevStmtKw = false; i++; continue; }
    if (c == '[') { st.push_back(Bracket); regexOk = true; prevStmtKw = false; i++; continue; }
    if (c == '{') { st.push_back(Brace); regexOk = true; prevStmtKw = false; i++; continue; }
    if (c == ')' || c == ']' || c == '}') {
      bool wasStmtParen = false;
      if (c == ')' && !st.empty() && (st.back() == Paren || st.back() == StmtParen)) {
        wasStmtParen = (st.back() == StmtParen);
        st.pop_back();
      } else if (c == ']' && !st.empty() && st.back() == Bracket) {
        st.pop_back();
      } else if (c == '}' && !st.empty() && (st.back() == Brace || st.back() == TmplHole)) {
        st.pop_back();
      } else {
        r.err = "unbalanced bracket";
        r.end = i;
        return r;
      }
      regexOk = wasStmtParen;
      prevStmtKw = false;
      i++;
      goto after;
    }
    if (!balancedMode && st.empty()) {
      if (c == '\n') { r.ok = true; r.end = i; return r; }
      if (c == ';') { r.ok = true; r.end = i + 1; r.hitSemicolon = true; return r; }
    }
    {
      u32 idEnd = 0;
      if (scanJsIdent(src, i, idEnd)) {
        std::string_view w = src.substr(i, idEnd - i);
        regexOk = isRegexKeyword(w);
        prevStmtKw = isStmtParenKw(w);
        i = idEnd;
        continue;
      }
    }
    if (c >= '0' && c <= '9') {
      while (i < n && (isIdentContChar(src[i]) || src[i] == '.')) i++;
      regexOk = false;
      prevStmtKw = false;
      continue;
    }
    if (isRegexPunct(c) || c == '/') { regexOk = true; prevStmtKw = false; }
    else if (c == '.') { regexOk = false; prevStmtKw = false; }
    else if (c != ' ' && c != '\t' && c != '\r' && c != '\n') prevStmtKw = false;
    i++;
    continue;
  after:
    if (balancedMode && st.empty()) { r.ok = true; r.end = i; return r; }
    continue;
  }
  if (i > n) i = n;
  if (!balancedMode && st.empty()) { r.ok = true; r.end = i; return r; }
  r.err = "unterminated";
  r.end = i;
  return r;
}

inline bool isIdentStart(char c) { return jslex_detail::isIdentStartChar(c); }
inline bool isIdentCont(char c) { return jslex_detail::isIdentContChar(c); }

// --- top-level token helpers (plan P0-05: statement framing and hygiene) ---
// Walks `src`, skipping strings, templates, #[...] pure content, regexes and
// comments, and calls fn(kind, start, end, depth) for identifiers ('i') and
// punctuation tokens ',', '=', ';', '.' ('p').
template <class Fn>
inline void jsTokens(std::string_view src, Fn&& fn) {
  using namespace jslex_detail;
  std::vector<u8> st;
  int depth = 0;
  u32 i = 0;
  const u32 n = (u32)src.size();
  bool regexOk = true;
  bool prevStmtKw = false;
  while (i < n) {
    char c = src[i];
    if (!st.empty() && st.back() == TmplLit) {
      if (c == '\\') { i = std::min(n, i + 2); continue; }
      if (c == '`') { st.pop_back(); regexOk = false; prevStmtKw = false; i++; continue; }
      if (c == '$' && i + 1 < n && src[i + 1] == '{') {
        st.push_back(TmplHole);
        depth++;
        regexOk = true;
        prevStmtKw = false;
        i += 2;
        continue;
      }
      i++;
      continue;
    }
    if (c == '#' && i + 1 < n && src[i + 1] == '[') {
      i32 close = scanContentBracket(src, i + 1);
      if (close >= 0) {
        i = (u32)close + 1;
        regexOk = false;
        prevStmtKw = false;
        continue;
      }
    }
    if (c == '\'' || c == '"') {
      char q = c;
      i++;
      while (i < n && src[i] != q && src[i] != '\n') i += (src[i] == '\\' && i + 1 < n) ? 2 : 1;
      if (i < n) i++;
      regexOk = false;
      prevStmtKw = false;
      continue;
    }
    if (c == '`') { st.push_back(TmplLit); prevStmtKw = false; i++; continue; }
    if (c == '/' && i + 1 < n && src[i + 1] == '/') {
      while (i < n && src[i] != '\n') i++;
      continue;
    }
    if (c == '/' && i + 1 < n && src[i + 1] == '*') {
      i += 2;
      while (i + 1 < n && !(src[i] == '*' && src[i + 1] == '/')) i++;
      i = (i + 1 < n) ? i + 2 : n;
      continue;
    }
    if (c == '/' && regexOk) {
      if (u32 reEnd = scanJsRegex(src, i)) {
        i = reEnd;
        regexOk = false;
        prevStmtKw = false;
        continue;
      }
    }
    if (c == '(') { st.push_back(prevStmtKw ? StmtParen : Paren); depth++; regexOk = true; prevStmtKw = false; i++; continue; }
    if (c == '[') { st.push_back(Bracket); depth++; regexOk = true; prevStmtKw = false; i++; continue; }
    if (c == '{') { st.push_back(Brace); depth++; regexOk = true; prevStmtKw = false; i++; continue; }
    if (c == ')' || c == ']' || c == '}') {
      bool wasStmtParen = false;
      if (c == ')' && !st.empty() && (st.back() == Paren || st.back() == StmtParen)) {
        wasStmtParen = (st.back() == StmtParen);
        st.pop_back();
      } else if (c == ']' && !st.empty() && st.back() == Bracket) {
        st.pop_back();
      } else if (c == '}' && !st.empty() && (st.back() == Brace || st.back() == TmplHole)) {
        st.pop_back();
      }
      depth--;
      regexOk = wasStmtParen;
      prevStmtKw = false;
      i++;
      continue;
    }
    u32 idEnd = 0;
    if (scanJsIdent(src, i, idEnd)) {
      std::string_view w = src.substr(i, idEnd - i);
      regexOk = isRegexKeyword(w);
      prevStmtKw = isStmtParenKw(w);
      fn('i', i, idEnd, depth);
      i = idEnd;
      continue;
    }
    if (c >= '0' && c <= '9') {
      while (i < n && (isIdentContChar(src[i]) || src[i] == '.')) i++;
      regexOk = false;
      prevStmtKw = false;
      continue;
    }
    if (c == ',' || c == '=' || c == ';' || c == '.') fn('p', i, i + 1, depth);
    if (isRegexPunct(c) || c == '/') { regexOk = true; prevStmtKw = false; }
    else if (c == '.') { regexOk = false; prevStmtKw = false; }
    else if (c != ' ' && c != '\t' && c != '\r' && c != '\n') prevStmtKw = false;
    i++;
  }
}

// Every identifier token of s outside strings, comments, #[...], and regexes,
// descending inside template ${…} holes; fn returns false to stop early.
template <class Fn>
inline void jsIdentsDeep(std::string_view s, Fn&& fn) {
  jsTokens(s, [&](char k, u32 a, u32 b, int) {
    if (k == 'i') (void)fn(s.substr(a, b - a));
  });
}

// Does `word` occur as an identifier anywhere in s?
inline bool jsMentions(std::string_view s, std::string_view word) {
  bool found = false;
  jsTokens(s, [&](char k, u32 a, u32 b, int) {
    if (!found && k == 'i' && s.substr(a, b - a) == word) found = true;
  });
  return found;
}

// An ECMAScript reserved word (strict mode and module code).
inline bool jsReservedWord(std::string_view w) {
  static constexpr std::string_view kWords[] = {
      "await", "break", "case", "catch", "class", "const", "continue", "debugger", "default",
      "delete", "do", "else", "enum", "export", "extends", "false", "finally", "for",
      "function", "if", "implements", "import", "in", "instanceof", "interface", "let", "new",
      "null", "package", "private", "protected", "public", "return", "static", "super",
      "switch", "this", "throw", "true", "try", "typeof", "var", "void", "while", "with",
      "yield", "arguments", "eval"};
  for (std::string_view k : kWords)
    if (k == w) return true;
  return false;
}

// `#let name = expr` with a single identifier and no top-level comma.
struct JsSimpleLet {
  bool ok = false;
  u32 identStart = 0, identEnd = 0, exprStart = 0;
};
inline JsSimpleLet jsSimpleLet(std::string_view s) {
  JsSimpleLet r;
  u32 i = 0;
  while (i < s.size() && (s[i] == ' ' || s[i] == '\t')) i++;
  if (i >= s.size() || !isIdentStart(s[i])) return r;
  r.identStart = i;
  while (i < s.size() && isIdentCont(s[i])) i++;
  r.identEnd = i;
  while (i < s.size() && (s[i] == ' ' || s[i] == '\t')) i++;
  if (i >= s.size() || s[i] != '=') return r;
  if (i + 1 < s.size() && (s[i + 1] == '=' || s[i + 1] == '>')) return r;
  r.exprStart = i + 1;
  bool comma = false;
  jsTokens(s.substr(r.exprStart), [&](char k, u32 a, u32, int depth) {
    if (k == 'p' && depth == 0 && s[r.exprStart + a] == ',') comma = true;
  });
  r.ok = !comma;
  return r;
}

// Does a statement block declare bindings at its top level (let/const/var/
// function/class)? Ignores property accesses (el.class, obj.function).
inline bool jsDeclares(std::string_view s) {
  bool decl = false;
  bool afterDot = false;
  jsTokens(s, [&](char k, u32 a, u32 b, int depth) {
    if (k == 'p') {
      afterDot = (s[a] == '.');
      return;
    }
    std::string_view w = s.substr(a, b - a);
    if (depth == 0 && !afterDot &&
        (w == "let" || w == "const" || w == "var" || w == "function" || w == "class")) {
      decl = true;
    }
    afterDot = false;
  });
  return decl;
}

// First identifier starting with "__" in a binding position (including across
// multi-declarators `, __rt` and Unicode escapes `\u005f\u005frt`). Empty = none.
inline std::string_view jsReservedBinding(std::string_view s, bool isLet) {
  std::string_view found;
  bool inDecl = isLet;
  bool binding = isLet;
  int bindDepth = 0;
  bool afterDot = false;
  std::string decoded;
  jsTokens(s, [&](char k, u32 a, u32 b, int depth) {
    if (!found.empty()) return;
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
    u32 endTmp = 0;
    std::string_view name = w;
    if (w.find("\\u") != std::string_view::npos && jslex_detail::scanJsIdent(s, a, endTmp, &decoded)) {
      name = decoded;
    }
    if (binding && name.size() >= 2 && name[0] == '_' && name[1] == '_') {
      found = w;
      return;
    }
    if (depth == 0 && !afterDot &&
        (w == "let" || w == "const" || w == "var" || w == "function" || w == "class")) {
      inDecl = (w == "let" || w == "const" || w == "var");
      binding = true;
      bindDepth = 0;
    }
    afterDot = false;
  });
  return found;
}

// The one argument-list grammar (plan P2-06; design T1 ArgList).
struct JsArgItem {
  enum K : u8 { Positional, Named, Shorthand, Spread } k = Positional;
  u32 start = 0, end = 0;  // the item, blanks and comments trimmed
};
struct JsArgList {
  enum Form : u8 { Empty, Positional, Named, Mixed } form = Empty;
  bool hasPositional = false;
  bool hasShorthand = false;
  bool hasSpread = false;
  std::vector<JsArgItem> items;
};
inline JsArgList jsArgList(std::string_view s) {
  JsArgList r;
  std::vector<std::pair<u32, u32>> parts;
  u32 start = 0;
  jsTokens(s, [&](char k, u32 a, u32, int depth) {
    if (k == 'p' && depth == 0 && s[a] == ',') {
      parts.push_back({start, a});
      start = a + 1;
    }
  });
  parts.push_back({start, (u32)s.size()});
  auto skip = [&](u32 p, u32 e) {
    while (p < e) {
      if (s[p] == ' ' || s[p] == '\t' || s[p] == '\n' || s[p] == '\r') p++;
      else if (p + 1 < e && s[p] == '/' && s[p + 1] == '*') {
        p += 2;
        while (p + 1 < e && !(s[p] == '*' && s[p + 1] == '/')) p++;
        p = std::min(e, p + 2);
      } else if (p + 1 < e && s[p] == '/' && s[p + 1] == '/') {
        while (p < e && s[p] != '\n') p++;
      } else break;
    }
    return p;
  };
  bool named = false, positional = false;
  for (auto [a, b] : parts) {
    u32 p = skip(a, b), e = b;
    if (p >= e) continue;
    while (e > p && (s[e - 1] == ' ' || s[e - 1] == '\t' || s[e - 1] == '\n' || s[e - 1] == '\r')) e--;
    JsArgItem it;
    it.start = p;
    it.end = e;
    u32 q = p;
    if (s.substr(p, 3) == "...") {
      it.k = JsArgItem::Spread;
      r.hasSpread = true;
    } else {
      if (isIdentStart(s[q])) {
        while (q < e && isIdentCont(s[q])) q++;
      } else if (s[q] == '"' || s[q] == '\'') {
        const char quote = s[q++];
        while (q < e && s[q] != quote) q += (s[q] == '\\' && q + 1 < e) ? 2 : 1;
        q = std::min(e, q + 1);
      } else if (s[q] >= '0' && s[q] <= '9') {
        while (q < e && (isIdentCont(s[q]) || s[q] == '.')) q++;
      } else if (s[q] == '[') {
        JsScan c = scanJs(s.substr(0, e), q, true);
        q = c.ok ? c.end : q;
      }
      u32 c = skip(q, e);
      if (q > p && c < e && s[c] == ':' && !(c + 1 < e && s[c + 1] == ':')) {
        it.k = JsArgItem::Named;
      } else if (c == e && q > p && isIdentStart(s[p]) && !jsReservedWord(s.substr(p, q - p))) {
        it.k = JsArgItem::Shorthand;
        it.end = q;
        r.hasShorthand = true;
      } else {
        it.k = JsArgItem::Positional;
        r.hasPositional = true;
      }
    }
    named = named || it.k == JsArgItem::Named;
    positional = positional || it.k == JsArgItem::Positional;
    r.items.push_back(it);
  }
  r.form = r.items.empty() ? JsArgList::Empty
           : named && positional ? JsArgList::Mixed
           : named ? JsArgList::Named
                   : JsArgList::Positional;
  return r;
}

inline std::string jsNamedFixit(std::string_view s, const JsArgList& l) {
  std::string out = "(";
  for (size_t k = 0; k < l.items.size(); k++) {
    const JsArgItem& it = l.items[k];
    std::string_view t = s.substr(it.start, it.end - it.start);
    if (k) out += ", ";
    if (it.k == JsArgItem::Shorthand) out += std::string(t) + ": " + std::string(t);
    else if (it.k == JsArgItem::Positional) out += "name: " + std::string(t);
    else out += t;
  }
  return out + ")";
}

}  // namespace tsr
