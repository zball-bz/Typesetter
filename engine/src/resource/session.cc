#include "session.h"

#include <cmath>
#include <cstring>

#include "../support/json.h"
#include "../syntax/exports.h"

namespace tsr {

namespace {
size_t mathBudgetOf(size_t total) {
  return std::min<size_t>(total, std::max<size_t>(total / 8, std::min<size_t>(total, 256u << 10)));
}
}  // namespace

const std::vector<Answerer>& answerers() {
  static const std::vector<Answerer> rows = {
      // the engine's own language (plan P1-09; code-design §2)
      {ResKind::codeTokens, "codeTokens.tsm",
       [](std::string_view lang, std::string_view body, std::vector<CodeToken>& out) {
         if (lang != "tsm") return false;
         out = syntaxTokens(body);
         return true;
       }},
  };
  return rows;
}

Session::Session(size_t budgetBytes) : enabled(answerers().size(), true), budget_(budgetBytes) {
  breakMemo.setBudget(budgetBytes / 4);
  const size_t mb = mathBudgetOf(budgetBytes);
  mathFonts.setBudget(mb);
  mathCache.setBudget(mb);
}

bool Session::configure(std::string_view json) {
  JsonValue v;
  JsonReader rd;
  if (!rd.parse(json, v) || v.t != JsonValue::T::Obj) return false;
  if (const JsonValue* b = v.get("budgetBytes"); b && b->t == JsonValue::T::Num && std::isfinite(b->num) && b->num > 0) {
    budget_ = (size_t)std::min<double>(b->num, (double)(1ull << 30));
    breakMemo.setBudget(budget_ / 4);
    const size_t mb = mathBudgetOf(budget_);
    mathFonts.setBudget(mb);
    mathCache.setBudget(mb);
  }
  if (const JsonValue* a = v.get("answerers"); a && a->t == JsonValue::T::Obj)
    for (size_t i = 0; i < answerers().size(); i++)
      if (const JsonValue* on = a->get(answerers()[i].name); on && on->t == JsonValue::T::Bool) enabled[i] = on->b;
  return true;
}

u32 Session::metricKey(std::string_view canonical) {
  auto it = mkIds_.find(canonical);
  if (it != mkIds_.end()) return it->second;
  const size_t cap = std::max<size_t>(4096, budget_ / 16);
  if (mkIds_.size() >= 65536 || mkBytes_ > cap) {
    mkIds_.clear();
    vmets_.clear();
    inks_.clear();
    widths_[0].clear();
    widths_[1].clear();
    mkBytes_ = 0;
    widthBytes_ = 0;
    ++mkEpoch_;
  }
  const u32 id = nextMkId_++;
  mkIds_.emplace(std::string(canonical), id);
  mkBytes_ += canonical.size() + 48;
  return id;
}

bool Session::width(u32 mk, std::string_view text, double& px) {
  probe_.assign((const char*)&mk, 4);
  probe_.append(text);
  auto it = widths_[0].find(std::string_view(probe_));
  if (it != widths_[0].end()) {
    px = it->second;
    stats.widthHits++;
    return true;
  }
  it = widths_[1].find(std::string_view(probe_));
  if (it == widths_[1].end()) {
    stats.widthMisses++;
    return false;
  }
  px = it->second;
  stats.widthHits++;
  putWidth(mk, text, px);  // promote
  return true;
}

void Session::putWidth(u32 mk, std::string_view text, double px) {
  probe_.assign((const char*)&mk, 4);
  probe_.append(text);
  auto [it, fresh] = widths_[0].try_emplace(probe_, px);
  if (!fresh) {
    it->second = px;
    return;
  }
  widthBytes_ += probe_.size() + 48;
  if (widthBytes_ > budget_ / 2) {  // the oldest generation goes
    widths_[1] = std::move(widths_[0]);
    widths_[0] = Map{};
    widthBytes_ = 0;
  }
}

bool Session::vmet(u32 mk, double& asc, double& desc) const {
  auto it = vmets_.find(mk);
  if (it == vmets_.end()) return false;
  asc = it->second.first;
  desc = it->second.second;
  return true;
}
void Session::putVmet(u32 mk, double asc, double desc) {
  auto [it, fresh] = vmets_.try_emplace(mk, asc, desc);
  if (fresh) mkBytes_ += 32;
  else it->second = {asc, desc};
}
bool Session::ink(u32 mk, double& asc, double& desc) const {
  auto it = inks_.find(mk);
  if (it == inks_.end()) return false;
  asc = it->second.first;
  desc = it->second.second;
  return true;
}
void Session::putInk(u32 mk, double asc, double desc) {
  auto [it, fresh] = inks_.try_emplace(mk, asc, desc);
  if (fresh) mkBytes_ += 32;
  else it->second = {asc, desc};
}

bool Session::tokens(std::string_view lang, std::string_view body, std::vector<CodeToken>& out) {
  tokProbe_.assign(lang);
  tokProbe_ += '\0';
  tokProbe_.append(body);
  auto it = tokens_.find(std::string_view(tokProbe_));
  if (it == tokens_.end()) return false;
  out = it->second;
  return true;
}
void Session::putTokens(std::string_view lang, std::string_view body, const std::vector<CodeToken>& toks) {
  const size_t cap = std::max<size_t>(4096, budget_ / 8);
  if (tokens_.size() >= 4096 || tokenBytes_ > cap) {
    tokens_.clear();
    tokenBytes_ = 0;
  }
  tokProbe_.assign(lang);
  tokProbe_ += '\0';
  tokProbe_.append(body);
  const size_t entryBytes = tokProbe_.size() + toks.size() * sizeof(CodeToken) + 64;
  auto [it, fresh] = tokens_.try_emplace(tokProbe_, toks);
  if (fresh) {
    tokenBytes_ += entryBytes;
  } else {
    const size_t prevBytes = it->first.size() + it->second.size() * sizeof(CodeToken) + 64;
    it->second = toks;
    tokenBytes_ = tokenBytes_ >= prevBytes ? tokenBytes_ - prevBytes + entryBytes : entryBytes;
  }
}

bool Session::hyph(std::string_view lang, std::shared_ptr<const HyphenDict>& out) const {
  auto it = hyph_.find(lang);
  if (it == hyph_.end()) return false;
  out = it->second;
  return true;
}
void Session::putHyph(std::string_view lang, std::shared_ptr<const HyphenDict> dict) {
  const size_t cap = std::max<size_t>(4096, budget_ / 16);
  if (hyph_.size() >= 64 || hyphBytes_ > cap) {
    hyph_.clear();
    hyphBytes_ = 0;
  }
  const size_t entryBytes = lang.size() + (dict ? dict->bytes() : 0) + 64;
  auto [it, fresh] = hyph_.try_emplace(std::string(lang), std::move(dict));
  if (fresh) {
    hyphBytes_ += entryBytes;
  } else {
    const size_t prevBytes = it->first.size() + (it->second ? it->second->bytes() : 0) + 64;
    it->second = std::move(dict);
    hyphBytes_ = hyphBytes_ >= prevBytes ? hyphBytes_ - prevBytes + entryBytes : entryBytes;
  }
}

bool Session::answerTokens(std::string_view lang, std::string_view body, std::vector<CodeToken>& out) const {
  for (size_t i = 0; i < answerers().size(); i++)
    if (enabled[i] && answerers()[i].kind == ResKind::codeTokens && answerers()[i].answer(lang, body, out)) return true;
  return false;
}

}  // namespace tsr
