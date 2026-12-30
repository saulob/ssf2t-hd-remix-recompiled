#pragma once

// What a counterproof may conclude from one walk without its defect and one with it.

#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <set>
#include <string>

#include "child_process.h"

namespace ssf2t::test {

struct WalkEvidence {
  ChildResult result;
  bool ended = false;  // the walk reached its last check
  int checks = 0;
  int failures = 0;
  std::set<std::string> failed = {};  // the names of the checks that failed
  int defect_reached = 0;
};

// Why the two walks prove nothing, or an empty text.
inline std::string RejectDefect(const WalkEvidence& healthy, const WalkEvidence& defective, const std::set<std::string>& caught) {
  if (caught.empty()) return "the counterproof expects no failure";
  if (!healthy.result.Exited(0)) return "the walk without the defect did not end cleanly: " + healthy.result.Describe();
  if (!healthy.ended) return "the result without the defect is cut off";
  if (healthy.checks <= 0) return "nothing was checked without the defect";
  if (healthy.failures != 0 || !healthy.failed.empty()) return "the checks fail without the defect";
  if (healthy.defect_reached != 0) return "the defect was on in the walk without it";
  if (!defective.result.Exited(0)) return "the walk with the defect did not end cleanly: " + defective.result.Describe();
  if (!defective.ended) return "the result with the defect is cut off";
  if (defective.checks != healthy.checks) {
    return std::to_string(defective.checks) + " checks with the defect, wanted " + std::to_string(healthy.checks);
  }
  if (defective.defect_reached <= 0) return "the changed code never ran";
  for (const std::string& what : caught) {
    if (!defective.failed.contains(what)) return "not caught: " + what;
  }
  for (const std::string& what : defective.failed) {
    if (!caught.contains(what)) return "another check failed: " + what;
  }
  return defective.failures >= int(caught.size()) ? "" : "the failures do not add up";
}

inline int DefectExitCode(const std::string& rejected) {
  if (rejected.empty()) std::printf("the defect is detected, and only it\n");
  else std::printf("the counterproof proves nothing: %s\n", rejected.c_str());
  return rejected.empty() ? 0 : 1;
}

inline constexpr char kEvidenceVariable[] = "SSF2T_WALK_EVIDENCE";

// The last act of a walk in a process of its own, for the counterproof that started it.
inline void LeaveEvidence(int checks, int failures, int defect_reached) {
  const char* path = std::getenv(kEvidenceVariable);
  if (!path || !*path) return;
  std::ofstream(path, std::ios::trunc) << checks << ' ' << failures << ' ' << defect_reached << " end\n";
}

inline WalkEvidence ReadEvidence(const std::filesystem::path& path, const ChildResult& result) {
  WalkEvidence evidence{.result = result};
  std::string end;
  std::ifstream file(path);
  evidence.ended = file >> evidence.checks >> evidence.failures >> evidence.defect_reached >> end && end == "end";
  return evidence;
}

// Runs this program in `mode`, which must not turn a defect on.
inline WalkEvidence HealthyWalk(const char* self, const std::string& mode, const std::filesystem::path& file,
                                std::chrono::milliseconds limit) {
  std::error_code ec;
  std::filesystem::remove(file, ec);
#if defined(_WIN32)
  _putenv_s(kEvidenceVariable, file.string().c_str());
#else
  setenv(kEvidenceVariable, file.string().c_str(), 1);
#endif
  const ChildResult result = RunChildProcess(self, mode.c_str(), limit);
  const WalkEvidence evidence = ReadEvidence(file, result);
  std::filesystem::remove(file, ec);
  return evidence;
}

}  // namespace ssf2t::test
