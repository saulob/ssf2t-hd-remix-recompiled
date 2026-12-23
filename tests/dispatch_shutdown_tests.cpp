// The kernel dispatch thread must stop when a runtime unloads right after starting it. ReXGlue 0.10.0 could lose the
// stop's wake-up between the thread's check and its wait, and the unload then waited forever. Several processes repeat
// the start and stop at once, as the hang needed a loaded machine.
// Run: ssf2t_dispatch_shutdown_tests [seconds]

#include <algorithm>
#include <array>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <string>
#include <thread>

#include "child_process.h"
#include "title_runtime_support.h"

namespace rex::kernel {
// Exported by rexkernel for ReXGlue's own tests, which keep the declaration private.
REX_KERNEL_API void StartDPCQueue(TitleRuntime& runtime);
}  // namespace rex::kernel

namespace {

using Clock = std::chrono::steady_clock;

constexpr int kProcesses = 4;
constexpr int kMinCycles = 20;
constexpr auto kSlowUnload = std::chrono::seconds(10);

enum ChildExit { kOk = 0, kSetupFailed = 2, kLoadFailed = 3, kUnloadTooSlow = 4, kTooFewCycles = 5 };

int RunChild(int seconds) {
  ssf2t::test::HeadlessApp app("ssf2t_dispatch_shutdown_tests");
  if (!app.Start() || !ssf2t::test::UseNoGameFiles()) {
    return kSetupFailed;
  }
  int cycles = 0;
  Clock::duration slowest{};
  const auto end = Clock::now() + std::chrono::seconds(seconds);
  while (Clock::now() < end) {
    rex::kernel::TitleRuntime runtime;
    if (!runtime.Load()) {
      return kLoadFailed;
    }
    rex::kernel::StartDPCQueue(runtime);
    // Sweeps the stop across the thread's start, its first check and its wait.
    const auto until = Clock::now() + std::chrono::microseconds((cycles % 40) * 5);
    while (Clock::now() < until) {
    }
    const auto begin = Clock::now();
    runtime.Unload(rex::kernel::TitleUnloadReason::kTitleExit);
    slowest = std::max(slowest, Clock::now() - begin);
    ++cycles;
  }
  app.Shutdown();
  std::printf("    %d cycles, slowest unload %.1f ms\n", cycles,
              std::chrono::duration<double, std::milli>(slowest).count());
  std::fflush(stdout);
  return slowest > kSlowUnload ? kUnloadTooSlow : cycles < kMinCycles ? kTooFewCycles : kOk;
}

}  // namespace

int main(int argc, char** argv) {
  if (argc == 2 && std::strncmp(argv[1], "child:", 6) == 0) {
    return RunChild(std::atoi(argv[1] + 6));
  }
  const int seconds = argc > 1 ? std::max(1, std::atoi(argv[1])) : 10;
  const std::string mode = "child:" + std::to_string(seconds);
  std::array<ssf2t::test::ChildResult, kProcesses> results;
  std::array<std::thread, kProcesses> threads;
  for (int i = 0; i < kProcesses; ++i) {
    threads[i] = std::thread([&, i] {
      results[i] = ssf2t::test::RunChildProcess(argv[0], mode.c_str(), std::chrono::seconds(seconds + 30));
    });
  }
  int failures = 0;
  for (int i = 0; i < kProcesses; ++i) {
    threads[i].join();
    std::printf("process %d: %s\n", i + 1, results[i].Describe().c_str());
    failures += !results[i].Exited(kOk);
  }
  std::printf("%s: %d of %d processes failed\n", failures ? "FAIL" : "PASS", failures, kProcesses);
  return failures ? 1 : 0;
}
