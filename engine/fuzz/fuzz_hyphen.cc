// libFuzzer target: HyphenDict::compile and hyphenation trie lookup.
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

#include "../src/hyphen/hyphen.h"

using namespace tsr;

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size) {
  const size_t n = std::min<size_t>(size, 16384);
  std::string_view raw(reinterpret_cast<const char*>(data), n);
  const u8 lmin = n > 0 ? data[0] : 2;
  const u8 rmin = n > 1 ? data[1] : 2;
  std::string_view payload = n > 2 ? raw.substr(2) : std::string_view{};
  const size_t nul = payload.find('\0');
  const std::string_view patterns = payload.substr(0, nul);
  const std::string_view exceptions = nul == std::string_view::npos ? std::string_view{} : payload.substr(nul + 1);

  HyphenDict dict;
  std::string err;
  if (!HyphenDict::compile("zz", patterns, exceptions, lmin, rmin, "-", dict, err)) {
    if (err.empty()) __builtin_trap();
    return 0;
  }

  static const char* const kWords[] = {
      "", "a", "hyphenation", "internationalization", "\xC3\xBC\x62\x65\x72\x74\x72\x61\x67\x65\x6E",
  };
  std::vector<u32> cps, pts;
  for (const char* w : kWords) {
    cps.clear();
    pts.clear();
    const std::string_view sv(w);
    for (u32 i = 0; i < sv.size();) {
      const u32 cp = utf8Next(sv, i);
      (void)dict.has(cp);
      cps.push_back(cp);
    }
    dict.points(cps.data(), (u32)cps.size(), pts);
  }
  (void)dict.bytes();
  return 0;
}
