#pragma once

// Counterproofs of the suites that count their own checks: one walk without the defect, then the same one with it.

#include <cstdio>
#include <functional>
#include <set>
#include <string>
#include <string_view>

#include "defect_switch.h"

namespace ssf2t::test {

struct DefectProof {
  std::string_view name;
  std::set<std::string> caught;  // exactly the checks that fail with it
};

// The exit code of a run with "--defect=<name>". `failed` holds the checks that failed so far.
inline int ProveDefect(const DefectProof& proof, const std::function<void()>& walk, const std::set<std::string>& failed) {
  walk();
  if (!failed.empty()) {
    std::printf("the checks fail without the defect, so it proves nothing\n");
    return 1;
  }
  std::printf("with the defect %.*s, whose failures are expected\n", int(proof.name.size()), proof.name.data());
  g_defect = proof.name;
  walk();
  const bool exact = failed == proof.caught;
  std::printf("%s\n", exact ? "the defect is detected" : "the defect was not detected exactly");
  return exact ? 0 : 1;
}

// The exit code of a build whose source already holds the defect; the normal build of the suite is the clean walk.
inline int ProveMutant(const DefectProof& proof, const std::set<std::string>& failed) {
  const bool exact = failed == proof.caught;
  for (const std::string& check : proof.caught) {
    if (!failed.count(check)) std::printf("not caught: %s\n", check.c_str());
  }
  for (const std::string& check : failed) {
    if (!proof.caught.count(check)) std::printf("not expected: %s\n", check.c_str());
  }
  std::printf("mutant %.*s: %s\n", int(proof.name.size()), proof.name.data(),
              exact ? "the defect is detected" : "the defect was not detected exactly");
  return exact ? 0 : 1;
}

}  // namespace ssf2t::test
