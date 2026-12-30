// The runtime's audio worker (src/kernel/apu.cpp) on a clock the test controls: how often it wakes up, how soon it
// answers a played frame, how it stops while the output device is gone and what becomes of a client that leaves while its
// callback runs. No audio, no window.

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
  std::atomic<int> client_waits{0};  // for the end of a callback
  std::atomic<bool> stop_client_wait{false};
  std::atomic<int> hold_client_wait_until{0};  // so many waits of the worker
  std::atomic<bool> hold_first_client_wait{false};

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
struct Stopped {};
thread_local bool t_is_worker = false;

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
  Result<void> Submit(AudioStreamID, AudioFrame) { return ++submitted, Ok(); }
  u32 GetOutputChannels() const { return 2; }

  MoveOnlyFunction<void()> played;
  std::atomic<int> submitted{0};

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

platform::WaitResult WaitHostObject(platform::WaitHandle* handle, std::chrono::milliseconds timeout) {
  const int number = ++g_clock->client_waits;
  if (t_is_worker || g_clock->stop_client_wait) throw Stopped{};
  if (number == 1 && g_clock->hold_first_client_wait) {
    SpinUntil([] { return !g_clock->hold_first_client_wait; });
    // No callback is left by then, so a signal that is not there never comes.
    if (platform::Wait(handle, false, 0ms) != platform::WaitResult::kSuccess) throw Stopped{};
    return platform::WaitResult::kSuccess;
  }
  const auto result = platform::Wait(handle, false, timeout);
  SpinUntil([] { return g_clock->waits >= g_clock->hold_client_wait_until; });
  return result;
}

class FunctionDispatcher {
 public:
  void Execute(ThreadState*, u32, u64*, size_t) {
    if (during) during();
    last_callback_ms = g_clock->now_ms.load();
    ++callbacks;  // last: the test reads the time once it sees the count
  }
  std::function<void()> during;  // in a callback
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
  alignas(16) std::array<u8, 0x2000> memory_{};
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
  void Start() { host_ = std::thread([this] { t_is_worker = true, main_(), ended = true; }); }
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

constexpr char kEndsFirst[] = "a client is gone only after its last callback";
constexpr char kLastFrame[] = "the last callback still plays its frame";
constexpr char kNoneAfter[] = "no callback begins once its client leaves";
constexpr char kLeavesItself[] = "a callback can end its own client";
constexpr char kOthers[] = "a client does not wait for the callback of another";
constexpr char kBothLeave[] = "two clients that leave together both learn that their callback ended";
constexpr char kStoppedWait[] = "a stop ends the wait and the shutdown closes the stream";
constexpr char kGone[] = "a frame for a client that is gone is dropped";
constexpr char kAgain[] = "a client that comes back is called for every credit, and no more";

// XAudioShutDown unregisters the driver of the title and frees its engine, whatever the worker does then.
void LeavesDuringItsCallback() {
  ssf2t::test::Gate gate;
  std::atomic<bool> inside{false}, returned{false}, ended_first{false};
  Player player;
  player.title.dispatcher.during = [&] {
    inside = true;
    gate.Arrive();
    player.apu->SubmitFrame(0, 0x100);
    inside = false;
  };
  constexpr int kCredits = 4;
  const int callbacks = player.callbacks(), frames = player.audio.submitted, waits = player.clock.waits;
  player.clock.hold_client_wait_until = waits + kCredits;
  player.PlayFrames(kCredits);
  gate.WaitArrived();
  std::thread title([&] {
    player.apu->UnregisterClient(0);
    ended_first = !inside;
    returned = true;
  });
  SpinUntil([&] { return returned || player.clock.client_waits > 0; });
  Check(!returned, kEndsFirst);
  gate.Open();
  title.join();
  SpinUntil([&] { return !inside; });
  Check(ended_first, kEndsFirst);
  Check(player.audio.submitted > frames, kLastFrame);
  player.apu->StopWorker();
  Check(player.callbacks() == callbacks + 1, kNoneAfter);
  Check(!player.audio.played, "the stream is closed");
}

void EndsItsOwnClient() {
  bool left = false;
  Player player;
  player.title.dispatcher.during = [&] {
    try {
      player.apu->UnregisterClient(0);
      left = true;
    } catch (const Stopped&) {
    }
  };
  const int callbacks = player.callbacks();
  player.PlayFrames(1);
  SpinUntil([&] { return player.callbacks() == callbacks + 1; });
  Check(left && !player.audio.played, kLeavesItself);
}

void LeavesDuringTheCallbackOfAnother() {
  ssf2t::test::Gate gate;
  Player player;
  Check(bool(player.apu->RegisterClient(0x82000000, 0)), "the worker and a client start");
  SpinUntil([&] { return player.callbacks() == 2 * kQueue; });
  player.title.dispatcher.during = [&] { gate.Arrive(); };
  player.PlayFrames(1);
  gate.WaitArrived();
  player.clock.stop_client_wait = true;
  bool returned = false;
  try {
    player.apu->UnregisterClient(0);
    returned = true;
  } catch (const Stopped&) {
  }
  Check(returned, kOthers);
  gate.Open();
}

// The first thread is held between its look at the running callback and its wait, while the second one waits for the
// callback of the other client.
void TwoLeaveTogether() {
  ssf2t::test::Gate gates[2];
  std::atomic<bool> first_returned{false}, second_returned{false};
  int callback = 0;
  Player player;
  auto first_played = std::move(player.audio.played);
  Check(bool(player.apu->RegisterClient(0x82000000, 0)), "the worker and a client start");
  SpinUntil([&] { return player.callbacks() == 2 * kQueue; });
  player.title.dispatcher.during = [&] { gates[callback++].Arrive(); };
  player.clock.hold_first_client_wait = true;
  first_played();
  gates[0].WaitArrived();
  player.PlayFrames(1);
  bool lost = false;
  std::thread first([&] {
    try {
      player.apu->UnregisterClient(0);
    } catch (const Stopped&) {
      lost = true;
    }
    first_returned = true;
  });
  SpinUntil([&] { return first_returned || player.clock.client_waits >= 1; });
  gates[0].Open();
  gates[1].WaitArrived();
  std::thread second([&] {
    player.apu->UnregisterClient(1);
    second_returned = true;
  });
  // The second wait of this thread is the one for the callback that still runs.
  SpinUntil([&] { return second_returned || player.clock.client_waits >= 3; });
  gates[1].Open();
  second.join();
  player.clock.hold_first_client_wait = false;
  first.join();
  Check(!lost, kBothLeave);
}

void StopsWhileItLeaves() {
  ssf2t::test::Gate gate;
  Player player;
  player.title.dispatcher.during = [&] { gate.Arrive(); };
  player.PlayFrames(1);
  gate.WaitArrived();
  player.clock.stop_client_wait = true;
  std::thread([&] {
    try {
      player.apu->UnregisterClient(0);
    } catch (const Stopped&) {
    }
  }).join();
  gate.Open();
  player.apu->Shutdown();
  Check(!player.audio.played, kStoppedWait);
}

// ReXGlue 0.10 read the driver of such a client through a null pointer.
void SubmitsAfterItLeft() {
  Player player;
  player.apu->UnregisterClient(0);
  player.apu->UnregisterClient(0);
  const int frames = player.audio.submitted;
  for (const rex::u32 index : {0u, 1u, 7u, 8u, 0xFFFFFFFFu}) player.apu->SubmitFrame(index, 0x100);
  Check(player.audio.submitted == frames, kGone);
}

void ComesBack() {
  Player player;
  for (int i = 0; i < 200; ++i) {
    player.PlayFrames(1);
    SpinUntil([&] { return player.callbacks() == kQueue + 1; });
    player.apu->UnregisterClient(0);
    player.title.dispatcher.callbacks = 0;
    const auto index = player.apu->RegisterClient(0x82000000, 0);
    Check(index && *index == 0, kAgain);
    SpinUntil([&] { return player.callbacks() >= kQueue; });
    Check(player.callbacks() == kQueue && player.apu->CountCredits(0) == 0, kAgain);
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
  LeavesDuringItsCallback();
  EndsItsOwnClient();
  LeavesDuringTheCallbackOfAnother();
  TwoLeaveTogether();
  StopsWhileItLeaves();
  SubmitsAfterItLeft();
  ComesBack();
  IdleWakeups();
  DeviceGoneForAnHour();
#if defined(SSF2T_WITHOUT_PATCH) && SSF2T_WITHOUT_PATCH == 86
  return ssf2t::test::Finish("audio worker", {kEndsFirst, kLastFrame});
#else
  return ssf2t::test::Finish("audio worker", {
      "the first frame after a pause is answered at once",
      "the whole queue refills without a delay",
      "one wait of 500 ms at a time and no other pause without a device",
      "an APC does not delay the next frame",
      "the worker stops at once while the device is gone",
      "the worker never sleeps outside its wait",
  }, {
      {"stream_left_open", {"the stream is closed", kStoppedWait}},
      {"called_while_leaving", {kNoneAfter}},
      {"waits_for_itself", {kLeavesItself}},
      {"gone_client_submits", {kGone}},
      {"one_signal_for_all", {kBothLeave}},
  });
#endif
}
