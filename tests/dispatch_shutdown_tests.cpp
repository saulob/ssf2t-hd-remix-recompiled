// The kernel dispatch thread must stop when a runtime unloads right after starting it. ReXGlue 0.10.0 could lose the
// stop's wake-up between the thread's check and its wait, and the unload then waited forever. Several processes repeat
// the start and stop at once, as the hang needed a loaded machine. Each reports its cycles, its resources and the
// runtime's log by kind of line.
// Run: ssf2t_dispatch_shutdown_tests [seconds | --defect=<name in kDefects>]

#include <algorithm>
#include <array>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <format>
#include <iterator>
#include <string>
#include <thread>

#include "child_process.h"
#include "log_digest.h"
#include "process_resources.h"
#include "title_runtime_support.h"

namespace rex::kernel {
// Exported by rexkernel for ReXGlue's own tests, which keep the declaration private.
REX_KERNEL_API void StartDPCQueue(TitleRuntime& runtime);
}  // namespace rex::kernel

namespace {

using Clock = std::chrono::steady_clock;
using ssf2t::test::ProcessResources;

constexpr int kProcesses = 4;
constexpr int kMinCycles = 20;
constexpr int kDefectCycles = 40;  // enough for every leak and divergence below to show
constexpr int kFloodCycles = 150;  // at one line each, past kMostReport
constexpr int kWarmUpCycles = 10;
constexpr auto kSlowUnload = std::chrono::seconds(10);
constexpr auto kDefectSeconds = 2;
constexpr auto kMostSeconds = 150;  // for the wanted cycles on a loaded machine

// A leak in every cycle passes these within a second; what the process allocates once does not.
constexpr ProcessResources kMostGrowth{8, 64, 64 << 20};
constexpr size_t kMostReport = 12 * 1024;

// The runtime writes each of these once for every load without game files.
constexpr const char* kNoGameFiles = "no game_data_root";
constexpr const char* kMemoryMapped = "Guest memory mapped";

enum ChildExit {
  kOk = 0,
  kSetupFailed = 2,
  kLoadFailed = 3,
  kUnloadTooSlow = 4,
  kTooFewCycles = 5,
  kUnexpectedLine = 6,
  kLineCountWrong = 7,
  kNotUnloaded = 8,
  kResourcesLeft = 9,
  kReportTooLong = 10
};

const char* Reason(int code) {
  static constexpr const char* kReasons[] = {
      "ok", "", "setup failed", "a runtime did not load", "an unload was too slow", "too few cycles",
      "the runtime wrote an unexpected warning or error", "the lines do not match the loads",
      "a runtime was still there after its unload", "resources were left behind", "the report is too long"};
  return code >= 0 && code < int(std::size(kReasons)) ? kReasons[code] : "unexpected exit";
}

struct Defect {
  const char* name;
  ChildExit caught;
  int cycles = kDefectCycles;
};
constexpr Defect kDefects[] = {
    {"unexpected-warning", kUnexpectedLine}, {"unexpected-error", kUnexpectedLine}, {"initialized-twice", kLineCountWrong},
    {"unload-skipped", kNotUnloaded},        {"handles-left", kResourcesLeft},      {"every-line-reported", kReportTooLong, kFloodCycles},
};

void LeaveHostHandles(int cycle) {
  constexpr int kEveryCycle = 4;
  if (cycle >= 100) return;  // Linux lets a process open 1024
  for (int i = 0; i < kEveryCycle; ++i) {
#if defined(_WIN32)
    static_cast<void>(CreateEventA(nullptr, TRUE, FALSE, nullptr));
#else
    static_cast<void>(dup(STDOUT_FILENO));
#endif
  }
}

// Goes on until both the time and the wanted cycles are over: what a run proves cannot depend on the machine's speed.
int RunChild(int seconds, int wanted, const std::string& defect) {
  std::string flood;
  ssf2t::test::LogDigest digest = defect == "every-line-reported"
                                      ? ssf2t::test::LogDigest({.printed = SIZE_MAX}, [&](const std::string& line) { flood += line; })
                                      : ssf2t::test::LogDigest();
  if (defect != "every-line-reported") digest.Declare(rex::log::Level::kWarn, kNoGameFiles);
  digest.Declare(rex::log::Level::kInfo, kMemoryMapped);
  const auto listening = REX_LOGGER().AddSink(digest);
  ssf2t::test::HeadlessApp app("ssf2t_dispatch_shutdown_tests");
  if (!app.Start({"--log.console=false"}) || !ssf2t::test::UseNoGameFiles()) {
    return kSetupFailed;
  }

  int cycles = 0, loads = 0, unloads = 0, first_wrong = 0;
  Clock::duration slowest{};
  ProcessResources before;
  const auto start = Clock::now();
  const auto end = start + std::chrono::seconds(seconds);
  const auto last = start + std::chrono::seconds(kMostSeconds);
  while (Clock::now() < end || (cycles < wanted && Clock::now() < last)) {
    if (cycles == kWarmUpCycles) before = ssf2t::test::MeasureProcess();
    rex::kernel::TitleRuntime runtime;
    if (!runtime.Load()) {
      std::printf("    cycle %d: the runtime did not load\n%s", cycles + 1, digest.Summary().c_str());
      return kLoadFailed;
    }
    ++loads;
    rex::kernel::StartDPCQueue(runtime);
    // Sweeps the stop across the thread's start, its first check and its wait.
    const auto until = Clock::now() + std::chrono::microseconds((cycles % 40) * 5);
    while (Clock::now() < until) {
    }
    const auto begin = Clock::now();
    if (defect != "unload-skipped" || cycles != kMinCycles) runtime.Unload(rex::kernel::TitleUnloadReason::kTitleExit);
    slowest = std::max(slowest, Clock::now() - begin);
    unloads += rex::kernel::GetProcessRuntime() == nullptr;
    ++cycles;
    if (cycles == kMinCycles) {
      if (defect == "unexpected-warning") REXSYS_WARN("a warning that no scenario declares");
      if (defect == "unexpected-error") REXSYS_ERROR("an error that no scenario declares");
      if (defect == "initialized-twice") REXSYS_INFO("{} once more", kMemoryMapped);
    }
    if (defect == "handles-left") LeaveHostHandles(cycles);
    const bool as_expected = unloads == cycles && digest.Seen(kMemoryMapped) == uint64_t(cycles) &&
                             digest.Seen(kNoGameFiles) == uint64_t(cycles) && digest.Unexpected() == 0;
    if (!as_expected && first_wrong == 0) first_wrong = cycles;
  }
  const auto elapsed = Clock::now() - start;
  const ProcessResources after = ssf2t::test::MeasureProcess();
  app.Shutdown();

  const auto ms = [](Clock::duration time) { return std::chrono::duration<double, std::milli>(time).count(); };
  std::string report = flood + std::format(
      "    {} cycles in {:.0f} ms, {} runtimes loaded, {} unloaded, slowest unload {:.1f} ms\n"
      "    from cycle {}: threads {} -> {}, handles {} -> {}, memory {:.1f} -> {:.1f} MB\n",
      cycles, ms(elapsed), loads, unloads, ms(slowest), kWarmUpCycles, before.threads, after.threads, before.handles,
      after.handles, double(before.bytes) / (1 << 20), double(after.bytes) / (1 << 20));
  if (first_wrong) report += std::format("    first divergence: cycle {}\n", first_wrong);
  report += digest.Summary();

  ChildExit verdict = kOk;
  if (slowest > kSlowUnload) {
    verdict = kUnloadTooSlow;
  } else if (cycles < wanted) {
    verdict = kTooFewCycles;
  } else if (report.size() > kMostReport) {
    verdict = kReportTooLong;
  } else if (unloads != loads) {
    verdict = kNotUnloaded;
  } else if (digest.Unexpected()) {
    verdict = kUnexpectedLine;
  } else if (digest.Seen(kMemoryMapped) != uint64_t(loads) || digest.Seen(kNoGameFiles) != uint64_t(loads)) {
    verdict = kLineCountWrong;
  } else if (after.threads - before.threads > kMostGrowth.threads || after.handles - before.handles > kMostGrowth.handles ||
             after.bytes - before.bytes > kMostGrowth.bytes) {
    verdict = kResourcesLeft;
  }
  if (report.size() > kMostReport) report.resize(kMostReport);
  std::printf("%s\n    verdict: %s\n", report.c_str(), Reason(verdict));
  std::fflush(stdout);
  return verdict;
}

// Runs the same child without and with the defect.
int CheckDefect(const char* self, const Defect& defect) {
  const std::string mode = std::format("child:{}:{}:", int(kDefectSeconds), defect.cycles);
  const auto limit = std::chrono::seconds(kMostSeconds + 30);
  const auto healthy = ssf2t::test::RunChildProcess(self, mode.c_str(), limit);
  if (!healthy.Exited(kOk)) {
    std::printf("setup failed: without the defect, %s\n", healthy.Describe().c_str());
    return 1;
  }
  const auto result = ssf2t::test::RunChildProcess(self, (mode + defect.name).c_str(), limit);
  const bool caught = result.Exited(defect.caught);
  std::printf("%s: %s, expected: %s\n", caught ? "the defect is detected" : "FAIL: the defect went unnoticed",
              result.Describe().c_str(), Reason(defect.caught));
  return caught ? 0 : 1;
}

}  // namespace

int main(int argc, char** argv) {
  if (argc == 2 && std::strncmp(argv[1], "child:", 6) == 0) {
    int seconds = 0, cycles = 0, read = 0;
    if (std::sscanf(argv[1] + 6, "%d:%d:%n", &seconds, &cycles, &read) != 2 || read == 0) return kSetupFailed;
    return RunChild(seconds, cycles, argv[1] + 6 + read);
  }
  if (argc == 2 && std::strncmp(argv[1], "--defect=", 9) == 0) {
    for (const Defect& defect : kDefects) {
      if (std::strcmp(argv[1] + 9, defect.name) == 0) return CheckDefect(argv[0], defect);
    }
    std::printf("setup failed: no such defect\n");
    return 1;
  }
  const int seconds = argc > 1 ? std::max(1, std::atoi(argv[1])) : 10;
  const std::string mode = std::format("child:{}:{}:", seconds, kMinCycles);
  std::array<ssf2t::test::ChildResult, kProcesses> results;
  std::array<std::thread, kProcesses> threads;
  for (int i = 0; i < kProcesses; ++i) {
    threads[i] = std::thread([&, i] {
      results[i] = ssf2t::test::RunChildProcess(argv[0], mode.c_str(), std::chrono::seconds(std::max<int>(seconds, kMostSeconds) + 30));
    });
  }
  int failures = 0;
  for (int i = 0; i < kProcesses; ++i) {
    threads[i].join();
    const bool exited = results[i].state == ssf2t::test::ChildResult::State::kExited;
    std::printf("process %d: %s%s%s\n", i + 1, results[i].Describe().c_str(), exited ? ", " : "",
                exited ? Reason(results[i].code) : "");
    failures += !results[i].Exited(kOk);
  }
  std::printf("%s: %d of %d processes failed\n", failures ? "FAIL" : "PASS", failures, kProcesses);
  return failures ? 1 : 0;
}
