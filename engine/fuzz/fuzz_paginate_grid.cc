// libFuzzer target: Layout + Table Grid + Paginate across multiple sheet heights.
#include <algorithm>
#include <cstddef>
#include <cstdint>

#include "../src/api/driver.h"

using namespace tsr;

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size) {
  const size_t n = std::min<size_t>(size, 32768);
  Doc doc;
  doc.cfg.widthPx = (n & 1) ? 180.0 : 320.0;
  doc.cfg.baseSizePx = 16.0;
  if (!doc.ingest(data, n)) return 0;
  if (!driveToCompletion(doc, mockProviders(), 8)) return 0;
  (void)doc.renderPaged(180.0);
  (void)doc.renderPaged(420.0);
  return 0;
}
