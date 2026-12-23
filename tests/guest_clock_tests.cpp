// The guest time base of the ReXGlue runtime: ratio arithmetic, continuity and monotonicity across ratio changes,
// including slower ratios, with concurrent readers.
// Run: ssf2t_guest_clock_tests

#include <atomic>
#include <chrono>
#include <cstdio>
#include <thread>
#include <vector>

#include <rex/chrono.h>

namespace {

using rex::Clock;

int g_failures = 0;
int g_checks = 0;

#define CHECK(cond)                                                 \
  do {                                                              \
    ++g_checks;                                                     \
    if (!(cond)) {                                                  \
      ++g_failures;                                                 \
      std::printf("  FAIL %s:%d  %s\n", __FILE__, __LINE__, #cond); \
    }                                                               \
  } while (0)

void ResetClock() {
  Clock::SetGuestTickFrequency(Clock::GetHostTickFrequency());
  Clock::SetGuestTimeScalar(1.0);
}

// Guest ticks that pass while the host clock advances by at least `host_ticks`, with the host ticks around the reads.
struct Elapsed {
  uint64_t guest;
  uint64_t host_min;
  uint64_t host_max;
};

Elapsed Measure(uint64_t host_ticks) {
  const uint64_t outer_start = Clock::GetHostTickCount();
  const uint64_t guest_start = Clock::QueryGuestTickCount();
  const uint64_t inner_start = Clock::GetHostTickCount();
  while (Clock::GetHostTickCount() - inner_start < host_ticks) {
  }
  const uint64_t inner_end = Clock::GetHostTickCount();
  const uint64_t guest_end = Clock::QueryGuestTickCount();
  const uint64_t outer_end = Clock::GetHostTickCount();
  return {guest_end - guest_start, inner_end - inner_start, outer_end - outer_start};
}

void TestRatios() {
  std::printf("1:1, greater and smaller ratios\n");
  const uint64_t frequency = Clock::GetHostTickFrequency();
  CHECK(!Clock::IsNoScaling());
  struct Case {
    double scalar;
    uint64_t numerator;
    uint64_t denominator;
  };
  for (const Case& c : {Case{1.0, 1, 1}, Case{2.0, 2, 1}, Case{4.0, 4, 1}, Case{0.5, 1, 2}, Case{0.25, 1, 4}}) {
    ResetClock();
    Clock::SetGuestTimeScalar(c.scalar);
    const auto [numerator, denominator] = Clock::GetGuestTickRatio();
    CHECK(numerator * c.denominator == denominator * c.numerator);
    const Elapsed elapsed = Measure(frequency / 200);
    CHECK(elapsed.guest + 1 >= elapsed.host_min * c.numerator / c.denominator);
    CHECK(elapsed.guest <= elapsed.host_max * c.numerator / c.denominator + 1);
  }
}

void TestGuestFrequency() {
  std::printf("the guest timebase frequency\n");
  constexpr uint64_t kGuestFrequency = 50000000;
  const uint64_t frequency = Clock::GetHostTickFrequency();
  ResetClock();
  Clock::SetGuestTickFrequency(kGuestFrequency);
  CHECK(Clock::GetGuestTickFrequency() == kGuestFrequency);
  const Elapsed elapsed = Measure(frequency / 100);
  const double expected_min = double(elapsed.host_min) * kGuestFrequency / double(frequency);
  const double expected_max = double(elapsed.host_max) * kGuestFrequency / double(frequency);
  CHECK(double(elapsed.guest) + 2 >= expected_min);
  CHECK(double(elapsed.guest) <= expected_max + 2);
  ResetClock();
}

void TestContinuityAcrossChange() {
  std::printf("continuity across ratio changes\n");
  ResetClock();
  const uint64_t frequency = Clock::GetHostTickFrequency();
  for (double scalar : {2.0, 0.25, 4.0, 0.5, 1.0}) {
    const uint64_t host_before = Clock::GetHostTickCount();
    const uint64_t before = Clock::QueryGuestTickCount();
    Clock::SetGuestTimeScalar(scalar);
    const uint64_t after = Clock::QueryGuestTickCount();
    const uint64_t host_after = Clock::GetHostTickCount();
    CHECK(after >= before);
    // No ratio used here is above 4, so a jump at the change would exceed this.
    CHECK(after - before <= (host_after - host_before) * 4 + 1);
    Measure(frequency / 2000);
  }
}

// `highest` is raised by every reader, so a value below what any thread already returned is caught too.
void TestConcurrentRatioChanges() {
  std::printf("concurrent ratio changes, including slower ones, and reads\n");
  ResetClock();
  std::atomic<bool> done{false};
  std::atomic<int> decreases{0};
  std::atomic<uint64_t> highest{0};
  std::atomic<uint64_t> reads{0};
  std::vector<std::thread> readers;
  for (int r = 0; r < 4; ++r) {
    readers.emplace_back([&] {
      uint64_t count = 0;
      while (!done.load(std::memory_order_acquire)) {
        const uint64_t floor = highest.load(std::memory_order_acquire);
        const uint64_t value = Clock::QueryGuestTickCount();
        if (value < floor) decreases.fetch_add(1, std::memory_order_relaxed);
        uint64_t seen = floor;
        while (seen < value && !highest.compare_exchange_weak(seen, value, std::memory_order_acq_rel)) {
        }
        ++count;
      }
      reads.fetch_add(count, std::memory_order_relaxed);
    });
  }
  const double scalars[] = {0.5, 1.0, 2.0, 4.0, 0.25};
  const auto end = std::chrono::steady_clock::now() + std::chrono::milliseconds(500);
  int changes = 0;
  while (std::chrono::steady_clock::now() < end) {
    Clock::SetGuestTimeScalar(scalars[changes++ % 5]);
    if (changes % 64 == 0) std::this_thread::yield();
  }
  done.store(true, std::memory_order_release);
  for (std::thread& reader : readers) {
    reader.join();
  }
  CHECK(changes > 100);
  CHECK(reads.load() > 1000);
  CHECK(decreases.load() == 0);
  ResetClock();
}

}  // namespace

int main() {
  TestRatios();
  TestGuestFrequency();
  TestContinuityAcrossChange();
  TestConcurrentRatioChanges();
  std::printf("%d checks, %d failures\n", g_checks, g_failures);
  return g_failures ? 1 : 0;
}
