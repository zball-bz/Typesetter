// libFuzzer target: semantics Registry JSON decoder + Cascade rule parser & fold.
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <string_view>

#include "../src/elements/registry.h"
#include "../src/model/cascade.h"

using namespace tsr;

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size) {
  const size_t n = std::min<size_t>(size, 65536);
  std::string_view all(reinterpret_cast<const char*>(data), n);
  const size_t sep = all.find('\0');
  const std::string_view regJson = all.substr(0, sep);
  const std::string_view rulesJson = sep == std::string_view::npos ? all : all.substr(sep + 1);

  std::string err;
  std::unique_ptr<Registry> reg = Registry::fromJson(regJson, err);
  if (reg) {
    (void)reg->reservedShape("fn-1");
    (void)reg->collector("toc");
  }

  Arena arena;
  Interner strs{arena};
  DiagSink diags;
  std::vector<StyleRule> rules = parseRules(rulesJson, strs, diags, "fuzz");
  Cascade cas(strs);
  cas.setBase({}, std::move(rules));
  RuleEnvId env = 0;
  if (!cas.baseRules().empty()) {
    env = cas.extend(env, cas.baseRules()[0]);
  }
  Styling st{};
  NodeProps np{};
  for (Kind k : {Kind::doc, Kind::para, Kind::heading, Kind::text}) {
    Cascade::NodeView view{k};
    cas.fold(st, np, view, env, {});
  }
  return 0;
}
