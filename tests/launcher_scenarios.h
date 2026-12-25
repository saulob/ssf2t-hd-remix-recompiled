#pragma once

#include <span>
#include <string>
#include <utility>
#include <vector>

// The launcher's suites are lists of scenarios. A counterproof links the scenarios twice, on the real sources and on a
// copy with one defect whose ssf2t namespace is renamed, so nothing here may live in that namespace.
namespace launcher_scenarios {

struct Result {
  int checks = 0;
  std::vector<std::string> failed;

  void Check(bool ok, std::string what) {
    ++checks;
    if (!ok) failed.push_back(std::move(what));
  }
};

struct Scenario {
  const char* name;
  void (*run)(Result&);
};

}  // namespace launcher_scenarios

namespace ssf2t::test {

std::span<const launcher_scenarios::Scenario> Scenarios();

}  // namespace ssf2t::test
