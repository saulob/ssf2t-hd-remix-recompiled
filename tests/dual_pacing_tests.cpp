// Two games on one PC: the runtime's own vertical blank schedule, which paces each game, on a controlled clock and then
// twice at once in real time. No GPU, no window.
// Run: ssf2t_dual_pacing_tests

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <set>
#include <string>
#include <thread>

#include "gpu/xenos/vblank_pacing.h"
#include "native_checks.h"

using namespace ssf2t::test;

namespace {

constexpr char kRate[] = "a game whose thread wakes late still receives sixty vertical blanks a second";
constexpr char kBurst[] = "a stalled game does not replay the lost time as a burst";
constexpr char kRecovery[] = "after a stall the rate is sixty again";
constexpr char kTogether[] = "two games running at once both keep sixty vertical blanks a second in real time";

constexpr uint64_t kFrequency = 1'000'000'000;
constexpr uint64_t kMillisecond = kFrequency / 1000;

// The state of the runtime's "GPU VSync" thread and one pass of its loop.
struct Schedule {
  uint64_t last = 0;
  uint64_t scheduled = 0;
  uint64_t blanks = 0;

  uint64_t Pass(uint64_t now) {
    const uint64_t interval = rex::gpu::GetVblankIntervalTicks(60.0, 60.0, kFrequency);
    rex::gpu::ApplyVblankInterval(now, last, scheduled, interval);
    return rex::gpu::DeliverVblanks(
        now, last, interval, rex::gpu::kMaxVblankCatchUp, [this] { ++blanks; }, [] { return true; });
  }

  uint64_t Due() const { return last + rex::gpu::GetVblankIntervalTicks(60.0, 60.0, kFrequency); }
};

struct Run {
  uint64_t blanks = 0;
  uint64_t largest_pass = 0;
  uint64_t last_second = 0;
};

// Ten seconds in which every wake is `late` behind its time by up to `jitter`, with one stall at the third second.
Run Simulate(uint64_t jitter, uint64_t stall) {
  Schedule schedule;
  Run run;
  uint64_t now = 0, before_last_second = 0, noise = 1;
  bool stalled = false;
  while (true) {
    noise = noise * 48271 % 2147483647;
    uint64_t next = std::max(schedule.Due(), now + kMillisecond) + (jitter ? noise % jitter : 0);
    if (stall && !stalled && next >= 3 * kFrequency) {
      next += stall;
      stalled = true;
    }
    if (next > 10 * kFrequency) break;
    if (now < 9 * kFrequency && next >= 9 * kFrequency) before_last_second = schedule.blanks;
    now = next;
    run.largest_pass = std::max(run.largest_pass, schedule.Pass(now));
  }
  run.blanks = schedule.blanks;
  run.last_second = run.blanks - before_last_second;
  return run;
}

bool Near(uint64_t value, uint64_t expected, uint64_t allowed) {
  return value + allowed >= expected && value <= expected + allowed;
}

std::string Count(uint64_t value) { return std::to_string(value) + " blanks"; }

void ControlledClock() {
  const Run punctual = Simulate(0, 0);
  const Run late = Simulate(9 * kMillisecond, 0);
  Expect(Near(punctual.blanks, 600, 1), kRate, "punctual thread: " + Count(punctual.blanks));
  Expect(Near(late.blanks, 600, 2), kRate, "late thread: " + Count(late.blanks));

  const Run stalled = Simulate(9 * kMillisecond, 500 * kMillisecond);
  Expect(stalled.largest_pass <= rex::gpu::kMaxVblankCatchUp, kBurst, "largest pass: " + Count(stalled.largest_pass));
  Expect(Near(stalled.last_second, 60, 2), kRecovery, "last second: " + Count(stalled.last_second));
}

#if !defined(SSF2T_MUTANT)

// Counts the blanks of one schedule driven by this PC's clock for `length`, as the runtime's thread drives it.
uint64_t RealTime(std::chrono::milliseconds length) {
  const auto start = std::chrono::steady_clock::now();
  const auto elapsed = [start] {
    return uint64_t(std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now() - start).count());
  };
  const uint64_t end = uint64_t(std::chrono::nanoseconds(length).count());
  Schedule schedule;
  for (uint64_t now = 0; now < end; now = elapsed()) {
    schedule.Pass(now);
    const uint64_t due = schedule.Due(), after = elapsed();
    if (due > after) {
      std::this_thread::sleep_for(std::chrono::nanoseconds(std::clamp(due - after, kMillisecond, 50 * kMillisecond)));
    }
  }
  return schedule.blanks;
}

// Three seconds are 180 blanks; 8 is the boundary blank plus one hiccup of this PC beyond the 4 the runtime catches up.
void BothAtOnce() {
  uint64_t first = 0, second = 0;
  std::thread one([&first] { first = RealTime(std::chrono::seconds(3)); });
  std::thread two([&second] { second = RealTime(std::chrono::seconds(3)); });
  one.join();
  two.join();
  std::printf("real time, 3 s: %llu and %llu blanks\n", static_cast<unsigned long long>(first),
              static_cast<unsigned long long>(second));
  Expect(Near(first, 180, 8), kTogether, "first game: " + Count(first));
  Expect(Near(second, 180, 8), kTogether, "second game: " + Count(second));
}

#endif

}  // namespace

int main(int argc, char**) {
  NoCrashDialogs();
  FailIfStuck(std::chrono::seconds(60));
  if (argc != 1) return SetupFailed("this suite takes no argument");
#if defined(SSF2T_MUTANT)
  g_defective = true;
  ControlledClock();
  const std::set<std::string> expected = std::string(SSF2T_MUTANT) == "schedule_drifts"
                                             ? std::set<std::string>{kRate, kRecovery}
                                             : std::set<std::string>{kBurst};
  std::printf("%d checks, %zu kinds failed, %zu expected\n", g_checks, g_failed.size(), expected.size());
  return g_failed == expected ? 0 : 1;
#else
  ControlledClock();
  BothAtOnce();
  std::printf("%d checks, %d failures\n", g_checks, g_failures);
  return g_checks > 0 && g_failures == 0 ? 0 : 1;
#endif
}
