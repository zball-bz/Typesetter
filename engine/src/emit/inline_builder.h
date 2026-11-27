// Sub-components of the decomposed HlInline paragraph shaper (Spec 04 §1.1–1.2):
// - WordSegmenter: Latin/URL/hyphenation/NFC/emergency-break segmentation;
// - HListBuilder: carrier stream & run formation + kinsoku/punctuation emission;
// - LineBreakFinalizer: emits legal TeX HList respecting all 4 HList invariants.
#pragma once
#include <string_view>
#include <vector>

#include "inline_flattener.h"
#include "../hyphen/hyphen.h"

namespace tsr {

struct WordSegmenter {
  enum : u8 { kCutNone, kCutPoint, kCutExplicit, kCutEmergency };
  struct Cut {
    u32 at = 0, skip = 0;
    u8 kind = kCutNone;
  };

  std::vector<Cut> cuts;
  std::vector<u32> clus, bases, lower, pts, cand;
  StrRef dictLang = 0;
  const HyphenDict* dict = nullptr;
  bool dictSet = false;
};

struct HListBuilderState {
  Flow* cur = nullptr;
  HList list;
  std::vector<float> pend;
  std::vector<u8> gapKind;
  std::vector<u8> forbidGlue;  // true iff pend >= kPenInf must also block a following Glue(pend=0)
  bool single = false;
  StrRef anchorNext = 0;
  bool nowrap = false;
  bool noBreakNext = false;
  size_t collapsibleAt = ~(size_t)0;
  size_t glueBan = ~(size_t)0;
  u32 replaceSeq = 0;
  StyleId juBase = 0;
};

}  // namespace tsr
