// GENERATED from engine/schema/schema.json by tools/gen-schema.mjs — do not edit.
// The URL policy (engine/schema/url_policy.def; plan P3-20): which references a
// document may make, by use. A relative reference is allowed for every use.
#pragma once
#include <cstdint>
#include <string>
#include <string_view>

namespace tsr {

enum class UrlUse : std::uint8_t { Image = 1, Link = 2, Load = 4 };

inline bool urlAllowed(std::string_view src, UrlUse use) {
  if (!src.empty() && (unsigned char)src[0] <= 0x20) return false;
  for (unsigned char c : src) if (c < 0x20 || c == 0x7f) return false;
  if (src.size() >= 2 && (src[0] == '/' || src[0] == '\\') && (src[1] == '/' || src[1] == '\\')) return false;
  if (!src.empty() && src[0] == '\\') return false;
  const size_t colon = src.find(':');
  if (colon == std::string_view::npos) return true;
  const size_t stop = src.find_first_of("/?#");
  if (stop != std::string_view::npos && stop < colon) return true;
  if (colon == 0) return false;
  auto asciiLowEq = [](std::string_view a, std::string_view b) {
    if (a.size() != b.size()) return false;
    for (size_t i = 0; i < a.size(); i++) {
      char ca = (a[i] >= 'A' && a[i] <= 'Z') ? (char)(a[i] + 32) : a[i];
      if (ca != b[i]) return false;
    }
    return true;
  };
  std::string low(src.substr(0, colon));
  for (char& c : low) c = (char)((c >= 'A' && c <= 'Z') ? c + 32 : c);
  const std::string_view rest = src.substr(colon + 1);
  const std::uint8_t u = (std::uint8_t)use;
  if (low == "http" && (u & 7) && true) return true;
  if (low == "https" && (u & 7) && true) return true;
  if (low == "mailto" && (u & 2) && true) return true;
  if (low == "data" && (u & 1) && (rest.size() > 9 && (rest[9] == ';' || rest[9] == ',') && asciiLowEq(rest.substr(0, 9), "image/png"))) return true;
  if (low == "data" && (u & 1) && (rest.size() > 10 && (rest[10] == ';' || rest[10] == ',') && asciiLowEq(rest.substr(0, 10), "image/jpeg"))) return true;
  if (low == "data" && (u & 1) && (rest.size() > 9 && (rest[9] == ';' || rest[9] == ',') && asciiLowEq(rest.substr(0, 9), "image/gif"))) return true;
  if (low == "data" && (u & 1) && (rest.size() > 10 && (rest[10] == ';' || rest[10] == ',') && asciiLowEq(rest.substr(0, 10), "image/webp"))) return true;
  if (low == "data" && (u & 1) && (rest.size() > 10 && (rest[10] == ';' || rest[10] == ',') && asciiLowEq(rest.substr(0, 10), "image/avif"))) return true;
  (void)rest;
  (void)asciiLowEq;
  return false;
}

}  // namespace tsr
