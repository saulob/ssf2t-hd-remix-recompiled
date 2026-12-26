// Bug report SSF2-CJUTR7: the end of a pass of the game's audio mixer, where its two threads meet. The game's recompiled
// barrier and the port's hook run on host threads, one of them paused where a busy processor would pause it. No game files,
// no audio, no window.
// Run: ssf2t_audio_pass_tests base013|tu023 [--defect=<name in kDefects>]

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <functional>
#include <memory>
#include <random>
#include <string>
#include <thread>
#include <vector>

#if defined(_WIN32)
#include <windows.h>
#else
#include <pthread.h>
#include <sched.h>
#include <signal.h>
#include <time.h>
#endif

#include <rex/kernel/object/kernel_thread.h>
#include <rex/kernel/object/object_table.h>
#include <rex/kernel/thread_registry.h>
#include <rex/ppc/hook.h>
#include <rex/ppc/image.h>

#include "native_checks.h"
#include "title_runtime_support.h"

#pragma push_macro("REX_HOOK_RAW")
#undef REX_HOOK_RAW
#define REX_HOOK_RAW(name) static void Port_##name(PPCContext& __restrict ctx, uint8_t* base)
#include "../src/audio_pass_hook.cpp"
#pragma pop_macro("REX_HOOK_RAW")

REX_EXTERN(__imp__base013_sub_839CB4B8);
REX_EXTERN(__imp__tu023_sub_839CBC70);

using namespace ssf2t::test;
using namespace std::chrono_literals;

namespace {

enum class Defect { kNone, kOriginal, kLeavesEarly, kStopIgnored, kNotCounted, kCountedPerMeeting };
Defect g_defect = Defect::kNone;

constexpr char kSetup[] = "the scenario is set up";
constexpr char kOriginalSticks[] = "in the game's own barrier a thread that is paused for a moment never leaves again, nor does the other";
constexpr char kGoesOn[] = "a thread that is paused while the others go on still leaves the meeting";
constexpr char kTogether[] = "nobody leaves a pass before everybody is there";
constexpr char kIdle[] = "a thread that waits for the other one leaves the processor to the game";
constexpr char kStops[] = "a thread that waits leaves when it has to stop";
constexpr char kCounted[] = "every pass is counted once, and nobody is left waiting";
constexpr char kAlone[] = "without threads of its own the engine does not wait";

const DefectCase<Defect> kDefects[] = {
    {Defect::kOriginal, "original-barrier", {kGoesOn, kIdle, kStops}, {}},
    {Defect::kLeavesEarly, "leaves-early", {kTogether}, {}, {kGoesOn, kIdle, kStops, kCounted}, "nobody waits at all"},
    {Defect::kStopIgnored, "stop-ignored", {kStops}, {kGoesOn}},
    {Defect::kNotCounted, "pass-not-counted", {kCounted}, {kGoesOn}},
    {Defect::kCountedPerMeeting, "counted-per-meeting", {kCounted}, {kGoesOn}},
};
const DefectCase<Defect>* g_case = nullptr;

// The wait of the port's hook without its look at a stop request.
void WaitIgnoringStop(const uint32_t* word, uint32_t seen) { ssf2t::BlockWhileWordHolds(word, seen, 2); }
template <typename G>
void StopIgnored(PPCContext& ctx, uint8_t* base) {
  MeetAtStageEnd<G>(ctx, base, WaitIgnoringStop);
}

struct Image {
  const char* name;
  PPCFunc *original, *port, *stop_ignored;
  uint32_t first_meeting, stage_meeting;  // where the game's two calls of the barrier return to
};
const Image kBase013{"base013",
                     __imp__base013_sub_839CB4B8,
                     Port_base013_sub_839CB4B8,
                     StopIgnored<ssf2t::Base013AudioPass>,
                     ssf2t::Base013AudioPass::kFirstMeetingReturn,
                     0x839CC028};
const Image kTitleUpdate023{"tu023",
                            __imp__tu023_sub_839CBC70,
                            Port_tu023_sub_839CBC70,
                            StopIgnored<ssf2t::TitleUpdate023AudioPass>,
                            ssf2t::TitleUpdate023AudioPass::kFirstMeetingReturn,
                            0x839CC798};
const Image* g_image = nullptr;

// An engine and the processor blocks of its threads, at small guest addresses.
struct Engine {
  static constexpr uint32_t kEngine = 0x1000, kMeeting = kEngine + 356, kBlocks = 0x2000, kBlockBytes = 0x200;
  static constexpr uint32_t kStages = 3;  // the meetings of a pass after its first, in two words that alternate

  explicit Engine(uint32_t processors) : memory(std::make_unique<Memory>()), base(memory->bytes) {
    std::memset(base, 0, sizeof(Memory));
    for (uint32_t i = 0; i < ssf2t::kConsoleProcessors; ++i) {
      base[kBlocks + i * kBlockBytes + ssf2t::kCurrentProcessor] = uint8_t(i);
      if ((processors >> i & 1) == 0) continue;
      ssf2t::StoreBE32(base, kEngine + ssf2t::kAudioThreads + i * 4, 0xF8000000 + i * 4);
      ++threads;
    }
    ssf2t::StoreBE32(base, kEngine + ssf2t::kAudioThreadCount, threads);
  }

  void Meet(PPCFunc* barrier, uint32_t processor, uint32_t stage = 0) {
    PPCContext ctx{};
    ctx.lr = stage == 0 ? g_image->first_meeting : g_image->stage_meeting;
    ctx.r3.u64 = kEngine, ctx.r4.u64 = kMeeting + (stage & 1) * 8, ctx.r13.u64 = kBlocks + processor * kBlockBytes;
    barrier(ctx, base);
  }
  // Whether a processor's mark stands in the first word. The game's barrier keeps a byte each, the port a bit.
  bool Arrived(PPCFunc* barrier, uint32_t processor) const {
    return barrier == g_image->original ? marks()[processor] != 0 : (MarksNow() >> processor & 1) != 0;
  }
  uint32_t Meetings(uint32_t stage) const {
    return ssf2t::AudioPassNumber(ssf2t::LoadAudioPass(word() + (stage & 1) * 2));
  }
  uint8_t* marks() const { return base + kMeeting; }
  uint32_t* word() const { return reinterpret_cast<uint32_t*>(base + kMeeting); }
  uint32_t MarksNow() const { return ssf2t::LoadAudioPass(word()) & ssf2t::kAudioPassMarks; }

  struct alignas(64) Memory {
    uint8_t bytes[0x4000];
  };
  std::unique_ptr<Memory> memory;
  uint8_t* base;
  uint32_t threads = 0;
};

void Barrier(PPCContext& ctx, uint8_t* base) {
  if (g_defect == Defect::kLeavesEarly) return;
  if (g_defect == Defect::kOriginal) return g_image->original(ctx, base);
  if (g_defect == Defect::kStopIgnored) return g_image->stop_ignored(ctx, base);
  g_image->port(ctx, base);
  if (g_defect == Defect::kNotCounted) ssf2t::g_audio_progress.passes = 0;
  if (g_defect == Defect::kCountedPerMeeting && uint32_t(ctx.lr) == g_image->stage_meeting) {
    ssf2t::g_audio_progress.Pass(ssf2t::AudioClockMs());
  }
}

// A thread the test can stop anywhere, as a scheduler does.
class PausableThread {
 public:
  explicit PausableThread(std::function<void()> run) : thread_([this, run = std::move(run)] {
#if !defined(_WIN32)
    id_ = pthread_self();
#endif
    started_ = true;
    run();
    ended_ = true;
  }) {
    WaitFor(started_);
  }
  ~PausableThread() { thread_.join(); }

  bool ended() const { return ended_; }
  static void WaitFor(const std::atomic<bool>& flag) {
    while (!flag) std::this_thread::yield();
  }

#if defined(_WIN32)
  void Pause() {
    SuspendThread(thread_.native_handle());
    CONTEXT context{};
    context.ContextFlags = CONTEXT_CONTROL;
    GetThreadContext(thread_.native_handle(), &context);  // returns once the thread really stands still
  }
  void Resume() { ResumeThread(thread_.native_handle()); }
#else
  void Pause() {
    static const bool installed = [] {
      struct sigaction action{};
      action.sa_handler = [](int) {
        s_paused = true;
        const timespec nap{0, 1000000};
        while (!s_resume) nanosleep(&nap, nullptr);
        s_paused = false;
      };
      sigemptyset(&action.sa_mask);
      return sigaction(SIGUSR1, &action, nullptr) == 0;
    }();
    Expect(installed, kSetup, "the signal that pauses a thread");
    s_resume = false;
    pthread_kill(id_, SIGUSR1);
    WaitFor(s_paused);
  }
  void Resume() {
    s_resume = true;
    while (s_paused) std::this_thread::yield();
  }
#endif

 private:
#if !defined(_WIN32)
  static inline std::atomic<bool> s_paused{false}, s_resume{false};
  std::atomic<pthread_t> id_{};
#endif
  std::atomic<bool> started_{false}, ended_{false};
  std::thread thread_;
};

bool Within(std::chrono::milliseconds limit, const std::function<bool()>& done) {
  const auto end = std::chrono::steady_clock::now() + limit;
  while (!done()) {
    if (std::chrono::steady_clock::now() > end) return done();
    std::this_thread::sleep_for(1ms);
  }
  return true;
}

struct Meeting {
  bool stuck = false;    // a finished pass still holds one thread, whose mark is gone, and the other waits for that mark
  bool finished = false;
};

// Both threads make two passes. The one on `paused` stands still from its arrival in the first until the other one has
// arrived in the second.
Meeting PauseOneThread(PPCFunc* barrier, uint32_t paused, uint32_t other) {
  Engine engine(1u << paused | 1u << other);
  std::atomic<int> left_by_paused{0}, left_by_other{0};
  std::atomic<bool> give_up{false};
  const auto pass_twice = [&](uint32_t processor, std::atomic<int>& left) {
    for (int pass = 0; pass < 2 && !give_up; ++pass) engine.Meet(barrier, processor), ++left;
  };
  Meeting meeting;
  {
    PausableThread first([&] { pass_twice(paused, left_by_paused); });
    const auto arrived = [&](uint32_t processor) { return engine.Arrived(barrier, processor); };
    Within(20s, [&] { return arrived(paused) || left_by_paused > 0; });
    first.Pause();
    PausableThread second([&] { pass_twice(other, left_by_other); });
    Within(20s, [&] { return left_by_other >= 1 && (arrived(other) || left_by_other == 2); });
    Expect(left_by_other >= 1, kSetup, "the other thread leaves the first pass");
    first.Resume();
    const auto stands = [&] { return left_by_paused == 0 && left_by_other == 1 && !arrived(paused) && arrived(other); };
    int stood = 0;
    Within(20s, [&] {
      stood = stands() ? stood + 1 : 0;
      return (first.ended() && second.ended()) || (barrier == g_image->original && stood >= 200);
    });
    meeting = {stood >= 200, first.ended() && second.ended()};
    give_up = true;
    while (!first.ended() || !second.ended()) {
      std::memset(engine.marks(), 0, 8);
      std::this_thread::sleep_for(1ms);
    }
  }
  return meeting;
}

void PausedThread() {
  std::printf("a thread that is paused between two passes\n");
  constexpr std::pair<uint32_t, uint32_t> kRoles[] = {{4, 5}, {5, 4}, {0, 3}};
  for (const auto& [paused, other] : kRoles) {
    const std::string where = std::string(g_image->name) + ", processor " + std::to_string(paused) + " paused";
    if (!g_case) {
      const Meeting original = PauseOneThread(g_image->original, paused, other);
      Expect(original.stuck && !original.finished, kOriginalSticks, where);
    }
    if (g_defect == Defect::kOriginal) {
      Expect(PauseOneThread(g_image->original, paused, other).finished, kGoesOn, where);
      continue;
    }
    Expect(PauseOneThread(Barrier, paused, other).finished, kGoesOn, where);
  }
}

void KeepToProcessors(uint32_t count) {
#if defined(_WIN32)
  DWORD_PTR process = 0, system = 0, mine = 0;
  GetProcessAffinityMask(GetCurrentProcess(), &process, &system);
  for (; count > 0 && process != 0; --count) mine |= process & (~process + 1), process &= process - 1;
  if (mine != 0) SetThreadAffinityMask(GetCurrentThread(), mine);
#else
  cpu_set_t process, mine;
  CPU_ZERO(&mine);
  sched_getaffinity(0, sizeof(process), &process);
  for (int i = 0; i < CPU_SETSIZE && count > 0; ++i) {
    if (CPU_ISSET(i, &process)) CPU_SET(i, &mine), --count;
  }
  sched_setaffinity(0, sizeof(mine), &mine);
#endif
}

// Thousands of passes with random work before each, on few processors and on all of them.
void ManyPasses() {
  std::printf("thousands of passes\n");
  constexpr int kPasses = 4000;
  constexpr uint32_t kAll = ssf2t::kAudioPassMarks;
  for (const auto& [mask, processors] : {std::pair{0x30u, 1u}, {0x30u, 2u}, {0x30u, 64u}, {0x15u, 2u}, {kAll, 2u}, {kAll, 64u}}) {
    Engine engine(mask);
    std::array<std::atomic<int>, ssf2t::kConsoleProcessors> arrived{};
    std::atomic<int> early{0};
    const uint64_t before = ssf2t::g_audio_progress.passes;
    std::vector<std::thread> threads;
    for (uint32_t i = 0; i < ssf2t::kConsoleProcessors; ++i) {
      if ((mask >> i & 1) == 0) continue;
      threads.emplace_back([&, i] {
        KeepToProcessors(processors);
        std::minstd_rand random(1 + i);
        for (int meeting = 0; meeting < kPasses * int(1 + Engine::kStages); ++meeting) {
          for (uint32_t work = random() % 64; work > 0; --work) std::atomic_signal_fence(std::memory_order_seq_cst);
          if (random() % 16 == 0) std::this_thread::yield();
          arrived[i] = meeting + 1;
          engine.Meet(Barrier, i, uint32_t(meeting) % (1 + Engine::kStages));
          for (uint32_t j = 0; j < ssf2t::kConsoleProcessors; ++j) early += (mask >> j & 1) != 0 && arrived[j] <= meeting;
        }
      });
    }
    for (std::thread& thread : threads) thread.join();
    const std::string where = std::string(g_image->name) + ", threads " + std::to_string(mask) + " on " +
                              std::to_string(processors) + " processors";
    constexpr uint32_t kInEachWord = kPasses * (1 + Engine::kStages) / 2;
    Expect(early == 0 && engine.Meetings(0) == kInEachWord && engine.Meetings(1) == kInEachWord, kTogether, where);
    Expect(ssf2t::g_audio_progress.passes - before == uint64_t(kPasses) && ssf2t::g_audio_progress.waiting == 0, kCounted, where);
  }
}

double ProcessorSeconds() {
#if defined(_WIN32)
  FILETIME created, exited, kernel, user;
  GetThreadTimes(GetCurrentThread(), &created, &exited, &kernel, &user);
  const auto ticks = [](const FILETIME& time) { return double(uint64_t(time.dwHighDateTime) << 32 | time.dwLowDateTime); };
  return (ticks(kernel) + ticks(user)) / 1e7;
#else
  timespec used{};
  clock_gettime(CLOCK_THREAD_CPUTIME_ID, &used);
  return double(used.tv_sec) + double(used.tv_nsec) / 1e9;
#endif
}

void LatePartner() {
  std::printf("a thread that waits for a late one\n");
  Engine engine(0x30);
  double used = 0;
  std::thread waiting([&] {
    const double before = ProcessorSeconds();
    engine.Meet(Barrier, 4);
    used = ProcessorSeconds() - before;
  });
  std::this_thread::sleep_for(1s);
  engine.Meet(Barrier, 5);
  waiting.join();
  std::printf("  %.0f ms of processor time in a second\n", used * 1000);
  Expect(used < 0.25, kIdle, g_image->name);
}

void StopRequest(rex::kernel::TitleRuntime& runtime) {
  std::printf("a stop request while a thread waits\n");
  for (int run = 0; run < 20; ++run) {
    Engine engine(0x30);
    std::atomic<bool> inside{false}, left{false};
    auto thread = std::make_unique<rex::kernel::KernelThread>(runtime, 64 * 1024, 0, [&]() -> int {
      struct Left {
        std::atomic<bool>& flag;
        ~Left() { flag = true; }
      } at_the_end{left};
      inside = true;
      engine.Meet(Barrier, 4);
      return 0;
    });
    const auto handle = runtime.GetThreadRegistry().Launch(std::move(thread));
    if (!handle) return Expect(false, kSetup, "a thread of the kernel");
    PausableThread::WaitFor(inside);
    PPCFunc* const barrier = g_defect == Defect::kOriginal ? g_image->original : Barrier;
    Expect(Within(20s, [&] { return engine.Arrived(barrier, 4) || left; }), kSetup, "the thread waits");
    runtime.GetThreadRegistry().FindByHandle(*handle)->RequestStop();
    const bool stopped = Within(g_defect == Defect::kNone ? 20s : 1s, [&] { return left.load(); });
    Expect(stopped, kStops, g_image->name);
    if (!stopped && g_defect != Defect::kOriginal) engine.Meet(Barrier, 5);
    while (!left) {
      if (g_defect == Defect::kOriginal) std::memset(engine.marks(), 0, 8);
      std::this_thread::sleep_for(1ms);
    }
    runtime.GetThreadRegistry().GetObjectWaiter().WaitGuestObject(*handle, 0, 0, 0, nullptr);
    rex::kernel::CloseOwned(runtime.GetObjectTable(), *handle);
    if (!stopped) return;
  }
}

void WithoutThreads() {
  Engine engine(0);
  engine.Meet(g_image->original, 4);
  engine.Meet(Barrier, 4);
  Expect(*engine.word() == 0, kAlone, g_image->name);
}

void RunChecks(rex::kernel::TitleRuntime& runtime) {
  if (Needs(g_case, {kGoesOn})) PausedThread();
  if (Needs(g_case, {kTogether, kCounted})) ManyPasses();
  if (Needs(g_case, {kIdle})) LatePartner();
  if (Needs(g_case, {kStops})) StopRequest(runtime);
  WithoutThreads();
}

}  // namespace

int main(int argc, char** argv) {
  NoCrashDialogs();
  const std::string image = argc > 1 ? argv[1] : "", option = argc > 2 ? argv[2] : "";
  if (image == "base013") g_image = &kBase013;
  if (image == "tu023") g_image = &kTitleUpdate023;
  for (const DefectCase<Defect>& known : kDefects) {
    if (option == std::string("--defect=") + known.name) g_case = &known;
  }
  if (!g_image || argc > 3 || (!option.empty() && !g_case)) {
    std::printf("usage: %s base013|tu023 [--defect=<name>]\n", argv[0]);
    return 2;
  }
  FailIfStuck(100s);

  HeadlessApp app("ssf2t_audio_pass_tests");
  if (!app.Start() || !UseNoGameFiles()) return SetupFailed("the runtime's modules");
  const PPCFuncMapping mappings[] = {{0x82000100, Barrier}, {0, nullptr}};
  rex::ppc::PPCImage code_image{};
  code_image.code_base = code_image.image_base = 0x82000000;
  code_image.code_size = 0x1000;
  code_image.image_size = 0x10000;
  code_image.func_mappings = mappings;
  rex::kernel::RecompiledModule code("ssf2t_test_code", code_image);
  auto runtime = MakeTitleRuntime(code);
  if (!runtime || !runtime->Load()) return SetupFailed("the runtime");

  RunChecks(*runtime);
  int baseline = 0;
  if (g_case) {
    baseline = g_failures;
    if (baseline != 0) return SetupFailed("the checks fail without the defect, so it proves nothing");
    g_defective = true, g_defect = g_case->defect;
    RunChecks(*runtime);
  }
  runtime.reset();
  Expect(app.Shutdown() == 0, kSetup, "the app shuts down cleanly");

  std::printf("%s %s: %d checks, %d failures\n", image.c_str(), option.empty() ? "as shipped" : option.c_str(), g_checks, g_failures);
  return Verdict(g_case, baseline);
}
