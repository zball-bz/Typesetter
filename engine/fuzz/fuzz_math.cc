// libFuzzer target: math parser, IR expander, box layouter, segmenter, and HTML writer.
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>

#include "../src/math/env.h"
#include "../src/math/ir.h"
#include "../src/math/math.h"
#include "../src/render/math_html.h"

using namespace tsr;

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size) {
  const size_t n = std::min<size_t>(size, 4096);
  std::string_view src(reinterpret_cast<const char*>(data), n);

  MathEnv env;
  Arena envArena;
  Interner envStrs{envArena};
  DiagSink envDiags;
  std::vector<Decl> decls;
  auto declId = [](std::string_view name) -> u16 {
    for (u16 i = 1; i < DECL_COUNT; i++)
      if (kDecls[i].name && kDecls[i].name == name) return i;
    return 0;
  };
  {
    Decl d;
    d.type = declId("math.op");
    d.flowIndex = 0;
    d.name = envStrs.intern("colim");
    d.args.push_back({ArgK::ext, ArgTag::Str, 0.0, envStrs.intern("display"), envStrs.intern("limits")});
    decls.push_back(std::move(d));
  }
  {
    Decl d;
    d.type = declId("math.fn");
    d.flowIndex = 0;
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
      MathIR ir = parseMath(src, arena, sc);
      (void)dumpMathIR(ir, src);
      MathBox* mb = layoutMathFormula(src, display, 16.0, arena, strs, diags, Span{0, (u32)n}, nullptr, true, sc);
      if (!mb) __builtin_trap();
      (void)dumpMathBox(mb, strs);
      std::string html;
      MathSpanOpts o;
      o.display = display;
      o.label = true;
      o.span = Span{0, (u32)n};
      writeMathSpan(html, mb, src, strs, o);
    }
    Arena segArena;
    Interner segStrs{segArena};
    DiagSink segDiags;
    (void)layoutMathSegments(src, false, 16.0, segArena, segStrs, segDiags, Span{0, (u32)n}, br, nullptr, true, sc);
  }
  return 0;
}
