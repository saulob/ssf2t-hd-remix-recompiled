#pragma once

// Checks, counterproofs and set-up shared by the suites that run the recompiled images.

#include <algorithm>
#include <chrono>
#include <random>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <initializer_list>
#include <set>
#include <string>
#include <thread>
#include <vector>

#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

namespace ssf2t::test {

inline int g_checks = 0;
inline int g_failures = 0;
inline bool g_defective = false;  // the defect of a counterproof is in place
inline std::set<std::string> g_failed;
inline std::string (*g_describe)() = nullptr;  // the state printed with a failure

inline void Expect(bool ok, const std::string& what, const std::string& where) {
  ++g_checks;
  if (ok) return;
  ++g_failures;
  if (g_failed.insert(what).second) {
    std::printf("  %s %s (first at: %s)\n", g_defective ? "caught" : "FAIL", what.c_str(), where.c_str());
    if (g_describe) std::printf("    %s\n", g_describe().c_str());
  }
}

template <typename Defect>
struct DefectCase {
  Defect defect;
  const char* name;
  std::vector<const char*> caught;
  std::vector<const char*> spared;
  std::vector<const char*> also = {};  // what the same cause breaks as well; any other failure is one too many
  const char* because = "";
};

inline bool Lists(const std::vector<const char*>& list, const char* what) {
  return std::ranges::find(list, std::string(what), [](const char* known) { return std::string(known); }) != list.end();
}

// A run with a defect only needs the checks its case names.
template <typename Defect>
bool Needs(const DefectCase<Defect>* known, std::initializer_list<const char*> checks) {
  return !known || std::ranges::any_of(checks, [known](const char* what) {
    return Lists(known->caught, what) || Lists(known->spared, what);
  });
}

inline int SetupFailed(const char* what) {
  std::printf("setup failed: %s\n", what);
  return 1;
}

template <typename Defect>
int Verdict(const DefectCase<Defect>* known, int baseline_failures) {
  if (!known) return g_checks > 0 && g_failures == 0 ? 0 : 1;
  if (baseline_failures != 0) return SetupFailed("the checks fail without the defect, so it proves nothing");
  const bool caught = std::ranges::all_of(known->caught, [](const char* what) { return g_failed.contains(what); });
  const bool spared = std::ranges::all_of(g_failed, [known](const std::string& what) {
    return Lists(known->caught, what.c_str()) || Lists(known->also, what.c_str());
  });
  if (!known->also.empty()) std::printf("the same cause may break %zu more: %s\n", known->also.size(), known->because);
  std::printf("%s\n", !caught ? "the defect went unnoticed" : !spared ? "the defect broke more than it should" : "the defect is detected");
  return caught && spared ? 0 : 1;
}

inline bool GameFilesAreHere(const std::filesystem::path& game, bool update) {
  return std::filesystem::exists(game / "default.xex") && (!update || std::filesystem::exists(game / "default.xexp"));
}

// Steps of the gate run side by side, so each process keeps its files under a name of its own.
inline std::string RunTag() {
  static const std::string tag = std::to_string(std::random_device{}());
  return tag;
}

inline bool MakeInstall(const std::filesystem::path& game, const std::filesystem::path& install, bool update) {
  namespace fs = std::filesystem;
  std::error_code ec;
  fs::remove_all(install, ec);
  fs::create_directories(install, ec);
  if (!fs::copy_file(game / "default.xex", install / "default.xex", ec)) return false;
  return !update || fs::copy_file(game / "default.xexp", install / "default.xexp", ec);
}

// A run that hangs is a failure, not a wait.
inline void FailIfStuck(std::chrono::seconds limit) {
  std::thread([limit] {
    std::this_thread::sleep_for(limit);
    std::printf("FAIL the test did not finish\n");
    std::fflush(stdout);
    std::_Exit(3);
  }).detach();
}

inline void NoCrashDialogs() {
#if defined(_WIN32)
  SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX);
#endif
  std::setvbuf(stdout, nullptr, _IONBF, 0);
}

}  // namespace ssf2t::test
