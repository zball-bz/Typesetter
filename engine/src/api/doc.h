// Document handle: owns all stage products; resumable typeset loop
// (architecture §2.4). Single-threaded; one pipeline state per handle.
#pragma once
#include <limits>
#include <memory>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

#include "../ast/ast.h"
#include "../boxtree/build.h"
#include "../code/languages.gen.h"
#include "../code/overlay.h"
#include "../code/tokens.h"
#include "../codegen/codegen.h"
#include "../emit/emit.h"
#include "../layout/layout.h"
#include "../layout/paginate.h"
#include "../math/cache.h"
#include "../math/env.h"
#include "../model/cascade.h"
#include "../render/html_writer.h"
#include "../render/paint_css.h"
#include "../render/rules_css.h"
#include "../render/semantic_html.h"
#include "../render/typeset_html.h"
#include "../resolve/resolve.h"
#include "../resource/resource_table.h"
#include "../resource/session.h"
#include "../semantic/declare.h"
#include "../semantic/locale.h"
#include "../semantic/manifest.h"
#include "../support/hash128.h"
#include "../syntax/exports.h"
#include "settings.gen.h"  // (plan P3-32) Config: the host's, never a stage's

namespace tsr {

struct Doc {
  // Effective merged configuration (EngineDefault < TemplateDefault < DocSetting < HostOverride).
  Config cfg;
  Config hostCfg_, templateCfg_, docCfg_;
  SettingMask hostMask_{}, templateMask_{}, docMask_{};
  std::vector<std::pair<std::string, std::string>> tokens_;

  Arena arena;
  Interner strs{arena};
  DiagSink diags;

  SourceText src;
  Skeleton skel;
  AstNode* ast = nullptr;
  Lowered js;  // the LowerProgram and the hole module (plan P2-02)

  RawOps raw;
  StyleTable styles;
  NodePropsTable nodeProps;  // block properties by the cascade (plan P3-01)
  Cascade cascade{strs};     // the rules: defaults, host, $.set, style.where
  ContentTree tree;
  // the element registry (plan P1-10, P2-07): built at Ingest (PHASE 0,
  // semantic/declare.h) from the built-in rows — or `registryBase`, a
  // test's replacement in their form — the host's semantics.* settings and
  // the document's declarations; the Index resolve leaves behind
  std::string registryBase;
  std::shared_ptr<const Registry> registryOwn;
  const Registry* registry = &Registry::builtin();
  Index index;

  // what the engine asks the host for after SoftBreak (plan P1-19;
  // resource/resources.def): code tokens and image sizes here, widths and
  // vertical metrics in the MetricStore
  ResourceTable rt;

  std::shared_ptr<Session> session_;
  std::vector<u32> sessionMk_;  // per FaceId: its session metric key, ~0u = not yet
  u64 sessionMkEpoch_ = 0;
  BoxTree boxtree;  // the block structure (plan P1-18)
  MathEnv mathEnv;  // the document's math declarations, by epoch (plan P2-15)
  Arena mathArena;      // finalized MathBox / MathRows allocations
  Arena mathIrScratch;  // reusable scratch arena for math ASTs
  DocMathCache mathCache;
  MeasureRequest pendingMeasure_;
  bool pendingMeasureValid_ = false;
  u64 pendingMeasureGen_ = ~0ull;
  std::vector<TopBlock> tops;
  // measurement faces (plan P1-04): the metric key; bound in the constructor
  FaceTable faces;
  MetricStore metrics;
  // Emit per top-level block (plan P1-20; design T9 M5)
  std::vector<u8> emitted;                              // per top
  std::vector<std::vector<u32>> waitTokens, waitBoxes;  // per pid: its needs
  LayoutResult layout;
  u64 generation = 0;

  // ---- stage model (plan P1-03; stages.def) --------------------------------
  int validThrough = -1;
  u64 layoutEpoch_ = 0;
  bool pagedLayout_ = false;
  StyleId runningStyle_ = ~0u;
  FaceId runningFace_ = ~0u;
  Key128 paintCacheKey_{}, paintDlKey_{}, pageCacheKey_{};
  bool paintHtmlValid_ = false, paintDlValid_ = false, pagedHtmlValid_ = false, semCssValid_ = false;
  double pageCacheHeight_ = 0;
  std::string paintHtmlCache_, paintDlCache_, pagedHtmlCache_;
  PaintStyleSheet paintSheetCache_, pagedSheetCache_, semSheetCache_;
  std::string paintCssCache_, pagedCssCache_, semCssCache_;
  std::vector<Diag> paintDiagsCache_, pagedDiagsCache_;

  void clearBranchCaches(bool paint = true, bool paged = true);
  void clearMeasureState();
  bool done(Stage s) const { return validThrough >= (int)s; }
  void dropThroughEmit();
  void invalidateFrom(Stage s);

  static constexpr u32 kLayoutAsks = 2;
  u32 layoutAsks = 0;
  std::string opsBytes;
  enum class Status { Ok, NeedMeasure };

  // ---- the Session (plan P1-21; design T9 A5) -----------------------------
  Session& session();
  void attach(std::shared_ptr<Session> s);
  u32 sessionMk(FaceId f);

  struct Backing final : MetricBacking {
    Doc* d;
    explicit Backing(Doc* doc) : d(doc) {}
    bool width(FaceId f, StrRef s, double& px) const override;
    bool vmet(FaceId f, double& asc, double& desc) const override;
    bool ink(FaceId f, double& asc, double& desc) const override;
  } backing{this};

  Doc();
  ~Doc();
  Doc(const Doc&) = delete;
  Doc& operator=(const Doc&) = delete;

  static constexpr int kApplied = 0, kRebuild = 4, kReexecute = 5;
  void rebuildConfig();
  int configure(std::string_view json);
  bool forkInto(Doc& f, std::string_view patch,
                const std::unordered_map<std::string, std::string>* extraInputs = nullptr) const;

  void compile(std::string source);
  bool ingest(const u8* buf, size_t len);
  bool stageIngest();

  std::unordered_map<std::string, std::string> projectUrls_;
  std::string projectUrlsFrom_;
  const std::unordered_map<std::string, std::string>& projectUrls();

  std::unordered_map<std::string, std::string> inputs;
  bool setInput(std::string_view name, std::string_view bytes);

  std::string langSource = "host";
  std::string docDir;
  void documentLanguage(bool reportInvalid = false);
  void stageResolve();
  void stageSoftBreak();

  std::vector<StrRef> hyphLangs_;
  bool hyphResolved_ = false;
  std::string_view langTag(StrRef l) const { return l ? strs.get(l) : std::string_view(cfg.lang); }
  bool ownPatterns(std::string_view tag) const;
  void collectLangs(const ContentNode* n);
  void scanHyphNeeds();
  void settleHyph(u32 i, std::shared_ptr<const HyphenDict> d);
  void resolveHyph();
  void resolveMathFonts();
  void scanTokenNeeds(const ContentNode* n, u32 pid);
  void scanImageNeeds(const ContentNode* n, Span outer = {});

  void settleTokens(u32 i, const CodeToken* toks, size_t n, ResState st);
  void settleBox(u32 i, double wPx, double hPx, double baselinePx, bool failed);

  struct BoxPull final : BoxAsker {
    enum class Mode : u8 { Ask, Settle, Lookup };
    Doc& d;
    Mode mode;
    bool emit;
    bool missedHost = false;
    std::vector<u32> filed;
    BoxPull(Doc& doc, Mode m, bool atEmit) : d(doc), mode(m), emit(atEmit) {}
    static BoxAnswer answerOf(const BoxNeed& b);
    BoxAnswer ask(BoxKind kind, StrRef ref, double widthPx, Span span) override;
  };

  void provideImage(u32 id, double wPx, double hPx);
  void provideTokens(u32 id, const CodeToken* toks, size_t n);
  void unmatched(const char* kind, u32 id);
  void requests(std::string& out, u32 kinds = 0);
  bool provide(const u8* p, size_t n);
  void failWord(const MeasureItem& w, u32& count);
  void failVmet(FaceId f, u32& count);
  void failInk(FaceId f, u32& count);

  Status typeset();
  bool topWaits(u32 pid) const;
  MeasureRequest pendingRequests();
  std::string codeLangsJson() const;

  static bool productStage(std::string_view name, Stage& st);
  bool productReady(std::string_view name) const;
  Key128 paintBranchKey() const;
  Key128 pageBranchKey(double pageHeightPx) const;
  std::string product(std::string_view name);
  std::string contentsProduct();
  std::string fontsJson() const;

  bool useCssSheet() const { return cfg.renderProfile != kRenderProfileFeed; }
  bool renderReady();
  std::string render();
  std::string renderResult(const Key128* held, size_t nHeld);
  void renderResultInto(std::string& out, const Key128* held, size_t nHeld, size_t prefixBytes = 0);

  std::string referencesJson() const;
  std::string docinfoJson() const;
  std::string containerJson() const;
  void setPaged(bool paged);
  bool hasRunningHeaders() const;
  StyleId ensureRunningStyle();
  void collectRunningMeasureNeeds(MeasureRequest& mr);
  PageBoxGeom pageGeom(double overrideHeightPx = 0.0) const;
  std::string pageGeomJson(double overrideHeightPx = 0.0) const;
  std::string renderPaged(double pageHeightPx = 0.0);

  SemanticMath semanticMath();
  std::string renderFallback();
  std::string renderPaintCss();
  std::string renderSemanticCss();
  std::string renderPagedCss(double pageHeightPx = 0.0);
  std::string renderFragment(std::string_view label);
  std::string renderCss();
  void reportWriterDefects();
  void setWidth(double widthPx);
  std::string dumpDiags() const;
  std::string diagnosticsJson() const;
};

}  // namespace tsr
