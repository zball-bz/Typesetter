// libFuzzer target: Full post-ops C++ typeset pipeline through Paint + Paginate + RenderResult.
#include <algorithm>
#include <cstddef>
#include <cstdint>

#include "../src/api/driver.h"

using namespace tsr;

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size) {
  const size_t n = std::min<size_t>(size, 32768);
  Doc doc;
  doc.cfg.widthPx = (n & 1) ? 200.0 : 360.0;
  doc.cfg.baseSizePx = 16.0;
  if (!doc.ingest(data, n)) return 0;
  (void)doc.renderFallback();
  if (!driveToCompletion(doc, mockProviders(), 8)) return 0;
  (void)doc.render();
  (void)doc.renderPaged(260.0);
  (void)doc.renderResult(nullptr, 0);
  return 0;
}
