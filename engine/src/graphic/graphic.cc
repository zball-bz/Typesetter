#include "graphic.h"

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <unordered_map>

#include "../support/json.h"

namespace tsr {

namespace {

constexpr u32 kMaxPrims = 4096;
constexpr u32 kMaxGroupDepth = 16;
constexpr u32 kMaxPoints = 2048;
constexpr u32 kMaxPathSegs = 2048;
constexpr u32 kMaxLabels = 1024;
constexpr double kMaxCoord = 1e6;

bool finiteInRange(double v, double lo = -kMaxCoord, double hi = kMaxCoord) {
  return std::isfinite(v) && v >= lo && v <= hi;
}

std::string fmtNum(double v) {
  if (!std::isfinite(v) || std::fabs(v) < 1e-9) return "0";
  char buf[48];
  const int n = std::snprintf(buf, sizeof buf, "%.4f", v);
  if (n <= 0) return "0";
  size_t len = std::min<size_t>((size_t)n, sizeof buf - 1);
  for (size_t i = 0; i < len; i++)
    if (buf[i] == ',') buf[i] = '.';
  while (len > 1 && buf[len - 1] == '0') len--;
  if (len > 1 && buf[len - 1] == '.') len--;
  if (len == 2 && buf[0] == '-' && buf[1] == '0') return "0";
  return std::string(buf, len);
}

void escapeAttr(std::string& out, std::string_view s) {
  for (char ch : s) {
    switch (ch) {
      case '&': out += "&amp;"; break;
      case '<': out += "&lt;"; break;
      case '>': out += "&gt;"; break;
      case '"': out += "&quot;"; break;
      default: out += ch; break;
    }
  }
}

bool validHexColor(std::string_view s) {
  if (s.size() != 4 && s.size() != 7 && s.size() != 9) return false;
  if (s[0] != '#') return false;
  for (size_t i = 1; i < s.size(); i++)
    if (!std::isxdigit((unsigned char)s[i])) return false;
  return true;
}

bool validIdToken(std::string_view s) {
  if (s.empty() || s.size() > 64) return false;
  for (unsigned char c : s)
    if (!(std::isalnum(c) || c == '-' || c == '_')) return false;
  return true;
}

struct SolidToken {
  const char* name;
  const char* css;
};

static constexpr SolidToken kSolidTokens[] = {
    {"none", "none"},
    {"ink", "var(--tsr-g-ink, currentColor)"},
    {"muted", "var(--tsr-g-muted, #6b6b6b)"},
    {"paper", "var(--tsr-g-paper, #ffffff)"},
    {"surface", "var(--tsr-g-surface, #f4f2ec)"},
    {"grid", "var(--tsr-g-grid, #d8d4ca)"},
    {"accent", "var(--tsr-g-accent, #1a5276)"},
    {"accent-soft", "var(--tsr-g-accent-soft, rgba(26, 82, 118, 0.14))"},
    {"c1", "var(--tsr-g-c1, #1d4ed8)"},
    {"c2", "var(--tsr-g-c2, #b45309)"},
    {"c3", "var(--tsr-g-c3, #0f766e)"},
    {"c4", "var(--tsr-g-c4, #b91c1c)"},
    {"c5", "var(--tsr-g-c5, #7c3aed)"},
    {"c6", "var(--tsr-g-c6, #4b5563)"},
    {"c1-soft", "var(--tsr-g-c1-soft, rgba(29, 78, 216, 0.14))"},
    {"c2-soft", "var(--tsr-g-c2-soft, rgba(180, 83, 9, 0.14))"},
    {"c3-soft", "var(--tsr-g-c3-soft, rgba(15, 118, 110, 0.14))"},
    {"c4-soft", "var(--tsr-g-c4-soft, rgba(185, 28, 28, 0.14))"},
    {"c5-soft", "var(--tsr-g-c5-soft, rgba(124, 58, 237, 0.14))"},
    {"c6-soft", "var(--tsr-g-c6-soft, rgba(75, 85, 99, 0.14))"},
};

struct HatchToken {
  const char* name;
  const char* strokeToken;
  int angle;
  bool cross;
};

static constexpr HatchToken kHatchTokens[] = {
    {"hatch", "ink", 45, false},
    {"hatch-rev", "ink", -45, false},
    {"hatch-grid", "muted", 0, true},
    {"hatch-accent", "accent", 45, false},
    {"hatch-accent-rev", "accent", -45, false},
    {"hatch-c1", "c1", 45, false},
    {"hatch-c1-rev", "c1", -45, false},
    {"hatch-c2", "c2", 45, false},
    {"hatch-c2-rev", "c2", -45, false},
    {"hatch-c3", "c3", 45, false},
    {"hatch-c3-rev", "c3", -45, false},
    {"hatch-c4", "c4", 45, false},
    {"hatch-c4-rev", "c4", -45, false},
    {"hatch-c5", "c5", 45, false},
    {"hatch-c5-rev", "c5", -45, false},
    {"hatch-c6", "c6", 45, false},
    {"hatch-c6-rev", "c6", -45, false},
};

const HatchToken* findHatch(std::string_view s) {
  for (const HatchToken& h : kHatchTokens)
    if (s == h.name) return &h;
  return nullptr;
}

bool validColorOrHatch(std::string_view s, bool allowHatch) {
  if (s.empty()) return false;
  if (validHexColor(s)) return true;
  for (const SolidToken& t : kSolidTokens)
    if (s == t.name) return true;
  if (allowHatch && findHatch(s)) return true;
  return false;
}

std::string sanitizeDash(const JsonValue* v) {
  if (!v) return {};
  std::vector<double> vals;
  if (v->t == JsonValue::T::Arr) {
    for (const JsonValue& e : v->arr) {
      if (vals.size() >= 16) break;
      if (e.t == JsonValue::T::Num && finiteInRange(e.num, 0.0, 1000.0)) vals.push_back(e.num);
    }
  } else if (v->t == JsonValue::T::Str) {
    const char* p = v->str.c_str();
    const char* end = p + v->str.size();
    while (p < end && vals.size() < 16) {
      while (p < end && (*p == ' ' || *p == ',' || *p == '\t')) p++;
      if (p >= end) break;
      char* nxt = nullptr;
      const double x = std::strtod(p, &nxt);
      if (nxt == p || !finiteInRange(x, 0.0, 1000.0)) return {};
      vals.push_back(x);
      p = nxt;
    }
  }
  std::string out;
  for (size_t i = 0; i < vals.size(); i++) {
    if (i) out += ' ';
    out += fmtNum(vals[i]);
  }
  return out;
}

// Strict SVG path tokenizer + canonical re-serializer (zero raw string passthrough).
bool sanitizeSvgPath(std::string_view src, std::string& out) {
  out.clear();
  if (src.empty() || src.size() > 65536) return false;
  const char* p = src.data();
  const char* end = p + src.size();
  auto skipSep = [&]() {
    while (p < end && (*p == ' ' || *p == '\t' || *p == '\n' || *p == '\r' || *p == ',')) p++;
  };
  auto readNum = [&](double& v) -> bool {
    skipSep();
    if (p >= end) return false;
    // Copy token into null-terminated small buffer so strtod cannot overrun src.
    const char* s0 = p;
    if (*p == '+' || *p == '-') p++;
    bool digits = false;
    while (p < end && std::isdigit((unsigned char)*p)) {
      digits = true;
      p++;
    }
    if (p < end && *p == '.') {
      p++;
      while (p < end && std::isdigit((unsigned char)*p)) {
        digits = true;
        p++;
      }
    }
    if (!digits) return false;
    if (p < end && (*p == 'e' || *p == 'E')) {
      const char* ep = p + 1;
      if (ep < end && (*ep == '+' || *ep == '-')) ep++;
      const char* ed = ep;
      while (ed < end && std::isdigit((unsigned char)*ed)) ed++;
      if (ed > ep) p = ed;
    }
    const size_t len = (size_t)(p - s0);
    if (len == 0 || len >= 64) return false;
    char buf[64];
    std::copy(s0, p, buf);
    buf[len] = '\0';
    char* nxt = nullptr;
    v = std::strtod(buf, &nxt);
    return nxt == buf + len && finiteInRange(v);
  };
  auto readFlag = [&](int& flag) -> bool {
    skipSep();
    if (p >= end || (*p != '0' && *p != '1')) return false;
    flag = *p++ - '0';
    return true;
  };

  u32 segs = 0;
  char cmd = 0;
  while (true) {
    skipSep();
    if (p >= end) break;
    if (std::isalpha((unsigned char)*p)) {
      cmd = *p++;
    } else if (!cmd) {
      return false;
    } else if (cmd == 'M') {
      cmd = 'L';
    } else if (cmd == 'm') {
      cmd = 'l';
    }
    if (++segs > kMaxPathSegs) return false;
    const char up = (char)std::toupper((unsigned char)cmd);
    if (up == 'Z') {
      if (!out.empty()) out += ' ';
      out += cmd;
      cmd = 0;
      continue;
    }
    if (up == 'A') {
      double rx, ry, rot, x, y;
      int largeArc = 0, sweep = 0;
      if (!readNum(rx) || !readNum(ry) || !readNum(rot) || !readFlag(largeArc) || !readFlag(sweep) || !readNum(x) ||
          !readNum(y))
        return false;
      if (!out.empty()) out += ' ';
      out += cmd;
      out += ' ';
      out += fmtNum(std::fabs(rx)) + ' ' + fmtNum(std::fabs(ry)) + ' ' + fmtNum(rot) + ' ' +
             (largeArc ? '1' : '0') + ' ' + (sweep ? '1' : '0') + ' ' + fmtNum(x) + ' ' + fmtNum(y);
      continue;
    }
    int arity = 0;
    if (up == 'H' || up == 'V') arity = 1;
    else if (up == 'M' || up == 'L' || up == 'T') arity = 2;
    else if (up == 'S' || up == 'Q') arity = 4;
    else if (up == 'C') arity = 6;
    else return false;
    if (!out.empty()) out += ' ';
    out += cmd;
    for (int k = 0; k < arity; k++) {
      double v = 0;
      if (!readNum(v)) return false;
      out += ' ';
      out += fmtNum(v);
    }
  }
  return !out.empty();
}

GArrow parseArrow(const JsonValue* v) {
  if (!v) return GArrow::None;
  if (v->t == JsonValue::T::Bool) return v->b ? GArrow::Arrow : GArrow::None;
  if (v->t != JsonValue::T::Str) return GArrow::None;
  const std::string_view s = v->str;
  if (s == "arrow") return GArrow::Arrow;
  if (s == "stealth") return GArrow::Stealth;
  if (s == "circle") return GArrow::Circle;
  if (s == "tick") return GArrow::Tick;
  return GArrow::None;
}

void parseAnchor(std::string_view s, GAlignX& ax, GAlignY& ay) {
  if (s == "center" || s == "c") { ax = GAlignX::Center; ay = GAlignY::Middle; }
  else if (s == "n" || s == "top") { ax = GAlignX::Center; ay = GAlignY::Top; }
  else if (s == "s" || s == "bottom") { ax = GAlignX::Center; ay = GAlignY::Bottom; }
  else if (s == "w" || s == "start" || s == "left") { ax = GAlignX::Start; ay = GAlignY::Middle; }
  else if (s == "e" || s == "end" || s == "right") { ax = GAlignX::End; ay = GAlignY::Middle; }
  else if (s == "nw" || s == "top-start") { ax = GAlignX::Start; ay = GAlignY::Top; }
  else if (s == "ne" || s == "top-end") { ax = GAlignX::End; ay = GAlignY::Top; }
  else if (s == "sw" || s == "bottom-start") { ax = GAlignX::Start; ay = GAlignY::Bottom; }
  else if (s == "se" || s == "bottom-end") { ax = GAlignX::End; ay = GAlignY::Bottom; }
  else if (s == "baseline" || s == "baseline-center") { ax = GAlignX::Center; ay = GAlignY::Baseline; }
  else if (s == "baseline-start") { ax = GAlignX::Start; ay = GAlignY::Baseline; }
  else if (s == "baseline-end") { ax = GAlignX::End; ay = GAlignY::Baseline; }
}

bool getNum(const JsonValue& o, std::string_view k, double& out, double lo = -kMaxCoord, double hi = kMaxCoord) {
  const JsonValue* v = o.get(k);
  if (!v || v->t != JsonValue::T::Num || !finiteInRange(v->num, lo, hi)) return false;
  out = v->num;
  return true;
}

struct Parser {
  u32 primCount = 0;
  u32 kidCount = 0;
  std::vector<GLabelMeta> labels;
  std::vector<bool> labelSeen;
  std::string err;

  bool parseStyle(const JsonValue& o, GPrim& p, bool defaultStroke) {
    if (const JsonValue* idv = o.get("id"); idv && idv->t == JsonValue::T::Str && validIdToken(idv->str))
      p.id = idv->str;
    if (const JsonValue* sv = o.get("stroke"); sv && sv->t == JsonValue::T::Str) {
      if (validColorOrHatch(sv->str, false)) p.stroke = sv->str;
    } else if (defaultStroke) {
      p.stroke = "ink";
    }
    if (const JsonValue* fv = o.get("fill"); fv && fv->t == JsonValue::T::Str) {
      if (validColorOrHatch(fv->str, true)) p.fill = fv->str;
    }
    getNum(o, "strokeWidth", p.strokeWidth, 0.0, 100.0);
    p.dash = sanitizeDash(o.get("dash"));
    getNum(o, "opacity", p.opacity, 0.0, 1.0);
    p.arrowStart = parseArrow(o.get("arrowStart"));
    p.arrowEnd = parseArrow(o.get("arrowEnd"));
    return true;
  }

  bool parsePrimList(const JsonValue& arr, std::vector<GPrim>& out, const Affine2D& curXf, double curRot, u32 depth) {
    if (arr.t != JsonValue::T::Arr) {
      err = "graphic primitives must be an array";
      return false;
    }
    if (depth > kMaxGroupDepth) {
      err = "graphic group nesting exceeds depth limit";
      return false;
    }
    for (const JsonValue& item : arr.arr) {
      if (item.t != JsonValue::T::Obj) continue;
      if (++primCount > kMaxPrims) {
        err = "graphic primitive count exceeds limit";
        return false;
      }
      const JsonValue* tv = item.get("t");
      if (!tv || tv->t != JsonValue::T::Str) continue;
      const std::string_view t = tv->str;
      GPrim p;
      if (t == "line") {
        p.kind = GPrimKind::Line;
        if (!getNum(item, "x1", p.x) || !getNum(item, "y1", p.y) || !getNum(item, "x2", p.w) ||
            !getNum(item, "y2", p.h))
          continue;
        parseStyle(item, p, true);
        out.push_back(std::move(p));
      } else if (t == "rect") {
        p.kind = GPrimKind::Rect;
        if (!getNum(item, "x", p.x) || !getNum(item, "y", p.y) || !getNum(item, "w", p.w, 0.0) ||
            !getNum(item, "h", p.h, 0.0))
          continue;
        getNum(item, "rx", p.rx, 0.0);
        if (!getNum(item, "ry", p.ry, 0.0)) p.ry = p.rx;
        parseStyle(item, p, true);
        out.push_back(std::move(p));
      } else if (t == "circle") {
        p.kind = GPrimKind::Circle;
        double r = 0;
        if (!getNum(item, "cx", p.x) || !getNum(item, "cy", p.y) || !getNum(item, "r", r, 0.0)) continue;
        p.w = p.h = r;
        parseStyle(item, p, true);
        out.push_back(std::move(p));
      } else if (t == "ellipse") {
        p.kind = GPrimKind::Ellipse;
        if (!getNum(item, "cx", p.x) || !getNum(item, "cy", p.y) || !getNum(item, "rx", p.w, 0.0) ||
            !getNum(item, "ry", p.h, 0.0))
          continue;
        parseStyle(item, p, true);
        out.push_back(std::move(p));
      } else if (t == "polyline" || t == "polygon") {
        p.kind = t == "polygon" ? GPrimKind::Polygon : GPrimKind::Polyline;
        const JsonValue* pts = item.get("points");
        if (!pts || pts->t != JsonValue::T::Arr || pts->arr.size() < 2 || pts->arr.size() > kMaxPoints) continue;
        p.points.reserve(pts->arr.size());
        bool ok = true;
        for (const JsonValue& pt : pts->arr) {
          if (pt.t != JsonValue::T::Arr || pt.arr.size() != 2 || pt.arr[0].t != JsonValue::T::Num ||
              pt.arr[1].t != JsonValue::T::Num || !finiteInRange(pt.arr[0].num) || !finiteInRange(pt.arr[1].num)) {
            ok = false;
            break;
          }
          p.points.push_back({pt.arr[0].num, pt.arr[1].num});
        }
        if (!ok) continue;
        parseStyle(item, p, true);
        out.push_back(std::move(p));
      } else if (t == "path") {
        p.kind = GPrimKind::Path;
        const JsonValue* dv = item.get("d");
        if (!dv || dv->t != JsonValue::T::Str || !sanitizeSvgPath(dv->str, p.pathD)) continue;
        parseStyle(item, p, true);
        out.push_back(std::move(p));
      } else if (t == "group") {
        p.kind = GPrimKind::Group;
        parseStyle(item, p, false);
        Affine2D local = Affine2D::identity();
        double addRot = 0;
        if (const JsonValue* tr = item.get("translate"); tr && tr->t == JsonValue::T::Arr && tr->arr.size() == 2 &&
            tr->arr[0].t == JsonValue::T::Num && tr->arr[1].t == JsonValue::T::Num &&
            finiteInRange(tr->arr[0].num) && finiteInRange(tr->arr[1].num)) {
          p.hasTranslate = true;
          p.tx = tr->arr[0].num;
          p.ty = tr->arr[1].num;
          local = Affine2D::mul(local, Affine2D::translate(p.tx, p.ty));
        }
        if (const JsonValue* rt = item.get("rotate")) {
          if (rt->t == JsonValue::T::Num && finiteInRange(rt->num, -36000.0, 36000.0)) {
            p.hasRotate = true;
            p.rotDeg = rt->num;
            addRot = p.rotDeg;
            local = Affine2D::mul(local, Affine2D::rotate(p.rotDeg));
          } else if (rt->t == JsonValue::T::Arr && rt->arr.size() == 3 && rt->arr[0].t == JsonValue::T::Num &&
                     rt->arr[1].t == JsonValue::T::Num && rt->arr[2].t == JsonValue::T::Num &&
                     finiteInRange(rt->arr[0].num, -36000.0, 36000.0) && finiteInRange(rt->arr[1].num) &&
                     finiteInRange(rt->arr[2].num)) {
            p.hasRotate = true;
            p.rotDeg = rt->arr[0].num;
            p.rotCx = rt->arr[1].num;
            p.rotCy = rt->arr[2].num;
            addRot = p.rotDeg;
            local = Affine2D::mul(local, Affine2D::rotate(p.rotDeg, p.rotCx, p.rotCy));
          }
        }
        if (const JsonValue* sc = item.get("scale")) {
          if (sc->t == JsonValue::T::Num && finiteInRange(sc->num, -100.0, 100.0) && sc->num != 0.0) {
            p.hasScale = true;
            p.sx = p.sy = sc->num;
            local = Affine2D::mul(local, Affine2D::scale(p.sx, p.sy));
          } else if (sc->t == JsonValue::T::Arr && sc->arr.size() == 2 && sc->arr[0].t == JsonValue::T::Num &&
                     sc->arr[1].t == JsonValue::T::Num && finiteInRange(sc->arr[0].num, -100.0, 100.0) &&
                     finiteInRange(sc->arr[1].num, -100.0, 100.0) && sc->arr[0].num != 0.0 && sc->arr[1].num != 0.0) {
            p.hasScale = true;
            p.sx = sc->arr[0].num;
            p.sy = sc->arr[1].num;
            local = Affine2D::mul(local, Affine2D::scale(p.sx, p.sy));
          }
        }
        if (const JsonValue* cl = item.get("clip"); cl && cl->t == JsonValue::T::Obj) {
          if (getNum(*cl, "x", p.clipX) && getNum(*cl, "y", p.clipY) && getNum(*cl, "w", p.clipW, 0.0) &&
              getNum(*cl, "h", p.clipH, 0.0)) {
            p.hasClip = true;
            getNum(*cl, "rx", p.clipRx, 0.0);
          }
        }
        const JsonValue* kids = item.get("kids");
        if (kids && !parsePrimList(*kids, p.kids, Affine2D::mul(curXf, local), curRot + addRot, depth + 1))
          return false;
        out.push_back(std::move(p));
      } else if (t == "label") {
        p.kind = GPrimKind::Label;
        double idxNum = -1;
        if (!getNum(item, "idx", idxNum, 0.0, (double)kMaxLabels - 1) || idxNum != (double)(u32)idxNum) continue;
        const u32 idx = (u32)idxNum;
        if (idx >= kidCount) continue;
        if (!getNum(item, "x", p.x) || !getNum(item, "y", p.y)) continue;
        p.labelIdx = idx;
        parseStyle(item, p, false);
        if (const JsonValue* off = item.get("offset"); off && off->t == JsonValue::T::Arr && off->arr.size() == 2 &&
            off->arr[0].t == JsonValue::T::Num && off->arr[1].t == JsonValue::T::Num &&
            finiteInRange(off->arr[0].num) && finiteInRange(off->arr[1].num)) {
          p.dx = off->arr[0].num;
          p.dy = off->arr[1].num;
        }
        getNum(item, "rotate", p.labelRotate, -36000.0, 36000.0);
        getNum(item, "size", p.labelSize, 0.25, 4.0);
        getNum(item, "maxWidth", p.maxWidth, 0.0, kMaxCoord);
        if (const JsonValue* av = item.get("anchor"); av && av->t == JsonValue::T::Str)
          parseAnchor(av->str, p.ax, p.ay);
        if (const JsonValue* cv = item.get("color"); cv && cv->t == JsonValue::T::Str &&
            validColorOrHatch(cv->str, false))
          p.labelColor = cv->str;
        if (const JsonValue* bg = item.get("bg"); bg && bg->t == JsonValue::T::Str &&
            validColorOrHatch(bg->str, true) && bg->str != "none") {
          p.hasBox = true;
          p.box.fill = bg->str;
          p.box.stroke = "none";
          p.box.padX = 3.0;
          p.box.padY = 1.5;
          p.box.rx = 2.0;
        }
        if (const JsonValue* bv = item.get("box"); bv && bv->t == JsonValue::T::Obj) {
          p.hasBox = true;
          double pad = -1;
          if (getNum(*bv, "pad", pad, 0.0, 200.0)) p.box.padX = p.box.padY = pad;
          getNum(*bv, "padX", p.box.padX, 0.0, 200.0);
          getNum(*bv, "padY", p.box.padY, 0.0, 200.0);
          getNum(*bv, "rx", p.box.rx, 0.0, 200.0);
          if (const JsonValue* bf = bv->get("fill"); bf && bf->t == JsonValue::T::Str &&
              validColorOrHatch(bf->str, true))
            p.box.fill = bf->str;
          else if (p.box.fill.empty())
            p.box.fill = "surface";
          if (const JsonValue* bs = bv->get("stroke"); bs && bs->t == JsonValue::T::Str &&
              validColorOrHatch(bs->str, false))
            p.box.stroke = bs->str;
          else if (p.box.stroke.empty())
            p.box.stroke = "ink";
          getNum(*bv, "strokeWidth", p.box.strokeWidth, 0.0, 100.0);
          p.box.dash = sanitizeDash(bv->get("dash"));
          getNum(*bv, "opacity", p.box.opacity, 0.0, 1.0);
        }
        if (idx < labels.size() && !labelSeen[idx]) {
          labelSeen[idx] = true;
          GLabelMeta& m = labels[idx];
          m.idx = idx;
          m.x = p.x;
          m.y = p.y;
          m.dx = p.dx;
          m.dy = p.dy;
          m.rotate = p.labelRotate;
          m.size = p.labelSize;
          m.maxWidth = p.maxWidth;
          m.ax = p.ax;
          m.ay = p.ay;
          m.color = resolveGraphicColorCss(p.labelColor);
          if (m.color == "none") m.color.clear();
          m.hasBox = p.hasBox;
          m.box = p.box;
          m.groupTransform = curXf;
          m.groupRotateDeg = curRot;
        }
        out.push_back(std::move(p));
      }
    }
    return true;
  }
};

struct SvgDefs {
  std::string prefix;
  std::vector<std::string> defs;
  std::unordered_map<std::string, std::string> markers;
  std::unordered_map<std::string, std::string> hatches;
  u32 clipSeq = 0;

  std::string arrowId(GArrow kind, std::string_view strokeToken, bool start) {
    if (kind == GArrow::None) return {};
    const char* kName = kind == GArrow::Arrow     ? "a"
                        : kind == GArrow::Stealth ? "s"
                        : kind == GArrow::Circle  ? "c"
                                                  : "t";
    std::string key = std::string(kName) + (start ? "0-" : "1-") + std::string(strokeToken.empty() ? "ink" : strokeToken);
    if (auto it = markers.find(key); it != markers.end()) return it->second;
    std::string id = prefix + "-m" + std::to_string(markers.size());
    markers.emplace(key, id);
    const std::string col = resolveGraphicColorCss(strokeToken.empty() ? "ink" : strokeToken);
    const std::string paint = col.empty() || col == "none" ? "currentColor" : col;
    std::string def = "<marker id=\"" + id + "\" ";
    if (kind == GArrow::Arrow) {
      def += "viewBox=\"0 0 10 10\" refX=\"9\" refY=\"5\" markerWidth=\"7\" markerHeight=\"7\" orient=\"auto-start-reverse\">"
             "<path d=\"M 1 1.5 L 9 5 L 1 8.5 z\" fill=\"";
      escapeAttr(def, paint);
      def += "\"/></marker>";
    } else if (kind == GArrow::Stealth) {
      def += "viewBox=\"0 0 10 10\" refX=\"9\" refY=\"5\" markerWidth=\"8\" markerHeight=\"7\" orient=\"auto-start-reverse\">"
             "<path d=\"M 0.5 1.5 L 9.5 5 L 0.5 8.5 L 2.8 5 z\" fill=\"";
      escapeAttr(def, paint);
      def += "\"/></marker>";
    } else if (kind == GArrow::Circle) {
      def += "viewBox=\"0 0 8 8\" refX=\"4\" refY=\"4\" markerWidth=\"5.5\" markerHeight=\"5.5\">"
             "<circle cx=\"4\" cy=\"4\" r=\"3\" fill=\"";
      escapeAttr(def, paint);
      def += "\"/></marker>";
    } else {
      def += "viewBox=\"0 0 6 10\" refX=\"3\" refY=\"5\" markerWidth=\"5\" markerHeight=\"8\" orient=\"auto\">"
             "<line x1=\"3\" y1=\"1\" x2=\"3\" y2=\"9\" stroke=\"";
      escapeAttr(def, paint);
      def += "\" stroke-width=\"1.8\"/></marker>";
    }
    defs.push_back(std::move(def));
    return id;
  }

  std::string hatchId(std::string_view token) {
    const HatchToken* ht = findHatch(token);
    if (!ht) return {};
    std::string key(token);
    if (auto it = hatches.find(key); it != hatches.end()) return it->second;
    std::string id = prefix + "-h" + std::to_string(hatches.size());
    hatches.emplace(key, id);
    const std::string col = resolveGraphicColorCss(ht->strokeToken);
    std::string def = "<pattern id=\"" + id + "\" patternUnits=\"userSpaceOnUse\" width=\"7\" height=\"7\"";
    if (ht->angle != 0) def += " patternTransform=\"rotate(" + std::to_string(ht->angle) + ")\"";
    def += "><line x1=\"0\" y1=\"0\" x2=\"0\" y2=\"7\" stroke=\"";
    escapeAttr(def, col);
    def += "\" stroke-width=\"1.2\" stroke-opacity=\"0.42\"/>";
    if (ht->cross) {
      def += "<line x1=\"0\" y1=\"0\" x2=\"7\" y2=\"0\" stroke=\"";
      escapeAttr(def, col);
      def += "\" stroke-width=\"1.2\" stroke-opacity=\"0.42\"/>";
    }
    def += "</pattern>";
    defs.push_back(std::move(def));
    return id;
  }

  std::string addClipRect(double x, double y, double w, double h, double rx) {
    std::string id = prefix + "-c" + std::to_string(clipSeq++);
    std::string def = "<clipPath id=\"" + id + "\"><rect x=\"" + fmtNum(x) + "\" y=\"" + fmtNum(y) + "\" width=\"" +
                      fmtNum(w) + "\" height=\"" + fmtNum(h) + "\"";
    if (rx > 0) def += " rx=\"" + fmtNum(rx) + "\"";
    def += "/></clipPath>";
    defs.push_back(std::move(def));
    return id;
  }
};

void writePaintAttrs(std::string& body, SvgDefs& defs, std::string_view fillTok, std::string_view strokeTok,
                     double strokeWidth, std::string_view dash, double opacity, GArrow aStart, GArrow aEnd) {
  if (fillTok.empty() || fillTok == "none") {
    body += " fill=\"none\"";
  } else if (findHatch(fillTok)) {
    const std::string hid = defs.hatchId(fillTok);
    body += " fill=\"url(#" + hid + ")\"";
  } else {
    const std::string fc = resolveGraphicColorCss(fillTok);
    body += " fill=\"";
    escapeAttr(body, fc.empty() ? "none" : fc);
    body += '"';
  }
  if (!strokeTok.empty() && strokeTok != "none" && strokeWidth > 0) {
    const std::string sc = resolveGraphicColorCss(strokeTok);
    if (!sc.empty() && sc != "none") {
      body += " stroke=\"";
      escapeAttr(body, sc);
      body += "\" stroke-width=\"" + fmtNum(strokeWidth) + "\"";
      if (!dash.empty()) body += " stroke-dasharray=\"" + std::string(dash) + "\"";
      if (aStart != GArrow::None) body += " marker-start=\"url(#" + defs.arrowId(aStart, strokeTok, true) + ")\"";
      if (aEnd != GArrow::None) body += " marker-end=\"url(#" + defs.arrowId(aEnd, strokeTok, false) + ")\"";
    }
  } else if (strokeTok == "none") {
    body += " stroke=\"none\"";
  }
  if (opacity < 0.9999) body += " opacity=\"" + fmtNum(opacity) + "\"";
}

void emitPrimsSvg(std::string& body, SvgDefs& defs, const std::vector<GPrim>& prims,
                  const std::vector<GResolvedLabel>* resolved) {
  for (const GPrim& p : prims) {
    switch (p.kind) {
      case GPrimKind::Line:
        body += "<line x1=\"" + fmtNum(p.x) + "\" y1=\"" + fmtNum(p.y) + "\" x2=\"" + fmtNum(p.w) + "\" y2=\"" +
                fmtNum(p.h) + "\"";
        writePaintAttrs(body, defs, "none", p.stroke, p.strokeWidth, p.dash, p.opacity, p.arrowStart, p.arrowEnd);
        body += "/>";
        break;
      case GPrimKind::Rect:
        body += "<rect x=\"" + fmtNum(p.x) + "\" y=\"" + fmtNum(p.y) + "\" width=\"" + fmtNum(p.w) + "\" height=\"" +
                fmtNum(p.h) + "\"";
        if (p.rx > 0) body += " rx=\"" + fmtNum(p.rx) + "\"";
        if (p.ry > 0 && std::fabs(p.ry - p.rx) > 1e-6) body += " ry=\"" + fmtNum(p.ry) + "\"";
        writePaintAttrs(body, defs, p.fill, p.stroke, p.strokeWidth, p.dash, p.opacity, GArrow::None, GArrow::None);
        body += "/>";
        break;
      case GPrimKind::Circle:
        body += "<circle cx=\"" + fmtNum(p.x) + "\" cy=\"" + fmtNum(p.y) + "\" r=\"" + fmtNum(p.w) + "\"";
        writePaintAttrs(body, defs, p.fill, p.stroke, p.strokeWidth, p.dash, p.opacity, GArrow::None, GArrow::None);
        body += "/>";
        break;
      case GPrimKind::Ellipse:
        body += "<ellipse cx=\"" + fmtNum(p.x) + "\" cy=\"" + fmtNum(p.y) + "\" rx=\"" + fmtNum(p.w) + "\" ry=\"" +
                fmtNum(p.h) + "\"";
        writePaintAttrs(body, defs, p.fill, p.stroke, p.strokeWidth, p.dash, p.opacity, GArrow::None, GArrow::None);
        body += "/>";
        break;
      case GPrimKind::Polyline:
      case GPrimKind::Polygon:
        body += p.kind == GPrimKind::Polygon ? "<polygon points=\"" : "<polyline points=\"";
        for (size_t i = 0; i < p.points.size(); i++) {
          if (i) body += ' ';
          body += fmtNum(p.points[i].first) + ',' + fmtNum(p.points[i].second);
        }
        body += '"';
        writePaintAttrs(body, defs, p.kind == GPrimKind::Polygon ? p.fill : std::string_view("none"), p.stroke,
                        p.strokeWidth, p.dash, p.opacity,
                        p.kind == GPrimKind::Polyline ? p.arrowStart : GArrow::None,
                        p.kind == GPrimKind::Polyline ? p.arrowEnd : GArrow::None);
        body += "/>";
        break;
      case GPrimKind::Path:
        body += "<path d=\"" + p.pathD + "\"";
        writePaintAttrs(body, defs, p.fill, p.stroke, p.strokeWidth, p.dash, p.opacity, p.arrowStart, p.arrowEnd);
        body += "/>";
        break;
      case GPrimKind::Group: {
        body += "<g";
        std::string xf;
        if (p.hasTranslate) xf += "translate(" + fmtNum(p.tx) + ' ' + fmtNum(p.ty) + ')';
        if (p.hasRotate) {
          if (!xf.empty()) xf += ' ';
          xf += "rotate(" + fmtNum(p.rotDeg);
          if (p.rotCx != 0 || p.rotCy != 0) xf += ' ' + fmtNum(p.rotCx) + ' ' + fmtNum(p.rotCy);
          xf += ')';
        }
        if (p.hasScale) {
          if (!xf.empty()) xf += ' ';
          xf += "scale(" + fmtNum(p.sx);
          if (std::fabs(p.sy - p.sx) > 1e-6) xf += ' ' + fmtNum(p.sy);
          xf += ')';
        }
        if (!xf.empty()) body += " transform=\"" + xf + "\"";
        if (p.hasClip) body += " clip-path=\"url(#" + defs.addClipRect(p.clipX, p.clipY, p.clipW, p.clipH, p.clipRx) + ")\"";
        if (p.opacity < 0.9999) body += " opacity=\"" + fmtNum(p.opacity) + "\"";
        body += '>';
        emitPrimsSvg(body, defs, p.kids, resolved);
        body += "</g>";
        break;
      }
      case GPrimKind::Label: {
        if (!p.hasBox || !resolved || p.labelIdx >= resolved->size()) break;
        const GResolvedLabel& rl = (*resolved)[p.labelIdx];
        if (rl.boxW <= 0 || rl.boxH <= 0) break;
        const double px = p.x + p.dx, py = p.y + p.dy;
        if (std::fabs(p.labelRotate) < 1e-6) {
          body += "<rect x=\"" + fmtNum(px + rl.localBoxX) + "\" y=\"" + fmtNum(py + rl.localBoxY) + "\" width=\"" +
                  fmtNum(rl.boxW) + "\" height=\"" + fmtNum(rl.boxH) + "\"";
        } else {
          body += "<rect x=\"" + fmtNum(rl.localBoxX) + "\" y=\"" + fmtNum(rl.localBoxY) + "\" width=\"" +
                  fmtNum(rl.boxW) + "\" height=\"" + fmtNum(rl.boxH) + "\" transform=\"translate(" + fmtNum(px) +
                  ' ' + fmtNum(py) + ") rotate(" + fmtNum(p.labelRotate) + ")\"";
        }
        if (p.box.rx > 0) body += " rx=\"" + fmtNum(p.box.rx) + "\"";
        writePaintAttrs(body, defs, p.box.fill, p.box.stroke, p.box.strokeWidth, p.box.dash, p.box.opacity,
                        GArrow::None, GArrow::None);
        body += "/>";
        break;
      }
    }
  }
}

}  // namespace

std::string resolveGraphicColorCss(std::string_view token) {
  if (token.empty()) return {};
  if (validHexColor(token)) return std::string(token);
  for (const SolidToken& t : kSolidTokens)
    if (token == t.name) return t.css;
  return {};
}

bool parseGraphicSpec(std::string_view json, double fallbackW, double fallbackH, u32 kidCount, GraphicSpec& out,
                      std::string& err) {
  out = {};
  err.clear();
  if (json.size() > (2u << 20)) {
    err = "graphic spec exceeds 2 MiB limit";
    return false;
  }
  JsonValue root;
  JsonReader rd;
  if (!rd.parse(json, root, 2u << 20) || root.t != JsonValue::T::Obj) {
    err = "graphic spec must be a JSON object";
    return false;
  }
  double w = fallbackW > 0 ? fallbackW : 320.0;
  double h = fallbackH > 0 ? fallbackH : 180.0;
  getNum(root, "w", w, 1.0, 100000.0);
  getNum(root, "h", h, 1.0, 100000.0);
  out.w = w;
  out.h = h;

  const u32 cappedKids = std::min<u32>(kidCount, kMaxLabels);
  Parser p;
  p.kidCount = cappedKids;
  p.labels.resize(cappedKids);
  p.labelSeen.assign(cappedKids, false);
  for (u32 i = 0; i < cappedKids; i++) p.labels[i].idx = i;

  if (const JsonValue* prims = root.get("prims")) {
    if (!p.parsePrimList(*prims, out.prims, Affine2D::identity(), 0.0, 0)) {
      err = p.err;
      return false;
    }
  }
  out.labels = std::move(p.labels);
  out.valid = true;
  return true;
}

void resolveGraphicLabels(const GraphicSpec& spec, const std::vector<GLabelMetric>& metrics,
                          std::vector<GResolvedLabel>& out) {
  out.assign(spec.labels.size(), {});
  for (size_t i = 0; i < spec.labels.size(); i++) {
    const GLabelMeta& m = spec.labels[i];
    const GLabelMetric met = i < metrics.size() ? metrics[i] : GLabelMetric{};
    const double padX = m.hasBox ? m.box.padX : 0.0;
    const double padY = m.hasBox ? m.box.padY : 0.0;
    const double bw = met.contentW + 2.0 * padX;
    const double bh = met.contentH + 2.0 * padY;
    double ox = 0.0, oy = 0.0;
    switch (m.ax) {
      case GAlignX::Start: ox = 0.0; break;
      case GAlignX::Center: ox = -0.5 * bw; break;
      case GAlignX::End: ox = -bw; break;
    }
    switch (m.ay) {
      case GAlignY::Top: oy = 0.0; break;
      case GAlignY::Middle: oy = -0.5 * bh; break;
      case GAlignY::Bottom: oy = -bh; break;
      case GAlignY::Baseline: oy = -(padY + met.firstAsc); break;
    }
    GResolvedLabel& rl = out[i];
    rl.localBoxX = ox;
    rl.localBoxY = oy;
    rl.boxW = bw;
    rl.boxH = bh;
    rl.contentW = met.contentW;
    rl.contentH = met.contentH;

    Affine2D xf = Affine2D::mul(m.groupTransform, Affine2D::translate(m.x + m.dx, m.y + m.dy));
    if (std::fabs(m.rotate) > 1e-6) xf = Affine2D::mul(xf, Affine2D::rotate(m.rotate));
    xf = Affine2D::mul(xf, Affine2D::translate(ox + padX, oy + padY));
    rl.overlayMatrix = xf;
  }
}

void writeGraphicSvg(std::string& out, const GraphicSpec& spec, const std::vector<GResolvedLabel>* resolved,
                     std::string_view idPrefix, std::string_view alt) {
  SvgDefs defs;
  defs.prefix = std::string(idPrefix);
  std::string body;
  body.reserve(1024);
  emitPrimsSvg(body, defs, spec.prims, resolved);

  out += "<svg class=\"tsr-gsvg\" viewBox=\"0 0 " + fmtNum(spec.w) + ' ' + fmtNum(spec.h) +
         "\" width=\"100%\" height=\"100%\" xmlns=\"http://www.w3.org/2000/svg\"";
  if (!alt.empty()) {
    out += " role=\"img\" aria-label=\"";
    escapeAttr(out, alt);
    out += '"';
  } else {
    out += " aria-hidden=\"true\"";
  }
  out += '>';
  if (!defs.defs.empty()) {
    out += "<defs>";
    for (const std::string& d : defs.defs) out += d;
    out += "</defs>";
  }
  out += body;
  out += "</svg>";
}

}  // namespace tsr
