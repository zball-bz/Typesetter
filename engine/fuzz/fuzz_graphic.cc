// libFuzzer target for declarative graphic spec parsing, label layout, and SVG serialization.
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

#include "../src/graphic/graphic.h"

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size) {
  std::string_view input(reinterpret_cast<const char*>(data), size);
  tsr::GraphicSpec spec;
  std::string err;
  if (!tsr::parseGraphicSpec(input, 320.0, 180.0, 32, spec, err)) return 0;

  std::vector<tsr::GLabelMetric> metrics(spec.labels.size());
  for (size_t i = 0; i < metrics.size(); i++) {
    metrics[i].contentW = 24.0 + (double)(i % 7) * 8.0;
    metrics[i].contentH = 14.0;
    metrics[i].firstAsc = 11.0;
  }
  std::vector<tsr::GResolvedLabel> resolved;
  tsr::resolveGraphicLabels(spec, metrics, resolved);

  std::string svg;
  tsr::writeGraphicSvg(svg, spec, &resolved, "fuzz-g0", "fuzz alt <\"&>");
  // Security invariants: no raw script/event/external url injection in serialized SVG
  if (svg.find("<script") != std::string::npos || svg.find("javascript:") != std::string::npos ||
      svg.find("onload=") != std::string::npos) {
    __builtin_trap();
  }
  return 0;
}
