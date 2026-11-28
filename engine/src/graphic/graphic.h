// Native declarative vector graphics (docs/v2/graphic-design.md).
// Self-contained scene spec, strict JSON validator, 2D affine transform math,
// label box layout, and SVG serializer shared by typeset and semantic renderers.
// Depends only on support/ headers (never includes model.h, emit.h, or settings.gen.h).
#pragma once
#include <cmath>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "../support/support.h"

namespace tsr {

struct Affine2D {
  double a = 1, b = 0, c = 0, d = 1, e = 0, f = 0;

  static Affine2D identity() { return {}; }
  static Affine2D translate(double tx, double ty) { return {1, 0, 0, 1, tx, ty}; }
  static Affine2D scale(double sx, double sy) { return {sx, 0, 0, sy, 0, 0}; }
  static Affine2D rotate(double deg, double cx = 0, double cy = 0) {
    constexpr double kPi = 3.14159265358979323846;
    const double rad = deg * (kPi / 180.0);
    const double cs = std::cos(rad), sn = std::sin(rad);
    Affine2D r{cs, sn, -sn, cs, 0, 0};
    if (cx == 0 && cy == 0) return r;
    return mul(mul(translate(cx, cy), r), translate(-cx, -cy));
  }
  static Affine2D mul(const Affine2D& lhs, const Affine2D& rhs) {
    return {
        lhs.a * rhs.a + lhs.c * rhs.b,
        lhs.b * rhs.a + lhs.d * rhs.b,
        lhs.a * rhs.c + lhs.c * rhs.d,
        lhs.b * rhs.c + lhs.d * rhs.d,
        lhs.a * rhs.e + lhs.c * rhs.f + lhs.e,
        lhs.b * rhs.e + lhs.d * rhs.f + lhs.f,
    };
  }
  std::pair<double, double> apply(double x, double y) const { return {a * x + c * y + e, b * x + d * y + f}; }
  bool isPureTranslation() const {
    return std::fabs(a - 1.0) < 1e-6 && std::fabs(b) < 1e-6 && std::fabs(c) < 1e-6 && std::fabs(d - 1.0) < 1e-6;
  }
};

enum class GPrimKind : u8 { Line, Rect, Circle, Ellipse, Polyline, Polygon, Path, Group, Label };
enum class GArrow : u8 { None, Arrow, Stealth, Circle, Tick };
enum class GAlignX : u8 { Start, Center, End };
enum class GAlignY : u8 { Top, Middle, Bottom, Baseline };

struct GLabelBox {
  double padX = 4.0, padY = 2.0, rx = 3.0;
  std::string fill;    // validated token / hatch / hex
  std::string stroke;  // validated token / hex
  double strokeWidth = 1.0;
  std::string dash;
  double opacity = 1.0;
};

struct GPrim {
  GPrimKind kind = GPrimKind::Line;
  std::string id;  // reserved for Phase 1B anchor references

  // Common stroke/fill style (validated tokens or hex; empty = default)
  std::string stroke;
  std::string fill;
  double strokeWidth = 1.2;
  std::string dash;
  double opacity = 1.0;
  GArrow arrowStart = GArrow::None;
  GArrow arrowEnd = GArrow::None;

  // Geometry parameters (by kind)
  double x = 0, y = 0, w = 0, h = 0;  // Line: (x,y)-(w,h); Rect: (x,y,w,h); Circle/Ellipse: cx=x, cy=y, rx=w, ry=h
  double rx = 0, ry = 0;              // Rect corner radius
  std::vector<std::pair<double, double>> points;  // Polyline / Polygon
  std::string pathD;                  // Path: strictly validated & re-serialized commands

  // Group transform & clip
  bool hasTranslate = false, hasRotate = false, hasScale = false, hasClip = false;
  double tx = 0, ty = 0;
  double rotDeg = 0, rotCx = 0, rotCy = 0;
  double sx = 1, sy = 1;
  double clipX = 0, clipY = 0, clipW = 0, clipH = 0, clipRx = 0;
  std::vector<GPrim> kids;

  // Label properties (when kind == GPrimKind::Label)
  u32 labelIdx = 0;
  double dx = 0, dy = 0;
  double labelRotate = 0;
  double labelSize = 0.85;  // relative to document baseSizePx
  double maxWidth = 0;      // > 0: wrap label content to maxWidth logical px
  GAlignX ax = GAlignX::Center;
  GAlignY ay = GAlignY::Middle;
  std::string labelColor;   // validated solid color token or hex
  bool hasBox = false;
  GLabelBox box;
};

// Flat metadata extracted in labelIdx order for Emit/Measure/SSR
struct GLabelMeta {
  u32 idx = 0;
  double x = 0, y = 0, dx = 0, dy = 0;
  double rotate = 0;
  double size = 0.85;
  double maxWidth = 0;
  GAlignX ax = GAlignX::Center;
  GAlignY ay = GAlignY::Middle;
  std::string color;  // resolved CSS value (var(--tsr-g-...) or #hex), empty = inherit
  bool hasBox = false;
  GLabelBox box;
  Affine2D groupTransform;  // accumulated transform of enclosing groups
  double groupRotateDeg = 0;
};

struct GraphicSpec {
  double w = 320, h = 180;
  std::vector<GPrim> prims;
  std::vector<GLabelMeta> labels;  // indexed by labelIdx (0..N-1)
  bool valid = false;
};

// Measured logical dimensions of one label (in logical graphic px)
struct GLabelMetric {
  double contentW = 0;
  double contentH = 0;
  double firstAsc = 0;  // baseline offset from top of first line
};

// Resolved placement for one label (computed once from GLabelMetric)
struct GResolvedLabel {
  // Local box relative to label's own (x+dx, y+dy) before label.rotate (used by SVG box rect)
  double localBoxX = 0, localBoxY = 0, boxW = 0, boxH = 0;
  // Total overlay matrix mapping (0, 0) of label content box into logical graphic coordinates
  Affine2D overlayMatrix;
  double contentW = 0, contentH = 0;
};

// Strict JSON parser for graphic spec; returns false on malformed JSON or budget violation.
bool parseGraphicSpec(std::string_view json, double fallbackW, double fallbackH, u32 kidCount, GraphicSpec& out,
                      std::string& err);

// Resolves solid color token / hex to CSS color string (empty if invalid/unset; "none" returns "none").
std::string resolveGraphicColorCss(std::string_view token);

// Computes anchored label boxes & overlay transforms from measured label metrics.
void resolveGraphicLabels(const GraphicSpec& spec, const std::vector<GLabelMetric>& metrics,
                          std::vector<GResolvedLabel>& out);

// Writes the bottom-layer <svg> element (including lazily generated <defs> markers, clips, hatches).
// When resolved != nullptr, emits auto-sized SVG <rect> boxes for labels with hasBox in declaration Z-order.
void writeGraphicSvg(std::string& out, const GraphicSpec& spec, const std::vector<GResolvedLabel>* resolved,
                     std::string_view idPrefix, std::string_view alt);

}  // namespace tsr
