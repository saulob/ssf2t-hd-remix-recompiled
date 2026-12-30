#pragma once

// Force-included in the sources of an executable that holds several defects, one of which a run turns on.

#include <atomic>
#include <string_view>

namespace ssf2t::test {
inline std::string_view g_defect;
inline std::atomic<int> g_defect_reached = 0;  // times the changed code ran with its defect on
#if defined(_WIN32)
inline constexpr bool kOnLinux = false;
#else
inline constexpr bool kOnLinux = true;
#endif

inline bool DefectIsOn(std::string_view name) {
  const bool on = g_defect == name;
  if (on) ++g_defect_reached;
  return on;
}
}  // namespace ssf2t::test

#define DEFECT(name) (ssf2t::test::DefectIsOn(#name))
