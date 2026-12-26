// Bug report SSF2-PNZSUH: the frames of a 60 Hz game through the runtime's own present policy, to a display simulated in
// exact time. No GPU, no window, no real clock. The same source runs on the policy without patch 0083
// and on one that waits with VSync Off.
// Run: ssf2t_present_latency_tests [--defect=<name in kDefects>]

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <deque>
#include <functional>
#include <set>
#include <string>
#include <vector>

#include "gpu/xenos/host/present_policy.h"
#include "native_checks.h"

using namespace ssf2t::test;

namespace {

enum class Defect { kNone, kQueueOneMore, kUnboundedQueue, kWaitsTwice, kRefreshDecides, kBusyLoop };
Defect g_defect = Defect::kNone;
bool Has(Defect defect) { return g_defect == defect; }

constexpr char kFresh[] = "at every refresh the display has the newest finished frame";
constexpr char kAtOnce[] = "with VSync Off a frame is on the display when it is finished";
constexpr char kWhole[] = "with VSync On no frame is torn";
constexpr char kQueue[] = "at most one frame waits for the display";
constexpr char kPace[] = "the display never holds the game back";
constexpr char kOrder[] = "frames are shown in order, each once";
constexpr char kReturn[] = "a window that comes back shows the newest frame first";
constexpr char kFallback[] = "a surface with FIFO alone shows every frame, whole, behind a queue of fixed length";
constexpr char kOverlay[] = "an overlay without new frames paints 60 times a second and sleeps in between";

const DefectCase<Defect> kDefects[] = {
    {Defect::kQueueOneMore, "queue-one-more", {kFresh, kQueue}, {kAtOnce, kWhole, kPace, kOrder, kOverlay},
     {kReturn}, "the same queue is behind a hidden window"},
    {Defect::kUnboundedQueue, "unbounded-queue", {kFallback}, {kFresh, kAtOnce, kWhole, kQueue, kPace, kOrder, kReturn, kOverlay}},
    {Defect::kWaitsTwice, "waits-twice", {kFresh, kAtOnce, kPace}, {kWhole, kOrder, kOverlay},
     {kReturn, kFallback}, "the newest frame is late for a window that comes back, and frames are lost behind FIFO"},
    {Defect::kRefreshDecides, "refresh-decides", {kFresh, kQueue, kPace}, {kAtOnce, kWhole, kOrder, kFallback, kOverlay},
     {kReturn}, "the same queue is behind a hidden window"},
    {Defect::kBusyLoop, "busy-loop", {kOverlay}, {kFresh, kAtOnce, kWhole, kQueue, kPace, kOrder, kReturn, kFallback}},
};

using Ns = int64_t;
constexpr Ns kMs = 1'000'000;
constexpr Ns kGuestFrame = 16'666'667;
constexpr size_t kDxgiFrameLatency = 3;  // what DXGI queues before Present blocks, unless told otherwise
constexpr size_t kFifoWaiting = 2;       // of three Vulkan images, one is on the display

enum class Carrier { kAtOnce, kReplaces, kFifo };

struct Shown {
  int frame;
  Ns at;
  bool torn;
};

class Display {
 public:
  Display(Ns refresh, Ns hidden_from, Ns hidden_to) : refresh_(refresh), hidden_from_(hidden_from), hidden_to_(hidden_to) {}

  // Returns when the caller goes on.
  Ns Present(int frame, Ns now, Carrier carrier, size_t queue_limit) {
    if (Has(Defect::kWaitsTwice)) now = next_;
    Advance(now);
    if (carrier == Carrier::kAtOnce) {
      waiting_.clear();
      Show(frame, now, true);
      return now;
    }
    if (carrier == Carrier::kReplaces) {
      const size_t kept = Has(Defect::kQueueOneMore) ? 1 : 0;
      while (waiting_.size() > kept) waiting_.pop_back();
    } else if (!Has(Defect::kUnboundedQueue)) {
      while (waiting_.size() >= queue_limit) Advance(now = next_);
    }
    waiting_.push_back(frame);
    most_waiting = std::max(most_waiting, waiting_.size());
    return now;
  }

  void Advance(Ns until) {
    for (; next_ <= until; next_ += refresh_) {
      if (next_ >= hidden_from_ && next_ < hidden_to_) continue;
      if (!waiting_.empty()) {
        Show(waiting_.front(), next_, false);
        waiting_.pop_front();
      }
      refreshes.push_back({shown.empty() ? -1 : shown.back().frame, next_, false});
    }
  }

  std::vector<Shown> shown;
  std::vector<Shown> refreshes;  // what each one had on the display
  size_t most_waiting = 0;

 private:
  void Show(int frame, Ns at, bool torn) { shown.push_back({frame, at, torn}); }

  Ns refresh_, hidden_from_, hidden_to_;
  Ns next_ = 3 * kMs;
  std::deque<int> waiting_;
};

struct System {
  const char* name;
  bool vulkan;
  bool tearing;  // of the system or of the surface
  bool mailbox;
};
constexpr System kSystems[] = {
    {"Direct3D 12", false, true, false},
    {"Direct3D 12 without tearing", false, false, false},
    {"Vulkan with every mode", true, true, true},
    {"Vulkan with mailbox", true, false, true},
    {"Vulkan with immediate", true, true, false},
    {"Vulkan with FIFO alone", true, false, false},
};

// gpu.vsync stays on: it paces the game. The VSync option is what the backend may tear.
bool HostVsync([[maybe_unused]] bool may_tear) {
#if defined(SSF2T_WITHOUT_PATCH)
  return true;
#else
  return rex::gpu::PresentsWithVsync(true, may_tear);
#endif
}

Carrier CarrierOf(const System& system, bool vsync_option, Ns refresh) {
  const bool may_tear = !vsync_option;
  if (system.vulkan) {
    switch (rex::gpu::ChooseVulkanPresentMode(HostVsync(may_tear), {may_tear && system.tearing, system.mailbox, false})) {
      case rex::gpu::VulkanPresentMode::kImmediate: return Carrier::kAtOnce;
      case rex::gpu::VulkanPresentMode::kMailbox: return Carrier::kReplaces;
      default: return Carrier::kFifo;
    }
  }
  const rex::gpu::PresentSync sync = rex::gpu::ChoosePresentSync(HostVsync(may_tear), may_tear && system.tearing);
  if (sync.sync_interval != 0 || (Has(Defect::kRefreshDecides) && vsync_option && refresh > kGuestFrame)) return Carrier::kFifo;
  return sync.allow_tearing ? Carrier::kAtOnce : Carrier::kReplaces;
}

struct Load {
  const char* name;
  Ns every_frame, odd_frames, seventh_frames;
  Ns stall;
  bool hidden;
};
constexpr Load kLoads[] = {
    {"a free GPU", 2 * kMs, 0, 0, 0, false},
    {"a loaded GPU", 13 * kMs, 0, 0, 0, false},
    {"late frames", 3 * kMs, 0, 11 * kMs, 0, false},
    {"frames in pairs", 1 * kMs, 15 * kMs, 0, 0, false},
    {"a stall of 16 ms", 4 * kMs, 0, 0, 16 * kMs, false},
    {"a stall of 33 ms", 4 * kMs, 0, 0, 33 * kMs, false},
    {"a stall of 50 ms", 4 * kMs, 0, 0, 50 * kMs, false},
    {"a stall of 100 ms", 4 * kMs, 0, 0, 100 * kMs, false},
    {"a hidden window", 4 * kMs, 0, 0, 0, true},
};

constexpr int kFrames = 600, kStallAt = 200;
constexpr Ns kHiddenFrom = 250 * kGuestFrame, kHiddenTo = 400 * kGuestFrame;

// When the drawing of each frame ends. The game takes one step per guest vblank and never catches up.
std::vector<Ns> FinishTimes(const Load& load) {
  std::vector<Ns> times;
  Ns vblank = 0;
  for (int i = 0; i < kFrames; ++i, vblank += kGuestFrame) {
    if (i == kStallAt) vblank += (load.stall + kGuestFrame - 1) / kGuestFrame * kGuestFrame;
    const Ns late = load.every_frame + (i % 2 ? load.odd_frames : 0) + (i % 7 == 0 ? load.seventh_frames : 0);
    times.push_back(vblank + late);
  }
  return times;
}

void CheckDisplay(const System& system, bool vsync, Ns refresh, const Load& load, const std::string& where) {
  const std::vector<Ns> finished = FinishTimes(load);
  const Carrier carrier = CarrierOf(system, vsync, refresh);
  const bool fifo_alone = system.vulkan && !system.mailbox && (vsync || !system.tearing);
  Display display(refresh, load.hidden ? kHiddenFrom : 0, load.hidden ? kHiddenTo : 0);
  Ns free_at = 0;
  bool held = false;
  for (int i = 0; i < kFrames; ++i) {
    const Ns start = std::max(finished[size_t(i)], free_at);
    free_at = display.Present(i, start, carrier, system.vulkan ? kFifoWaiting : kDxgiFrameLatency);
    held |= free_at != finished[size_t(i)];
  }
  display.Advance(free_at + 20 * refresh);

  const bool in_order =
      std::ranges::adjacent_find(display.shown, std::ranges::greater_equal{}, &Shown::frame) == display.shown.end();
  const bool whole = std::ranges::none_of(display.shown, &Shown::torn);
  if (fifo_alone) {
    Expect(whole && in_order && display.shown.size() == size_t(kFrames) && display.most_waiting <= kFifoWaiting, kFallback, where);
    return;
  }
  Expect(in_order, kOrder, where);
  if (vsync) Expect(whole, kWhole, where);
  Expect(display.most_waiting <= 1, kQueue, where + ", " + std::to_string(display.most_waiting) + " waited");
  Expect(!held, kPace, where);
  if (!vsync && system.tearing) {
    const bool at_once = display.shown.size() == size_t(kFrames) && std::ranges::all_of(display.shown, [&](const Shown& shown) {
      return shown.at == finished[size_t(shown.frame)];
    });
    Expect(at_once, kAtOnce, where);
  }

  bool returned = false;
  for (const Shown& refreshed : display.refreshes) {
    const int newest = int(std::ranges::lower_bound(finished, refreshed.at) - finished.begin()) - 1;
    const bool first_after_hiding = load.hidden && !returned && refreshed.at >= kHiddenTo;
    returned |= first_after_hiding;
    Expect(refreshed.frame == newest, first_after_hiding ? kReturn : kFresh,
           where + ": frame " + std::to_string(refreshed.frame) + " with frame " + std::to_string(newest) + " finished");
  }
}

void TestDisplays() {
  struct Rate {
    const char* name;
    Ns refresh;
  };
  constexpr Rate kRates[] = {{"50 Hz", 20'000'000}, {"59.94 Hz", 16'683'350}, {"60 Hz", kGuestFrame}, {"75 Hz", 13'333'333},
                             {"90 Hz", 11'111'111}, {"120 Hz", 8'333'333},    {"144 Hz", 6'944'444},  {"165 Hz", 6'060'606},
                             {"240 Hz", 4'166'667}};
  for (const System& system : kSystems) {
    for (const bool vsync : {false, true}) {
      for (const Rate& rate : kRates) {
        for (const Load& load : kLoads) {
          CheckDisplay(system, vsync, rate.refresh, load,
                       std::string(system.name) + ", VSync " + (vsync ? "On" : "Off") + ", " + rate.name + ", " + load.name);
        }
      }
    }
  }
}

void TestOverlay() {
  using namespace std::chrono;
  constexpr int kMostTurns = 100'000;
  steady_clock::time_point now{seconds(10)}, last_paint = now - seconds(1);
  const steady_clock::time_point end = now + seconds(1);
  int paints = 0, turns = 0;
  for (; now < end && turns < kMostTurns; ++turns) {
    const nanoseconds wait = rex::gpu::GetOverlayPaintDelay(now, last_paint);
    if (wait > nanoseconds{0}) {
      now += duration_cast<steady_clock::duration>(Has(Defect::kBusyLoop) ? nanoseconds(1000) : wait);
      continue;
    }
    last_paint = now;
    ++paints;
    now += microseconds(500);
  }
  Expect(paints >= 59 && paints <= 61 && turns <= 2 * paints + 1, kOverlay,
         std::to_string(paints) + " paints in " + std::to_string(turns) + " turns");
}

void RunTests() {
  TestDisplays();
  TestOverlay();
}

}  // namespace

int main(int argc, char** argv) {
  NoCrashDialogs();
#if defined(SSF2T_WITHOUT_PATCH) || defined(SSF2T_MUTANT)
  if (argc != 1) return SetupFailed("the suite on a changed policy takes no argument");
  static_cast<void>(argv);
  g_defective = true;
  RunTests();
  const std::set<std::string> expected = {kFresh, kAtOnce, kQueue, kPace, kReturn};
  std::printf("%d checks, %zu kinds failed, %zu expected\n", g_checks, g_failed.size(), expected.size());
  return g_failed == expected ? 0 : 1;
#else
  const std::string option = argc > 1 ? argv[1] : "";
  const DefectCase<Defect>* known = nullptr;
  for (const DefectCase<Defect>& defect : kDefects) {
    if (option == std::string("--defect=") + defect.name) known = &defect;
  }
  if (argc > 2 || (argc == 2 && !known)) {
    std::printf("usage: %s [--defect=<name>], where <name> is one of:\n", argv[0]);
    for (const DefectCase<Defect>& defect : kDefects) std::printf("  %s\n", defect.name);
    return 2;
  }
  RunTests();
  const int baseline_failures = g_failures;
  if (known && baseline_failures == 0) {
    g_defect = known->defect;
    g_defective = true;
    RunTests();
  }
  std::printf("%d checks, %d failures\n", g_checks, g_failures);
  return Verdict(known, baseline_failures);
#endif
}
