// Runs the scenarios of one launcher suite. A counterproof runs one scenario on the real sources, where it must pass,
// and then on the copy with the defect, where the named check and no other must fail.
// Run: ssf2t_launcher_SUITE_tests [scenario]

#include <cstdio>
#include <string_view>

#include "launcher_scenarios.h"

#if defined(SSF2T_DEFECT_SCENARIO)
namespace ssf2t_defect::test {
std::span<const launcher_scenarios::Scenario> Scenarios();
}
#endif

namespace {

using launcher_scenarios::Result;
using launcher_scenarios::Scenario;

#if defined(SSF2T_DEFECT_SCENARIO)

Result Run(std::span<const Scenario> scenarios, std::string_view name) {
  Result result;
  for (const Scenario& scenario : scenarios) {
    if (name == scenario.name) scenario.run(result);
  }
  return result;
}

int RunCounterproof() {
  const Result healthy = Run(ssf2t::test::Scenarios(), SSF2T_DEFECT_SCENARIO);
  for (const std::string& what : healthy.failed) std::printf("  FAIL without the defect: %s\n", what.c_str());
  if (healthy.checks == 0) std::printf("  FAIL no scenario is called %s\n", SSF2T_DEFECT_SCENARIO);
  if (healthy.checks == 0 || !healthy.failed.empty()) return 1;
  std::printf("%s: %d checks pass on the real sources\n", SSF2T_DEFECT_SCENARIO, healthy.checks);

  const Result defect = Run(ssf2t_defect::test::Scenarios(), SSF2T_DEFECT_SCENARIO);
  for (const std::string& what : defect.failed) std::printf("caught %s\n", what.c_str());
  if (defect.failed.empty()) std::printf("  FAIL the defect went unnoticed by: %s\n", SSF2T_DEFECT_CHECK);
  bool exact = !defect.failed.empty();
  for (const std::string& what : defect.failed) {
    if (what == SSF2T_DEFECT_CHECK) continue;
    exact = false;
    std::printf("  FAIL the defect was expected to break only: %s\n", SSF2T_DEFECT_CHECK);
  }
  if (exact) std::printf("the defect is detected\n");
  return exact ? 0 : 1;
}

#else

int RunSuite(std::string_view only) {
  int checks = 0;
  int failures = 0;
  for (const Scenario& scenario : ssf2t::test::Scenarios()) {
    if (!only.empty() && only != scenario.name) continue;
    std::printf("%s\n", scenario.name);
    std::fflush(stdout);
    Result result;
    scenario.run(result);
    for (const std::string& what : result.failed) std::printf("  FAIL %s\n", what.c_str());
    checks += result.checks;
    failures += int(result.failed.size());
  }
  std::printf("%d checks, %d failures\n", checks, failures);
  return checks > 0 && failures == 0 ? 0 : 1;
}

#endif

}  // namespace

int main([[maybe_unused]] int argc, [[maybe_unused]] char** argv) {
#if defined(SSF2T_DEFECT_SCENARIO)
  return RunCounterproof();
#else
  return RunSuite(argc > 1 ? argv[1] : "");
#endif
}
