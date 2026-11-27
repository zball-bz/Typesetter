#pragma once
#include "../ast/ast.h"
#include "lower.h"

namespace tsr {

// A compiled document (plan P2-02; docs/lowering-design.md): the markup as a
// LowerProgram of constructor calls, and the hole body — the user's
// JavaScript only (empty when the document has none).
struct Lowered {
  std::string program;
  std::string js;
};

struct CodegenOptions {
  bool safe = false;  // trust: 'safe' — reject JS holes/statements cleanly with unsafe-script
};

// AST -> LowerProgram + JS body. runtime/src/shared/lower.mjs runs the
// program; spans ride on its ops (SPAN at execution).
Lowered codegen(const AstNode* doc, const SourceText& src, const Interner& strs,
                CodegenOptions opts = {}, DiagSink* diags = nullptr);

// Fragments (plan P2-13; docs/lowering-design.md §6): markup parsed at run
// time — m`…`, m.parse, ctx.m.parse, a code block's sidecar notes — as one
// LowerProgram the same interpreter runs.
struct FragmentText {
  std::string text;
  u32 base = 0;
};
Lowered codegenFragments(const std::vector<FragmentText>& texts, const Span* clamp);

// tsr2_fragments' wire form. Request: [u32 n][u8 clamped][u32 s][u32 e],
// then per text [u32 base][u32 len][len bytes] (u32 little-endian).
struct FragmentRequest {
  std::vector<FragmentText> texts;
  bool clamped = false;
  Span clamp;
};
bool decodeFragmentRequest(std::string_view bytes, FragmentRequest& out);
std::string runFragmentRequest(std::string_view request);

}  // namespace tsr
