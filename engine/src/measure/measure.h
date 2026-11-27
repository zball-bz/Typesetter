// Metric store + request building (document-model §6.3/§7). Widths are
// quantized on ingestion: ceil to su + epsilon (the §7 ε policy as arithmetic).
#pragma once
#include <algorithm>
#include <cmath>
#include <cstdlib>
#include "../api/config.h"
#include "../model/style.h"
#include "face.h"

namespace tsr {

struct VMet {
  Su ascent = 0, descent = 0;
  bool have = false;
};

struct WordMet {
  Su su;      // quantized: ceil + ε — feeds the breaker (overflow safety)
  double px;  // raw — feeds justification arithmetic (document-model §6.1)
};

// Where a document's store looks a missing answer up before its host is
// asked (plan P1-21: the Session, content-keyed): a hit is copied in.
struct MetricBacking {
  virtual ~MetricBacking() = default;
  virtual bool width(FaceId f, StrRef s, double& px) const = 0;
  virtual bool vmet(FaceId f, double& asc, double& desc) const = 0;
  virtual bool ink(FaceId f, double& asc, double& desc) const = 0;
};

// Answers keyed by (string, face): a style query resolves its face first
// (plan P1-04), so paint-only variants of a style never re-request widths.
class MetricStore {
 public:
  void bind(FaceTable* faces) { faces_ = faces; }
  void bindBacking(const MetricBacking* b) { backing_ = b; }
  // 32 bits each: no aliasing below 4G strings / faces
  static u64 key(StrRef s, FaceId f) { return ((u64)s << 32) | f; }
  FaceId faceOf(StyleId st) const { return faces_->faceOf(st); }
  bool hasFaceWord(StrRef s, FaceId f) const { return find(s, f) != nullptr; }
  bool hasWord(StrRef s, StyleId st) const { return hasFaceWord(s, faceOf(st)); }
  // Pure read-only lookup for reentrant Paginate running headers (never touches FaceTable or backing).
  bool peekFaceWordPx(StrRef s, FaceId f, double& pxOut) const {
    if (!s || f == ~0u) return false;
    if (const double* px = findLocal(s, f)) {
      pxOut = *px;
      return true;
    }
    return false;
  }
  // the store keeps raw px (plan P1-19: answers are the host's, quantization
  // is Measure's): ceil to su + the per-word ε of the Measure stage
  WordMet word(StrRef s, StyleId st) const {
    const double* px = find(s, faceOf(st));
    if (!px) std::abort();  // precondition: hasWord
    return {suCeilPx(*px) + epsilon_, *px};
  }
  void setEpsilon(Su eps) {
    if (eps != epsilon_) {
      epsilon_ = eps;
      ++metricGen_;
    }
  }
  u64 metricGen() const { return metricGen_; }
  // host metrics are clamped to a finite, representable range (plan P0-11):
  // NaN or 1e300 would overflow the su conversion
  static double hostPx(double px) { return std::isfinite(px) ? std::clamp(px, 0.0, 1e6) : 0.0; }
  void provideWord(StrRef s, FaceId f, double px) {
    px = hostPx(px);
    if (double* w = const_cast<double*>(findLocal(s, f))) {
      if (*w != px) {
        *w = px;
        ++metricGen_;
      }
      return;
    }
    if (s >= head_.size()) head_.resize((size_t)s + 1, 0);
    slots_.push_back({f, head_[s], px});
    head_[s] = (u32)slots_.size();
    ++metricGen_;
  }
  bool hasFaceVmet(FaceId f) const {
    if (f < vmets_.size() && vmets_[f].have) return true;
    double a, d;
    if (!backing_ || !backing_->vmet(f, a, d)) return false;
    const_cast<MetricStore*>(this)->provideVmet(f, a, d);  // copied in
    return true;
  }
  bool hasVmet(StyleId st) const { return hasFaceVmet(faceOf(st)); }
  const VMet& vmet(StyleId st) const { return vmets_[faceOf(st)]; }
  void provideVmet(FaceId f, double ascentPx, double descentPx) {
    if (vmets_.size() <= f) vmets_.resize(f + 1);
    const Su a = suRoundPx(hostPx(ascentPx)), d = suRoundPx(hostPx(descentPx));
    if (!vmets_[f].have || vmets_[f].ascent != a || vmets_[f].descent != d) {
      vmets_[f] = {a, d, true};
      ++metricGen_;
    }
  }
  // (plan P5-01; D-M03) a face's reference ink (fontInk): kept like vmet
  bool hasFaceInk(FaceId f) const {
    if (f < inks_.size() && inks_[f].have) return true;
    double a, d;
    if (!backing_ || !backing_->ink(f, a, d)) return false;
    const_cast<MetricStore*>(this)->provideInk(f, a, d);
    return true;
  }
  bool hasInk(StyleId st) const { return hasFaceInk(faceOf(st)); }
  const VMet& ink(StyleId st) const { return inks_[faceOf(st)]; }
  void provideInk(FaceId f, double ascentPx, double descentPx) {
    if (inks_.size() <= f) inks_.resize(f + 1);
    const Su a = suRoundPx(hostPx(ascentPx)), d = suRoundPx(hostPx(descentPx));
    if (!inks_[f].have || inks_[f].ascent != a || inks_[f].descent != d) {
      inks_[f] = {a, d, true};
      ++metricGen_;
    }
  }
  void invalidate() {
    head_.clear();
    slots_.clear();
    vmets_.clear();
    inks_.clear();
    ++metricGen_;
  }

 private:
  // words by string: StrRefs are dense interner ids (host answers are
  // interned engine-side), and a string is measured in few faces — a slot
  // chain per string replaces a hash lookup on the measure loop's hot path
  struct Slot {
    FaceId face;
    u32 next;  // 1 + the next slot of this string, 0 = none
    double px;
  };
  const double* findLocal(StrRef s, FaceId f) const {
    if (s < head_.size())
      for (u32 i = head_[s]; i; i = slots_[i - 1].next)
        if (slots_[i - 1].face == f) return &slots_[i - 1].px;
    return nullptr;
  }
  const double* find(StrRef s, FaceId f) const {
    if (const double* px = findLocal(s, f)) return px;
    double px;
    if (!backing_ || !backing_->width(f, s, px)) return nullptr;
    MetricStore* self = const_cast<MetricStore*>(this);  // a backing hit is copied in
    self->provideWord(s, f, px);
    return &self->slots_.back().px;
  }
  FaceTable* faces_ = nullptr;
  const MetricBacking* backing_ = nullptr;
  std::vector<u32> head_;  // per string: 1 + its first slot, 0 = none
  std::vector<Slot> slots_;
  std::vector<VMet> vmets_, inks_;
  Su epsilon_ = 1;
  u64 metricGen_ = 0;
};

struct MeasureItem {
  StrRef str;
  FaceId face;
};
struct MeasureRequest {
  std::vector<FaceId> vmetFaces;
  std::vector<MeasureItem> words;
  std::vector<FaceId> inkFaces;  // (plan P5-01) fontInk
  bool empty() const { return vmetFaces.empty() && words.empty() && inkFaces.empty(); }
};

// What a pass that needs text metrics before Measure reads them through
// (plan P1-20; design T9 A1 need()): the store, and where to record what is
// still missing — the pass defers on it, nothing re-runs the document.
struct MeasureNeeds {
  const MetricStore* metrics = nullptr;
  StyleTable* styles = nullptr;
  Interner* strs = nullptr;
  double docBasePx = 0;                 // Config::baseSizePx (style ids scale on it)
  std::vector<MeasureItem>* missing = nullptr;
  // (plan P5-01; D-M03, math.referenceInk) a run's extents are its style's
  // reference ink (fontInk), not its line metrics
  bool referenceInk = false;
};

// The measurement description of a face (for the JS measurer and the mock).
struct StyleDesc {
  std::string family;
  double sizePx;
  int weight;
  bool italic;
};
inline StyleDesc describeFace(const FaceTable& faces, FaceId f) {
  const FaceKey& k = faces.get(f);
  return {std::string(faces.family(f)), k.sizePx, k.weight, k.italic != 0};
}

}  // namespace tsr
