#pragma once

#include <charconv>
#include <string>
#include <string_view>

namespace ssf2t {

// The version players read. Tags, packages, reports and the updater use the three numbers of the project VERSION, which
// v0.4.0's updater needs; from 0.50 on a zero third number is not shown.
inline std::string PublicVersion(std::string_view version) {
  unsigned numbers[3] = {};
  const char* at = version.data();
  const char* const end = at + version.size();
  for (int i = 0; i < 3; ++i) {
    if (i > 0 && (at == end || *at++ != '.')) return std::string(version);
    const auto [next, error] = std::from_chars(at, end, numbers[i]);
    if (error != std::errc()) return std::string(version);
    at = next;
  }
  const bool shortened = at == end && numbers[2] == 0 && (numbers[0] > 0 || numbers[1] >= 50);
  return std::string(shortened ? version.substr(0, version.rfind('.')) : version);
}

}  // namespace ssf2t
