#include "paint_css.h"

#include <algorithm>
#include <charconv>
#include <cstdio>
#include <cstring>

#include "../boxtree/block.h"
#include "../support/json.h"
#include "html_writer.h"

namespace tsr {

namespace {

bool cssSafeImpl(std::string_view v, bool allowSemicolon) {
  if (v.empty()) return false;
  if (v.find("/*") != std::string_view::npos || v.find("*/") != std::string_view::npos) return false;
  bool inSingle = false, inDouble = false;
  for (unsigned char c : v) {
    if (c < 0x20 || c == 0x7f || c == '{' || c == '}' || c == '<' || c == '>' || c == '\\' || c == '@' || c == '!')
      return false;
    if (!allowSemicolon && c == ';') return false;
    if (c == '\'' && !inDouble) inSingle = !inSingle;
    else if (c == '"' && !inSingle) inDouble = !inDouble;
  }
  return !inSingle && !inDouble;
}

std::string decorationList(u8 dec) {
  std::string t;
  if (dec & DECORATION_UNDER) t += "underline ";
  if (dec & DECORATION_OVER) t += "overline ";
  if (dec & DECORATION_STRIKE) t += "line-through ";
  if (!t.empty()) t.pop_back();
  return t;
}

}  // namespace

std::string formatCssDecimal(const char* fmt, double val) {
  char buf[48];
  const int n = std::snprintf(buf, sizeof buf, fmt, val);
  if (n <= 0) return {};
  const size_t len = std::min<size_t>((size_t)n, sizeof buf - 1);
  // Normalize radix point in case a host locale uses ',' instead of '.'.
  for (size_t i = 0; i < len; i++)
    if (buf[i] == ',') buf[i] = '.';
  return std::string(buf, len);
}

bool cssSafe(std::string_view v) { return cssSafeImpl(v, false); }
bool cssDeclsSafe(std::string_view decls) { return cssSafeImpl(decls, true); }

void appendCssDecl(std::string& out, std::string_view prop, std::string_view val) {
  if (prop.empty() || !cssSafe(val)) return;
  if (!out.empty()) out += ';';
  out += prop;
  out += ':';
  out += val;
}

void appendCssPx(std::string& out, std::string_view prop, double px) {
  char buf[48];
  const size_t n = fmtPxBuf(buf, px);
  appendCssDecl(out, prop, std::string_view(buf, n));
}

void appendCssFloat(std::string& out, std::string_view prop, const char* fmt, double val) {
  const std::string s = formatCssDecimal(fmt, val);
  appendCssDecl(out, prop, s);
}

void PaintStyleSheet::appendClass(std::string& clsOut, std::string_view cls) {
  if (cls.empty()) return;
  if (!clsOut.empty()) clsOut += ' ';
  clsOut += cls;
}

std::string_view PaintStyleSheet::intern(std::string_view decls, bool metric) {
  if (decls.empty() || !cssDeclsSafe(decls)) return {};
  std::string lookup;
  lookup.reserve(2 + decls.size());
  lookup += metric ? "m:" : "p:";
  lookup += decls;
  if (auto it = byDecls_.find(lookup); it != byDecls_.end()) return entries_[it->second].cls;

  const Key128 h = hash128(decls);
  char hex[17];
  std::snprintf(hex, sizeof hex, "%016llx", (unsigned long long)h.lo);
  std::string base = metric ? "tsr-s-" : "tsr-p-";
  base.append(hex, 16);

  std::string cls = base;
  for (unsigned probe = 1; usedClasses_.count(cls) != 0; probe++) {
    cls = base;
    cls += '-';
    char num[16];
    auto r = std::to_chars(num, num + sizeof num, probe);
    cls.append(num, (size_t)(r.ptr - num));
  }

  const size_t idx = entries_.size();
  usedClasses_.emplace(cls, idx);
  byDecls_.emplace(std::move(lookup), idx);
  entries_.push_back(Entry{std::move(cls), std::string(decls), metric});
  return entries_.back().cls;
}

std::string_view PaintStyleSheet::internPaint(std::string_view decls) { return intern(decls, false); }
std::string_view PaintStyleSheet::internMetric(std::string_view decls) { return intern(decls, true); }

void PaintStyleSheet::internRun(const Styling& st, double basePx, float lh, bool italicStyle, bool relFontSize,
                                const Interner& strs, std::string& clsOut) {
  std::string paint, metric;
  if (st.sizePx > 0) {
    appendCssPx(metric, "font-size", (double)st.sizePx * (double)st.sizeMul);
  } else if (st.sizeMul != 1.0f) {
    if (relFontSize) appendCssFloat(metric, "font-size", "%gem", (double)st.sizeMul);
    else appendCssPx(metric, "font-size", emPx(basePx, st));
  }
  if (st.fontFamily) appendCssDecl(metric, "font-family", strs.get(st.fontFamily));
  if (st.color) appendCssDecl(paint, "color", strs.get(st.color));
  if (st.decoration) appendCssDecl(paint, "text-decoration", decorationList(st.decoration));
  if (st.weight && st.weight != 400 && st.weight != 700) {
    char w[16];
    auto r = std::to_chars(w, w + sizeof w, (unsigned)st.weight);
    appendCssDecl(metric, "font-weight", std::string_view(w, (size_t)(r.ptr - w)));
  }
  if (italicStyle) appendCssDecl(metric, "font-style", "italic");
  if (lh > 0) appendCssFloat(metric, "line-height", "%.4f", (double)lh);

  if (!metric.empty()) appendClass(clsOut, internMetric(metric));
  if (!paint.empty()) appendClass(clsOut, internPaint(paint));
}

void PaintStyleSheet::internFrame(const BoxModel& b, const Interner& strs, std::string& clsOut) {
  std::string paint, metric;
  if (b.border[0] || b.border[1] || b.border[2] || b.border[3]) {
    std::string w;
    for (int side = 0; side < 4; side++) {
      char buf[48];
      if (side) w += ' ';
      w.append(buf, fmtPxBuf(buf, suToPx(b.border[side])));
    }
    appendCssDecl(metric, "border-width", w);
    if (b.borderColor) appendCssDecl(paint, "border-color", strs.get(b.borderColor));
  }
  if (b.background) appendCssDecl(paint, "background", strs.get(b.background));

  if (!metric.empty()) appendClass(clsOut, internMetric(metric));
  if (!paint.empty()) appendClass(clsOut, internPaint(paint));
}

void PaintStyleSheet::internCodeRow(const Styling& rowSt, double basePx, std::string_view features,
                                    std::string& clsOut) {
  std::string metric;
  if (!features.empty()) appendCssDecl(metric, "font-feature-settings", features);
  appendCssPx(metric, "font-size", emPx(basePx, rowSt));
  if (!metric.empty()) appendClass(clsOut, internMetric(metric));
}

void PaintStyleSheet::internColor(std::string_view color, std::string& clsOut) {
  std::string paint;
  appendCssDecl(paint, "color", color);
  if (!paint.empty()) appendClass(clsOut, internPaint(paint));
}

void PaintStyleSheet::internFontFamily(std::string_view fam, std::string& clsOut) {
  if (fam.empty() || fam.find('"') != std::string_view::npos || !cssSafe(fam)) return;
  std::string quoted;
  quoted.reserve(fam.size() + 2);
  quoted += '"';
  quoted += fam;
  quoted += '"';
  std::string metric;
  appendCssDecl(metric, "font-family", quoted);
  if (!metric.empty()) appendClass(clsOut, internMetric(metric));
}

std::string PaintStyleSheet::toCss() const {
  if (entries_.empty()) return {};
  std::string paintRules, metricRules;
  for (const Entry& e : entries_) {
    if (!e.metric) {
      paintRules += ":where(.";
      paintRules += e.cls;
      paintRules += "){";
      paintRules += e.decls;
      paintRules += "}\n";
    } else {
      metricRules += '.';
      metricRules += e.cls;
      metricRules += '{';
      metricRules += e.decls;
      metricRules += "}\n";
    }
  }
  std::string out = "@layer tsr-theme, tsr-contract, tsr-metrics, tsr-behaviors;\n";
  if (!paintRules.empty()) {
    out += "@layer tsr-theme {\n";
    out += paintRules;
    out += "}\n";
  }
  if (!metricRules.empty()) {
    out += "@layer tsr-metrics {\n";
    out += metricRules;
    out += "}\n";
  }
  return out;
}

std::string PaintStyleSheet::toJson() const {
  std::string out = "{";
  for (size_t i = 0; i < entries_.size(); i++) {
    if (i) out += ',';
    jsonString(out, entries_[i].cls);
    out += ':';
    jsonString(out, entries_[i].decls);
  }
  out += '}';
  return out;
}

}  // namespace tsr
