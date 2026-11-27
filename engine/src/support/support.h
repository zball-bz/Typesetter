// Foundations: fixed-point su units, arena, string interner, diagnostics, utf8.
#pragma once
#include <algorithm>
#include <cstdarg>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <cmath>
#include <new>
#include <type_traits>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

#include "url_policy.gen.h"

namespace tsr {

using u8 = uint8_t;
using u16 = uint16_t;
using u32 = uint32_t;
using u64 = uint64_t;
using i32 = int32_t;
using i64 = int64_t;

// --- su: 1/64 CSS px fixed point (document-model §6.1) ---
using Su = i32;
inline Su clampSu(i64 v) { return (Su)std::clamp<i64>(v, (i64)INT32_MIN / 2, (i64)INT32_MAX / 2); }
inline Su suCeilPx(double px) { return (Su)std::ceil(px * 64.0 - 1e-9); }
inline Su suFloorPx(double px) { return (Su)std::floor(px * 64.0 + 1e-9); }
inline Su suRoundPx(double px) { return (Su)std::llround(px * 64.0); }
inline double suToPx(Su s) { return (double)s / 64.0; }

struct Span {
  u32 start = 0, end = 0;
  bool empty() const { return end <= start; }
};

// --- arena: document-scoped bump allocator ---
// Node types placement-new'd here carry std::vector members whose heap
// buffers are NOT arena memory — construct them through make<T>() so their
// destructors run at arena teardown (LeakSanitizer-clean by construction).
class Arena {
 public:
  Arena() = default;
  Arena(const Arena&) = delete;
  Arena& operator=(const Arena&) = delete;
  ~Arena() {
    for (size_t i = fins_.size(); i > 0; i--) fins_[i - 1].fn(fins_[i - 1].p);
    for (char* b : blocks_) std::free(b);
  }

  template <class T>
  T* make() {
    T* p = new (alloc(sizeof(T), alignof(T))) T();
    if constexpr (!std::is_trivially_destructible_v<T>)
      fins_.push_back({p, [](void* q) { ((T*)q)->~T(); }});
    return p;
  }
  void* alloc(size_t n, size_t align = 8) {
    uintptr_t base = (uintptr_t)cur_;
    uintptr_t p = (base + pos_ + align - 1) & ~(uintptr_t)(align - 1);
    if (!cur_ || p + n > base + cap_) {
      grow(n + align);
      base = (uintptr_t)cur_;
      p = (base + align - 1) & ~(uintptr_t)(align - 1);
    }
    pos_ = (p + n) - base;
    return (void*)p;
  }
  template <class T>
  T* allocArray(size_t n) {
    return (T*)alloc(n * sizeof(T), alignof(T));
  }
  template <class T>
  const T* copySlice(const T* src, size_t n) {
    if (!n) return nullptr;
    T* p = allocArray<T>(n);
    std::memcpy(p, src, n * sizeof(T));
    return p;
  }
  char* copy(std::string_view s) {
    char* p = (char*)alloc(s.size() + 1, 1);
    std::memcpy(p, s.data(), s.size());
    p[s.size()] = 0;
    return p;
  }

  void reset() {
    for (size_t i = fins_.size(); i > 0; i--) fins_[i - 1].fn(fins_[i - 1].p);
    fins_.clear();
    if (blocks_.empty()) {
      cur_ = nullptr;
      cap_ = pos_ = firstCap_ = totalBytes_ = 0;
      return;
    }
    if (firstCap_ > 256 * 1024) {
      for (char* b : blocks_) std::free(b);
      blocks_.clear();
      cur_ = nullptr;
      cap_ = pos_ = firstCap_ = totalBytes_ = 0;
      return;
    }
    for (size_t i = 1; i < blocks_.size(); i++) std::free(blocks_[i]);
    blocks_.resize(1);
    cur_ = blocks_[0];
    cap_ = firstCap_;
    pos_ = 0;
    totalBytes_ = firstCap_;
  }
  size_t bytes() const { return totalBytes_ + fins_.capacity() * sizeof(Fin); }

 private:
  void grow(size_t min) {
    size_t sz = min > 64 * 1024 ? min : 64 * 1024;
    cur_ = (char*)std::malloc(sz);
    cap_ = sz;
    pos_ = 0;
    if (blocks_.empty()) firstCap_ = sz;
    totalBytes_ += sz;
    blocks_.push_back(cur_);
  }
  struct Fin {
    void* p;
    void (*fn)(void*);
  };
  std::vector<Fin> fins_;
  std::vector<char*> blocks_;
  char* cur_ = nullptr;
  size_t cap_ = 0, pos_ = 0, firstCap_ = 0, totalBytes_ = 0;
};

// --- interner ---
using StrRef = u32;

// Read-only arena-owned slices (Spec 01 §5.4: typed AST slices replacing ASCII comma protocols).
struct U32Slice {
  const u32* data = nullptr;
  u32 len = 0;
  bool empty() const { return len == 0; }
  const u32* begin() const { return data; }
  const u32* end() const { return data + len; }
  u32 operator[](u32 i) const { return data[i]; }
};
struct StrSlice {
  const StrRef* data = nullptr;
  u32 len = 0;
  bool empty() const { return len == 0; }
  const StrRef* begin() const { return data; }
  const StrRef* end() const { return data + len; }
  StrRef operator[](u32 i) const { return data[i]; }
};

class Interner {
 public:
  // ref 0 is pre-interned "" so StrRef 0 is a safe "unset" sentinel
  // everywhere (marker, linkUrl, labels, …).
  explicit Interner(Arena& a) : arena_(a) { intern(""); }
  StrRef intern(std::string_view s) {
    auto it = map_.find(s);
    if (it != map_.end()) return it->second;
    char* p = arena_.copy(s);
    std::string_view v(p, s.size());
    StrRef r = (StrRef)strs_.size();
    strs_.push_back(v);
    map_.emplace(v, r);
    return r;
  }
  std::string_view get(StrRef r) const { return strs_[r]; }
  // the ref of a string already interned, else 0 (nothing is added)
  StrRef find(std::string_view s) const {
    auto it = map_.find(s);
    return it == map_.end() ? 0 : it->second;
  }
  size_t count() const { return strs_.size(); }

 private:
  Arena& arena_;
  std::vector<std::string_view> strs_;
  std::unordered_map<std::string_view, StrRef> map_;
};

// "3,5-7" → 1-based line numbers (validated by the ops reader; at most
// kRailRangeLines lines per range keeps a hostile range bounded: rails.h)
inline void parseRangeSet(std::string_view h, std::vector<u32>& out, u32 maxLines, u64 maxNumber) {
  size_t p = 0;
  auto num = [&](size_t& i) {
    while (i < h.size() && h[i] == ' ') i++;
    u64 v = 0;
    while (i < h.size() && h[i] >= '0' && h[i] <= '9' && v < maxNumber) v = v * 10 + (u64)(h[i++] - '0');
    while (i < h.size() && h[i] == ' ') i++;
    return v;
  };
  while (p < h.size()) {
    u64 lo = num(p), hi = lo;
    if (p < h.size() && h[p] == '-') { p++; hi = num(p); }
    for (u64 k = lo; k <= hi && k - lo < maxLines; k++)
      if (k > 0) out.push_back((u32)k);
    while (p < h.size() && h[p] != ',') p++;
    p++;
  }
}

// (plan P3-04; design T7 AnchorNamer) the id namespace of document labels:
// a label's anchor id is this prefix + the label (render/html_writer.h
// AnchorNamer spells it; dumps print an internal link as its href)
constexpr std::string_view kAnchorPrefix = "tsr-";

// (plan P3-13) a deferred flow entry's insert reference (ContentNode and
// LayoutBlock insertAt): its marker's source position, none, or the rest of
// the flow's wrap (the inserts' separator)
constexpr u32 kNotInsert = ~0u, kInsertArea = ~0u - 1;

// --- diagnostics (document-model §10) ---
enum class Sev : u8 { Error, Warning, Info };
// The pass that reported a diagnostic (plan P0-11, design T9 M1). A pass
// that can re-run (emit after late metrics or a width change, render)
// truncates its own slice when it begins, so re-runs never duplicate.
enum class DiagOrigin : u8 { Settings, Compile, Ingest, Resolve, Provide, Emit, Layout, Render };
struct Diag {
  Sev sev;
  const char* code;
  Span span;
  std::string msg;
  DiagOrigin origin = DiagOrigin::Compile;
  u32 pid = ~0u;  // a per-pid pass's block (Emit), else ~0u
};
struct DiagSink {
  std::vector<Diag> items;
  DiagOrigin origin = DiagOrigin::Compile;  // stamped on every add
  u32 pid = ~0u;                            // and the top-level block, in a per-pid pass
  void add(Sev s, const char* code, Span sp, std::string msg) {
    items.push_back({s, code, sp, std::move(msg), origin, pid});
  }
  void addAs(DiagOrigin o, Sev s, const char* code, Span sp, std::string msg) {
    items.push_back({s, code, sp, std::move(msg), o});
  }
  // starts pass `o`: drops what an earlier run of it reported
  void begin(DiagOrigin o) {
    origin = o;
    pid = ~0u;
    std::erase_if(items, [o](const Diag& d) { return d.origin == o; });
  }
  // starts pass `o` for one top-level block (plan P1-20: Emit runs per
  // pid): drops what an earlier run of it reported for that block
  void beginPid(DiagOrigin o, u32 p) {
    origin = o;
    pid = p;
    std::erase_if(items, [o, p](const Diag& d) { return d.origin == o && d.pid == p; });
  }
  // a per-pid pass's slice in block order, wherever a retry appended it
  void sortPids(DiagOrigin o) {
    std::vector<size_t> at;
    std::vector<Diag> slice;
    for (size_t i = 0; i < items.size(); i++)
      if (items[i].origin == o) {
        at.push_back(i);
        slice.push_back(std::move(items[i]));
      }
    std::stable_sort(slice.begin(), slice.end(), [](const Diag& a, const Diag& b) { return a.pid < b.pid; });
    for (size_t k = 0; k < at.size(); k++) items[at[k]] = std::move(slice[k]);
  }
};

// --- utf8 ---
// Decodes the codepoint at i, advances i using the WHATWG UTF-8 maximal
// subpart rule: invalid prefixes consume at most their maximal valid prefix
// (minimum 1 byte) and return U+FFFD so utf16Len matches JS TextDecoder.
inline u32 utf8Next(std::string_view s, u32& i) {
  const u8 c = (u8)s[i];
  if (c < 0x80) {
    i++;
    return c;
  }
  u32 cp = 0;
  int need = 0;
  u8 lo = 0x80, hi = 0xBF;
  if (c >= 0xC2 && c <= 0xDF) {
    cp = c & 0x1F;
    need = 1;
  } else if (c >= 0xE0 && c <= 0xEF) {
    cp = c & 0x0F;
    need = 2;
    if (c == 0xE0) lo = 0xA0;
    if (c == 0xED) hi = 0x9F;
  } else if (c >= 0xF0 && c <= 0xF4) {
    cp = c & 0x07;
    need = 3;
    if (c == 0xF0) lo = 0x90;
    if (c == 0xF4) hi = 0x8F;
  } else {
    i++;
    return 0xFFFDu;
  }
  i++;
  for (int k = 0; k < need; k++) {
    if (i >= s.size()) return 0xFFFDu;
    const u8 b = (u8)s[i];
    if (b < lo || b > hi) return 0xFFFDu;
    cp = (cp << 6) | (b & 0x3F);
    lo = 0x80;
    hi = 0xBF;
    i++;
  }
  return cp;
}

inline u32 utf16Len(std::string_view s) {
  u32 n = 0;
  for (u32 i = 0; i < s.size();) n += utf8Next(s, i) > 0xFFFF ? 2u : 1u;
  return n;
}

// (Character classes: shape/textrules.h, plan P1-11.)

// Decodes the codepoint ENDING at byte offset `end` (exclusive).
inline u32 utf8PrevCp(std::string_view s, u32 end) {
  u32 i = end;
  while (i > 0 && ((u8)s[i - 1] & 0xC0) == 0x80) i--;
  if (i > 0) i--;
  u32 j = i;
  return utf8Next(s, j);
}

// --- dump helper ---
inline void appendf(std::string& out, const char* fmt, ...) {
  char buf[1024];
  va_list ap;
  va_start(ap, fmt);
  int n = std::vsnprintf(buf, sizeof buf, fmt, ap);
  va_end(ap);
  if (n > 0) out.append(buf, (size_t)((n < (int)sizeof buf) ? n : (int)sizeof buf - 1));
}

// (plan P3-20) the URL policy, one table for the engine and the host's
// locator (engine/schema/url_policy.def): an image's src — relative paths,
// http(s), data:image/* (figure-design.md §5); a link's href — relative
// references, http(s), mailto. Never javascript: or another
// scheme. Shared by both serializers, emit and the ops reader.
inline bool safeImageSrc(std::string_view src) { return !src.empty() && urlAllowed(src, UrlUse::Image); }
inline bool safeLinkUrl(std::string_view url) { return urlAllowed(url, UrlUse::Link); }

// JSON-style escaping for dumps and JS string literals.
inline void appendEscaped(std::string& out, std::string_view s) {
  for (unsigned char c : s) {
    switch (c) {
      case '"': out += "\\\""; break;
      case '\\': out += "\\\\"; break;
      case '\n': out += "\\n"; break;
      case '\r': out += "\\r"; break;
      case '\t': out += "\\t"; break;
      default:
        if (c < 0x20) appendf(out, "\\u%04x", c);
        else out += (char)c;
    }
  }
}

}  // namespace tsr
