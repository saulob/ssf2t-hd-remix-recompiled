// The runtime's audio worker (src/kernel/apu.cpp) on a clock the test controls: how often it wakes up, how soon it
// answers a played frame and how it stops while the output device is gone. No audio, no window.

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cstddef>
#include <functional>
#include <memory>
#include <mutex>
#include <span>
#include <thread>
#include <utility>
#include <vector>

#include <rex/apu/audio_driver.h>
#include <rex/kernel/types/status.h>
#include <rex/logging/log_category.h>
#include <rex/memory.h>
#include <rex/platform.h>
#include <rex/platform/lock_order.h>
#include <rex/platform/perf.h>
#include <rex/platform/sync.h>
#include <rex/platform/thread.h>
#include <rex/result.h>
#include <rex/types.h>
#include <rex/utility.h>

#include "sdk_component.h"

using namespace std::chrono_literals;
using ssf2t::test::Check;
using ssf2t::test::SpinUntil;

namespace {

// Time passes only when the test lets a wait of the worker end without a credit, and when the worker sleeps.
struct Clock {
  enum class End { kTimeout, kApc };

  std::atomic<bool> real{false};
  std::atomic<int64_t> now_ms{0};
  std::atomic<int> waits{0};
  std::atomic<int> endless_waits{0};
  std::atomic<int> empty_waits{0};
  std::atomic<int> sleeps{0};
  std::atomic<bool> sleeps_last_until_stop{false};
  std::atomic<bool> stop_requested{false};

  // Ends the next waits without a credit; `after` runs as the last of them ends.
  void EndWaits(int count, End how, std::function<void()> after = {}) {
    std::lock_guard lock(mutex_);
    how_ = how;
    after_ = std::move(after);
    left_ = count;
  }
  bool Take(std::chrono::milliseconds timeout, rex::platform::WaitResult& result) {
    std::function<void()> after;
    {
      std::lock_guard lock(mutex_);
      if (left_ == 0) return false;
      result = how_ == End::kTimeout ? rex::platform::WaitResult::kTimeout : rex::platform::WaitResult::kUserCallback;
      if (how_ == End::kTimeout) now_ms += timeout.count();
      if (--left_ == 0) after = std::move(after_);
    }
    if (after) after();
    return true;
  }
  bool Ended() {
    std::lock_guard lock(mutex_);
    return left_ == 0;
  }

 private:
  std::mutex mutex_;
  std::function<void()> after_;
  End how_ = End::kTimeout;
  int left_ = 0;
};
Clock* g_clock = nullptr;

}  // namespace

namespace rex::platform {

std::pair<WaitResult, size_t> ClockedWaitAny(WaitHandle* handles[], size_t count, bool alertable,
                                             std::chrono::milliseconds timeout) {
  const bool real = g_clock->real;  // read before the count tells the test that the wait began
  if (timeout == std::chrono::milliseconds::max()) ++g_clock->endless_waits;
  if (timeout <= 0ms) ++g_clock->empty_waits;
  ++g_clock->waits;
  if (real) return WaitMultiple(handles, count, false, alertable, timeout);
  for (std::chrono::milliseconds poll = 0ms;; poll = 1ms) {
    const auto signaled = WaitMultiple(handles, count, false, alertable, poll);
    if (signaled.first != WaitResult::kTimeout) return signaled;
    WaitResult result;
    if (g_clock->Take(timeout, result)) return {result, 0};
  }
}
void ClockedSleepFor(std::chrono::milliseconds duration) {
  ++g_clock->sleeps;
  if (g_clock->sleeps_last_until_stop) SpinUntil([] { return g_clock->stop_requested.load(); });
  g_clock->now_ms += duration.count();
}

}  // namespace rex::platform

namespace rex::apu {

enum class AudioStreamID : u32 {};
using AudioFrame = std::span<const f32, kAudioFrameSamples>;

class IAudioSystem {
 public:
  struct Setting {
    u32 Get() const { return 8; }
  };
  struct Settings {
    Setting max_queued_frames;
  };
  Settings& GetSettings() { return settings_; }
  Result<AudioStreamID> OpenStream(MoveOnlyFunction<void()> on_frame_played) {
    played = std::move(on_frame_played);
    return AudioStreamID{1};
  }
  void CloseStream(AudioStreamID) { played = nullptr; }
  Result<void> Submit(AudioStreamID, AudioFrame) { return Ok(); }
  u32 GetOutputChannels() const { return 2; }

  MoveOnlyFunction<void()> played;

 private:
  Settings settings_;
};

}  // namespace rex::apu

// Its own name keeps these classes apart from the ones in the runtime library the test links.
namespace rex::component {
using namespace ::rex::kernel;
}
#define kernel component
namespace rex::kernel {

struct ThreadState {};
class TitleRuntime;

class FunctionDispatcher {
 public:
  void Execute(ThreadState*, u32, u64*, size_t) {
    last_callback_ms = g_clock->now_ms.load();
    ++callbacks;  // last: the test reads the time once it sees the count
  }
  std::atomic<int> callbacks{0};
  std::atomic<int64_t> last_callback_ms{0};
};

class GuestAddressSpace {
 public:
  u32 SystemHeapAlloc(u32) { return 0x10; }
  void SystemHeapFree(u32) {}
  template <typename T>
  T TranslateVirtual(u32 address) {
    return reinterpret_cast<T>(memory_.data() + address);
  }

 private:
  alignas(16) std::array<u8, 0x100> memory_{};
};

class KernelThread {
 public:
  KernelThread(TitleRuntime&, u32, u32, std::function<int()> main) : main_(std::move(main)) {}
  void SetName(const char*) {}
  static KernelThread* GetCallingThread() {
    static KernelThread thread;
    return &thread;
  }
  ThreadState* GetThreadState() { return &state_; }
  void Start() { host_ = std::thread([this] { main_(), ended = true; }); }
  void Join() { host_.join(); }
  void RequestStop() { g_clock->stop_requested = true; }
  std::atomic<bool> ended{false};

 private:
  KernelThread() = default;
  std::function<int()> main_;
  ThreadState state_;
  std::thread host_;
};
using ThreadPin = std::shared_ptr<KernelThread>;

class ThreadRegistry {
 public:
  Result<X_HANDLE> Launch(std::unique_ptr<KernelThread> thread) {
    thread_ = std::move(thread);
    thread_->Start();
    return X_HANDLE{1};
  }
  ThreadPin FindByHandle(X_HANDLE) { return thread_; }

 private:
  ThreadPin thread_;
};

struct ObjectTable {};
void CloseOwned(ObjectTable&, X_HANDLE) {}

template <typename Range, typename Report>
void WaitForThreadsToStop(const Range& threads, std::chrono::milliseconds, Report) {
  for (const auto& thread : threads) thread->Join();
}

class TitleRuntime {
 public:
  ThreadRegistry& GetThreadRegistry() { return threads_; }
  ObjectTable& GetObjectTable() { return objects_; }
  FunctionDispatcher* GetFunctionDispatcher() { return &dispatcher; }
  GuestAddressSpace* GetAddressSpace() { return &memory_; }
  FunctionDispatcher dispatcher;

 private:
  ThreadRegistry threads_;
  ObjectTable objects_;
  GuestAddressSpace memory_;
};
TitleRuntime& StateOf(TitleRuntime& runtime) { return runtime; }

class XMADecoder {
 public:
  explicit XMADecoder(FunctionDispatcher*) {}
  X_STATUS Setup() { return X_STATUS_SUCCESS; }
  void Shutdown() {}
  void Pause() {}
  void Resume() {}
};

}  // namespace rex::kernel

#define WaitAny ClockedWaitAny
#define SleepFor ClockedSleepFor
#include "kernel/apu.cpp"
#undef kernel
#undef WaitAny
#undef SleepFor

namespace {

constexpr int kQueue = 8;

// A title with one playing stream whose first credits are spent.
struct Player {
  Clock clock;
  rex::component::TitleRuntime title;
  rex::apu::IAudioSystem audio;
  std::unique_ptr<rex::component::APU> apu;
  int64_t played_ms = 0;

  Player() {
    g_clock = &clock;
    apu = std::make_unique<rex::component::APU>(title, &audio);
    Check(bool(apu->Setup()) && bool(apu->RegisterClient(0x82000000, 0)), "the worker and a client start");
    SpinUntil([this] { return callbacks() == kQueue; });
    SpinUntil([this] { return clock.waits == kQueue + 1; });
  }
  int callbacks() const { return title.dispatcher.callbacks; }
  void PlayFrames(int count) {
    played_ms = clock.now_ms;
    for (int i = 0; i < count; ++i) audio.played();
  }
  int64_t AnswerDelay() const { return title.dispatcher.last_callback_ms - played_ms; }
  void End(int count, Clock::End how, std::function<void()> after = {}) {
    clock.EndWaits(count, how, std::move(after));
    SpinUntil([this] { return clock.Ended(); });
  }
};

void FirstFrameAfterAPause() {
  Player player;
  player.End(3, Clock::End::kTimeout, [&] { player.PlayFrames(1); });
  SpinUntil([&] { return player.callbacks() == kQueue + 1; });
  Check(player.AnswerDelay() == 0, "the first frame after a pause is answered at once");
}

void RefillAfterAPause() {
  Player player;
  player.End(1, Clock::End::kTimeout, [&] { player.PlayFrames(kQueue); });
  SpinUntil([&] { return player.callbacks() == 2 * kQueue; });
  Check(player.AnswerDelay() == 0, "the whole queue refills without a delay");
  Check(player.apu->CountCredits(0) == 0, "every credit is used once");
}

void DeviceGoneForAnHour() {
  Player player;
  const int before = player.clock.waits;
  constexpr int kWaits = 7200;
  player.End(kWaits, Clock::End::kTimeout);
  SpinUntil([&] { return player.clock.waits == before + kWaits; });
  Check(player.clock.now_ms == int64_t{3600} * 1000, "one wait of 500 ms at a time and no other pause without a device");
  Check(player.clock.endless_waits == 0 && player.clock.empty_waits == 0, "every wait has a limit and none is empty");
  Check(player.callbacks() == kQueue, "the title is not called without a credit");
  player.PlayFrames(1);
  SpinUntil([&] { return player.callbacks() == kQueue + 1; });
  Check(player.AnswerDelay() == 0, "the worker still answers after an hour");
}

void ApcDuringTheWait() {
  Player player;
  const int before = player.clock.waits;
  player.End(100, Clock::End::kApc, [&] { player.PlayFrames(1); });
  SpinUntil([&] { return player.callbacks() == kQueue + 1; });
  Check(player.AnswerDelay() == 0, "an APC does not delay the next frame");
  SpinUntil([&] { return player.clock.waits == before + 101; });
  Check(player.clock.sleeps == 0, "the worker never sleeps outside its wait");
}

void Pauses() {
  Player player;
  for (int i = 0; i < 50; ++i) {
    const int callbacks = player.callbacks();
    player.apu->SetPaused(true);
    player.audio.played();
    Check(player.callbacks() == callbacks, "a paused worker does not call the title");
    player.apu->SetPaused(false);
    SpinUntil([&] { return player.callbacks() == callbacks + 1; });
  }
  Check(player.clock.now_ms == 0, "pausing and resuming takes no worker time");
}

void Stops() {
  {
    Player player;
    player.apu->StopWorker();
    Check(player.clock.now_ms == 0, "the worker stops from its wait at once");
    player.apu->StopWorker();
  }
  {
    Player player;
    player.apu->SetPaused(true);
    player.apu->StopWorker();
    Check(!player.apu->IsPaused(), "a paused worker stops");
  }
  {
    Player player;
    const int before = player.clock.waits;
    player.clock.sleeps_last_until_stop = true;
    player.End(1, Clock::End::kTimeout);
    SpinUntil([&] { return player.clock.waits == before + 1 || player.clock.sleeps == 1; });
    player.apu->Shutdown();
    Check(player.clock.now_ms == 500, "the worker stops at once while the device is gone");
    Check(!player.audio.played, "the stream is closed");
  }
}

// The same loop on the real clock. Only a wait that ends too early can fail this, not a busy machine.
void IdleWakeups() {
  Player player;
  const auto start = std::chrono::steady_clock::now();
  player.clock.real = true;
  player.End(1, Clock::End::kTimeout);
  const int before = player.clock.waits;
  SpinUntil([&] { return player.clock.waits >= before + 3; });
  Check(std::chrono::steady_clock::now() - start >= 900ms, "an idle worker wakes up at most twice a second");
}

}  // namespace

int main() {
  ssf2t::test::Watchdog watchdog(std::chrono::seconds(100));
  FirstFrameAfterAPause();
  RefillAfterAPause();
  ApcDuringTheWait();
  Pauses();
  Stops();
  IdleWakeups();
  DeviceGoneForAnHour();
  return ssf2t::test::Finish("audio worker", {
      "the first frame after a pause is answered at once",
      "the whole queue refills without a delay",
      "one wait of 500 ms at a time and no other pause without a device",
      "an APC does not delay the next frame",
      "the worker stops at once while the device is gone",
      "the worker never sleeps outside its wait",
  }, {{"stream_left_open", {"the stream is closed"}}});
}
