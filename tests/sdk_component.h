#pragma once

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <cstdlib>
#include <map>
#include <mutex>
#include <set>
#include <string>
#include <thread>

// Support for the tests that compile one source file of the patched runtime (ssf2t_sdk_source in cmake/). The same test
// also runs on that file without a patch or with one defect, and must then fail exactly the checks it names.
namespace ssf2t::test {

inline int g_checks = 0;
inline std::set<std::string> g_failed;

inline void Check(bool ok, const char* name) {
  ++g_checks;
  if (ok) return;
  g_failed.insert(name);
}

inline int Finish(const char* suite, [[maybe_unused]] const std::set<std::string>& failures_without_patch,
                  [[maybe_unused]] const std::map<std::string, std::set<std::string>>& failures_of_mutants = {}) {
#if defined(SSF2T_MUTANT)
  const std::set<std::string> expected = failures_of_mutants.at(SSF2T_MUTANT);
#elif defined(SSF2T_WITHOUT_PATCH)
  const std::set<std::string>& expected = failures_without_patch;
#else
  const std::set<std::string> expected;
#endif
  for (const std::string& name : g_failed) std::printf("  %s: %s\n", expected.contains(name) ? "caught" : "FAIL", name.c_str());
  for (const std::string& name : expected) {
    if (!g_failed.contains(name)) std::printf("  FAIL: the defect was not caught by: %s\n", name.c_str());
  }
  const bool ok = g_checks > 0 && g_failed == expected;
  std::printf("%s: %d checks, %zu failed, %zu expected to fail\n", suite, g_checks, g_failed.size(), expected.size());
  return ok ? 0 : 1;
}

// Stops one thread at a known point until the test lets it go on.
class Gate {
 public:
  void Arrive() {
    std::unique_lock lock(mutex_);
    arrived_ = true;
    changed_.notify_all();
    changed_.wait(lock, [this] { return open_; });
  }
  void WaitArrived() {
    std::unique_lock lock(mutex_);
    changed_.wait(lock, [this] { return arrived_; });
  }
  void Open() {
    std::lock_guard lock(mutex_);
    open_ = true;
    changed_.notify_all();
  }

 private:
  std::mutex mutex_;
  std::condition_variable changed_;
  bool arrived_ = false;
  bool open_ = false;
};

template <typename Condition>
void SpinUntil(Condition condition) {
  while (!condition()) std::this_thread::yield();
}

// A deadlock ends the program instead of the gate's time limit.
class Watchdog {
 public:
  explicit Watchdog(std::chrono::seconds limit)
      : thread_([this, limit] {
          std::unique_lock lock(mutex_);
          if (done_changed_.wait_for(lock, limit, [this] { return done_; })) return;
          std::printf("  FAIL: deadlock, a step did not finish\n");
          std::fflush(stdout);
          std::_Exit(3);
        }) {}
  ~Watchdog() {
    {
      std::lock_guard lock(mutex_);
      done_ = true;
    }
    done_changed_.notify_all();
    thread_.join();
  }

 private:
  std::mutex mutex_;
  std::condition_variable done_changed_;
  bool done_ = false;
  std::thread thread_;
};

}  // namespace ssf2t::test
