// Exit Game with guest threads still alive, on the real kernel and runtime: the main guest thread terminates the
// title while a worker sleeps in a 500 ms KeDelayExecutionThread loop, one waits on a periodic timer that termination
// cancels and one runs guest code; then the runtime is torn down as TitleApp does after the title exits. No guest code
// may run once the main thread has finished, and every other guest thread must have stopped by then. A last case adds a
// thread that never reaches a kernel wait: after runtime.terminate_timeout_ms the runtime must force it out of guest
// code. Each case runs in a child process, as it can crash. Counterproofs then check that the verdict still rejects a
// forced stop that comes too early.
// Run: ssf2t_title_thread_shutdown_tests [runs]

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <iterator>
#include <memory>
#include <string>
#include <thread>
#include <utility>

#include <rex/kernel/object/kernel_thread.h>
#include <rex/kernel/object/object_table.h>
#include <rex/kernel/object/timer_object.h>
#include <rex/kernel/runtime_settings.h>
#include <rex/kernel/thread_registry.h>
#include <rex/ppc/image.h>
#include <rex/ppc/recompiled_code.h>

#include "child_process.h"
#include "owned_handles.h"
#include "title_runtime_support.h"

namespace {

using Clock = std::chrono::steady_clock;
using rex::kernel::KernelThread;
using rex::kernel::TimerObject;
using rex::kernel::TitleRuntime;
using rex::kernel::X_HANDLE;

constexpr uint32_t kCodeBase = 0x82000000;
constexpr uint32_t kPollerEntry = kCodeBase + 0x100;
constexpr uint32_t kTimerEntry = kCodeBase + 0x200;
constexpr uint32_t kBusyEntry = kCodeBase + 0x300;
constexpr uint32_t kMainEntry = kCodeBase + 0x400;
constexpr uint32_t kRunawayEntry = kCodeBase + 0x500;

// Relative kernel intervals, in 100 ns units.
constexpr int64_t kPollerSleep = -500 * 10000;
constexpr int64_t kShortSleep = -1 * 10000;
constexpr auto kBusyRound = std::chrono::milliseconds(30);
// Longer than the poller's sleep: a poller left running wakes up and runs again within it.
constexpr auto kAfterTeardown = std::chrono::milliseconds(1200);
constexpr auto kChildLimit = std::chrono::seconds(20);

constexpr auto kRunawayTimeout = std::chrono::milliseconds(300);
// Short enough that the other workers cannot make up the difference to kRunawayTimeout.
constexpr auto kEarlyTimeout = std::chrono::milliseconds(200);
// ReXGlue counts the time left in whole milliseconds, so its timeout ends up to 1 ms early.
constexpr auto kTimeoutResolution = std::chrono::milliseconds(1);
// How far past the timeout the forced stop may take on a loaded machine.
constexpr auto kForceStopSlack = std::chrono::milliseconds(5000);

#if defined(_WIN32)
constexpr const char* kPlatform = "Windows";
#else
constexpr const char* kPlatform = "Linux";
#endif

enum ChildExit {
  kOk = 0,
  kSetupFailed = 2,
  kLateGuestCode = 3,
  kStillRunning = 4,
  kForcedBeforeTimeout = 5,
  kForcedTooLate = 6,
  kHandleRefused = 7
};

struct Shutdown {
  bool runaway = false;
  std::chrono::milliseconds timeout{0};
  Clock::duration elapsed{0};
  int late_rounds = 0;
  bool still_running = false;
  size_t refused_handles = 0;
};

ChildExit Judge(const Shutdown& shutdown, std::chrono::milliseconds resolution = kTimeoutResolution) {
  if (shutdown.late_rounds) {
    return kLateGuestCode;
  }
  if (shutdown.still_running) {
    return kStillRunning;
  }
  if (shutdown.refused_handles) {
    return kHandleRefused;
  }
  if (!shutdown.runaway) {
    return kOk;
  }
  if (shutdown.elapsed < shutdown.timeout - resolution) {
    return kForcedBeforeTimeout;
  }
  return shutdown.elapsed > shutdown.timeout + kForceStopSlack ? kForcedTooLate : kOk;
}

const char* Reason(int code) {
  switch (code) {
    case kOk:
      return "ok";
    case kSetupFailed:
      return "setup failed";
    case kLateGuestCode:
      return "guest code ran after the title finished";
    case kStillRunning:
      return "a guest thread was still running";
    case kForcedBeforeTimeout:
      return "forced before the timeout";
    case kForcedTooLate:
      return "forced too late";
    case kHandleRefused:
      return "the runtime refused to close a handle";
    default:
      return "unexpected exit";
  }
}

double Milliseconds(Clock::duration duration) {
  return std::chrono::duration<double, std::milli>(duration).count();
}

struct Title {
  TitleRuntime* runtime = nullptr;
  X_HANDLE timer = 0;
  uint32_t scratch = 0;
  std::atomic<bool> poller_asleep{false};
  std::atomic<bool> finished{false};
  std::atomic<bool> teardown{false};
  std::atomic<int> late_rounds{0};
  std::atomic<int64_t> terminate_begin{0};
  std::string wait_order;
};
Title title;

const char* WorkerName(uint32_t entry) {
  switch (entry) {
    case kPollerEntry:
      return "poller";
    case kTimerEntry:
      return "timer";
    case kBusyEntry:
      return "busy";
    case kRunawayEntry:
      return "never-waiting";
    default:
      return "other";
  }
}

// The runtime waits for the threads one by one in the registry's order, which differs between standard libraries.
std::string WaitOrder(TitleRuntime& runtime) {
  std::string order;
  for (const auto& thread : runtime.GetThreadRegistry().All()) {
    const uint32_t entry = thread->GetCreationParams()->start_address;
    if (thread->IsGuestThread() && entry != kMainEntry) {
      order += std::string(order.empty() ? "" : ", ") + WorkerName(entry) + (thread->IsRunning() ? "" : " (stopped)");
    }
  }
  return order;
}

void Delay(int64_t interval) {
  KernelThread::GetCallingThread()->Delay(0, 0, uint64_t(interval));
}

// One round of guest work: guest memory is touched as the game's workers do.
REX_RECOMPILED_CODE_SECTION void GuestRound(uint8_t* base, uint32_t slot) {
  if (title.finished.load() && title.late_rounds.fetch_add(1) == 0) {
    std::printf("    guest code ran after the title finished%s\n",
                title.teardown.load() ? ", during or after the runtime teardown" : "");
    std::fflush(stdout);
  }
  auto* word = reinterpret_cast<volatile uint32_t*>(base + title.scratch + slot * 4);
  *word = *word + 1;
}

REX_RECOMPILED_CODE_SECTION REX_FUNC(Poller) {
  for (;;) {
    GuestRound(base, 0);
    title.poller_asleep.store(true);
    Delay(kPollerSleep);
  }
}

// A 10 ms timer thread: a periodic timer without a routine, which termination cancels.
REX_FUNC(TimerWaiter) {
  title.runtime->GetObjectTable().Get<TimerObject>(title.timer)->Set(*title.runtime, -10 * 10000, 10, 0, 0, false);
  for (;;) {
    GuestRound(base, 1);
    title.runtime->GetThreadRegistry().GetObjectWaiter().WaitGuestObject(title.timer, 0, 0, 0, nullptr);
  }
}

REX_FUNC(Busy) {
  for (;;) {
    GuestRound(base, 2);
    const auto until = Clock::now() + kBusyRound;
    while (Clock::now() < until) {
      auto* word = reinterpret_cast<volatile uint32_t*>(base + title.scratch + 12);
      *word = *word + 1;
    }
    Delay(kShortSleep);
  }
}

REX_RECOMPILED_CODE_SECTION REX_FUNC(Runaway) {
  for (;;) {
    GuestRound(base, 3);
  }
}

// Exit Game: XamLoaderLaunchTitle terminates the title on the main thread. The poller has just fallen asleep, so
// its sleep outlasts the termination.
REX_FUNC(Main) {
  static_cast<void>(base);
  while (!title.poller_asleep.load()) {
    Delay(kShortSleep);
  }
  Delay(-20 * 10000);
  title.wait_order = WaitOrder(*title.runtime);
  title.terminate_begin.store(Clock::now().time_since_epoch().count());
  title.runtime->GetTitleExit().TerminateTitle();
}

const PPCFuncMapping kMappings[] = {{kPollerEntry, Poller}, {kTimerEntry, TimerWaiter}, {kBusyEntry, Busy},
                                   {kMainEntry, Main},     {kRunawayEntry, Runaway},  {0, nullptr}};

X_HANDLE Start(TitleRuntime& runtime, uint32_t entry, bool main) {
  auto launched = runtime.GetThreadRegistry().Launch(
      std::make_unique<KernelThread>(runtime, 64 * 1024, 0, entry, 0, 0, true, main));
  return launched ? *launched : 0;
}

bool IsRunning(TitleRuntime& runtime, X_HANDLE handle) {
  const auto thread = runtime.GetThreadRegistry().FindByHandle(handle);
  return thread && thread->IsRunning();
}

int RunChild(const std::string& mode) {
  const bool runaway = mode != "child";
  ssf2t::test::HeadlessApp app("ssf2t_title_thread_shutdown_tests");
  if (!app.Start() || !ssf2t::test::UseNoGameFiles() || !rex::ppc::AddRecompiledCode(REX_RECOMPILED_CODE())) {
    return kSetupFailed;
  }
  rex::ppc::PPCImage image{};
  image.code_base = kCodeBase;
  image.code_size = 0x1000;
  image.image_base = kCodeBase;
  image.image_size = 0x10000;
  image.func_mappings = kMappings;
  rex::kernel::RecompiledModule code("ssf2t_test_code", image);
  auto runtime = ssf2t::test::MakeTitleRuntime(code);
  if (!runtime) {
    return kSetupFailed;
  }
  title.runtime = runtime.get();
  const auto set_timeout = mode == "forced-early" ? kEarlyTimeout : kRunawayTimeout;
  if (runaway && !runtime->GetRuntimeSettings().terminate_timeout_ms.Set(uint32_t(set_timeout.count()))) {
    return kSetupFailed;
  }
  if (!runtime->Load()) {
    return kSetupFailed;
  }
  const auto configured = std::chrono::milliseconds(runtime->GetRuntimeSettings().terminate_timeout_ms.Get());
  const auto expected = runaway ? kRunawayTimeout : configured;
  title.scratch = runtime->GetGuestHeap().SystemHeapAlloc(64);
  const auto timer = runtime->GetObjectTable().Emplace<TimerObject>({}, 1u);
  if (!timer) {
    return kSetupFailed;
  }
  title.timer = *timer;

  ssf2t::test::OwnedHandles handles(runtime->GetObjectTable());
  handles.Add(title.timer);
  const X_HANDLE poller = handles.Add(Start(*runtime, kPollerEntry, false));
  const X_HANDLE timer_waiter = handles.Add(Start(*runtime, kTimerEntry, false));
  const X_HANDLE busy = handles.Add(Start(*runtime, kBusyEntry, false));
  const X_HANDLE runaway_thread = runaway ? handles.Add(Start(*runtime, kRunawayEntry, false)) : 0;
  const X_HANDLE main_thread = handles.Add(Start(*runtime, kMainEntry, true));
  if (!poller || !timer_waiter || !busy || (runaway && !runaway_thread) || !main_thread) {
    return kSetupFailed;
  }

  runtime->GetThreadRegistry().GetObjectWaiter().WaitGuestObject(main_thread, 0, 0, 0, nullptr);
  title.finished.store(true);
  const auto elapsed = Clock::now() - Clock::time_point(Clock::duration(title.terminate_begin.load()));
  bool still_running = false;
  std::string states;
  for (const auto& [name, thread] : {std::pair{"poller", poller}, std::pair{"timer", timer_waiter},
                                     std::pair{"busy", busy}, std::pair{"never-waiting", runaway_thread}}) {
    if (thread) {
      const bool running = IsRunning(*runtime, thread);
      still_running = still_running || running;
      states += std::string(states.empty() ? "" : ", ") + name + (running ? " running" : " stopped");
    }
  }
  std::printf("    platform: %s\n", kPlatform);
  std::printf("    timeout: %lld ms set on the runtime, %lld ms expected", static_cast<long long>(configured.count()),
              static_cast<long long>(expected.count()));
  if (runaway) {
    std::printf(", forced stop accepted from %lld to %lld ms",
                static_cast<long long>((expected - kTimeoutResolution).count()),
                static_cast<long long>((expected + kForceStopSlack).count()));
  }
  std::printf("\n    wait order: %s\n", title.wait_order.c_str());
  std::printf("    observed: %.3f ms from TerminateTitle to the end of the main thread\n", Milliseconds(elapsed));
  std::printf("    threads after: %s\n", states.c_str());
  const size_t opened = handles.Count();
  const size_t refused = handles.CloseAll();
  std::printf("    handles: %zu opened, %zu refused to close\n", opened, refused);
  std::fflush(stdout);

  title.teardown.store(true);
  const auto teardown_start = Clock::now();
  runtime.reset();
  app.Shutdown();
  std::printf("    runtime torn down in %.1f ms\n", Milliseconds(Clock::now() - teardown_start));
  std::fflush(stdout);
  std::this_thread::sleep_for(kAfterTeardown);

  const int late = title.late_rounds.load();
  const ChildExit verdict = Judge({runaway, expected, elapsed, late, still_running, refused});
  std::printf("    guest rounds after the title finished: %d\n", late);
  std::printf("    verdict: %s\n", Reason(verdict));
  std::fflush(stdout);
  return verdict;
}

// Runs one child and prints a FAIL line that names the scenario when it does not end as expected.
bool RunScenario(const char* self, const char* mode, const std::string& name, int expected) {
  std::printf("%s\n", name.c_str());
  std::fflush(stdout);
  const auto result = ssf2t::test::RunChildProcess(self, mode, kChildLimit);
  if (result.Exited(expected)) {
    std::printf("  ok (exit code %d)\n", expected);
    return true;
  }
  const bool exited = result.state == ssf2t::test::ChildResult::State::kExited;
  std::printf("FAIL: %s: %s (%s, expected %d)\n", name.c_str(),
              exited ? Reason(result.code) : "the process did not end by itself", result.Describe().c_str(), expected);
  return false;
}

// The verdict on given times.
int CheckVerdicts() {
  using std::chrono::microseconds;
  struct Case {
    const char* what;
    Shutdown shutdown;
    ChildExit expected;
    std::chrono::milliseconds resolution = kTimeoutResolution;
  };
  const auto forced = [](int64_t us) { return Shutdown{true, kRunawayTimeout, microseconds(us)}; };
  const Case cases[] = {
      {"299.9 ms is on time", forced(299900), kOk},
      {"299.9 ms fails a comparison without the resolution", forced(299900), kForcedBeforeTimeout,
       std::chrono::milliseconds(0)},
      {"299.0 ms is on time", forced(299000), kOk},
      {"298.999 ms is early", forced(298999), kForcedBeforeTimeout},
      {"no wait at all is early", forced(0), kForcedBeforeTimeout},
      {"5300 ms is on time", forced(5300000), kOk},
      {"5300.001 ms is late", forced(5300001), kForcedTooLate},
      {"late guest code fails", {true, kRunawayTimeout, microseconds(300000), 1}, kLateGuestCode},
      {"a running thread fails", {true, kRunawayTimeout, microseconds(300000), 0, true}, kStillRunning},
      {"a handle that does not close fails", {true, kRunawayTimeout, microseconds(300000), 0, false, 1}, kHandleRefused},
  };
  int failures = 0;
  for (const Case& test : cases) {
    const ChildExit verdict = Judge(test.shutdown, test.resolution);
    if (verdict != test.expected) {
      std::printf("FAIL: verdict, %s: got %s\n", test.what, Reason(verdict));
      ++failures;
    }
  }
  std::printf("verdict counterproofs: %d of %d as expected\n", int(std::size(cases)) - failures, int(std::size(cases)));
  return failures;
}

}  // namespace

int main(int argc, char** argv) {
  if (argc == 2) {
    for (const char* mode : {"child", "runaway", "forced-early"}) {
      if (std::strcmp(argv[1], mode) == 0) {
        return RunChild(mode);
      }
    }
  }
  const int runs = argc > 1 ? std::max(1, std::atoi(argv[1])) : 5;
  int failures = 0;
  for (int i = 0; i < runs; ++i) {
    failures += !RunScenario(argv[0], "child", "cooperative threads, run " + std::to_string(i + 1), kOk);
  }
  failures += !RunScenario(argv[0], "runaway", "never-waiting thread", kOk);
  std::printf("%s: %d of %d shutdowns failed\n", failures ? "FAIL" : "PASS", failures, runs + 1);

  int counterproofs = CheckVerdicts();
  counterproofs += !RunScenario(argv[0], "forced-early", "counterproof: the runtime forces the thread after 200 of 300 ms",
                                kForcedBeforeTimeout);
  return failures || counterproofs ? 1 : 0;
}
