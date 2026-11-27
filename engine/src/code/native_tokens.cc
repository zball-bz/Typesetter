// Native token provider (plan P1-03 moved it from engine/test into the
// engine's native build): statically linked tree-sitter + grammars, the same
// parse tables the web side modules are compiled from — highlight goldens
// are therefore byte-deterministic (code-design.md §2).
#include "native_tokens.h"

#include <tree_sitter/api.h>

#include <algorithm>
#include <memory>
#include <unordered_map>

#include "native_queries.gen.h"

namespace tsr {

namespace {
const NativeGrammar* nativeGrammar(std::string_view lang) {
  for (const NativeGrammar& g : kNativeGrammars)
    if (g.name == lang) return &g;
  return nullptr;
}

using QueryPtr = std::unique_ptr<TSQuery, decltype(&ts_query_delete)>;

struct NativeTokenCache {
  std::unique_ptr<TSParser, decltype(&ts_parser_delete)> parser{ts_parser_new(), ts_parser_delete};
  std::unique_ptr<TSQueryCursor, decltype(&ts_query_cursor_delete)> cursor{ts_query_cursor_new(), ts_query_cursor_delete};
  std::unordered_map<const NativeGrammar*, QueryPtr> queries;

  const TSQuery* queryFor(const NativeGrammar* g) {
    auto it = queries.find(g);
    if (it != queries.end()) return it->second.get();
    uint32_t eo = 0;
    TSQueryError et;
    QueryPtr q(ts_query_new(g->language(), g->query.data(), (uint32_t)g->query.size(), &eo, &et), ts_query_delete);
    const TSQuery* raw = q.get();
    queries.emplace(g, std::move(q));
    return raw;
  }
};

// the text predicates of the match's pattern hold
bool predicatesHold(const TSQuery* q, const TSQueryMatch& m, std::string_view body) {
  uint32_t n = 0;
  const TSQueryPredicateStep* st = ts_query_predicates_for_pattern(q, m.pattern_index, &n);
  auto str = [&](uint32_t id) {
    uint32_t len = 0;
    const char* s = ts_query_string_value_for_id(q, id, &len);
    return std::string_view(s, len);
  };
  auto text = [&](const TSQueryPredicateStep& a, std::string_view& out) {
    if (a.type == TSQueryPredicateStepTypeString) {
      out = str(a.value_id);
      return true;
    }
    for (u16 i = 0; i < m.capture_count; i++)
      if (m.captures[i].index == a.value_id) {
        const u32 s = ts_node_start_byte(m.captures[i].node), e = ts_node_end_byte(m.captures[i].node);
        out = body.substr(s, e - s);
        return true;
      }
    return false;
  };
  for (uint32_t i = 0; i < n;) {
    uint32_t j = i;
    while (j < n && st[j].type != TSQueryPredicateStepTypeDone) j++;
    if (j > i && st[i].type == TSQueryPredicateStepTypeString) {
      const std::string_view name = str(st[i].value_id);
      std::string_view subject;
      const bool has = j - i >= 2 && text(st[i + 1], subject);
      if ((name == "eq?" || name == "not-eq?") && has && j - i == 3) {
        std::string_view other;
        if (text(st[i + 2], other) && (subject == other) != (name == "eq?")) return false;
      } else if ((name == "any-of?" || name == "not-any-of?") && has) {
        bool in = false;
        for (uint32_t k = i + 2; k < j && !in; k++) {
          std::string_view v;
          in = text(st[k], v) && v == subject;
        }
        if (in != (name == "any-of?")) return false;
      }
    }
    i = j + 1;
  }
  return true;
}
}  // namespace

std::vector<CodeToken> nativeTokens(std::string_view lang, std::string_view body) {
  std::vector<CodeToken> out;
  const NativeGrammar* g = nativeGrammar(lang);
  if (!g) return out;
  thread_local NativeTokenCache cache;
  if (!cache.parser || !cache.cursor) return out;
  if (!ts_parser_set_language(cache.parser.get(), g->language())) return out;
  std::unique_ptr<TSTree, decltype(&ts_tree_delete)> tree(
      ts_parser_parse_string(cache.parser.get(), nullptr, body.data(), (uint32_t)body.size()), ts_tree_delete);
  if (!tree) return out;
  const TSQuery* q = cache.queryFor(g);
  if (!q) return out;

  struct Cap { u32 s, e, pat; int tag; };
  std::vector<Cap> caps;
  ts_query_cursor_exec(cache.cursor.get(), q, ts_tree_root_node(tree.get()));
  TSQueryMatch m;
  while (ts_query_cursor_next_match(cache.cursor.get(), &m)) {
    if (!predicatesHold(q, m, body)) continue;
    for (u16 i = 0; i < m.capture_count; i++) {
      const TSQueryCapture& c = m.captures[i];
      uint32_t len = 0;
      const char* nm = ts_query_capture_name_for_id(q, c.index, &len);
      int tag = tokenTagFromCapture(std::string_view(nm, len));
      if (tag < 0) continue;
      caps.push_back({ts_node_start_byte(c.node), ts_node_end_byte(c.node), m.pattern_index, tag});
    }
  }
  std::stable_sort(caps.begin(), caps.end(), [](const Cap& a, const Cap& b) {
    return a.s != b.s ? a.s < b.s : a.pat < b.pat;
  });
  u32 covered = 0;
  for (const Cap& c : caps) {
    if (c.s < covered || c.e <= c.s) continue;
    out.push_back({c.s, c.e, (u8)c.tag});
    covered = c.e;
  }
  return out;
}

}  // namespace tsr
