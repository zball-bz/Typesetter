// Two-tier math layout cache (Phase 3A Step 5):
// - DocMathCache (Tier A): document-scoped cache of laid-out MathBox trees
//   in Doc::mathArena, invalidated on metricGen or StyleId changes when text-font
//   metrics were used.
// - SessionMathCache (Tier B): process/session-scoped pointer-free LRU cache
//   of pure-math formulas (no text-font metrics), bounded by memory budget and
//   entry count.
#pragma once
#include <list>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

#include "../support/hash128.h"
#include "../support/support.h"
#include "font.h"
#include "math.h"

namespace tsr {

enum class MathCacheMode : u8 { FormulaInline, FormulaDisplay, SegmentsInline, SegmentsDisplay, Rows };

struct CachedMathDiag {
  Sev sev = Sev::Warning;
  const char* code = "";
  std::string msg;
};

struct MathCacheCtx {
  Arena* irScratch = nullptr;
  class DocMathCache* doc = nullptr;
  class SessionMathCache* session = nullptr;
};

Key128 mathCacheBaseKey(MathCacheMode mode, std::string_view src, double sizePx, Key128 fontChainHash,
                        Key128 declDigest, bool referenceInk, bool estimated,
                        const MathBreaks* breaks = nullptr);

MathBox* cloneMathBox(const MathBox* src, Arena& dst);

void replayMathDiags(const std::vector<CachedMathDiag>& saved, DiagSink& diags, Span span);

class DocMathCache {
 public:
  static constexpr size_t kMaxEntries = 4096;
  struct Stats {
    u64 hits = 0;
    u64 misses = 0;
  } stats;

  void clear();
  size_t size() const { return entries_.size(); }

  const MathBox* findFormula(const Key128& baseKey, bool display, StyleId textStyle, u64 metricGen,
                             std::vector<CachedMathDiag>& diags);
  void putFormula(const Key128& baseKey, bool display, MathBox* box, bool usedTextMetrics, StyleId textStyle,
                  u64 metricGen, std::vector<CachedMathDiag> diags);

  bool findSegments(const Key128& baseKey, bool display, StyleId textStyle, u64 metricGen, std::vector<MathSeg>& out,
                    std::vector<CachedMathDiag>& diags);
  void putSegments(const Key128& baseKey, bool display, std::vector<MathSeg> segs, bool usedTextMetrics,
                   StyleId textStyle, u64 metricGen, std::vector<CachedMathDiag> diags);

  bool findRows(const Key128& baseKey, StyleId textStyle, u64 metricGen, MathRows& out,
                std::vector<CachedMathDiag>& diags);
  void putRows(const Key128& baseKey, MathRows rows, bool usedTextMetrics, StyleId textStyle, u64 metricGen,
               std::vector<CachedMathDiag> diags);

 private:
  struct Entry {
    MathCacheMode mode = MathCacheMode::FormulaInline;
    bool usedTextMetrics = false;
    u64 metricGen = 0;
    MathBox* formula = nullptr;
    std::vector<MathSeg> segs;
    MathRows rows;
    std::vector<CachedMathDiag> diags;
  };
  static Key128 textKey(const Key128& baseKey, StyleId textStyle);
  const Entry* lookup(const Key128& baseKey, MathCacheMode mode, StyleId textStyle, u64 metricGen);
  void insert(const Key128& baseKey, Entry&& e, StyleId textStyle);

  std::unordered_map<Key128, Entry, Key128Hash> entries_;
};

class SessionMathCache {
 public:
  static constexpr size_t kMaxEntries = 4096;
  struct Stats {
    u64 hits = 0;
    u64 misses = 0;
  } stats;

  void setBudget(size_t bytes) {
    budgetBytes_ = bytes;
    evict();
  }
  size_t bytes() const { return bytes_ + (index_.bucket_count() <= 1 ? 0 : index_.bucket_count() * sizeof(void*)); }
  size_t size() const { return lru_.size(); }
  void clear();

  MathBox* findFormula(const Key128& baseKey, bool display, const MathFont* const* chain, size_t nChain, Arena& arena,
                       Interner& strs, std::vector<CachedMathDiag>& diags);
  void putFormula(const Key128& baseKey, bool display, const MathBox* box, const Interner& strs,
                  const MathFont* const* chain, size_t nChain, const std::vector<CachedMathDiag>& diags);

  bool findSegments(const Key128& baseKey, bool display, const MathFont* const* chain, size_t nChain, Arena& arena,
                    Interner& strs, std::vector<MathSeg>& out, std::vector<CachedMathDiag>& diags);
  void putSegments(const Key128& baseKey, bool display, const std::vector<MathSeg>& segs, const Interner& strs,
                   const MathFont* const* chain, size_t nChain, const std::vector<CachedMathDiag>& diags);

  bool findRows(const Key128& baseKey, const MathFont* const* chain, size_t nChain, Arena& arena, Interner& strs,
                MathRows& out, std::vector<CachedMathDiag>& diags);
  void putRows(const Key128& baseKey, const MathRows& rows, const Interner& strs, const MathFont* const* chain,
               size_t nChain, const std::vector<CachedMathDiag>& diags);

 private:
  struct FlatBox {
    MathKind kind = MathKind::HBox;
    u8 cls = 0, firstCls = 0, lastCls = 0;
    u8 scripted = 0;
    u16 fontChainIdx = 0;
    Su w = 0, asc = 0, desc = 0, italic = 0, topAccent = 0;
    Su lineAsc = 0, lineDesc = 0;
    Su coreAsc = 0, coreDesc = 0, reachAsc = 0, reachDesc = 0;
    float px = 0;
    u32 textOff = 0, textLen = 0;
    u32 kid0 = 0, kidN = 0;
  };
  struct FlatKid {
    Su dx = 0, dy = 0;
    u32 boxIdx = 0;
  };
  struct FlatSeg {
    u32 rootBox = 0;
    Su glueBefore = 0;
    float penalty = 0;
  };
  struct FlatCell {
    u32 rootBox = 0;
    Su lead = 0;
  };
  struct Entry {
    Key128 key;
    MathCacheMode mode = MathCacheMode::FormulaInline;
    size_t bytes = 0;
    u32 rootBox = 0;
    Su em = 0;
    std::vector<FlatBox> boxes;
    std::vector<FlatKid> kids;
    std::string textPool;
    std::vector<FlatSeg> segs;
    std::vector<FlatCell> cells;
    std::vector<u32> rowStarts;
    std::vector<CachedMathDiag> diags;
  };

  static bool serializeBox(const MathBox* src, const Interner& strs, const MathFont* const* chain, size_t nChain,
                           Entry& dst, u32& outIdx);
  static MathBox* materializeBoxes(const Entry& e, const MathFont* const* chain, size_t nChain, Arena& arena,
                                   Interner& strs, std::vector<MathBox*>& nodes);
  void putEntry(Entry&& e);
  void evict();

  std::list<Entry> lru_;
  std::unordered_map<Key128, std::list<Entry>::iterator, Key128Hash> index_;
  size_t budgetBytes_ = 8u << 20;
  size_t bytes_ = 0;
};

}  // namespace tsr
