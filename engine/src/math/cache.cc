#include "cache.h"

#include <cmath>

namespace tsr {

namespace {
double canonDouble(double v) {
  if (v == 0.0) return 0.0;
  if (std::isnan(v)) return std::numeric_limits<double>::quiet_NaN();
  return v;
}
}  // namespace

Key128 mathCacheBaseKey(MathCacheMode mode, std::string_view src, double sizePx, Key128 fontChainHash,
                        Key128 declDigest, bool referenceInk, bool estimated, const MathBreaks* breaks) {
  Hasher h;
  h.word(0x4D434B3100000000ull | ((u64)mode << 8) | (referenceInk ? 1u : 0u) | (estimated ? 2u : 0u));
  h.word(src.size());
  h.bytes(src.data(), src.size());
  h.dbl(canonDouble(sizePx));
  h.word(fontChainHash.lo);
  h.word(fontChainHash.hi);
  h.word(declDigest.lo);
  h.word(declDigest.hi);
  if (breaks) {
    for (double v : breaks->after) h.dbl(canonDouble(v));
    for (double v : breaks->before) h.dbl(canonDouble(v));
  }
  return h.done();
}

MathBox* cloneMathBox(const MathBox* src, Arena& dst) {
  if (!src) return nullptr;
  MathBox* b = dst.make<MathBox>();
  *b = *src;
  b->kids.clear();
  b->kids.reserve(src->kids.size());
  for (const MathKid& k : src->kids) b->kids.push_back({k.dx, k.dy, cloneMathBox(k.box, dst)});
  return b;
}

void replayMathDiags(const std::vector<CachedMathDiag>& saved, DiagSink& diags, Span span) {
  for (const CachedMathDiag& d : saved) diags.add(d.sev, d.code, span, d.msg);
}

// ---- Tier A: DocMathCache --------------------------------------------------

void DocMathCache::clear() { entries_.clear(); }

Key128 DocMathCache::textKey(const Key128& baseKey, StyleId textStyle) {
  Hasher h;
  h.word(0x544558544B455931ull);
  h.word(baseKey.lo);
  h.word(baseKey.hi);
  h.word(textStyle);
  return h.done();
}

const DocMathCache::Entry* DocMathCache::lookup(const Key128& baseKey, MathCacheMode mode, StyleId textStyle,
                                                u64 metricGen) {
  if (auto it = entries_.find(baseKey); it != entries_.end()) {
    const Entry& e = it->second;
    if (e.mode == mode && !e.usedTextMetrics) {
      ++stats.hits;
      return &e;
    }
  }
  if (auto it = entries_.find(textKey(baseKey, textStyle)); it != entries_.end()) {
    const Entry& e = it->second;
    if (e.mode == mode && e.usedTextMetrics && e.metricGen == metricGen) {
      ++stats.hits;
      return &e;
    }
  }
  ++stats.misses;
  return nullptr;
}

void DocMathCache::insert(const Key128& baseKey, Entry&& e, StyleId textStyle) {
  const Key128 k = e.usedTextMetrics ? textKey(baseKey, textStyle) : baseKey;
  if (entries_.size() >= kMaxEntries && !entries_.count(k)) entries_.clear();
  entries_[k] = std::move(e);
}

const MathBox* DocMathCache::findFormula(const Key128& baseKey, bool display, StyleId textStyle, u64 metricGen,
                                         std::vector<CachedMathDiag>& diags) {
  const Entry* e = lookup(baseKey, display ? MathCacheMode::FormulaDisplay : MathCacheMode::FormulaInline,
                          textStyle, metricGen);
  if (!e) return nullptr;
  diags = e->diags;
  return e->formula;
}

void DocMathCache::putFormula(const Key128& baseKey, bool display, MathBox* box, bool usedTextMetrics,
                              StyleId textStyle, u64 metricGen, std::vector<CachedMathDiag> diags) {
  Entry e;
  e.mode = display ? MathCacheMode::FormulaDisplay : MathCacheMode::FormulaInline;
  e.usedTextMetrics = usedTextMetrics;
  e.metricGen = metricGen;
  e.formula = box;
  e.diags = std::move(diags);
  insert(baseKey, std::move(e), textStyle);
}

bool DocMathCache::findSegments(const Key128& baseKey, bool display, StyleId textStyle, u64 metricGen,
                                std::vector<MathSeg>& out, std::vector<CachedMathDiag>& diags) {
  const Entry* e =
      lookup(baseKey, display ? MathCacheMode::SegmentsDisplay : MathCacheMode::SegmentsInline, textStyle, metricGen);
  if (!e) return false;
  out = e->segs;
  diags = e->diags;
  return true;
}

void DocMathCache::putSegments(const Key128& baseKey, bool display, std::vector<MathSeg> segs, bool usedTextMetrics,
                               StyleId textStyle, u64 metricGen, std::vector<CachedMathDiag> diags) {
  Entry e;
  e.mode = display ? MathCacheMode::SegmentsDisplay : MathCacheMode::SegmentsInline;
  e.usedTextMetrics = usedTextMetrics;
  e.metricGen = metricGen;
  e.segs = std::move(segs);
  e.diags = std::move(diags);
  insert(baseKey, std::move(e), textStyle);
}

bool DocMathCache::findRows(const Key128& baseKey, StyleId textStyle, u64 metricGen, MathRows& out,
                            std::vector<CachedMathDiag>& diags) {
  const Entry* e = lookup(baseKey, MathCacheMode::Rows, textStyle, metricGen);
  if (!e) return false;
  out = e->rows;
  diags = e->diags;
  return true;
}

void DocMathCache::putRows(const Key128& baseKey, MathRows rows, bool usedTextMetrics, StyleId textStyle,
                           u64 metricGen, std::vector<CachedMathDiag> diags) {
  Entry e;
  e.mode = MathCacheMode::Rows;
  e.usedTextMetrics = usedTextMetrics;
  e.metricGen = metricGen;
  e.rows = std::move(rows);
  e.diags = std::move(diags);
  insert(baseKey, std::move(e), textStyle);
}

// ---- Tier B: SessionMathCache ----------------------------------------------

void SessionMathCache::clear() {
  index_.clear();
  lru_.clear();
  bytes_ = 0;
}

void SessionMathCache::evict() {
  while (!lru_.empty() && (lru_.size() > kMaxEntries || bytes() > budgetBytes_)) {
    const Entry& tail = lru_.back();
    bytes_ = bytes_ >= tail.bytes ? bytes_ - tail.bytes : 0;
    index_.erase(tail.key);
    lru_.pop_back();
  }
  if (lru_.empty() && bytes() > budgetBytes_) decltype(index_)().swap(index_);
}

bool SessionMathCache::serializeBox(const MathBox* src, const Interner& strs, const MathFont* const* chain,
                                    size_t nChain, Entry& dst, u32& outIdx) {
  if (!src || src->font == kTextFont) return false;
  u16 chainIdx = 0;
  if (src->kind == MathKind::Glyph) {
    if (nChain > 0 && chain) {
      bool found = false;
      for (size_t i = 0; i < nChain; i++) {
        if (chain[i] == src->fontPtr) {
          chainIdx = (u16)i;
          found = true;
          break;
        }
      }
      if (!found) {
        if (!src->fontPtr || src->fontPtr == &embeddedMathFont()) chainIdx = 0;
        else return false;
      }
    } else if (src->fontPtr && src->fontPtr != &embeddedMathFont()) {
      return false;
    }
  }
  outIdx = (u32)dst.boxes.size();
  FlatBox fb;
  fb.kind = src->kind;
  fb.cls = src->cls;
  fb.firstCls = src->firstCls;
  fb.lastCls = src->lastCls;
  fb.scripted = src->scripted ? 1 : 0;
  fb.fontChainIdx = chainIdx;
  fb.w = src->w;
  fb.asc = src->asc;
  fb.desc = src->desc;
  fb.italic = src->italic;
  fb.topAccent = src->topAccent;
  fb.lineAsc = src->lineAsc;
  fb.lineDesc = src->lineDesc;
  fb.coreAsc = src->coreAsc;
  fb.coreDesc = src->coreDesc;
  fb.reachAsc = src->reachAsc;
  fb.reachDesc = src->reachDesc;
  fb.px = src->px;
  if (src->text) {
    const std::string_view sv = strs.get(src->text);
    fb.textOff = (u32)dst.textPool.size();
    fb.textLen = (u32)sv.size();
    dst.textPool.append(sv);
  }
  dst.boxes.push_back(fb);

  std::vector<FlatKid> localKids;
  localKids.reserve(src->kids.size());
  for (const MathKid& k : src->kids) {
    u32 childIdx = 0;
    if (!serializeBox(k.box, strs, chain, nChain, dst, childIdx)) return false;
    localKids.push_back({k.dx, k.dy, childIdx});
  }
  FlatBox& self = dst.boxes[outIdx];
  self.kid0 = (u32)dst.kids.size();
  self.kidN = (u32)localKids.size();
  dst.kids.insert(dst.kids.end(), localKids.begin(), localKids.end());
  return true;
}

MathBox* SessionMathCache::materializeBoxes(const Entry& e, const MathFont* const* chain, size_t nChain, Arena& arena,
                                            Interner& strs, std::vector<MathBox*>& nodes) {
  if (e.boxes.empty()) return nullptr;
  nodes.resize(e.boxes.size());
  for (size_t i = 0; i < e.boxes.size(); i++) {
    const FlatBox& fb = e.boxes[i];
    MathBox* b = arena.make<MathBox>();
    b->kind = fb.kind;
    b->cls = fb.cls;
    b->firstCls = fb.firstCls;
    b->lastCls = fb.lastCls;
    b->scripted = fb.scripted != 0;
    b->w = fb.w;
    b->asc = fb.asc;
    b->desc = fb.desc;
    b->italic = fb.italic;
    b->topAccent = fb.topAccent;
    b->lineAsc = fb.lineAsc;
    b->lineDesc = fb.lineDesc;
    b->coreAsc = fb.coreAsc;
    b->coreDesc = fb.coreDesc;
    b->reachAsc = fb.reachAsc;
    b->reachDesc = fb.reachDesc;
    b->px = fb.px;
    if (fb.kind == MathKind::Glyph) {
      const MathFont* mf =
          (chain && fb.fontChainIdx < nChain && chain[fb.fontChainIdx]) ? chain[fb.fontChainIdx] : &embeddedMathFont();
      b->font = mf->id;
      b->fontPtr = mf;
    }
    if (fb.textLen) b->text = strs.intern(std::string_view(e.textPool).substr(fb.textOff, fb.textLen));
    nodes[i] = b;
  }
  for (size_t i = 0; i < e.boxes.size(); i++) {
    const FlatBox& fb = e.boxes[i];
    nodes[i]->kids.reserve(fb.kidN);
    for (u32 k = 0; k < fb.kidN; k++) {
      const FlatKid& fk = e.kids[fb.kid0 + k];
      nodes[i]->kids.push_back({fk.dx, fk.dy, nodes[fk.boxIdx]});
    }
  }
  return nodes[0];
}

void SessionMathCache::putEntry(Entry&& e) {
  size_t b = sizeof(Entry) + e.boxes.capacity() * sizeof(FlatBox) + e.kids.capacity() * sizeof(FlatKid) +
             e.textPool.capacity() + e.segs.capacity() * sizeof(FlatSeg) + e.cells.capacity() * sizeof(FlatCell) +
             e.rowStarts.capacity() * sizeof(u32) + 96;
  for (const CachedMathDiag& d : e.diags) b += sizeof(CachedMathDiag) + d.msg.capacity();
  if (b > budgetBytes_) return;
  e.bytes = b;
  if (auto it = index_.find(e.key); it != index_.end()) {
    bytes_ = bytes_ >= it->second->bytes ? bytes_ - it->second->bytes : 0;
    *it->second = std::move(e);
    lru_.splice(lru_.begin(), lru_, it->second);
    bytes_ += lru_.front().bytes;
  } else {
    lru_.push_front(std::move(e));
    index_.emplace(lru_.front().key, lru_.begin());
    bytes_ += lru_.front().bytes;
  }
  evict();
}

MathBox* SessionMathCache::findFormula(const Key128& baseKey, bool display, const MathFont* const* chain,
                                       size_t nChain, Arena& arena, Interner& strs,
                                       std::vector<CachedMathDiag>& diags) {
  const MathCacheMode want = display ? MathCacheMode::FormulaDisplay : MathCacheMode::FormulaInline;
  auto it = index_.find(baseKey);
  if (it == index_.end() || it->second->mode != want || it->second->rootBox >= it->second->boxes.size()) {
    ++stats.misses;
    return nullptr;
  }
  lru_.splice(lru_.begin(), lru_, it->second);
  ++stats.hits;
  const Entry& e = *it->second;
  diags = e.diags;
  std::vector<MathBox*> nodes;
  (void)materializeBoxes(e, chain, nChain, arena, strs, nodes);
  return e.rootBox < nodes.size() ? nodes[e.rootBox] : nullptr;
}

void SessionMathCache::putFormula(const Key128& baseKey, bool display, const MathBox* box, const Interner& strs,
                                  const MathFont* const* chain, size_t nChain,
                                  const std::vector<CachedMathDiag>& diags) {
  Entry e;
  e.key = baseKey;
  e.mode = display ? MathCacheMode::FormulaDisplay : MathCacheMode::FormulaInline;
  e.diags = diags;
  if (!serializeBox(box, strs, chain, nChain, e, e.rootBox)) return;
  putEntry(std::move(e));
}

bool SessionMathCache::findSegments(const Key128& baseKey, bool display, const MathFont* const* chain, size_t nChain,
                                    Arena& arena, Interner& strs, std::vector<MathSeg>& out,
                                    std::vector<CachedMathDiag>& diags) {
  const MathCacheMode want = display ? MathCacheMode::SegmentsDisplay : MathCacheMode::SegmentsInline;
  auto it = index_.find(baseKey);
  if (it == index_.end() || it->second->mode != want) {
    ++stats.misses;
    return false;
  }
  const Entry& ce = *it->second;
  for (const FlatSeg& fs : ce.segs) {
    if (fs.rootBox >= ce.boxes.size()) {
      ++stats.misses;
      return false;
    }
  }
  lru_.splice(lru_.begin(), lru_, it->second);
  ++stats.hits;
  const Entry& e = *it->second;
  diags = e.diags;
  std::vector<MathBox*> nodes;
  (void)materializeBoxes(e, chain, nChain, arena, strs, nodes);
  out.clear();
  out.reserve(e.segs.size());
  for (const FlatSeg& fs : e.segs) out.push_back({nodes[fs.rootBox], fs.glueBefore, fs.penalty});
  return true;
}

void SessionMathCache::putSegments(const Key128& baseKey, bool display, const std::vector<MathSeg>& segs,
                                   const Interner& strs, const MathFont* const* chain, size_t nChain,
                                   const std::vector<CachedMathDiag>& diags) {
  Entry e;
  e.key = baseKey;
  e.mode = display ? MathCacheMode::SegmentsDisplay : MathCacheMode::SegmentsInline;
  e.diags = diags;
  e.segs.reserve(segs.size());
  for (const MathSeg& s : segs) {
    u32 idx = 0;
    if (!serializeBox(s.box, strs, chain, nChain, e, idx)) return;
    e.segs.push_back({idx, s.glueBefore, s.penalty});
  }
  putEntry(std::move(e));
}

bool SessionMathCache::findRows(const Key128& baseKey, const MathFont* const* chain, size_t nChain, Arena& arena,
                                Interner& strs, MathRows& out, std::vector<CachedMathDiag>& diags) {
  auto it = index_.find(baseKey);
  if (it == index_.end() || it->second->mode != MathCacheMode::Rows) {
    ++stats.misses;
    return false;
  }
  const Entry& ce = *it->second;
  if (ce.rowStarts.empty()) {
    ++stats.misses;
    return false;
  }
  for (size_t r = 0; r + 1 < ce.rowStarts.size(); r++) {
    const u32 lo = ce.rowStarts[r], hi = ce.rowStarts[r + 1];
    if (hi < lo || hi > ce.cells.size()) {
      ++stats.misses;
      return false;
    }
    for (u32 c = lo; c < hi; c++) {
      if (ce.cells[c].rootBox >= ce.boxes.size()) {
        ++stats.misses;
        return false;
      }
    }
  }
  lru_.splice(lru_.begin(), lru_, it->second);
  ++stats.hits;
  const Entry& e = *it->second;
  diags = e.diags;
  std::vector<MathBox*> nodes;
  (void)materializeBoxes(e, chain, nChain, arena, strs, nodes);
  out.rows.clear();
  out.em = e.em;
  for (size_t r = 0; r + 1 < e.rowStarts.size(); r++) {
    auto& row = out.rows.emplace_back();
    const u32 lo = e.rowStarts[r], hi = e.rowStarts[r + 1];
    row.reserve(hi - lo);
    for (u32 c = lo; c < hi; c++) {
      const FlatCell& fc = e.cells[c];
      row.push_back({nodes[fc.rootBox], fc.lead});
    }
  }
  return true;
}

void SessionMathCache::putRows(const Key128& baseKey, const MathRows& rows, const Interner& strs,
                               const MathFont* const* chain, size_t nChain,
                               const std::vector<CachedMathDiag>& diags) {
  Entry e;
  e.key = baseKey;
  e.mode = MathCacheMode::Rows;
  e.em = rows.em;
  e.diags = diags;
  e.rowStarts.push_back(0);
  for (const auto& row : rows.rows) {
    for (const MathCell& c : row) {
      u32 idx = 0;
      if (!serializeBox(c.box, strs, chain, nChain, e, idx)) return;
      e.cells.push_back({idx, c.lead});
    }
    e.rowStarts.push_back((u32)e.cells.size());
  }
  putEntry(std::move(e));
}

}  // namespace tsr
