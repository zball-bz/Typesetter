// Op buffer decoding (document-model §4). The writer lives in runtime JS.
#pragma once
#include <deque>

#include "../support/support.h"
#include "schema.gen.h"

namespace tsr {

enum class Op : u8 {
#define OP(n, c) n = c,
#define KIND(n, c)
#define ARGK(e, n, c)
#include "ops.def"
#undef OP
#undef KIND
#undef ARGK
};

enum class Kind : u16 {
#define OP(n, c)
#define KIND(n, c) n = c,
#define ARGK(e, n, c)
#include "ops.def"
#undef OP
#undef KIND
#undef ARGK
};

enum class ArgK : u16 {
#define OP(n, c)
#define KIND(n, c)
#define ARGK(e, n, c) e = c,
#include "ops.def"
#undef OP
#undef KIND
#undef ARGK
};

const char* kindName(Kind k);
const char* argName(ArgK a);

enum class ArgTag : u8 { Null = 0, Bool = 1, Num = 2, Str = 3, Node = 4 };
struct ArgVal {
  ArgK key;
  ArgTag tag;
  double num = 0;   // Bool: 0/1; Num: value
  u32 ref = 0;      // Str: StrRef (raw-buffer index); Node: node id
  u32 name = 0;     // ArgK::ext (plan P2-05): the EXT name (a StrRef)
};

constexpr u32 kNoAlias = 0xFFFFFFFFu;

struct RawNode {
  Kind kind;
  Span span;                 // set by SPAN ops; default empty (synthetic)
  u32 alias = kNoAlias;      // AT (plan P2-04): an occurrence of node `alias`,
                             // instantiated with this node's span at its root
  std::vector<u32> rawmap;   // RAWMAP (plan P2-04): a text's cooked→raw
                             // breakpoints, (cooked, raw − span start) pairs
  StrRef str = 0;            // MAKE_TEXT payload (raw-buffer string index)
  bool isText = false;
  std::vector<ArgVal> args;
  std::vector<u32> children;
};

struct SchedItem {
  Op op;          // EMIT | STYLE_PUSH | STYLE_POP_TO
  u32 a = 0;      // EMIT: node id; STYLE_PUSH: its delta node (plan P2-08:
                  // a childless styled node); STYLE_POP_TO: height
};

// Decoded, validated buffer. Strings live in the buffer's own table; the
// model instantiation re-interns what it keeps.
// a DECL op (plan P2-05; D-I07): its type (kDecls), span, flow position (the
// EMITs before it), attributes (name, EXT data) and template node ids
struct RawDecl {
  u16 type = 0;
  u32 declId = 0;
  Span span;
  u32 flowIndex = 0;
  std::vector<ArgVal> args;
  std::vector<u32> templates;
};

struct RawSetting {
  u8 tier = 0;  // 0: template, 1: doc
  StrRef json = 0;
  Span span;
};

struct RawFont {
  StrRef family = 0, src = 0, weight = 0, style = 0, role = 0, metricsUrl = 0;
  Span span;
};

struct RawToken {
  u8 tier = 0;  // 0: template, 1: doc
  StrRef name = 0, value = 0;
  Span span;
};

struct RawNodeSource {
  u32 sourceId = 0;
  StrRef uri = 0;
  Span callSite;
};

struct RawOps {
  std::vector<std::string_view> strings;  // views into `blob` (and `extra`)
  size_t nWireStrings = 0;                // wire string count frozen before op decode
  std::string blob;
  std::deque<std::string> extra;          // strings the reader synthesizes (error messages)
  std::vector<RawNode> nodes;
  std::vector<SchedItem> sched;
  std::vector<RawDecl> decls;
  std::vector<RawSetting> settings;
  std::vector<RawFont> fonts;
  std::vector<RawToken> tokens;
  std::unordered_map<u32, RawNodeSource> nodeSources;
  u8 version = 0;  // the buffer's version byte (within OPS_MIN_COMPAT..OPS_VERSION)
  bool ok = false;
};

inline const RawNode& resolveAlias(const RawOps& r, u32 id) {
  const RawNode& n = r.nodes[id];
  return n.alias != kNoAlias ? r.nodes[n.alias] : n;
}

bool validCssTokenName(std::string_view name);
bool validCssTokenValue(std::string_view value);

// Decodes IN PLACE into `out` (out is reset first). The strings are views
// into out.blob — decoding into the final home avoids dangling views when a
// short blob would sit in std::string's SSO buffer (a returned/moved RawOps
// would carry views into the moved-from object).
void decodeOps(const u8* buf, size_t len, RawOps& out, DiagSink& diags);
// a styled attribute's value from outside a buffer (plan P3-01: rules in
// JSON) through the same domain check — `text`: a Str value's string;
// numbers are clamped like the reader's; false = drop it (`why`)
bool checkStyledValue(ArgVal& a, std::string_view text, std::string& why);
// a style attribute's value domain (Dom::Delta: none such) — a value read as
// text (a rule naming a setting) takes its tag from it (plan P3-02)
Dom styledDom(ArgK k);
std::string dumpOps(const RawOps& r);

}  // namespace tsr
