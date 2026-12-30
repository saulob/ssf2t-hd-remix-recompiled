// The sound cut that the end of a match holds back (src/match_end_fade_hook.cpp), with threads that meet at chosen points.
// CMake adds BetweenLockAndUse to that file, where another thread can get in; the rest of it is the port's own code.
// No game files, no sound. Run: ssf2t_fade_cut_tests [--defect=<name in kDefects>]

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstdio>
#include <functional>
#include <latch>
#include <mutex>
#include <set>
#include <string>
#include <thread>
#include <vector>

#include <rex/ppc/hook.h>
#include <rex/settings_registry.h>

namespace ssf2t::test {
inline std::function<void()> g_between;
inline void BetweenLockAndUse() {
  if (g_between) g_between();
}
}  // namespace ssf2t::test

// The hooks themselves need the recompiled game; everything they call is a template of this file's own memory layout.
// These two are hooked there and called from another hook, so their names still have to exist.
REX_EXTERN(base013_sub_823D4798);
REX_EXTERN(tu023_sub_823D4E68);

#undef REX_HOOK_RAW
#define REX_HOOK_RAW(name) \
  template <int>           \
  void Port_##name([[maybe_unused]] PPCContext& ctx, [[maybe_unused]] uint8_t* base)
#include "match_end_fade_hook.cpp"

#include "defect_verdict.h"
#include "native_checks.h"

namespace {

using namespace ssf2t;
using namespace ssf2t::test;
namespace work = ssf2t::fight_work;

constexpr char kOwnArgument[] = "a cut that was held back happens with its own argument";
constexpr char kOnce[] = "a cut that was held back happens once";
constexpr char kNoLock[] = "the game's sound code never runs inside the port's lock";
constexpr char kNothingLeft[] = "nothing of a match is left for the next one";
constexpr char kNoFade[] = "without a fade the game's own cut happens";
constexpr char kFades[] = "the music of every match fades and stops once";

struct Case {
  const char* name;
  std::set<std::string> caught;  // exactly the checks that fail with it
};
const Case kDefects[] = {
    {"cut_read_after_unlock", {kOwnArgument}},
    {"lock_over_the_game", {kNoLock}},
    {"cut_outlives_its_music", {kNothingLeft}},
    {"cut_lost_without_music", {kNoFade}},
};

struct FakeGame {
  struct Fight {
    static constexpr uint32_t kFightWork = 0x20000, kFighterBlockPointer = 0x20004, kGameMode = 0x20010;
  };
  static constexpr uint32_t kCurrentMusic = 0x20020, kMusicSlots = 0x21000;
};
constexpr uint32_t kWork = 0x22000, kBlock = 0x24000, kMusic = 7, kVoice = 0x1234;
constexpr uint32_t kSlot = FakeGame::kMusicSlots + kMusic * kMusicSlotBytes;

std::vector<uint8_t> g_memory(0x30000);
uint8_t* const g_base = g_memory.data();
double g_now = 0;
std::mutex g_seen_mutex;
std::vector<uint64_t> g_cuts;  // what the game's cut was called with
int g_volumes = 0, g_stops = 0;
bool g_locked = false;  // the port's lock was held while the game's code ran
bool g_crowd = false;   // another thread may hold it for its own work

void LookAtLock() {
  if (g_crowd) return;
  std::thread([] {
    if (match_end_fade::g_state.mutex.try_lock()) match_end_fade::g_state.mutex.unlock();
    else g_locked = true;
  }).join();
}

void Cut(PPCContext& ctx, uint8_t*) {
  LookAtLock();
  const std::scoped_lock lock(g_seen_mutex);
  g_cuts.push_back(ctx.r3.u64);
}
void MusicVolume(PPCContext& ctx, uint8_t* base) {
  ctx.f1.f64 = 1.0;
  match_end_fade::ScaleVolume<FakeGame>(ctx, base);
}
void SetSlotVolume(PPCContext&, uint8_t*) { LookAtLock(), ++g_volumes; }
void StopSlot(PPCContext&, uint8_t*) { LookAtLock(), ++g_stops; }
void Queue(PPCContext&, uint8_t*) {}

void Consume() {
  PPCContext ctx{};
  match_end_fade::ConsumeSounds<FakeGame>(ctx, g_base, Queue, {Cut, MusicVolume, SetSlotVolume, StopSlot});
}
// The game cuts the sound; true when the port keeps that for later.
bool GameCuts(uint64_t argument) { return match_end_fade::HoldCut<FakeGame>(g_base, argument); }

void SetOption(bool on) { (void)Settings().match_end_music_fade.Set(rex::SettingLayer::kRuntime, on); }

// A result on screen for `frames`, of a round or of the whole match.
void ShowResult(bool match_over, int frames = 0) {
  StoreBE16(g_base, kWork + work::kScreen, work::kFightScreen);
  StoreBE16(g_base, kWork + work::kPhase, work::kRoundResultPhase);
  StoreBE16(g_base, kWork + work::kStep, work::kWinnerShownStep);
  StoreBE16(g_base, kWork + work::kTimer, uint16_t(work::kWinnerShownFrames - frames));
  g_base[kBlock + netplay::kFighterOffsets[0] + netplay::kRoundWinsOffset] = match_over ? 2 : 1;
}
void Fight() { StoreBE16(g_base, kWork + work::kPhase, 10); }

void PlayMusic(bool playing = true) {
  StoreBE32(g_base, FakeGame::kCurrentMusic, kMusic);
  StoreBE32(g_base, kSlot + kMusicSlotVoice, kVoice);
  g_base[kSlot + kMusicSlotPlaying] = playing;
  g_base[kSlot + kMusicSlotPaused] = 0;
}

void NewGame() {
  std::ranges::fill(g_memory, uint8_t{0});
  StoreBE32(g_base, FakeGame::Fight::kFightWork, kWork);
  StoreBE32(g_base, FakeGame::Fight::kFighterBlockPointer, kBlock);
  StoreBE16(g_base, kWork + netplay::kWinsToBeatOffset, 1);
  g_base[FakeGame::Fight::kGameMode] = 1;
  SetOption(true);
  PlayMusic();
  Fight();
  g_between = nullptr;
  match_end_fade::Release<FakeGame>(g_base);
  g_cuts.clear();
  g_volumes = g_stops = 0;
}

std::string Cuts() {
  std::string text = std::to_string(g_cuts.size()) + " cuts:";
  char one[24];
  for (const uint64_t cut : g_cuts) std::snprintf(one, sizeof one, " %llX", static_cast<unsigned long long>(cut)), text += one;
  return text;
}

// A rollback takes the end of a match back, the held cut is on its way, and before it happens the match ends again.
void CheckMeeting() {
  NewGame();
  ShowResult(true);
  Expect(GameCuts(0x1111), kOnce, "the end of a match holds its cut");
  ShowResult(false);
  const auto end_again = [] {
    ShowResult(true);
    Expect(GameCuts(0x2222), kOnce, "the match ends again");
  };
  bool ended_again = false;
  g_between = [&] {
    std::thread([&] {
      if (!match_end_fade::g_state.mutex.try_lock()) return void(g_locked = true);
      match_end_fade::g_state.mutex.unlock();
      end_again();
      ended_again = true;
    }).join();
  };
  Consume();
  g_between = nullptr;
  if (!ended_again) end_again();
  Expect(g_cuts.size() == 1, kOnce, "the first cut: " + Cuts());
  Expect(!g_cuts.empty() && g_cuts[0] == 0x1111, kOwnArgument, "another cut comes before the first one happened: " + Cuts());
  ShowResult(false);
  Consume(), Consume();
  Expect(g_cuts.size() == 2 && g_cuts[1] == 0x2222, kOwnArgument, "the second cut: " + Cuts());
}

// Two threads hold cuts at once, then two let them go at once: one cut, and whole.
void CheckCrowd() {
  constexpr int kTimes = 400;
  int wrong = 0, torn = 0;
  g_crowd = true;
  for (int time = 0; time < kTimes; ++time) {
    NewGame();
    const auto both = [](const std::function<void(uint64_t)>& what) {
      std::latch start(2);
      std::array<std::thread, 2> threads;
      for (uint64_t i = 0; i < 2; ++i) threads[i] = std::thread([&, i] { start.arrive_and_wait(), what(i); });
      for (std::thread& thread : threads) thread.join();
    };
    ShowResult(true);
    both([time](uint64_t i) { GameCuts((uint64_t(time) * 2 + i) * 0x100000001u); });
    ShowResult(false);
    both([](uint64_t) { Consume(); });
    wrong += g_cuts.size() != 1;
    torn += !g_cuts.empty() && (g_cuts[0] >> 32 != uint32_t(g_cuts[0]) || uint32_t(g_cuts[0]) / 2 != uint32_t(time));
  }
  g_crowd = false;
  Expect(wrong == 0, kOnce, std::to_string(wrong) + " of " + std::to_string(kTimes) + " meetings of threads");
  Expect(torn == 0, kOwnArgument, std::to_string(torn) + " of " + std::to_string(kTimes) + " meetings of threads");
}

void CheckWithoutFade() {
  const int final_frame = FinalResultFrames();
  NewGame();
  SetOption(false);
  ShowResult(true);
  Expect(!GameCuts(0x31), kNoFade, "the option is off");
  Consume();
  Expect(g_cuts.empty() && g_volumes == 0, kNoFade, "the option is off, and the port cuts nothing itself: " + Cuts());

  struct End {
    const char* name;
    void (*change)();
  };
  const End kEnds[] = {{"the option goes off", [] { SetOption(false); }},
                       {"the music is not playing", [] { PlayMusic(false); }},
                       {"the voice is gone", [] { StoreBE32(g_base, kSlot + kMusicSlotVoice, 0); }},
                       {"there is no music", [] { StoreBE32(g_base, FakeGame::kCurrentMusic, 0xFFFFFFFF); }}};
  for (const End& end : kEnds) {
    NewGame();
    ShowResult(true);
    Expect(GameCuts(0x32), kNoFade, std::string(end.name) + " after the cut was held");
    end.change();
    ShowResult(true, final_frame);
    Consume(), Consume();
    Expect(g_cuts == std::vector<uint64_t>{0x32} && g_volumes == 0, kNoFade, std::string(end.name) + ": " + Cuts());
  }
}

// Plays the end of a match until its music stopped.
void EndMatch(const std::string& where) {
  g_volumes = g_stops = 0;
  ShowResult(true);
  Expect(GameCuts(0x41), kFades, where + ": the cut waits");
  ShowResult(true, FinalResultFrames());
  for (int frame = 0; frame < 200; ++frame, g_now += 1.0 / 60) Consume();
  Expect(g_volumes > 60 && g_stops == 1 && g_cuts.empty(), kFades,
         where + ": " + std::to_string(g_volumes) + " volumes, " + std::to_string(g_stops) + " stops, " + Cuts());
}

void CheckMatches() {
  NewGame();
  EndMatch("the first match");
  for (const char* where : {"a rematch", "another rematch"}) {
    Fight();
    Consume();
    match_end_fade::Release<FakeGame>(g_base);  // the music of the next stage starts
    PlayMusic();
    EndMatch(where);
  }

  NewGame();  // a rollback takes the end back and the fight goes on without a result
  ShowResult(true);
  GameCuts(0x51);
  Fight();
  Consume();
  ShowResult(false);
  Consume();
  Expect(g_cuts.empty(), kNothingLeft, "a fight that goes on: " + Cuts());

  NewGame();  // the match is left while its cut waits, and the next music starts
  ShowResult(true);
  GameCuts(0x52);
  match_end_fade::Release<FakeGame>(g_base);
  ShowResult(false);
  Consume();
  Expect(g_cuts.empty(), kNothingLeft, "the first round of the next match: " + Cuts());
}

void RunChecks() {
  g_locked = false;
  CheckMeeting();
  CheckCrowd();
  CheckWithoutFade();
  CheckMatches();
  Expect(!g_locked, kNoLock, "in all of the above");
}

}  // namespace

int main(int argc, char** argv) {
  NoCrashDialogs();
  FailIfStuck(std::chrono::seconds(100));
  match_end_fade::g_seconds = [] { return g_now; };
  const std::string option = argc > 1 ? argv[1] : "";
  const Case* known = nullptr;
  for (const Case& each : kDefects) {
    if (option == std::string("--defect=") + each.name) known = &each;
  }
  if (argc > 2 || (argc == 2 && !known)) {
    std::printf("usage: %s [--defect=<name>], where <name> is one of:\n", argv[0]);
    for (const Case& each : kDefects) std::printf("  %s\n", each.name);
    return 2;
  }
  SetOption(false);
  if (Settings().match_end_music_fade.Get()) return SetupFailed("the option of the fade does not change");
  RunChecks();
  std::printf("%d checks, %d failures\n", g_checks, g_failures);
  if (!known) return g_checks > 0 && g_failures == 0 ? 0 : 1;
  const WalkEvidence healthy{{ChildResult::State::kExited, 0}, true, g_checks, g_failures, g_failed, g_defect_reached};
  std::printf("with the defect\n");
  g_defective = true;
  g_defect = known->name;
  RunChecks();
  const WalkEvidence defective{{ChildResult::State::kExited, 0}, true, g_checks - healthy.checks, g_failures - healthy.failures,
                               g_failed, g_defect_reached};
  return DefectExitCode(RejectDefect(healthy, defective, known->caught));
}
