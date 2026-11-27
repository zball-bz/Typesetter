#include "doc.h"

#include <algorithm>
#include <cassert>
#include <cmath>
#include <cstring>
#include <functional>
#include <unordered_set>

#include "../math/font.h"
#include "../math/math.h"
#include "../model/softbreak.h"
#include "../ops/domains.gen.h"
#include "../paint/displaylist.h"
#include "../support/json.h"

namespace tsr {

namespace {

bool hasMaskBit(const SettingMask& a, const SettingMask& b) {
  return (a.lo & b.lo) != 0 || (a.hi & b.hi) != 0;
}

const SettingMask& docLangMask() {
  static const SettingMask m = [] {
    Config c;
    DiagSink ig;
    return applySettings(c, R"({"doc":{"lang":"en"}})", ig, SettingTier::Host).touched;
  }();
  return m;
}

const SettingMask& hostWidthMask() {
  static const SettingMask m = [] {
    Config c;
    DiagSink ig;
    return applySettings(c, R"({"host":{"width":300}})", ig, SettingTier::Host).touched;
  }();
  return m;
}

}  // namespace

void Doc::clearBranchCaches(bool paint, bool paged) {
  if (paint) {
    paintCacheKey_ = {};
    paintDlKey_ = {};
    paintHtmlValid_ = false;
    paintDlValid_ = false;
    paintHtmlCache_.clear();
    paintDlCache_.clear();
    paintSheetCache_.clear();
    paintCssCache_.clear();
    semCssValid_ = false;
    semSheetCache_.clear();
    semCssCache_.clear();
    paintDiagsCache_.clear();
  }
  if (paged) {
    pageCacheKey_ = {};
    pagedHtmlValid_ = false;
    pageCacheHeight_ = 0;
    pagedHtmlCache_.clear();
    pagedSheetCache_.clear();
    pagedCssCache_.clear();
    pagedDiagsCache_.clear();
  }
}

void Doc::clearMeasureState() {
  rt.batch = {};
  faces.clear();
  sessionMk_.clear();
  metrics.invalidate();
  mathCache.clear();
  pendingMeasureValid_ = false;
  runningStyle_ = ~0u;
  runningFace_ = ~0u;
  tops.clear();
  emitted.clear();
  mathArena.reset();
  if (validThrough >= (int)Stage::Emit) validThrough = (int)Stage::BoxTree;
}

void Doc::dropThroughEmit() {
  if (validThrough >= (int)Stage::Emit) validThrough = (int)Stage::BoxTree;
  pendingMeasureValid_ = false;
  runningStyle_ = ~0u;
  runningFace_ = ~0u;
  clearBranchCaches(true, true);
}

void Doc::invalidateFrom(Stage s) {
  pendingMeasureValid_ = false;
  if (validThrough >= (int)s) validThrough = (int)s - 1;
  if (s <= Stage::Paint || s <= Stage::Paginate) {
    clearBranchCaches(s <= Stage::Layout || s == Stage::Paint,
                      s <= Stage::Layout || s == Stage::Paginate || s == Stage::Paint);
  }
  if (s <= Stage::Layout) layoutAsks = 0;  // a new layout: its own rounds
  if (s <= Stage::Measure) clearMeasureState();
  if (s <= Stage::Emit) {
    runningStyle_ = ~0u;
    runningFace_ = ~0u;
    tops.clear();
    emitted.clear();
    mathCache.clear();
    mathArena.reset();
  }
  if (s <= Stage::SoftBreak) {
    waitTokens.clear();
    waitBoxes.clear();
  }
}

Session& Doc::session() {
  if (!session_) {
    session_ = std::make_shared<Session>();
    session_->refs++;
  }
  return *session_;
}

void Doc::attach(std::shared_ptr<Session> s) {
  if (!s || s == session_) return;
  if (session_) session_->refs--;
  session_ = std::move(s);
  session_->refs++;
  sessionMk_.clear();
  sessionMkEpoch_ = session_->mkEpoch();
}

u32 Doc::sessionMk(FaceId f) {
  Session& s = session();
  if (sessionMkEpoch_ != s.mkEpoch()) {
    sessionMk_.clear();
    sessionMkEpoch_ = s.mkEpoch();
  }
  if (f < sessionMk_.size() && sessionMk_[f] != ~0u) return sessionMk_[f];
  const FaceKey& k = faces.get(f);
  std::string b;
  auto str = [&](StrRef r) {
    std::string_view v = strs.get(r);
    const u32 n = (u32)v.size();
    b.append((const char*)&n, 4);
    b.append(v);
  };
  auto f64 = [&](double v) {
    if (v == 0) v = 0;  // -0
    if (v != v) v = std::numeric_limits<double>::quiet_NaN();
    b.append((const char*)&v, 8);
  };
  str(k.family);
  b.append((const char*)&k.faceDigest, 8);
  f64(k.sizePx);
  b.append((const char*)&k.weight, 2);
  b += (char)k.italic;
  b += (char)k.caps;
  str(k.features);
  str(k.lang);
  f64(k.dppx);
  if (sessionMk_.size() <= f) sessionMk_.resize((size_t)f + 1, ~0u);
  return sessionMk_[f] = s.metricKey(b);
}

bool Doc::Backing::width(FaceId f, StrRef s, double& px) const {
  return d->session().width(d->sessionMk(f), d->strs.get(s), px);
}
bool Doc::Backing::vmet(FaceId f, double& asc, double& desc) const {
  return d->session().vmet(d->sessionMk(f), asc, desc);
}
bool Doc::Backing::ink(FaceId f, double& asc, double& desc) const {
  return d->session().ink(d->sessionMk(f), asc, desc);
}

Doc::Doc() {
  faces.bind(cfg, &styles, &strs);
  metrics.bind(&faces);
  metrics.bindBacking(&backing);
}

Doc::~Doc() {
  if (session_) session_->refs--;
}

void Doc::rebuildConfig() {
  cfg = Config{};
  mergeConfig(cfg, templateCfg_, templateMask_);
  mergeConfig(cfg, docCfg_, docMask_);
  mergeConfig(cfg, hostCfg_, hostMask_);
}

int Doc::configure(std::string_view json) {
  DiagSink tmp;
  tmp.begin(DiagOrigin::Settings);
  Config nextHost = hostCfg_;
  SettingsPatch p = applySettings(nextHost, json, tmp, SettingTier::Host);
  auto commitDiags = [&] {
    diags.begin(DiagOrigin::Settings);
    for (Diag& d : tmp.items) diags.items.push_back(std::move(d));
  };
  if (!p.applied) {
    commitDiags();
    return kApplied;
  }
  SettingMask nextMask = hostMask_;
  nextMask.merge(p.touched);
  Config nextCfg;
  mergeConfig(nextCfg, templateCfg_, templateMask_);
  mergeConfig(nextCfg, docCfg_, docMask_);
  mergeConfig(nextCfg, nextHost, nextMask);
  const Stage first = firstStage(p.affects);
  const bool hasPartialEmit = !tops.empty() || !emitted.empty() || faces.count() > 0 || !waitBoxes.empty();
  if ((int)first > validThrough && !(first <= Stage::Measure && hasPartialEmit)) {
    commitDiags();
    hostCfg_ = std::move(nextHost);
    hostMask_ = nextMask;
    cfg = std::move(nextCfg);
    if (done(Stage::Ingest) && raw.ok) documentLanguage();
    clearBranchCaches((p.affects & stageBit(Stage::Paint)) != 0,
                      (p.affects & (stageBit(Stage::Paginate) | stageBit(Stage::Paint))) != 0);
    return kApplied;
  }
  if (first <= Stage::Execute) return kReexecute;
  for (int k = (int)first; k <= validThrough; k++)
    if (!reentrant(kStageRerun[k])) return kRebuild;
  commitDiags();
  hostCfg_ = std::move(nextHost);
  hostMask_ = nextMask;
  cfg = std::move(nextCfg);
  if (done(Stage::Ingest) && raw.ok) documentLanguage();
  invalidateFrom(first);
  if (first > Stage::Layout) {
    clearBranchCaches((p.affects & stageBit(Stage::Paint)) != 0,
                      (p.affects & (stageBit(Stage::Paginate) | stageBit(Stage::Paint))) != 0);
  }
  return kApplied;
}

bool Doc::forkInto(Doc& f, std::string_view patch,
                   const std::unordered_map<std::string, std::string>* extraInputs) const {
  if (!done(Stage::Ingest)) return false;
  f.registryBase = registryBase;
  f.hostCfg_ = hostCfg_;
  f.hostMask_ = hostMask_;
  f.inputs = inputs;  // (plan P3-31: its declared inputs are its identity)
  if (extraInputs)
    for (const auto& [k, v] : *extraInputs) f.inputs[k] = v;
  f.diags.begin(DiagOrigin::Settings);
  SettingsPatch p = applySettings(f.hostCfg_, patch, f.diags, SettingTier::Host);
  f.hostMask_.merge(p.touched);
  if (p.applied && firstStage(p.affects) <= Stage::Execute) return false;
  f.rebuildConfig();
  for (const Diag& d : diags.items)  // compile happened once, for both
    if (d.origin == DiagOrigin::Compile) f.diags.items.push_back(d);
  for (StrRef r = 1; r < (StrRef)strs.count(); r++) f.strs.intern(strs.get(r));
  f.styles = styles;
  f.attach(session_);  // the fork shares its source's Session (plan P1-21)
  const bool mathChanged = extraInputs && extraInputs->count("mathFonts");
  if (!(p.affects & stageBit(Stage::Measure)) && !mathChanged) {  // faces and answers stay valid
    f.faces = faces;
    f.faces.bind(f.cfg, &f.styles, &f.strs);
    f.metrics = metrics;
    f.metrics.bind(&f.faces);
    f.metrics.bindBacking(&f.backing);
  }
  f.validThrough = (int)Stage::Execute;
  if (!f.ingest((const u8*)opsBytes.data(), opsBytes.size())) return false;
  // settled answers replay by key (content-keyed: the same key, the same
  // answer), so the fork does not ask again
  for (u32 i = 0; i < f.rt.tokenNeeds.size(); i++) {
    const TokenNeed& t = f.rt.tokenNeeds[i];
    if (t.st != ResState::Pending) continue;
    const TokenNeed* src = rt.tokens(strs.find(f.strs.get(t.lang)), strs.find(f.strs.get(t.body)), t.overlays);
    if (src && src->st != ResState::Pending) f.settleTokens(i, src->toks.data(), src->toks.size(), src->st);
  }
  for (u32 i = 0; i < f.rt.boxNeeds.size(); i++) {
    const BoxNeed& b = f.rt.boxNeeds[i];
    if (b.st != ResState::Pending) continue;
    const BoxNeed* src = rt.box(b.kind, strs.find(f.strs.get(b.src)), b.availPx);
    if (src && src->st != ResState::Pending)
      f.settleBox(i, src->w, src->h, src->baseline, src->st == ResState::Failed);
  }
  // (plan P3-28) the boxes measured at a width: a fork at the same widths
  // asks again for none of them (strings are cloned: same refs)
  for (const BoxNeed& b : rt.boxNeeds)
    if (b.st == ResState::Ready) {
      bool fresh = false;
      const u32 i = f.rt.needBox(b.kind, b.src, b.availPx, b.span, &fresh);
      if (fresh) f.settleBox(i, b.w, b.h, b.baseline, false);
    }
  return true;
}

void Doc::compile(std::string source) {
  if (validThrough >= (int)Stage::Compile) {
    diags.add(Sev::Error, "doc-reuse", {}, "compile on a document that already compiled: use a new document");
    return;
  }
  diags.begin(DiagOrigin::Compile);
  validThrough = (int)Stage::Compile;
  src.init(std::move(source));
  skel = linepass(src, arena, diags, FrontEndOptions{cfg.frontMatter});  // (plan P3-35) its host options
  ast = parseDoc(src, skel, arena, strs, diags);
  js = codegen(ast, src, strs, CodegenOptions{cfg.trust == kTrustSafe}, &diags);
}

bool Doc::ingest(const u8* buf, size_t len) {
  if (done(Stage::Ingest)) {
    diags.add(Sev::Error, "doc-reuse", {}, "ingest on a document that already ingested: use a new document");
    return false;
  }
  opsBytes.assign((const char*)buf, len);
  if (!stageIngest()) return false;
  stageResolve();
  stageSoftBreak();
  return true;
}

bool Doc::stageIngest() {
  diags.begin(DiagOrigin::Ingest);
  decodeOps((const u8*)opsBytes.data(), opsBytes.size(), raw, diags);  // raw views raw.blob
  validThrough = std::min(validThrough, (int)Stage::Execute);
  if (!raw.ok) return false;
  templateCfg_ = Config{};
  templateMask_ = SettingMask{};
  docCfg_ = Config{};
  docMask_ = SettingMask{};
  tokens_.clear();
  for (const RawSetting& s : raw.settings) {
    Config& targetCfg = s.tier == 0 ? templateCfg_ : docCfg_;
    SettingMask& targetMask = s.tier == 0 ? templateMask_ : docMask_;
    SettingsPatch sp = applySettings(targetCfg, raw.strings[s.json], diags,
                                     s.tier == 0 ? SettingTier::Template : SettingTier::Doc, s.span);
    targetMask.merge(sp.touched);
  }
  rebuildConfig();
  {
    std::unordered_map<std::string, size_t> idxByName;
    for (u8 t = 0; t <= 1; t++) {
      for (const RawToken& rt : raw.tokens) {
        if (rt.tier != t) continue;
        std::string k(raw.strings[rt.name]);
        std::string v(raw.strings[rt.value]);
        if (auto it = idxByName.find(k); it != idxByName.end()) tokens_[it->second].second = std::move(v);
        else {
          idxByName.emplace(k, tokens_.size());
          tokens_.push_back({std::move(k), std::move(v)});
        }
      }
    }
  }
  documentLanguage(true);
  registryOwn = declaredRegistry(raw, cfg, registryBase, diags);
  registry = registryOwn.get();
  // the base rules (plan P3-01): the engine's defaults, then host/doc/template rules
  {
    JsonValue settings;
    JsonReader jr;
    jr.parse(settingsJson(cfg), settings);
    auto setting = [&](std::string_view path, std::string& out) -> bool {
      const JsonValue* v = &settings;
      for (size_t at = 0; v && at <= path.size();) {
        size_t dot = path.find('.', at);
        if (dot == std::string_view::npos) dot = path.size();
        v = v->get(path.substr(at, dot - at));
        at = dot + 1;
      }
      out.clear();
      if (!v) return false;
      if (v->t == JsonValue::T::Num) appendf(out, "%g", v->num);
      else if (v->t == JsonValue::T::Bool) out = v->b ? "true" : "false";
      else if (v->t == JsonValue::T::Str) out = v->str;
      else return false;
      return true;
    };
    // a code block's rule by its fence tag (lang)
    auto codeRule = [&](std::string_view lang, ArgK key, std::string_view value) {
      StyleRule r;
      r.sel.kind = (u16)Kind::codeblock;
      r.sel.where.push_back({ArgK::lang, strs.intern(lang)});
      r.patch.push_back({key, ArgTag::Str, 0, strs.intern(value)});
      return r;
    };
    std::vector<StyleRule> host;
    const auto& byLang = cfg.codeFontFeaturesByLang;
    for (const auto& [lang, feats] : byLang)
      for (const LangAlias& a : kLangAliases)
        if (a.lang == languageOfTag(lang) && a.tag != lang && !byLang.count(std::string(a.tag)))
          host.push_back(codeRule(a.tag, ArgK::features, feats));
    for (const auto& [lang, feats] : byLang) host.push_back(codeRule(lang, ArgK::features, feats));
    auto addRules = [&](const std::string& json, bool allowForce) {
      if (json.empty()) return;
      const SettingText noSetting;
      for (StyleRule& r : parseRules(json, strs, diags, "style.rules", allowForce ? setting : noSetting, allowForce))
        host.push_back(std::move(r));
    };
    addRules(templateCfg_.styleRules, false);
    addRules(docCfg_.styleRules, false);
    addRules(hostCfg_.styleRules, true);
    std::vector<StyleRule> defaults = parseRules(defaultRulesJson(), strs, diags, "defaults", setting, true);
    for (const LangProfile& p : kProfiles) defaults.push_back(codeRule(p.tag, ArgK::overlays, overlayNames(p.overlays)));
    for (StyleRule& r : defaults) r.builtin = true;
    cascade.setBase(std::move(defaults), std::move(host));
  }
  tree = instantiate(raw, arena, strs, styles, nodeProps, cascade, diags, *registry,
                     cfg.allowRawHtml && cfg.trust != kTrustSafe);
  checkDeclarations(raw, tree, *registry, strs, diags);
  mathEnv.build(tree.decls, strs, diags);
  validThrough = (int)Stage::Ingest;
  return true;
}

const std::unordered_map<std::string, std::string>& Doc::projectUrls() {
  if (projectUrlsFrom_ != cfg.projectUrls) {
    projectUrlsFrom_ = cfg.projectUrls;
    projectUrls_.clear();
    JsonValue v;
    JsonReader rd;
    if (!cfg.projectUrls.empty() && rd.parse(cfg.projectUrls, v) && v.t == JsonValue::T::Obj)
      for (size_t k = 0; k < v.keys.size(); k++)
        if (v.vals[k].t == JsonValue::T::Str) projectUrls_[v.keys[k]] = v.vals[k].str;
  }
  return projectUrls_;
}

bool Doc::setInput(std::string_view name, std::string_view bytes) {
  bool known = false;
#define INPUT(n, version, schema, stage) known = known || name == #n;
#include "inputs.def"
#undef INPUT
  if (!known) {
    diags.add(Sev::Warning, "input-unknown", {}, "no declared input '" + std::string(name) + "' (inputs.def)");
    return false;
  }
  if (done(Stage::Ingest)) {
    diags.add(Sev::Warning, "input-late", {}, "input '" + std::string(name) + "' after Ingest: ignored (fork a new document)");
    return false;
  }
  inputs[std::string(name)] = std::string(bytes);
  return true;
}

void Doc::documentLanguage(bool reportInvalid) {
  std::string_view declared;
  std::string_view declaredDir;
  for (const RawDecl& d : raw.decls) {
    if (d.type >= DECL_COUNT || std::string_view(kDecls[d.type].name) != "doc") continue;
    for (const ArgVal& a : d.args) {
      if (a.key == ArgK::ext && a.tag == ArgTag::Str && a.name < raw.strings.size() && raw.strings[a.name] == "lang" &&
          a.ref < raw.strings.size() && !raw.strings[a.ref].empty()) {
        const std::string_view cand = raw.strings[a.ref];
        if (matchDomain(TextDomain::Lang, cand)) declared = cand;
        else if (reportInvalid)
          diags.add(Sev::Warning, "decl-invalid", d.span,
                    "doc.lang '" + std::string(cand) + "' is not a valid language tag (ignored)");
      } else if ((a.key == ArgK::dir ||
                  (a.key == ArgK::ext && a.name < raw.strings.size() && raw.strings[a.name] == "dir")) &&
                 a.tag == ArgTag::Str && a.ref < raw.strings.size() && !raw.strings[a.ref].empty()) {
        const std::string_view cand = raw.strings[a.ref];
        if (cand == "ltr" || cand == "rtl" || cand == "auto") declaredDir = cand;
        else if (reportInvalid)
          diags.add(Sev::Warning, "decl-invalid", d.span,
                    "doc.dir '" + std::string(cand) + "' is not 'ltr', 'rtl', or 'auto' (ignored)");
      }
    }
  }
  docDir = std::string(declaredDir);
  if (!declared.empty()) {
    cfg.lang = std::string(declared);
    langSource = "document";
  } else if (cfg.lang == "auto") {
    cfg.lang = detectDocumentLang(raw);
    langSource = "detected";
  } else {
    const SettingMask& kLangBit = docLangMask();
    if (hasMaskBit(hostMask_, kLangBit)) langSource = "host";
    else if (hasMaskBit(docMask_, kLangBit)) langSource = "document";
    else if (hasMaskBit(templateMask_, kLangBit)) langSource = "template";
    else langSource = "host";
  }
}

void Doc::stageResolve() {
  diags.begin(DiagOrigin::Resolve);
  resolveMathFonts();
  resolveDoc(tree, arena, strs, styles, nodeProps, cascade, cfg, diags, *registry, index, inputs["labels"]);
  validThrough = (int)Stage::Resolve;
}

void Doc::stageSoftBreak() {
  resolveSoftBreaks(tree.root, arena, strs, styles);
  refreshExcerpts(index, *registry, strs);
  rt.clear();
  waitTokens.clear();
  waitBoxes.clear();
  if (tree.root) {
    waitTokens.resize(tree.root->kids.size());
    waitBoxes.resize(tree.root->kids.size());
    for (u32 pid = 0; pid < tree.root->kids.size(); pid++) {
      scanTokenNeeds(tree.root->kids[pid], pid);
      scanImageNeeds(tree.root->kids[pid]);
    }
  }
  scanHyphNeeds();
  validThrough = (int)Stage::SoftBreak;
}

bool Doc::ownPatterns(std::string_view tag) const {
  if (residentHyphenLang(tag) || !localeHyphenates(tag, &tree.decls, &strs)) return false;
  const std::string full = maximizeLocale(tag);  // lang-Script-REGION
  for (std::string_view cjk : {"-Hani", "-Hans", "-Hant", "-Jpan", "-Kore", "-Hang", "-Hira", "-Kana", "-Bopo"})
    if (full.find(cjk) != std::string::npos) return false;
  return true;
}

void Doc::collectLangs(const ContentNode* n) {
  if (!n) return;
  const StrRef l = styles.get(n->style).lang;
  if (std::find(hyphLangs_.begin(), hyphLangs_.end(), l) == hyphLangs_.end()) hyphLangs_.push_back(l);
  for (const ContentNode* k : n->kids) collectLangs(k);
}

void Doc::scanHyphNeeds() {
  hyphLangs_.assign(1, 0);
  hyphResolved_ = false;
  collectLangs(tree.root);
  for (StrRef l : hyphLangs_) {
    const std::string_view tag = langTag(l);
    if (!ownPatterns(tag)) continue;
    bool fresh = false;
    const u32 i = rt.needHyph(strs.intern(tag), &fresh);
    std::shared_ptr<const HyphenDict> d;
    if (fresh && session().hyph(tag, d)) settleHyph(i, std::move(d));
  }
}

void Doc::settleHyph(u32 i, std::shared_ptr<const HyphenDict> d) {
  HyphNeed& h = rt.hyphNeeds[i];
  h.st = d ? ResState::Ready : ResState::Failed;
  h.dict = std::move(d);
  invalidateFrom(Stage::Emit);
}

void Doc::resolveHyph() {
  if (hyphResolved_) return;
  hyphResolved_ = true;
  rt.hyphDicts.clear();
  for (StrRef l : hyphLangs_) {
    const std::string_view tag = langTag(l);
    const HyphenDict* d = &residentHyphenDict();
    if (ownPatterns(tag)) {
      const HyphNeed& h = rt.hyphNeeds[rt.needHyph(strs.intern(tag))];
      d = h.dict.get();
      if (!d) {
        for (const std::string& name : localeChain(tag))
          if (name != "root" && residentHyphenLang(name)) d = &residentHyphenDict();
        diags.addAs(DiagOrigin::Resolve, d ? Sev::Info : Sev::Warning, "hyph-unavailable", {},
                    "no hyphenation patterns for '" + std::string(tag) + "' (the host has none): " +
                        (d ? "en-US's are used" : "its words break only at soft and explicit hyphens"));
      }
    }
    rt.hyphDicts[l] = d;
  }
}

void Doc::resolveMathFonts() {
  std::vector<std::shared_ptr<const OwnedMathFont>> own;
  if (auto it = inputs.find("mathFonts"); it != inputs.end() && !it->second.empty()) {
    std::string err;
    own = session().mathFonts.loadAll(it->second, err);
    if (!err.empty())
      diags.add(Sev::Warning, "math-font-invalid", {}, "a math font of the input mathFonts is not loaded: " + err);
  }
  const MathFont* euler = &embeddedMathFont();
  auto byName = [&](std::string_view n) -> std::pair<const MathFont*, std::shared_ptr<const OwnedMathFont>> {
    for (const auto& sp : own)
      if (sp->font.name == n) return {&sp->font, sp};
    if (n == euler->name) return {euler, nullptr};
    return {nullptr, nullptr};
  };
  std::vector<const MathFont*> chain;
  std::vector<std::shared_ptr<const OwnedMathFont>> pinned;
  auto add = [&](const MathFont* f, std::shared_ptr<const OwnedMathFont> sp) {
    if (std::find(chain.begin(), chain.end(), f) == chain.end()) {
      chain.push_back(f);
      if (sp) pinned.push_back(std::move(sp));
    }
  };
  JsonValue v;
  JsonReader rd;
  if (!cfg.mathFonts.empty() && rd.parse(cfg.mathFonts, v) && v.t == JsonValue::T::Arr && !v.arr.empty()) {
    for (const JsonValue& x : v.arr) {
      if (x.t != JsonValue::T::Str) continue;
      if (auto [f, sp] = byName(x.str); f != nullptr) add(f, std::move(sp));
      else
        diags.add(Sev::Warning, "math-font-unknown", {},
                  "no math font named '" + x.str + "' (the embedded 'euler', or a font of the input mathFonts)");
    }
  } else {
    for (const auto& sp : own) add(&sp->font, sp);
    add(euler, nullptr);
  }
  if (chain.empty()) add(euler, nullptr);
  const MathFont& p = *chain[0];
  auto ratio = [](const MathFont& f, C c) { return (double)f.constant(c) / f.upem; };
  for (size_t k = 1; k < chain.size(); k++)
    for (C c : {C::AxisHeight, C::AccentBaseHeight}) {
      const double a = ratio(p, c), b = ratio(*chain[k], c);
      if (a > 0 && std::abs(b - a) > 0.05 * a) {
        diags.add(Sev::Warning, "math-font-mismatch", {},
                  "math font '" + std::string(chain[k]->name) + "' differs from the primary '" + std::string(p.name) +
                      "' in its " + (c == C::AxisHeight ? "axis height" : "x-height") +
                      " by more than 5%: its glyphs sit on the primary's constants");
        break;
      }
    }
  mathEnv.ownedFonts = std::move(pinned);
  mathEnv.fonts = std::move(chain);
}

void Doc::scanTokenNeeds(const ContentNode* n, u32 pid) {
  if (!n) return;
  if (n->kind == Kind::codeblock && !n->kids.empty() && n->kids[0]->kind == Kind::text) {
    const StrRef lang = attrStr(n, ArgK::lang);
    if (lang && !strs.get(lang).empty()) {
      const StrRef body = n->kids[0]->str;
      std::vector<std::string_view> unknown;
      const u32 overlays = overlayMask(strs.get(nodeProps.get(n->props).codeOverlays), &unknown);
      for (std::string_view u : unknown)
        diags.add(Sev::Warning, "code-overlay", n->span,
                  "no overlay '" + std::string(u) + "' (engine/schema/languages.json has: " + overlayNames(~0u) + ")");
      bool fresh = false;
      const u32 i = rt.needTokens(lang, body, overlays, &fresh);
      TokenNeed& need = rt.tokenNeeds[i];
      if (fresh && overlays) {
        need.spans = overlaySpans(strs.get(body), overlays);
        if (!need.spans.empty()) need.sent = strs.intern(maskSpans(strs.get(body), need.spans));
      }
      waitTokens[pid].push_back(i);
      std::vector<CodeToken> toks;
      if (need.st == ResState::Pending &&
          (session().answerTokens(strs.get(lang), strs.get(need.sent), toks) ||
           session().tokens(strs.get(lang), strs.get(need.sent), toks)))
        settleTokens(i, toks.data(), toks.size(), ResState::Ready);
    }
  }
  for (const ContentNode* k : n->kids) scanTokenNeeds(k, pid);
}

void Doc::scanImageNeeds(const ContentNode* n, Span outer) {
  if (!n) return;
  if (!n->span.empty()) outer = n->span;
  if (n->kind == Kind::image) {
    const double iw = attrNum(n, ArgK::w, 0), ih = attrNum(n, ArgK::h, 0);
    const StrRef src = attrStr(n, ArgK::src);
    if (src && !safeImageSrc(strs.get(src)))
      diags.add(Sev::Warning, "image-src", n->span.empty() ? outer : n->span, "image src scheme not allowed");
    else if (src && !(iw > 0 && ih > 0))
      rt.needBox(BoxKind::Image, src, 0, outer);
  }
  for (const ContentNode* k : n->kids) scanImageNeeds(k, outer);
}

void Doc::settleTokens(u32 i, const CodeToken* toks, size_t n, ResState st) {
  if (i >= rt.tokenNeeds.size() || rt.tokenNeeds[i].st != ResState::Pending) return;
  TokenNeed& t = rt.tokenNeeds[i];
  if (st == ResState::Ready && !validTokens(strs.get(t.sent), toks, n)) {
    diags.addAs(DiagOrigin::Provide, Sev::Warning, "provider-invalid", {},
                "code tokens for '" + std::string(strs.get(t.lang)) + "' rejected: unsorted, overlapping, "
                "off a UTF-8 boundary, past the body or of an unknown tag");
    st = ResState::Failed;
  }
  t.st = st;
  if (st == ResState::Ready) t.toks.assign(toks, toks + n);
  if (st == ResState::Ready && !t.spans.empty()) t.merged = mergeSpans(t.toks, t.spans);
  dropThroughEmit();
}

void Doc::settleBox(u32 i, double wPx, double hPx, double baselinePx, bool failed) {
  if (i >= rt.boxNeeds.size() || rt.boxNeeds[i].st != ResState::Pending) return;
  BoxNeed& b = rt.boxNeeds[i];
  const bool image = b.kind == BoxKind::Image;
  if (!failed && std::isfinite(wPx) && std::isfinite(hPx) && (image ? wPx > 0 && hPx > 0 : hPx >= 0)) {
    b.st = ResState::Ready;
    b.w = image ? wPx : b.availPx;
    b.h = hPx;
    b.baseline = std::isfinite(baselinePx) && baselinePx >= 0 && baselinePx <= hPx ? baselinePx : hPx;
  } else {
    b.st = ResState::Failed;
    if (image)
      diags.addAs(DiagOrigin::Provide, Sev::Warning, "image-load", b.span,
                  "image failed to load: " + std::string(strs.get(b.src)));
    else
      diags.addAs(DiagOrigin::Provide, Sev::Warning, "box-measure", b.span,
                  "the host could not measure a raw(measure: 'host') box: its declared size is used");
  }
  pendingMeasureValid_ = false;
  if (b.emit) dropThroughEmit();
}

BoxAnswer Doc::BoxPull::answerOf(const BoxNeed& b) {
  BoxAnswer a;
  a.ready = b.st == ResState::Ready;
  a.pending = b.st == ResState::Pending;
  if (a.ready) a.w = b.w, a.h = b.h, a.baseline = b.baseline;
  return a;
}

BoxAnswer Doc::BoxPull::ask(BoxKind kind, StrRef ref, double widthPx, Span span) {
  if (mode == Mode::Lookup) {
    const BoxNeed* b = d.rt.box(kind, ref, widthPx);
    if ((!b || b->st == ResState::Pending) && (kind == BoxKind::Html || kind == BoxKind::Svg))
      missedHost = true;
    return b ? answerOf(*b) : BoxAnswer{};
  }
  bool fresh = false;
  const u32 i = d.rt.needBox(kind, ref, widthPx, span, &fresh);
  if (emit) d.rt.boxNeeds[i].emit = true;
  double h = 0, base = 0;
  if (fresh && kind == BoxKind::Svg && svgBoxPx(d.strs.get(ref), widthPx, h, base))
    d.settleBox(i, widthPx, h, base, false);
  BoxNeed& b = d.rt.boxNeeds[i];
  if (b.st == ResState::Pending) {
    if (mode == Mode::Ask) {
      if (std::find(filed.begin(), filed.end(), i) == filed.end()) filed.push_back(i);
    } else {
      b.st = ResState::Failed;
      d.diags.add(Sev::Warning, "box-unsettled", b.span,
                  kind == BoxKind::Image
                      ? "an image's size was still unanswered after " + std::to_string(kLayoutAsks) +
                            " rounds: its placeholder is used"
                      : "a raw(measure: 'host') box was still unmeasured after " + std::to_string(kLayoutAsks) +
                            " rounds (its width kept changing): its declared size is used");
    }
  }
  return answerOf(b);
}

void Doc::provideImage(u32 id, double wPx, double hPx) {
  if (id >= rt.boxNeeds.size() || rt.boxNeeds[id].st != ResState::Pending) return unmatched("image", id);
  settleBox(id, wPx, hPx, hPx, false);
}

void Doc::provideTokens(u32 id, const CodeToken* toks, size_t n) {
  if (id >= rt.tokenNeeds.size() || rt.tokenNeeds[id].st != ResState::Pending) return unmatched("tokens", id);
  settleTokens(id, toks, n, ResState::Ready);
}

void Doc::unmatched(const char* kind, u32 id) {
  diags.addAs(DiagOrigin::Provide, Sev::Warning, "provider-invalid", {},
              std::string(kind) + " answer " + std::to_string(id) + " matches no pending need");
}

void Doc::requests(std::string& out, u32 kinds) {
  auto want = [&](ResKind k) { return kinds == 0 || (kinds >> (u16)k & 1); };
  ResourceTable::Batch& b = rt.batch;
  b = {};
  b.id = rt.nextBatch++;
  b.open = true;
  if (want(ResKind::textWidth) || want(ResKind::fontVmet) || want(ResKind::fontInk)) {
    MeasureRequest mr = pendingRequests();
    if (want(ResKind::textWidth)) b.words = std::move(mr.words);
    if (want(ResKind::fontVmet)) b.vmets = std::move(mr.vmetFaces);
    if (want(ResKind::fontInk)) b.inks = std::move(mr.inkFaces);
  }
  for (u32 i = 0; i < rt.tokenNeeds.size() && want(ResKind::codeTokens); i++)
    if (rt.tokenNeeds[i].st == ResState::Pending) b.tokens.push_back(i);
  for (u32 i = 0; i < rt.boxNeeds.size() && want(ResKind::boxInfo); i++)
    if (rt.boxNeeds[i].st == ResState::Pending) b.boxes.push_back(i);
  for (u32 i = 0; i < rt.hyphNeeds.size() && want(ResKind::hyphPatterns); i++)
    if (rt.hyphNeeds[i].st == ResState::Pending) b.hyphs.push_back(i);
  WireBatch w;
  w.batch = b.id;
  std::unordered_map<StrRef, u32> strIdx;
  auto str = [&](StrRef r) -> u32 {
    auto it = strIdx.find(r);
    if (it != strIdx.end()) return it->second;
    return strIdx[r] = w.str(strs.get(r));
  };
  std::unordered_map<FaceId, u32> mkIdx;
  auto mk = [&](FaceId f) -> u32 {
    auto it = mkIdx.find(f);
    if (it != mkIdx.end()) return it->second;
    const FaceKey& k = faces.get(f);
    WireMetricKey m;
    m.stack = str(k.family);
    m.faceDigest = k.faceDigest;
    m.sizePx = k.sizePx;
    m.weight = k.weight;
    m.italic = k.italic;
    m.features = str(k.features);
    m.lang = str(k.lang);
    m.dppx = k.dppx;
    w.mks.push_back(m);
    return mkIdx[f] = (u32)w.mks.size() - 1;
  };
  auto kind = [&](ResKind k, size_t n) -> WireKind& {
    WireKind& wk = w.kinds.emplace_back();
    wk.kind = (u16)k;
    wk.rows.resize(n);
    for (u32 i = 0; i < n; i++) wk.rows[i].resId = i;
    return wk;
  };
  if (!b.boxes.empty()) {
    WireKind& k = kind(ResKind::boxInfo, b.boxes.size());
    for (size_t i = 0; i < b.boxes.size(); i++) {
      const BoxNeed& bn = rt.boxNeeds[b.boxes[i]];
      k.rows[i].col[0] = (u64)bn.kind;
      k.rows[i].col[1] = str(bn.src);
      k.rows[i].setF64(2, bn.availPx);
    }
  }
  if (!b.hyphs.empty()) {
    WireKind& k = kind(ResKind::hyphPatterns, b.hyphs.size());
    for (size_t i = 0; i < b.hyphs.size(); i++) k.rows[i].col[0] = str(rt.hyphNeeds[b.hyphs[i]].lang);
  }
  if (!b.tokens.empty()) {
    WireKind& k = kind(ResKind::codeTokens, b.tokens.size());
    for (size_t i = 0; i < b.tokens.size(); i++) {
      k.rows[i].col[0] = str(rt.tokenNeeds[b.tokens[i]].lang);
      k.rows[i].col[1] = str(rt.tokenNeeds[b.tokens[i]].sent);
    }
  }
  if (!b.vmets.empty()) {
    WireKind& k = kind(ResKind::fontVmet, b.vmets.size());
    for (size_t i = 0; i < b.vmets.size(); i++) k.rows[i].col[0] = mk(b.vmets[i]);
  }
  if (!b.inks.empty()) {
    WireKind& k = kind(ResKind::fontInk, b.inks.size());
    for (size_t i = 0; i < b.inks.size(); i++) k.rows[i].col[0] = mk(b.inks[i]);
  }
  if (!b.words.empty()) {
    WireKind& k = kind(ResKind::textWidth, b.words.size());
    for (size_t i = 0; i < b.words.size(); i++) {
      k.rows[i].col[0] = mk(b.words[i].face);
      k.rows[i].col[1] = str(b.words[i].str);
    }
  }
  encodeWire(w, false, out);
}

bool Doc::provide(const u8* p, size_t n) {
  WireBatch a;
  std::string err;
  if (!decodeWire(p, n, true, a, err) || !rt.batch.open || a.batch != rt.batch.id) {
    if (err.empty())
      err = "answers batch " + std::to_string(a.batch) + ", the open batch is " + std::to_string(rt.batch.id);
    diags.addAs(DiagOrigin::Provide, Sev::Warning, "provider-invalid", {}, "resource answer rejected: " + err);
    return false;
  }
  const ResourceTable::Batch b = std::move(rt.batch);
  rt.batch = {};
  pendingMeasureValid_ = false;
  struct Tally {
    u32 missing = 0, invalid = 0, failed = 0;
  };
  Tally tally[kResKindCount + 1] = {};
  std::vector<u8> seenWords(b.words.size()), seenVmets(b.vmets.size()), seenTokens(b.tokens.size()),
      seenBoxes(b.boxes.size()), seenHyphs(b.hyphs.size()), seenInks(b.inks.size());
  auto fresh = [&](std::vector<u8>& seen, u32 id, Tally& t) {
    if (id >= seen.size() || seen[id]) {
      t.invalid++;
      return false;
    }
    seen[id] = 1;
    return true;
  };
  auto okNum = [](double v) { return std::isfinite(v) && v >= 0; };
  for (const WireKind& k : a.kinds) {
    Tally& t = tally[k.kind <= kResKindCount ? k.kind : 0];
    for (const WireRow& r : k.rows) {
      const bool ok = r.status == 0;
      switch ((ResKind)k.kind) {
        case ResKind::textWidth:
          if (!fresh(seenWords, r.resId, t)) break;
          if (ok && okNum(r.f64(0))) {
            const MeasureItem& w = b.words[r.resId];
            metrics.provideWord(w.str, w.face, r.f64(0));
            if (r.flags & 1) session().putWidth(sessionMk(w.face), strs.get(w.str), r.f64(0));
          } else {
            failWord(b.words[r.resId], ok ? t.invalid : t.failed);
          }
          break;
        case ResKind::fontVmet:
          if (!fresh(seenVmets, r.resId, t)) break;
          if (ok && okNum(r.f64(0)) && okNum(r.f64(1))) {
            metrics.provideVmet(b.vmets[r.resId], r.f64(0), r.f64(1));
            if (r.flags & 1) session().putVmet(sessionMk(b.vmets[r.resId]), r.f64(0), r.f64(1));
          } else {
            failVmet(b.vmets[r.resId], ok ? t.invalid : t.failed);
          }
          break;
        case ResKind::fontInk:
          if (!fresh(seenInks, r.resId, t)) break;
          if (ok && okNum(r.f64(0)) && okNum(r.f64(1))) {
            metrics.provideInk(b.inks[r.resId], r.f64(0), r.f64(1));
            if (r.flags & 1) session().putInk(sessionMk(b.inks[r.resId]), r.f64(0), r.f64(1));
          } else {
            failInk(b.inks[r.resId], ok ? t.invalid : t.failed);
          }
          break;
        case ResKind::codeTokens: {
          if (!fresh(seenTokens, r.resId, t)) break;
          std::vector<CodeToken> toks;
          const bool shaped = r.list.size() % 3 == 0;
          for (size_t i = 0; shaped && i + 2 < r.list.size(); i += 3)
            toks.push_back({r.list[i], r.list[i + 1], (u8)std::min<u32>(r.list[i + 2], 255)});
          if (!ok) t.failed++;
          const u32 ti = b.tokens[r.resId];
          settleTokens(ti, toks.data(), toks.size(), ok && shaped ? ResState::Ready : ResState::Failed);
          const TokenNeed& tn = rt.tokenNeeds[ti];
          if ((r.flags & 1) && tn.st == ResState::Ready)
            session().putTokens(strs.get(tn.lang), strs.get(tn.sent), tn.toks);
          break;
        }
        case ResKind::boxInfo:
          if (!fresh(seenBoxes, r.resId, t)) break;
          settleBox(b.boxes[r.resId], r.f64(0), r.f64(1), r.f64(2), !ok);
          break;
        case ResKind::hyphPatterns: {
          if (!fresh(seenHyphs, r.resId, t)) break;
          const u32 hi = b.hyphs[r.resId];
          const std::string tag(strs.get(rt.hyphNeeds[hi].lang));
          std::shared_ptr<HyphenDict> d;
          if (ok) {
            d = std::make_shared<HyphenDict>();
            std::string hErr;
            if (!HyphenDict::compile(tag, a.strings[r.col[0]], a.strings[r.col[1]], (u8)r.col[2], (u8)r.col[3],
                                     a.strings[r.col[4]], *d, hErr)) {
              diags.addAs(DiagOrigin::Provide, Sev::Warning, "provider-invalid", {},
                          "hyphenation patterns for '" + tag + "' rejected: " + hErr);
              d.reset();
              t.invalid++;
            }
          }
          if (r.flags & 1) session().putHyph(tag, d);
          settleHyph(hi, std::move(d));
          break;
        }
        case ResKind::fontFace:
          t.invalid++;
          break;
      }
    }
  }
  Tally& tw = tally[(u16)ResKind::textWidth];
  for (u32 i = 0; i < seenWords.size(); i++)
    if (!seenWords[i]) failWord(b.words[i], tw.missing);
  Tally& tv = tally[(u16)ResKind::fontVmet];
  for (u32 i = 0; i < seenVmets.size(); i++)
    if (!seenVmets[i]) failVmet(b.vmets[i], tv.missing);
  for (u32 i = 0; i < seenInks.size(); i++)
    if (!seenInks[i]) failInk(b.inks[i], tally[(u16)ResKind::fontInk].missing);
  for (u32 i = 0; i < seenTokens.size(); i++)
    if (!seenTokens[i]) {
      tally[(u16)ResKind::codeTokens].missing++;
      settleTokens(b.tokens[i], nullptr, 0, ResState::Failed);
    }
  for (u32 i = 0; i < seenBoxes.size(); i++)
    if (!seenBoxes[i]) {
      tally[(u16)ResKind::boxInfo].missing++;
      settleBox(b.boxes[i], 0, 0, 0, true);
    }
  for (u32 i = 0; i < seenHyphs.size(); i++)
    if (!seenHyphs[i]) {
      tally[(u16)ResKind::hyphPatterns].missing++;
      settleHyph(b.hyphs[i], nullptr);
    }
  for (const ResKindInfo& k : kResKinds) {
    const Tally& t = tally[(u16)k.kind];
    if (t.missing)
      diags.addAs(DiagOrigin::Provide, Sev::Warning, "provider-missing", {},
                  std::to_string(t.missing) + " " + k.name + " answer(s) missing");
    if (t.invalid)
      diags.addAs(DiagOrigin::Provide, Sev::Warning, "provider-invalid", {},
                  std::to_string(t.invalid) + " " + k.name + " answer(s) invalid");
    if (t.failed)
      diags.addAs(DiagOrigin::Provide, Sev::Warning, "measure-failed", {},
                  std::to_string(t.failed) + " " + k.name + " answer(s) failed");
  }
  return true;
}

void Doc::failWord(const MeasureItem& w, u32& count) {
  count++;
  metrics.provideWord(w.str, w.face, failedWidthPx(strs.get(w.str), faces.get(w.face).sizePx));
}

void Doc::failVmet(FaceId f, u32& count) {
  count++;
  const double px = faces.get(f).sizePx;
  metrics.provideVmet(f, px, 0.3 * px);
}

void Doc::failInk(FaceId f, u32& count) {
  count++;
  const double px = faces.get(f).sizePx;
  metrics.provideInk(f, 0.7 * px, 0.2 * px);
}

Doc::Status Doc::typeset() {
  if (!done(Stage::SoftBreak)) return Status::NeedMeasure;
  if (done(Stage::Layout)) return Status::Ok;
  if (!done(Stage::BoxTree)) {
    boxtree = buildBoxTree(tree, strs, styles, nodeProps, cfg, *registry);
    boxtree.math = &mathEnv;
    boxtree.cascade = &cascade;
    validThrough = (int)Stage::BoxTree;
  }
  if (!done(Stage::Emit)) {
    pendingMeasureValid_ = false;
    if (rt.hyphPending()) return Status::NeedMeasure;
    resolveHyph();
    const size_t n = boxtree.tops.size();
    if (tops.size() != n || emitted.size() != n) {
      tops.assign(n, {});
      emitted.assign(n, 0);
    }
    BoxPull inlineBoxes(*this, BoxPull::Mode::Ask, /*atEmit=*/true);
    EmitPass pass(boxtree, arena, strs, styles, cfg, diags, nullptr, &rt, &inlineBoxes);
    bool waiting = false;
    std::vector<MeasureItem> none;
    for (size_t t = 0; t < n; t++) {
      if (emitted[t]) continue;
      const u32 pid = boxtree.tops[t].pid;
      if (topWaits(pid)) {
        waiting = true;
        continue;
      }
      diags.beginPid(DiagOrigin::Emit, pid);
      inlineBoxes.filed.clear();
      pass.top(t, tops[t], none);
      if (!inlineBoxes.filed.empty()) {
        if (pid >= waitBoxes.size()) waitBoxes.resize(pid + 1);
        waitBoxes[pid].insert(waitBoxes[pid].end(), inlineBoxes.filed.begin(), inlineBoxes.filed.end());
        waiting = true;
        continue;
      }
      emitted[t] = 1;
    }
    diags.origin = DiagOrigin::Emit;
    diags.pid = ~0u;
    diags.sortPids(DiagOrigin::Emit);
    if (waiting) return Status::NeedMeasure;
    validThrough = (int)Stage::Emit;
  }
  if (!done(Stage::Measure)) {
    metrics.setEpsilon((Su)cfg.epsilonPerWordSu);
    BoxPull images(*this, BoxPull::Mode::Ask, /*atEmit=*/false);
    MathCacheCtx mctx{&mathIrScratch, &mathCache, &session().mathCache};
    ObjectEnv oe{arena, strs, styles, cfg.baseSizePx, &diags, &mathEnv, &images, &mathArena, &mctx};
    diags.origin = DiagOrigin::Emit;
    MeasureRequest missing = resolveWidths(tops, metrics, styles, cfg, &oe);
    collectRunningMeasureNeeds(missing);
    diags.pid = ~0u;
    pendingMeasure_ = missing;
    pendingMeasureGen_ = metrics.metricGen();
    pendingMeasureValid_ = true;
    if (!missing.empty() || !images.filed.empty()) return Status::NeedMeasure;
    validThrough = (int)Stage::Measure;
  }
  diags.begin(DiagOrigin::Layout);
  BoxPull boxes(*this, layoutAsks < kLayoutAsks ? BoxPull::Mode::Ask : BoxPull::Mode::Settle, false);
  layout = layoutDoc(tops, metrics, strs, cfg, diags, &session().breakMemo, pagedLayout_, &boxes);
  if (!boxes.filed.empty()) {
    layoutAsks++;
    return Status::NeedMeasure;
  }
  validThrough = (int)Stage::Layout;
  ++layoutEpoch_;
  clearBranchCaches(true, true);
  return Status::Ok;
}

bool Doc::topWaits(u32 pid) const {
  if (pid < waitTokens.size())
    for (u32 i : waitTokens[pid])
      if (rt.tokenNeeds[i].st == ResState::Pending) return true;
  if (pid < waitBoxes.size())
    for (u32 i : waitBoxes[pid])
      if (rt.boxNeeds[i].st == ResState::Pending) return true;
  return false;
}

MeasureRequest Doc::pendingRequests() {
  if (pendingMeasureValid_ && pendingMeasureGen_ == metrics.metricGen()) return pendingMeasure_;
  MathCacheCtx mctx{&mathIrScratch, &mathCache, &session().mathCache};
  ObjectEnv oe{arena, strs, styles, cfg.baseSizePx, &diags, &mathEnv, nullptr, &mathArena, &mctx};
  diags.origin = DiagOrigin::Emit;
  MeasureRequest r = resolveWidths(tops, metrics, styles, cfg, &oe);
  collectRunningMeasureNeeds(r);
  diags.pid = ~0u;
  pendingMeasure_ = r;
  pendingMeasureGen_ = metrics.metricGen();
  pendingMeasureValid_ = true;
  return r;
}

std::string Doc::codeLangsJson() const {
  std::vector<StrRef> seen;
  auto walk = [&](const AstNode* n, auto&& self) -> void {
    if (!n) return;
    if (n->isCall(SugarId::fence)) {
      const StrRef l = side<FenceP>(n).lang;
      if (l && std::find(seen.begin(), seen.end(), l) == seen.end()) seen.push_back(l);
    }
    for (const AstNode* k : n->kids()) self(k, self);
  };
  walk(ast, walk);
  std::string out = "[";
  for (StrRef l : seen) {
    if (out.size() > 1) out += ',';
    jsonString(out, strs.get(l));
  }
  return out + "]";
}

bool Doc::productStage(std::string_view name, Stage& st) {
#define PRODUCT(n, stage) \
  if (name == #n) {       \
    st = Stage::stage;    \
    return true;          \
  }
#include "products.def"
#undef PRODUCT
  return false;
}

bool Doc::productReady(std::string_view name) const {
  Stage st;
  if (!productStage(name, st)) return false;
  if (name == "diags" || name == "diagnostics" || name == "settings" || name == "pagegeom") return true;
  if (st == Stage::Paginate || st == Stage::Paint) return done(Stage::Layout);
  return done(st);
}

Key128 Doc::paintBranchKey() const {
  Hasher h;
  auto str = [&](std::string_view v) {
    const u32 n = (u32)v.size();
    h.bytes(&n, 4);
    h.bytes(v.data(), v.size());
  };
  h.word(layoutEpoch_);
  h.word(((u64)cfg.renderMath << 8) | ((u64)cfg.renderProfile << 16) | (cfg.a11yMathLabel ? 1u : 0u) |
         (cfg.runWidths ? 2u : 0u) | (cfg.a11yTextLayer ? 4u : 0u));
  h.dbl(cfg.baseSizePx);
  str(cfg.idPrefix);
  str(cfg.projectUrls);
  str(cfg.bodyFont);
  str(cfg.cjkFont);
  str(cfg.monoFont);
  str(cfg.monoCjkFont);
  str(cfg.lang);
  str(docDir);
  h.word((u64)tokens_.size());
  for (const auto& [k, v] : tokens_) {
    str(k);
    str(v);
  }
  return h.done();
}

Key128 Doc::pageBranchKey(double pageHeightPx) const {
  Hasher h;
  auto str = [&](std::string_view v) {
    const u32 n = (u32)v.size();
    h.bytes(&n, 4);
    h.bytes(v.data(), v.size());
  };
  const Key128 pk = paintBranchKey();
  h.word(pk.lo);
  h.word(pk.hi);
  h.dbl(cfg.pageWidthPx);
  h.dbl(cfg.pageHeightPx);
  h.dbl(cfg.pageMarginPx);
  str(cfg.pageSize);
  str(cfg.pageMargins);
  str(cfg.pageHeader);
  str(cfg.pageFooter);
  h.dbl(pageHeightPx);
  h.word(pagedLayout_ ? 1u : 0u);
  h.word((u64)runningStyle_);
  h.word(metrics.metricGen());
  return h.done();
}

std::string Doc::product(std::string_view name) {
  if (name == "skeleton") return dumpSkeleton(skel, src);
  if (name == "ast") return dumpAst(ast, src, strs);
  if (name == "js") return js.js;
  if (name == "lower") return dumpLowerProgram(js.program);
  if (name == "program") return js.program;
  if (name == "tokens") return dumpTokens(syntaxTokens(ast, src, strs), src);
  if (name == "outline") return outlineJson(ast, src, strs, diags) + "\n";
  if (name == "frontmatter") {
    if (ast && ast->nkids && ast->kids()[0]->kind == AstKind::Comment &&
        side<CommentP>(ast->kids()[0]).front)
      return std::string(strs.get(ast->kids()[0]->str));
    return {};
  }
  if (name == "codelangs") return codeLangsJson() + "\n";
  if (name == "astjson") return astJson(ast, src, strs) + "\n";
  if (name == "ops") return dumpOps(raw);
  if (name == "fonts") return fontsJson();
  if (name == "tree") return dumpTree(tree, strs, styles);
  if (name == "index") return dumpIndex(index, *registry);
  if (name == "semantic") return renderFallback();
  if (name == "css") return renderCss();
  if (name == "paintcss") return renderPaintCss();
  if (name == "container") return containerJson();
  if (name == "blocktree") return dumpBlockTree(boxtree.tops, strs);
  if (name == "mathir") return dumpMathIRs(tops, strs, &mathEnv);
  if (name == "mathbox") return dumpMathBoxes(tops, strs);
  if (name == "hlist") {
    BoxPull answers(*this, BoxPull::Mode::Lookup, false);
    return dumpHLists(tops, strs, styles, &answers);
  }
  if (name == "breaks") return dumpBreaks(layout);
  if (name == "layout") return dumpLayout(layout);
  if (name == "vlist") return dumpVList(layout, tops);
  if (name == "dl") {
    const Key128 k = paintBranchKey();
    if (paintDlValid_ && paintDlKey_ == k) return paintDlCache_;
    paintDlCache_ = dumpDisplayList(layout, tops, styles, strs, cfg);
    paintDlKey_ = k;
    paintDlValid_ = true;
    return paintDlCache_;
  }
  if (name == "paged") return renderPaged(0.0);
  if (name == "pagegeom") return pageGeomJson(0.0) + "\n";
  if (name == "html") return render();
  if (name == "diags") return dumpDiags();
  if (name == "diagnostics") return diagnosticsJson() + "\n";
  if (name == "settings") return settingsJson(cfg) + "\n";
  if (name == "references") return referencesJson();
  if (name == "docinfo") return docinfoJson();
  if (name == "labels") return labelsProduct(index, *registry, cfg.projectDoc);
  if (name == "contents") return contentsProduct();
  return {};
}

std::string Doc::fontsJson() const {
  std::string out = "[";
  auto strAt = [&](StrRef r) -> std::string_view {
    return r < raw.strings.size() ? raw.strings[r] : std::string_view{};
  };
  for (size_t i = 0; i < raw.fonts.size(); i++) {
    const RawFont& f = raw.fonts[i];
    if (i) out += ',';
    out += "{\"family\":";
    jsonString(out, strAt(f.family));
    out += ",\"src\":";
    jsonString(out, strAt(f.src));
    out += ",\"weight\":";
    jsonString(out, strAt(f.weight));
    out += ",\"style\":";
    jsonString(out, strAt(f.style));
    out += ",\"role\":";
    jsonString(out, strAt(f.role));
    out += ",\"metricsUrl\":";
    jsonString(out, strAt(f.metricsUrl));
    appendf(out, ",\"span\":[%u,%u]}", f.span.start, f.span.end);
  }
  out += "]\n";
  return out;
}

std::string Doc::contentsProduct() {
  std::unordered_set<std::string> want;
  for (const Instance& in : index.instances)
    if (registry->cls(in.cls).outline && in.anchored) want.insert(in.label);
  Arena semMathArena, semIrScratch;
  MathCacheCtx semMathCache{&semIrScratch, nullptr, &session().mathCache};
  SemanticMath sm = semanticMath();
  sm.arena = &semMathArena;
  sm.cache = &semMathCache;
  std::unordered_map<std::string, std::string> titles;
  {
    AnchorScope ids(cfg.idPrefix, /*suppress=*/true);
    titles = renderSemanticTitles(tree, strs, styles, &rt, registry, &cascade, &nodeProps, want, sm);
  }
  std::string out = "{\"v\":1,\"entries\":[";
  bool first = true;
  for (const Instance& in : index.instances) {
    if (!registry->cls(in.cls).outline || !in.anchored) continue;
    out += first ? "\n" : ",\n";
    first = false;
    out += "{\"class\":";
    jsonString(out, registry->cls(in.cls).name);
    appendf(out, ",\"level\":%d,\"number\":", in.level);
    jsonString(out, in.number);
    out += ",\"anchor\":";
    jsonString(out, in.label);
    out += ",\"title\":";
    jsonString(out, in.title);
    out += ",\"html\":";
    const auto t = titles.find(in.label);
    jsonString(out, t != titles.end() ? t->second : std::string());
    out += '}';
  }
  out += "\n]}\n";
  return out;
}

bool Doc::renderReady() {
  if (done(Stage::Layout)) return true;
  diags.add(Sev::Error, "render-precondition", {}, "render before the typeset converged");
  return false;
}

std::string Doc::render() {
  if (!renderReady()) return {};
  const Key128 key = paintBranchKey();
  if (paintHtmlValid_ && paintCacheKey_ == key) {
    diags.begin(DiagOrigin::Render);
    for (const Diag& d : paintDiagsCache_) diags.items.push_back(d);
    return paintHtmlCache_;
  }
  diags.begin(DiagOrigin::Render);
  writerDefects() = {};
  AnchorScope ids(cfg.idPrefix, false, &projectUrls());
  PaintStyleSheet* css = useCssSheet() ? &paintSheetCache_ : nullptr;
  if (css) css->clear();
  std::string html;
  writeRoot(html, "tsr-doc", paintRoot(cfg, &layout, &tokens_, docDir));
  DLBlock b;
  for (size_t p = 0; p < layout.paras.size(); p++) {
    paintBlock(layout, p, tops, strs, cfg, b, &styles, &metrics);
    writeBlock(html, b, styles, strs, cfg.baseSizePx, css);
  }
  html += "</div>\n";
  paintCssCache_ = css ? css->toCss() : std::string();
  reportWriterDefects();
  paintDiagsCache_.clear();
  for (const Diag& d : diags.items)
    if (d.origin == DiagOrigin::Render) paintDiagsCache_.push_back(d);
  paintCacheKey_ = key;
  paintHtmlCache_ = html;
  paintHtmlValid_ = true;
  return html;
}

std::string Doc::renderResult(const Key128* held, size_t nHeld) {
  std::string out;
  renderResultInto(out, held, nHeld, 0);
  return out;
}

void Doc::renderResultInto(std::string& out, const Key128* held, size_t nHeld, size_t prefixBytes) {
  if (!renderReady()) {
    out.assign(prefixBytes, '\0');
    return;
  }
  diags.begin(DiagOrigin::Render);
  writerDefects() = {};
  const auto& urls = projectUrls();
  AnchorScope ids(cfg.idPrefix, false, &urls);
  std::unordered_set<Key128, Key128Hash> have(held, held + nHeld);
  std::string root;
  writeRoot(root, "tsr-doc", paintRoot(cfg, &layout, &tokens_, docDir));
  while (!root.empty() && root.back() == '\n') root.pop_back();
  PaintStyleSheet sheet;
  PaintStyleSheet* css = useCssSheet() ? &sheet : nullptr;
  std::string table, html, anchors, gaps, heights, roles;
  u32 html16 = 0;
  auto put32 = [&](u32 v) { table.append((const char*)&v, 4); };
  auto put64 = [&](u64 v) { table.append((const char*)&v, 8); };
  auto putF = [&](double v) { table.append((const char*)&v, 8); };
  auto anchorRow = [&](StrRef label, u32 pid) {
    if (!label) return;
    std::string cls;
    bool preview = false;
    auto it = index.labels.find(std::string(strs.get(label)));
    if (it != index.labels.end() && it->second.inst != kNoInst) {
      const ElementClass& C = registry->cls(index.instances[it->second.inst].cls);
      cls = C.name;
      preview = it->second.k == LabelTarget::K::Instance && C.preview == ElementClass::Preview::Block;
    }
    if (!anchors.empty()) anchors += ',';
    anchors += '[';
    jsonString(anchors, strs.get(label));
    appendf(anchors, ",%u,", pid);
    jsonString(anchors, cls);
    anchors += preview ? ",\"block\"]" : ",\"\"]";
  };
  const u32 n = (u32)layout.paras.size();
  put32(n);
  DLBlock b;
  std::vector<StrRef> blockAnchors;
  for (size_t p = 0; p < layout.paras.size(); p++) {
    const ParaFrame& fr = layout.paras[p];
    const TopBlock& tb = tops[p];
    const double hPx = suToPx(fr.h);
    const double gapAfterPx = p + 1 < layout.paras.size() ? (double)((i64)layout.paras[p + 1].y - ((i64)fr.y + fr.h)) / 64.0 : -1.0;
    const bool scrollX = fr.overflowR > fr.w;
    const std::string_view role = tb.tree && tb.tree->role ? strs.get(tb.tree->role) : std::string_view{};
    u32 srcBase = 0xFFFFFFFFu;
    for (const Fragment& l : fr.lines)
      if ((!l.srcSpan.empty() || l.spanned) && l.srcSpan.start < srcBase) srcBase = l.srcSpan.start;
    if (srcBase == 0xFFFFFFFFu) srcBase = 0;

    u32 s1 = srcBase;
    blockAnchors.clear();
    const Key128 key = blockSignature(layout, p, tops, strs, styles, metrics, cfg, &urls, css, &s1, &blockAnchors);
    const bool send = !have.count(key);
    const u32 off16 = html16;
    u32 len16 = 0;
    if (send) {
      paintBlock(layout, p, tops, strs, cfg, b, &styles, &metrics);
      const size_t nodesAt = html.size();
      writeBlockInnerNodes(html, b, styles, strs, cfg.baseSizePx, css);
      const std::string_view inner = std::string_view(html).substr(nodesAt);
      len16 = utf16Len(inner);
      html16 += len16;
    }
    for (StrRef ar : blockAnchors) anchorRow(ar, fr.pid);
#ifndef NDEBUG
    {
      DLBlock ob;
      paintBlock(layout, p, tops, strs, cfg, ob, &styles, &metrics);
      PaintStyleSheet localSheet;
      std::string openNoPos, canonInner;
      writeBlockOpen(openNoPos, ob, false);
      writeBlockInnerNodes(canonInner, ob, styles, strs, cfg.baseSizePx, css ? &localSheet : nullptr);
      u32 os1 = ob.srcBase;
      std::vector<StrRef> oAnchors;
      for (const DLNode& x : ob.nodes) {
        os1 = std::max(os1, x.span.end);
        if (x.anchor) oAnchors.push_back(x.anchor);
        if (x.anchor2) oAnchors.push_back(x.anchor2);
      }
      for (const DLRun& r : ob.runs)
        if (r.id) oAnchors.push_back(r.id);
      assert(s1 == os1 && "blockSignature s1 diverged from paintBlock");
      assert(blockAnchors.size() == oAnchors.size() && "blockSignature anchors count diverged");
      for (size_t ai = 0; ai < oAnchors.size(); ai++)
        assert(strs.get(blockAnchors[ai]) == strs.get(oAnchors[ai]) && "blockSignature anchor order diverged");
      std::string digest;
      digest.reserve(openNoPos.size() + canonInner.size() + 64);
      digest += openNoPos;
      digest.push_back('\0');
      digest += canonInner;
      digest.push_back('\0');
      digest += localSheet.toJson();
      digest.push_back('\0');
      appendf(digest, "%u|%u", (unsigned)(os1 - ob.srcBase), (unsigned)oAnchors.size());
      for (StrRef ar : oAnchors) {
        digest.push_back('|');
        digest += strs.get(ar);
      }
      auto& digests = session().oracleDigests;
      auto it = digests.find(key);
      if (it != digests.end()) {
        assert(it->second == digest && "blockSignature collision or missing signature input");
      } else {
        if (digests.size() >= 8192) digests.clear();
        digests.emplace(key, std::move(digest));
      }
    }
#endif
    const u32 stateBits = 2u | (scrollX ? 256u : 0u) | (send ? 512u : 0u);
    put32(fr.pid);
    put32(srcBase);
    put32(s1);
    put32(stateBits);
    putF(hPx);
    putF(gapAfterPx);
    put64(key.lo);
    put64(key.hi);
    put32(off16);
    put32(len16);
    if (p) {
      gaps += ',';
      heights += ',';
      roles += ',';
    }
    gaps += '"';
    if (gapAfterPx >= 0) fmtPx(gaps, gapAfterPx);
    gaps += '"';
    heights += '"';
    fmtPx(heights, hPx);
    heights += '"';
    jsonString(roles, role);
  }
  generation = ++session().generation;
  std::string head = "{\"generation\":";
  appendf(head, "%llu,\"heightPx\":%g,\"idPrefix\":", (unsigned long long)generation,
          (double)layout.docHeightSu / 64.0);
  jsonString(head, cfg.idPrefix);
  head += ",\"root\":";
  jsonString(head, root);
  head += ",\"container\":" + containerJson();
  head += ",\"styles\":" + (css ? css->toJson() : std::string("{}"));
  head += ",\"anchors\":[" + anchors + "],\"gaps\":[" + gaps + "],\"heights\":[" + heights + "],\"roles\":[" +
          roles + "]}";
  out.assign(prefixBytes, '\0');
  out += "TSRR";
  const u32 hl = (u32)head.size();
  out.append((const char*)&hl, 4);
  out += head;
  out += table;
  out += html;
  reportWriterDefects();
}

std::string Doc::referencesJson() const {
  std::string out;
  std::function<void(const ContentNode*)> walk = [&](const ContentNode* n) {
    if (n->kind == Kind::image)
      if (StrRef src = attrStr(n, ArgK::src)) {
        const std::string_view v = strs.get(src);
        out += "{\"role\":\"image\",\"src\":";
        jsonString(out, v);
        appendf(out, ",\"s\":%u,\"e\":%u,\"allowed\":%s}\n", n->span.start, n->span.end,
                safeImageSrc(v) ? "true" : "false");
      }
    for (const ContentNode* k : n->kids) walk(k);
  };
  if (tree.root) walk(tree.root);
  return out;
}

std::string Doc::docinfoJson() const {
  std::string title;
  std::function<bool(const ContentNode*)> first = [&](const ContentNode* n) {
    if (n->synthetic) return false;
    if (n->kind == Kind::heading) {
      excerptInto(n, strs, title, /*skipSynthetic=*/true);
      return true;
    }
    for (const ContentNode* k : n->kids)
      if (first(k)) return true;
    return false;
  };
  if (tree.root) first(tree.root);
  std::string out = "{\"lang\":";
  jsonString(out, cfg.lang);
  out += ",\"langSource\":";
  jsonString(out, langSource);
  out += ",\"title\":";
  jsonString(out, title);
  out += "}\n";
  return out;
}

std::string Doc::containerJson() const {
  double f[4] = {0, 0, 0, 0};  // body, cjk, mono, monoCjk
  for (StyleId id = 0; id < (StyleId)styles.count(); id++) {
    const Styling& st = styles.get(id);
    if (st.fontFamily || st.weight > 500 || st.italic || !metrics.hasVmet(id)) continue;
    const int r = (st.fontRole == FONTROLE_MONO ? 2 : 0) + (st.script == SCRIPT_CJK ? 1 : 0);
    if (f[r] > 0) continue;
    const VMet& v = metrics.vmet(id);
    const double em = emPx(cfg.baseSizePx, st);
    if (em > 0) f[r] = suToPx(v.ascent + v.descent) / em;
  }
  static const char* const kRole[] = {"body", "cjk", "mono", "monoCjk"};
  std::string out = "{\"lh\":{";
  bool first = true;
  for (int r = 0; r < 4; r++) {
    if (f[r] <= 0) continue;
    appendf(out, "%s\"%s\":%.4f", first ? "" : ",", kRole[r], f[r]);
    first = false;
  }
  out += "}}";
  return out;
}

void Doc::setPaged(bool paged) {
  if (pagedLayout_ == paged) return;
  pagedLayout_ = paged;
  if (done(Stage::Layout)) invalidateFrom(Stage::Layout);
  else clearBranchCaches(false, true);
}

bool Doc::hasRunningHeaders() const {
  return parseRunningSpec(cfg.pageHeader).active() || parseRunningSpec(cfg.pageFooter).active();
}

StyleId Doc::ensureRunningStyle() {
  if (runningStyle_ != ~0u && runningStyle_ < (StyleId)styles.count()) return runningStyle_;
  Styling rs = styles.get(0);
  rs.sizeMul = 0.85f;
  runningStyle_ = styles.idOf(rs);
  return runningStyle_;
}

void Doc::collectRunningMeasureNeeds(MeasureRequest& mr) {
  if (!hasRunningHeaders()) return;
  const StyleId st = ensureRunningStyle();
  const FaceId rf = metrics.faceOf(st);
  runningFace_ = rf;
  if (!metrics.hasFaceVmet(rf) &&
      std::find(mr.vmetFaces.begin(), mr.vmetFaces.end(), rf) == mr.vmetFaces.end()) {
    mr.vmetFaces.push_back(rf);
  }
  std::unordered_set<u64> seen;
  seen.reserve(mr.words.size() + 32);
  for (const MeasureItem& w : mr.words) seen.insert(MetricStore::key(w.str, w.face));
  auto askStr = [&](std::string_view sv) {
    if (sv.empty()) return;
    const StrRef r = strs.intern(sv);
    if (metrics.hasFaceWord(r, rf)) return;
    const u64 k = MetricStore::key(r, rf);
    if (seen.insert(k).second) mr.words.push_back({r, rf});
  };
  auto askCps = [&](std::string_view sv) {
    size_t asked = 0;
    for (u32 i = 0; i < (u32)sv.size() && asked < 512;) {
      const u32 lo = i;
      (void)utf8Next(sv, i);
      askStr(sv.substr(lo, i - lo));
      asked++;
    }
  };
  for (char d = '0'; d <= '9'; d++) askStr(std::string_view(&d, 1));
  static constexpr std::string_view kEllipsis = "\xE2\x80\xA6";
  askStr(kEllipsis);
  for (std::string_view sep : {" ", "/", "-", "|", "\xC2\xB7", "\xE2\x80\x94"}) askStr(sep);

  auto scanSlot = [&](std::string_view tpl) {
    if (tpl.empty()) return;
    bool hasPlaceholder = false;
    std::string literal;
    auto flushLit = [&] {
      if (!literal.empty()) {
        askStr(literal);
        askCps(literal);
        literal.clear();
      }
    };
    for (size_t i = 0; i < tpl.size();) {
      if (tpl.substr(i, 6) == "{page}") {
        hasPlaceholder = true;
        flushLit();
        i += 6;
      } else if (tpl.substr(i, 7) == "{pages}") {
        hasPlaceholder = true;
        flushLit();
        i += 7;
      } else if (tpl.substr(i, 9) == "{section}") {
        hasPlaceholder = true;
        flushLit();
        i += 9;
      } else {
        literal += tpl[i++];
      }
    }
    flushLit();
    if (!hasPlaceholder) askStr(tpl);
  };
  const RunningSlotSpec hs = parseRunningSpec(cfg.pageHeader);
  const RunningSlotSpec fs = parseRunningSpec(cfg.pageFooter);
  for (const RunningSlotSpec* rs : {&hs, &fs}) {
    if (!rs->active()) continue;
    scanSlot(rs->left);
    scanSlot(rs->center);
    scanSlot(rs->right);
  }
  for (const TopTree& t : boxtree.tops) {
    for (const LayoutBlock& b : t.blocks) {
      if (b.sectionTitle) {
        const std::string_view sv = strs.get(b.sectionTitle);
        askStr(sv);
        askCps(sv);
      }
    }
  }
}

PageBoxGeom Doc::pageGeom(double overrideHeightPx) const {
  double headerLinePx = 0.0, footerLinePx = 0.0;
  if (runningStyle_ != ~0u && runningStyle_ < (StyleId)styles.count() && done(Stage::Measure) &&
      metrics.hasVmet(runningStyle_)) {
    const VMet& vm = metrics.vmet(runningStyle_);
    const double linePx = suToPx(vm.ascent + vm.descent);
    if (linePx > 0.0) {
      headerLinePx = linePx;
      footerLinePx = linePx;
    }
  }
  return resolvePageBox(cfg, cfg.baseSizePx, overrideHeightPx, headerLinePx, footerLinePx);
}

std::string Doc::pageGeomJson(double overrideHeightPx) const {
  const PageBoxGeom g = pageGeom(overrideHeightPx);
  std::string out;
  out.reserve(256);
  auto num = [&](std::string_view k, double v, bool first = false) {
    if (!first) out += ',';
    out += '"';
    out += k;
    out += "\":";
    char buf[48];
    const size_t n = fmtPxBuf(buf, v == 0.0 ? 0.0 : v);
    out.append(buf, n >= 2 ? n - 2 : n);
  };
  out += '{';
  num("sheetW", g.sheetW, true);
  num("sheetH", g.sheetH);
  num("marginTop", g.marginTop);
  num("marginBottom", g.marginBottom);
  num("marginLeft", g.marginLeft);
  num("marginRight", g.marginRight);
  num("marginInner", g.marginInner);
  num("marginOuter", g.marginOuter);
  out += ",\"mirrored\":";
  out += g.mirrored ? "true" : "false";
  num("printableW", g.printableW);
  num("printableH", g.printableH);
  num("headerH", g.headerH);
  num("headerGap", g.headerGap);
  num("footerH", g.footerH);
  num("footerGap", g.footerGap);
  num("bodyAvailH", g.bodyAvailH);
  out += '}';
  return out;
}

std::string Doc::renderPaged(double pageHeightPx) {
  if (!renderReady()) return {};
  if (pageHeightPx != 0.0 && (!std::isfinite(pageHeightPx) || pageHeightPx < 16.0 || pageHeightPx > 100000.0))
    return {};
  const Key128 key = pageBranchKey(pageHeightPx);
  if (pagedHtmlValid_ && pageCacheKey_ == key && pageCacheHeight_ == pageHeightPx) {
    diags.begin(DiagOrigin::Render);
    for (const Diag& d : pagedDiagsCache_) diags.items.push_back(d);
    return pagedHtmlCache_;
  }
  diags.begin(DiagOrigin::Render);
  writerDefects() = {};
  AnchorScope ids(cfg.idPrefix, false, &projectUrls());
  const PageBoxGeom geom = pageGeom(pageHeightPx);
  PageSpec spec;
  spec.h = suRoundPx(geom.bodyAvailH);
  spec.footnoteSkip = suRoundPx(cfg.baseSizePx);
  spec.headerH = suRoundPx(geom.headerH);
  spec.headerGap = suRoundPx(geom.headerGap);
  spec.footerH = suRoundPx(geom.footerH);
  spec.footerGap = suRoundPx(geom.footerGap);
  spec.printableW = suRoundPx(geom.printableW);
  spec.printableH = suRoundPx(geom.printableH);
  spec.header = parseRunningSpec(cfg.pageHeader);
  spec.footer = parseRunningSpec(cfg.pageFooter);
  spec.runningFace = runningFace_;
  spec.baseSizePx = cfg.baseSizePx;
  spec.metrics = &metrics;
  spec.strs = &strs;
  bool media = false;
  for (const TopBlock& t : tops)
    for (const LayoutBlock& b : t.tree->blocks) media = media || b.tr.media;
  LayoutResult own;
  if (media && !pagedLayout_) {
    BoxPull boxes(*this, BoxPull::Mode::Lookup, false);
    own = layoutDoc(tops, metrics, strs, cfg, diags, &session().breakMemo, /*paged=*/true, &boxes);
    if (boxes.missedHost) {
      diags.add(Sev::Warning, "paged-unmeasured", {},
                "media: paged host box was not measured before pagination; call setPaged(true) before typeset()");
    }
  }
  const LayoutResult& lay = (media && !pagedLayout_) ? own : layout;
  const PageResult pr = paginate(lay, spec, &diags);
  std::vector<DLBlock> dl(lay.paras.size());
  for (size_t p = 0; p < lay.paras.size(); p++) paintBlock(lay, p, tops, strs, cfg, dl[p], &styles, &metrics);
  PaintStyleSheet* css = useCssSheet() ? &pagedSheetCache_ : nullptr;
  if (css) css->clear();
  std::string html;
  writeRoot(html, "tsr-doc tsr-paged", paintRoot(cfg, nullptr, &tokens_, docDir));
  const Su bodyTopSu = spec.headerH + spec.headerGap;
  auto emitRunningBand = [&](const char* cls, const char* syn, double topPx, double heightPx,
                             std::string_view leftTxt, std::string_view centerTxt, std::string_view rightTxt) {
    const double fontPx = (cfg.baseSizePx > 0.0 ? cfg.baseSizePx : 16.0) * 0.85;
    Tag b(html, "div");
    b.attrSafe("class", cls)
        .attrSafe("data-syn", syn)
        .decl("position", "absolute")
        .px("top", topPx)
        .decl("left", "0px")
        .decl("width", "100%")
        .px("height", heightPx)
        .decl("display", "grid")
        .decl("grid-template-columns", "1fr auto 1fr")
        .decl("align-items", "center")
        .px("font-size", fontPx)
        .px("line-height", heightPx)
        .decl("white-space", "nowrap")
        .decl("overflow", "hidden")
        .open();
    auto slotSpan = [&](const char* justify, std::string_view txt) {
      Tag sp(html, "span");
      sp.decl("justify-self", justify).decl("overflow", "hidden").decl("text-overflow", "ellipsis").open();
      escapeHtml(html, txt);
      html += "</span>";
    };
    slotSpan("start", leftTxt);
    slotSpan("center", centerTxt);
    slotSpan("end", rightTxt);
    html += "</div>\n";
  };
  for (const Page& pg : pr.pages) {
    {
      Tag t(html, "div");
      t.attrSafe("class", "tsr-sheet");
      bool wide = false;
      for (const PageBand& band : pg.bands) wide = wide || lay.paras[band.para].overflowR > lay.paras[band.para].w;
      t.decl("position", "relative")
          .decl("overflow", pg.overflow > 0 || wide || lay.gutterSu > 0 ? "visible" : "hidden")
          .px("height", suToPx(pr.height));
      if (lay.gutterSu > 0 && pg.overflow <= 0 && !wide) {
        char buf[48];
        std::string clip = "inset(0px 0px 0px -";
        clip.append(buf, fmtPxBuf(buf, suToPx(lay.gutterSu)));
        clip += ")";
        t.decl("clip-path", clip);
      }
      t.open();
      html += "\n";
    }
    if (pg.showHeader)
      emitRunningBand("tsr-page-header", "page-header", 0.0, geom.headerH, pg.headerLeft, pg.headerCenter,
                      pg.headerRight);
    for (size_t k = 0; k < pg.bands.size(); k++) {
      const PageBand& band = pg.bands[k];
      if (k == 0 || pg.bands[k - 1].para != band.para) {
        Tag t(html, "div");
        t.attrSafe("class", "tsr-band");
        if (!dl[band.para].role.empty()) t.attr("data-role", dl[band.para].role);
        t.num("data-b", dl[band.para].pid);
        t.open();
        html += "\n";
      }
      const Su at = clampSu((i64)lay.paras[band.para].y - pg.top + band.yShift + bodyTopSu);
      const double frameH = band.clipped ? suToPx(band.clipHeight) : -1.0;
      if (band.repeat) {
        AnchorScope none(cfg.idPrefix, /*suppress=*/true);
        writeNodes(html, dl[band.para], band.lo, band.hi, at, styles, strs, cfg.baseSizePx, css, frameH);
      } else {
        writeNodes(html, dl[band.para], band.lo, band.hi, at, styles, strs, cfg.baseSizePx, css, frameH);
      }
      if (k + 1 == pg.bands.size() || pg.bands[k + 1].para != band.para) html += "</div>\n";
    }
    if (pg.showFooter)
      emitRunningBand("tsr-page-footer", "page-footer", std::max(0.0, suToPx(pr.height) - geom.footerH),
                      geom.footerH, pg.footerLeft, pg.footerCenter, pg.footerRight);
    html += "</div>\n";
  }
  html += "</div>\n";
  pagedCssCache_ = css ? css->toCss() : std::string();
  reportWriterDefects();
  pagedDiagsCache_.clear();
  for (const Diag& d : diags.items)
    if (d.origin == DiagOrigin::Render) pagedDiagsCache_.push_back(d);
  pageCacheKey_ = key;
  pageCacheHeight_ = pageHeightPx;
  pagedHtmlCache_ = html;
  pagedHtmlValid_ = true;
  return html;
}

SemanticMath Doc::semanticMath() {
  SemanticMath m;
  m.boxes = cfg.renderMath == kRenderMathBoxes;
  m.label = cfg.a11yMathLabel;
  m.basePx = cfg.baseSizePx;
  m.env = &mathEnv;
  m.arena = &arena;
  return m;
}

std::string Doc::renderFallback() {
  diags.begin(DiagOrigin::Render);
  writerDefects() = {};
  AnchorScope ids(cfg.idPrefix, false, &projectUrls());
  PaintStyleSheet* css = useCssSheet() ? &semSheetCache_ : nullptr;
  if (css) css->clear();
  Arena semMathArena, semIrScratch;
  MathCacheCtx mctx{&semIrScratch, nullptr, &session().mathCache};
  SemanticMath sm = semanticMath();
  sm.arena = &semMathArena;
  sm.cache = &mctx;
  std::string html =
      renderSemantic(tree, strs, styles, &rt, registry, &cascade, &nodeProps, sm, css, &tokens_, docDir);
  semCssCache_ = css ? css->toCss() : std::string();
  semCssValid_ = true;
  (void)rulesToCss(cascade, tree, strs, &diags, registry);
  reportWriterDefects();
  return html;
}

std::string Doc::renderPaintCss() {
  if (done(Stage::Layout)) {
    (void)render();
    return paintCssCache_;
  }
  if (done(Stage::SoftBreak)) {
    if (!semCssValid_) (void)renderFallback();
    return semCssCache_;
  }
  return {};
}

std::string Doc::renderSemanticCss() {
  if (!done(Stage::SoftBreak)) return {};
  if (!semCssValid_) (void)renderFallback();
  return semCssCache_;
}

std::string Doc::renderPagedCss(double pageHeightPx) {
  if (!renderReady()) return {};
  if (pageHeightPx != 0.0 && (!std::isfinite(pageHeightPx) || pageHeightPx < 16.0 || pageHeightPx > 100000.0))
    return {};
  (void)renderPaged(pageHeightPx);
  return pagedCssCache_;
}

std::string Doc::renderFragment(std::string_view label) {
  AnchorScope ids(cfg.idPrefix, /*suppress=*/true);
  const std::function<bool(StrRef)> backlink = [&](StrRef to) {
    auto it = index.labels.find(std::string(strs.get(to)));
    return it != index.labels.end() && it->second.k == LabelTarget::K::Marker;
  };
  Arena semMathArena, semIrScratch;
  MathCacheCtx mctx{&semIrScratch, nullptr, &session().mathCache};
  SemanticMath sm = semanticMath();
  sm.arena = &semMathArena;
  sm.cache = &mctx;
  return renderSemanticFragment(tree, strs, styles, &rt, registry, &cascade, &nodeProps, label, backlink, sm);
}

std::string Doc::renderCss() { return rulesToCss(cascade, tree, strs, nullptr, registry); }

void Doc::reportWriterDefects() {
  const WriterDefects& d = writerDefects();
  if (d.count)
    diags.add(Sev::Error, "render-attr", {},
              std::to_string(d.count) + " attribute defect(s), first: " + d.first);
}

void Doc::setWidth(double widthPx) {
  const SettingMask& kWidthBit = hostWidthMask();
  if (hasMaskBit(hostMask_, kWidthBit) ? hostCfg_.widthPx == widthPx : cfg.widthPx == widthPx) {
    hostCfg_.widthPx = widthPx;
    hostMask_.merge(kWidthBit);
    return;
  }
  hostCfg_.widthPx = widthPx;
  hostMask_.merge(kWidthBit);
  rebuildConfig();
  if (done(Stage::Ingest) && raw.ok) documentLanguage();
  invalidateFrom(Stage::Layout);
}

std::string Doc::dumpDiags() const {
  std::string out;
  for (const Diag& d : diags.items) {
    const char* sev = d.sev == Sev::Error ? "error" : d.sev == Sev::Warning ? "warning" : "info";
    appendf(out, "%s %s @[%u,%u) ", sev, d.code, d.span.start, d.span.end);
    out += d.msg;
    out += "\n";
  }
  return out;
}

std::string Doc::diagnosticsJson() const {
  static constexpr const char* kOrigin[] = {"settings", "compile", "ingest", "resolve",
                                           "provide",  "emit",    "layout", "render"};
  std::string out = "[";
  for (const Diag& d : diags.items) {
    if (out.size() > 1) out += ',';
    out += "{\"sev\":\"";
    out += d.sev == Sev::Error ? "error" : d.sev == Sev::Warning ? "warning" : "info";
    out += "\",\"code\":";
    jsonString(out, d.code);
    appendf(out, ",\"span\":[%u,%u],\"message\":", d.span.start, d.span.end);
    jsonString(out, d.msg);
    out += ",\"origin\":\"";
    out += kOrigin[(u8)d.origin];
    out += '"';
    if (d.pid != ~0u) appendf(out, ",\"pid\":%u", d.pid);
    out += '}';
  }
  out += "]";
  return out;
}

}  // namespace tsr
