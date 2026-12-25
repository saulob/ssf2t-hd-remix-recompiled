// Shared by the file picker suites. A mutant build runs only the scenario of its defect and passes only when exactly the
// expected checks fail.
#pragma once

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <exception>
#include <filesystem>
#include <fstream>
#include <initializer_list>
#include <map>
#include <random>
#include <set>
#include <string>
#include <thread>
#include <vector>

namespace picker_test {

namespace fs = std::filesystem;

inline int g_checks = 0;
inline std::vector<std::string> g_failed;
inline bool g_cleanup_threw = false;

inline void Check(bool ok, const std::string& what) {
  ++g_checks;
  if (ok) return;
  g_failed.push_back(what);
  std::printf("  FAIL %s\n", what.c_str());
  std::fflush(stdout);
}

struct Scenario {
  const char* name;
  void (*run)();
};

inline void RunScenario(const Scenario& scenario) {
  try {
    scenario.run();
  } catch (const std::exception& e) {
    Check(false, std::string(scenario.name) + " threw: " + e.what());
  }
}

// An empty value removes the variable.
inline void SetEnvironment(const char* name, const std::string& value) {
#if defined(_WIN32)
  _putenv_s(name, value.c_str());
#else
  if (value.empty()) unsetenv(name);
  else setenv(name, value.c_str(), 1);
#endif
}

#if defined(SSF2T_HEALTHY_SUITE)
// The suite built from the unchanged sources must pass the scenario before a failure of the changed one means anything.
inline bool HealthyPasses() {
  SetEnvironment("SSF2T_RUN_SCENARIO", SSF2T_SCENARIO);
  std::fflush(stdout);
  const int status = std::system("\"" SSF2T_HEALTHY_SUITE "\"");
  SetEnvironment("SSF2T_RUN_SCENARIO", "");
  if (status != 0) std::printf("  the unchanged suite does not pass \"%s\" (%d)\n", SSF2T_SCENARIO, status);
  return status == 0;
}
#else
inline bool HealthyPasses() { return true; }
#endif

inline int Run(const char* suite, std::initializer_list<Scenario> scenarios) {
#if defined(SSF2T_EXPECTED_CHECKS)
  if (!HealthyPasses()) return 1;
  bool ran = false;
  for (const Scenario& scenario : scenarios) {
    if (std::strcmp(scenario.name, SSF2T_SCENARIO) != 0) continue;
    RunScenario(scenario);
    ran = true;
  }
  std::set<std::string> expected;
  const std::string list = SSF2T_EXPECTED_CHECKS;
  for (size_t at = 0, end = 0; end != std::string::npos; at = end + 1) {
    end = list.find('|', at);
    expected.insert(list.substr(at, end - at));
  }
  const std::set<std::string> failed(g_failed.begin(), g_failed.end());
  for (const std::string& what : expected) {
    if (!failed.contains(what)) std::printf("  expected to fail and did not: %s\n", what.c_str());
  }
  for (const std::string& what : failed) {
    if (!expected.contains(what)) std::printf("  unexpected failure: %s\n", what.c_str());
  }
  const bool caught = ran && !g_cleanup_threw && failed == expected;
  std::printf("%s counterproof (%s): the defect %s\n", suite, SSF2T_SCENARIO, caught ? "is caught" : "is NOT caught");
  return caught ? 0 : 1;
#else
  const char* only = std::getenv("SSF2T_RUN_SCENARIO");
  for (const Scenario& scenario : scenarios) {
    if (!only || std::strcmp(only, scenario.name) == 0) RunScenario(scenario);
  }
  std::printf("%s: %d checks, %zu failed\n", suite, g_checks, g_failed.size());
  return g_checks > 0 && g_failed.empty() && !g_cleanup_threw ? 0 : 1;
#endif
}

// For fixtures the test expects to be removable: a leftover is a failed check, not an exception.
inline void Remove(const fs::path& path) {
  std::error_code ec;
  const bool removed = fs::remove(path, ec);
  if (ec) std::printf("  remove failed: %s\n", ec.message().c_str());
  Check(removed && !ec, "a fixture is removed");
}

// A new folder with a space in its name, removed at the end.
class TempTree {
 public:
  explicit TempTree(const fs::path& base = fs::temp_directory_path()) : base_(fs::canonical(base)) {
    std::random_device random;
    do {
      root_ = base_ / ("ssf2t picker " + std::to_string(random()));
    } while (!fs::create_directory(root_));
  }
  // Removes only the folder this object created, and never through a link put in its place.
  ~TempTree() {
    try {
      std::error_code ec;
      if (root_.parent_path() != base_ || !fs::is_directory(fs::symlink_status(root_, ec))) {
        Check(false, "the temporary folder is still the one the test created");
        return;
      }
      fs::remove_all(root_, ec);
      if (!ec) return;
      std::printf("  cleanup failed: %s\n", ec.message().c_str());
      Check(false, "the temporary folder is removed");
    } catch (...) {
      std::fputs("  FAIL cleanup threw\n", stdout);
      g_cleanup_threw = true;
    }
  }
  TempTree(const TempTree&) = delete;
  TempTree& operator=(const TempTree&) = delete;

  const fs::path& root() const { return root_; }
  fs::path Folder(const fs::path& relative) const {
    fs::create_directories(root_ / relative);
    return root_ / relative;
  }
  fs::path File(const fs::path& relative, const std::string& content = "text") const {
    fs::create_directories((root_ / relative).parent_path());
    std::ofstream(root_ / relative, std::ios::binary) << content;
    return root_ / relative;
  }
  // The start of a package of this game. Without a licence, the installer names it a trial.
  fs::path Package(const fs::path& relative) const {
    std::string header(0x1000, '\0');
    header.replace(0, 4, "LIVE");
    header.replace(0x344, 4, std::string("\x00\x0D\x00\x00", 4));
    header.replace(0x360, 4, std::string("\x58\x41\x08\xA4", 4));
    return File(relative, header);
  }

  // Every path with its size.
  std::map<fs::path, uintmax_t> Snapshot() const {
    std::map<fs::path, uintmax_t> all;
    for (const fs::directory_entry& entry : fs::recursive_directory_iterator(root_)) {
      all[entry.path()] = entry.is_regular_file() ? entry.file_size() : 0;
    }
    return all;
  }

 private:
  fs::path base_;
  fs::path root_;
};

template <class Done, class Step>
bool WaitFor(Done done, Step step, int seconds = 10) {
  const auto end = std::chrono::steady_clock::now() + std::chrono::seconds(seconds);
  while (!done()) {
    if (std::chrono::steady_clock::now() >= end) return false;
    step();
    std::this_thread::sleep_for(std::chrono::milliseconds(1));
  }
  return true;
}

}  // namespace picker_test
