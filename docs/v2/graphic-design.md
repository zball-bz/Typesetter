# Typesetter v2 — Native Declarative Graphics (`KIND.graphic`)

Status: Phase 1A design contract (2026-11-29).

## 1. Architecture & Core Invariants

Typesetter graphics split cleanly between **engine primitives** (C++ validated vector scene + native Typesetter inline labels) and **authoring helpers** (JS stdlib / `#use` libraries):

1. **Single schema kind (`KIND.graphic`, `OPS_VERSION` 18)**:
   - Block-level replaced element (`level: "block"`, `body: "data"`).
   - Attributes: `w`, `h` (logical canvas coordinates, SVG origin top-left, `+y` downward), `scale` (optional fraction of measure, same sizing rule as `image`), `alt` (accessible text / feed fallback), `spec` (JSON scene specification).
   - Children (`kids[0..N-1]`): real `ContentNode` subtrees (`Kind::seq`) carrying the inline content for each `label` (`labelIdx`). Because labels are real content nodes, `@ref`, `$.math.op`, `$.set`, citations, and source spans work automatically with zero special resolver logic.
2. **Width-independent `Emit` & `Measure` (uniform scaling)**:
   - Every label is shaped into `FlowUnit::cells[labelIdx]` at its logical font size (`label.size * baseSizePx`, default `0.85`).
   - `resolveWidths()` measures text runs and inline `MathBox`es via the existing `NeedMeasure` / `MetricStore` pipeline — zero protocol changes.
   - `Layout` resolves display size `(displayW, displayH)` via `resolveImageSize(size, measurePx)` and computes `s = displayW / logicalW`. Resizing is O(1) with zero re-measurement or label/wire drift.
3. **Dual-layer rendering (zero `<foreignObject>`)**:
   - **Typeset / Print (`.tsr-doc`, `.tsr-paged`)**:
     - Outer `<div class="tsr-graphic" style="top:..;left:..;width:dispW;height:dispH">` (`overflow: hidden`).
     - Bottom layer: `<svg viewBox="0 0 W H" width="100%" height="100%" role="img" aria-label="...">` with per-graphic unique `<defs>` IDs (`<idPrefix>-g<pid>-<unit>-...`) for arrow markers, clip paths, and hatch patterns.
     - Top layer: `<div class="tsr-glabels" style="width:Wpx;height:Hpx;transform:scale(s);transform-origin:0 0">` holding positioned `.tsr-glabel` nodes rendered by the exact same `writeRuns` / `mathSpan` helpers as ordinary text lines.
   - **Static SSR (`.tsr-flow`)**:
     - Bottom `<svg viewBox="0 0 W H">` (without auto-sized label `<rect>`s, since SSR has no host font metrics).
     - Top `.tsr-glabels-s` with each label positioned at `(gx/W*100)%, (gy/H*100)%` + CSS `transform: rotate(deg) translate(ax%, ay%)` and inline box styling (`padding`/`background`/`border`/`border-radius`).
   - **Feed (`profile: 'feed'`)**: degrades cleanly to `[alt]`.

## 2. Primitives & Security Contract

All geometry and style values are parsed by `parseGraphicSpec()` with hard limits (`kMaxPrims = 4096`, `kMaxGroupDepth = 16`, `kMaxPoints = 2048`, `kMaxPathSegs = 2048`, finite coordinates only) and fuzzed by `fuzz_graphic`:

- **Shapes**: `line`, `rect` (`rx`/`ry`), `circle`, `ellipse`, `polyline`, `polygon`, `path` (strictly tokenized SVG path subset `M/m/L/l/H/h/V/v/C/c/S/s/Q/q/T/t/A/a/Z/z`, re-serialized cleanly; zero raw passthrough).
- **Groups**: `group` with `translate: [dx, dy]`, `rotate: deg | [deg, cx, cy]`, `scale: s | [sx, sy]`, `clip: {x, y, w, h, rx?}`. The accumulated 2D affine matrix (`Affine2D`) applies to both SVG shapes/boxes and overlay `label` elements.
- **Labels**: `label` referencing `idx` (`kids[idx]`), with `(x, y)`, `offset: [dx, dy]`, `anchor` (`center`, `n/ne/e/se/s/sw/w/nw`, `baseline`, `baseline-start`, `baseline-end`), `rotate` (deg), `size` (multiplier of `baseSizePx`, default `0.85`), `maxWidth`, `color`, and optional auto-sized `box` (`pad`/`padX`/`padY`/`rx`/`fill`/`stroke`/`strokeWidth`/`dash`/`opacity`, also powering `bg` line-masking halos).
- **Markers**: `arrowStart` / `arrowEnd`: `none` | `arrow` | `stealth` | `circle` | `tick`.
- **Semantic palette & print-friendly hatches**:
  - Solid tokens: `none`, `ink`, `muted`, `paper`, `surface`, `grid`, `accent`, `accent-soft`, `c1`..`c6`, `c1-soft`..`c6-soft`, or validated `#rgb`/`#rrggbb`/`#rrggbbaa`.
  - Fill hatch patterns: `hatch`, `hatch-rev`, `hatch-grid`, `hatch-accent`, `hatch-accent-rev`, `hatch-c1`..`hatch-c6`, `hatch-c1-rev`..`hatch-c6-rev`.
  - `@media print` forces light-mode ink-on-paper variables regardless of OS dark mode.
  - Zero external `url(...)`, zero inline `<script>`, zero raw `style` passthrough — safe in `trust: "safe"` mode.
- **Phase 1B reservation**: Every primitive accepts an optional `id` identifier; endpoint references `{ ref, port, dx, dy }` are reserved in the spec schema for Phase 1B node-anchor edges without breaking v18 ops.

## 3. Authoring Surface (JS `stdlib`)

```tsm
#!figure(label: "fig-lanes")
#(graphic({ w: 560, h: 110, alt: "8-lane vector strip" }, (g) => {
  for (let i = 0; i < 8; i++) {
    g.rect(i * 64 + 16, 20, 58, 34, { rx: 4, fill: i === 0 ? "c1-soft" : "surface" });
    g.label(i * 64 + 45, 37, #[$a_#(i)$]);
  }
}))

向量通道示意图。
#figure!
```
