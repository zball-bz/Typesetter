// Deduplicated Layer 1 (:where(.tsr-p-*), @layer tsr-theme) & Layer 2
// (.tsr-s-*, @layer tsr-metrics) stylesheets for page-profile HTML serialization
// (docs/v2/05-protocol-runtime-perf.md §1.1).
#pragma once
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

#include "../model/style.h"
#include "../support/hash128.h"

namespace tsr {

class Interner;
struct BoxModel;

// True when a single CSS property value cannot break out of a declaration,
// rule block, comment, or <style> element (rejects controls, delimiters,
// comment tokens, and unbalanced quotes).
bool cssSafe(std::string_view v);

// Same safety check for a pre-joined declaration list (permits ';' between
// declarations while rejecting unbalanced quotes, braces, comments, and '<'/'>').
bool cssDeclsSafe(std::string_view decls);

// Locale-independent floating-point formatter (normalizes radix point to '.').
std::string formatCssDecimal(const char* fmt, double val);

void appendCssDecl(std::string& out, std::string_view prop, std::string_view val);
void appendCssPx(std::string& out, std::string_view prop, double px);
void appendCssFloat(std::string& out, std::string_view prop, const char* fmt, double val);

class PaintStyleSheet {
 public:
  std::string_view internPaint(std::string_view decls);
  std::string_view internMetric(std::string_view decls);

  void internRun(const Styling& st, double basePx, float lh, bool italicStyle, bool relFontSize,
                 const Interner& strs, std::string& clsOut);
  void internFrame(const BoxModel& b, const Interner& strs, std::string& clsOut);
  void internCodeRow(const Styling& rowSt, double basePx, std::string_view features,
                     std::string& clsOut);
  void internColor(std::string_view color, std::string& clsOut);
  void internFontFamily(std::string_view fam, std::string& clsOut);

  void clear() {
    entries_.clear();
    byDecls_.clear();
    usedClasses_.clear();
  }
  bool empty() const { return entries_.empty(); }

  std::string toCss() const;
  std::string toJson() const;

 private:
  struct Entry {
    std::string cls;
    std::string decls;
    bool metric;
  };
  std::string_view intern(std::string_view decls, bool metric);
  static void appendClass(std::string& clsOut, std::string_view cls);

  std::vector<Entry> entries_;
  std::unordered_map<std::string, size_t> byDecls_;
  std::unordered_map<std::string, size_t> usedClasses_;
};

}  // namespace tsr
