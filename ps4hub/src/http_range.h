#pragma once
// "Range: bytes=..." parsing shared by the static and NTFS file endpoints.
#include <cstdint>
#include <cstdlib>
#include <string>

namespace HttpRange {

enum class Kind { None, Partial, Unsatisfiable };

struct Range {
  Kind kind = Kind::None;
  uint64_t start = 0;
  uint64_t end = 0; // inclusive
};

// `headLower` is the lower-cased request head. A range that runs past the end
// of the file is clamped (RFC 9110): BGFT asks for fixed-size blocks, so for a
// file smaller than one block the very first request does exactly that.
inline Range parse(const std::string &headLower, uint64_t total) {
  Range r;
  r.end = total ? total - 1 : 0;
  static const std::string kKey = "\r\nrange: bytes=";
  size_t p = headLower.find(kKey);
  if (p == std::string::npos)
    return r;
  p += kKey.size();
  size_t eol = headLower.find('\r', p);
  std::string spec = headLower.substr(
      p, eol == std::string::npos ? std::string::npos : eol - p);
  spec = spec.substr(0, spec.find(','));
  size_t dash = spec.find('-');
  if (dash == std::string::npos)
    return r;
  auto isDigit = [&](size_t i) {
    return i < spec.size() && spec[i] >= '0' && spec[i] <= '9';
  };
  const bool hasStart = isDigit(0), hasEnd = isDigit(dash + 1);
  if (!hasStart && !hasEnd)
    return r;
  const uint64_t a = hasStart ? std::strtoull(spec.c_str(), nullptr, 10) : 0;
  const uint64_t b =
      hasEnd ? std::strtoull(spec.c_str() + dash + 1, nullptr, 10) : 0;
  if (hasStart) {
    if (hasEnd && b < a)
      return r; // malformed: ignore the header
    r.start = a;
    if (hasEnd && b < r.end)
      r.end = b;
  } else { // last N bytes
    if (b == 0) {
      r.kind = Kind::Unsatisfiable;
      return r;
    }
    r.start = b < total ? total - b : 0;
  }
  r.kind = total == 0 || r.start >= total ? Kind::Unsatisfiable : Kind::Partial;
  return r;
}

} // namespace HttpRange
