// Issue #18 on a recompiled image, fight and sound together: the game's own fight decides a match, asks for its sounds and
// plays them through its own XAudio into memory, with the port's hooks. Exits 77 without the game files.
// Run: ssf2t_match_end_fade_live_tests base013|tu023 [--defect=<name in kDefects>]

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#include <rex/platform/file.h>
#include <rex/ppc/hook.h>
#include <rex/settings_registry.h>

#include "crash_scene.h"
#define SSF2T_ARENA_HEARS_MUSIC
#define SSF2T_ARENA_GAME_HEAP
#include "fight_arena.h"
#include "capture_audio.h"
#include "match_end_fade.h"
#include "match_end_fade_sound.h"
#include "port_settings.h"

REX_EXTERN(base013_sub_823D4798);
REX_EXTERN(tu023_sub_823D4E68);

// The port's hooks, as functions a defect can change.
#pragma push_macro("REX_HOOK_RAW")
#undef REX_HOOK_RAW
#define REX_HOOK_RAW(name) static void Port_##name(PPCContext& __restrict ctx, uint8_t* base)
#include "../src/match_end_fade_hook.cpp"
#pragma pop_macro("REX_HOOK_RAW")
#include "match_end_fade_state.h"

namespace fs = std::filesystem;
namespace work = ssf2t::fight_work;
using namespace ssf2t::test;
using namespace ssf2t::test::sound;

namespace {

enum class Defect { kNone, kAbruptCut, kUnheldCut, kVoiceLeftPlaying };
Defect g_defect = Defect::kNone;
bool Has(Defect defect) { return g_defect == defect; }

double g_now = 0.0;
double TestSeconds() { return g_now; }
int g_cuts = 0;           // the game's own commands for an abrupt cut of the music
bool g_serving = false;   // the sound files come from memory
rex::apu::IAudioSystem* g_audio = nullptr;

}  // namespace

#define FADE_HOOK(name) \
  REX_HOOK_RAW(name) { (Has(Defect::kAbruptCut) ? __imp__##name : Port_##name)(ctx, base); }
#define CUT_HOOK(name)                                                                               \
  REX_HOOK_RAW(name) {                                                                               \
    ++g_cuts;                                                                                        \
    (Has(Defect::kAbruptCut) || Has(Defect::kUnheldCut) ? __imp__##name : Port_##name)(ctx, base);   \
  }
#define STOP_HOOK(name)                                                                      \
  REX_EXTERN(__imp__##name);                                                                 \
  REX_HOOK_RAW(name) {                                                                       \
    if (Has(Defect::kVoiceLeftPlaying) && fade::g_state.stage == fade::Stage::kSilent) return; \
    __imp__##name(ctx, base);                                                                \
  }
#define SOUND_FILE(open, read, close)                                                                  \
  REX_EXTERN(__imp__##open);                                                                           \
  REX_EXTERN(__imp__##read);                                                                           \
  REX_EXTERN(__imp__##close);                                                                          \
  REX_HOOK_RAW(open) { if (g_serving) ServeOpen(ctx, base); else __imp__##open(ctx, base); }           \
  REX_HOOK_RAW(read) { if (g_serving) ServeRead(ctx, base); else __imp__##read(ctx, base); }           \
  REX_HOOK_RAW(close) { if (g_serving) ServeClose(ctx); else __imp__##close(ctx, base); }

namespace {
void RunInsteadOfTheGame(PPCContext& ctx, uint8_t* base);
}

LEFT_OUT(base013_sub_823E9760)  // achievements
FADE_HOOK(base013_sub_823D4798)
FADE_HOOK(base013_sub_82376908)
FADE_HOOK(base013_sub_823D5B80)
FADE_HOOK(base013_sub_82376B18)
FADE_HOOK(base013_sub_823773B8)
CUT_HOOK(base013_sub_82376D30)
STOP_HOOK(base013_sub_823D4E00)
SOUND_FILE(base013_sub_823F2A18, base013_sub_823F25C8, base013_sub_823F26E8)
REX_HOOK_RAW(base013_sub_823E9478) { RunInsteadOfTheGame(ctx, base); }

LEFT_OUT(tu023_sub_823E9E98)
FADE_HOOK(tu023_sub_823D4E68)
FADE_HOOK(tu023_sub_823769D8)
FADE_HOOK(tu023_sub_823D6240)
FADE_HOOK(tu023_sub_82376BE8)
FADE_HOOK(tu023_sub_82377488)
CUT_HOOK(tu023_sub_82376E00)
STOP_HOOK(tu023_sub_823D54C8)
SOUND_FILE(tu023_sub_823F3188, tu023_sub_823F2D38, tu023_sub_823F2E58)
REX_HOOK_RAW(tu023_sub_823E9BB0) { RunInsteadOfTheGame(ctx, base); }

REX_EXTERN(base013_sub_823D4858);
REX_EXTERN(base013_sub_823D5D18);
REX_EXTERN(base013_sub_823D4AF0);
REX_EXTERN(base013_sub_823B5290);
REX_EXTERN(base013_sub_82376E28);
REX_EXTERN(base013_sub_823773B8);
REX_EXTERN(base013_sub_823C6FC0);
REX_EXTERN(tu023_sub_823D4F28);
REX_EXTERN(tu023_sub_823D63D8);
REX_EXTERN(tu023_sub_823D51C0);
REX_EXTERN(tu023_sub_823B52C0);
REX_EXTERN(tu023_sub_82376EF8);
REX_EXTERN(tu023_sub_82377488);
REX_EXTERN(tu023_sub_823C75B8);

namespace {

struct Sounds {
  const FightBuild& fight;
  PPCFunc *xaudio_init, *load_all, *load_group, *load_stage, *queue_init, *run_queue, *restart_match;
  uint32_t stage_tables, stage_music, low_health_music, music_slots, current_music;
};
const Sounds kBase013{kFightBase013,        base013_sub_823D4858, base013_sub_823D5D18, base013_sub_823D4AF0,
                      base013_sub_823B5290, base013_sub_82376E28, base013_sub_823773B8, base013_sub_823C6FC0,
                      0x83BE5B34,           0x83A3877C,           0x83A38780,
                      ssf2t::Base013MatchEndFade::kMusicSlots,     ssf2t::Base013MatchEndFade::kCurrentMusic};
const Sounds kTitleUpdate023{kFightTitleUpdate023, tu023_sub_823D4F28, tu023_sub_823D63D8, tu023_sub_823D51C0,
                             tu023_sub_823B52C0,   tu023_sub_82376EF8, tu023_sub_82377488, tu023_sub_823C75B8,
                             0x83BE5BB4,           0x83A387F4,         0x83A387F8,
                             ssf2t::TitleUpdate023MatchEndFade::kMusicSlots,
                             ssf2t::TitleUpdate023MatchEndFade::kCurrentMusic};
const Sounds* g_build = nullptr;
uint8_t* g_base = nullptr;

constexpr uint32_t kFastMusic = 1367, kRoundOver = 1411, kDrawKind = 1414, kTimeOver = 1415, kClock = 1408, kClockTicks = 1409;
constexpr uint32_t kSettled = 0x1A0;  // of a fighter: he has finished falling, or his pose
constexpr uint16_t kMatchOverPhase = 18, kMatchOverScreen = 8;
constexpr uint32_t kBootSounds = 352;  // the menu groups the game loads at startup
constexpr uint32_t kStage = 0;  // the one whose music the fight asks for
constexpr int kStageHz = 2250;

constexpr char kSetup[] = "the scenario is set up";
constexpr char kSound[] = "every sample is finite, nothing clips and the output never waits for the game";
constexpr char kCommand[] = "the game asks to cut its low health music, and only that one, when a match ends";
constexpr char kCurve[] = "the music that is heard follows the curve of the fade from the final result";
constexpr char kSilent[] = "nothing of the music is heard after the fade";
constexpr char kStopped[] = "the voice of the faded music is stopped";
constexpr char kOff[] = "with the option Off the music is heard as in the original";

const DefectCase<Defect> kDefects[] = {
    {Defect::kAbruptCut, "abrupt-cut", {kCurve, kSilent, kStopped}, {}},
    {Defect::kUnheldCut, "unheld-cut", {kCurve}, {}},
    {Defect::kVoiceLeftPlaying, "voice-left-playing", {kStopped}, {}},
};
const DefectCase<Defect>* g_case = nullptr;
int g_baseline_failures = 0;

std::string Describe() {
  const char* defect = g_case ? g_case->name : nullptr;
  return g_build == &kBase013 ? DescribeFade<ssf2t::Base013MatchEndFade>(g_base, defect, g_defective)
                              : DescribeFade<ssf2t::TitleUpdate023MatchEndFade>(g_base, defect, g_defective);
}

enum class End { kWins, kOnTime, kDoubleKo };

struct Scenario {
  const char* name;
  End end;
  bool low_health_music;
  bool option;
};
constexpr Scenario kScenarios[] = {
    {"a win on time, normal music", End::kOnTime, false, true},
    {"a win on time, low health music", End::kOnTime, true, true},
    {"a KO, low health music", End::kWins, true, true},
    {"a draw that ends the match, low health music", End::kDoubleKo, true, true},
    {"the option Off, low health music", End::kWins, true, false},
    {"the option Off, normal music", End::kOnTime, false, false},
};

bool RunsWithDefect(const Scenario& scenario) {
  switch (g_case->defect) {
    case Defect::kAbruptCut: return scenario.option && scenario.end == End::kOnTime;
    case Defect::kUnheldCut: return scenario.option && scenario.end == End::kWins && scenario.low_health_music;
    case Defect::kVoiceLeftPlaying: return scenario.option && !scenario.low_health_music;
    default: return false;
  }
}

struct Live : FightArena {
  const Sounds& sounds;
  rex::apu::IAudioSystem& audio;
  Pcm tape{};
  double played = 0;  // periods the frames so far are worth
  int stalls = 0;
  int matches = 0;
  bool settle = false;

  Live(const Sounds& build, PPCContext& guest_ctx, uint8_t* guest_base, rex::apu::IAudioSystem& output)
      : FightArena{build.fight, guest_ctx, guest_base}, sounds(build), audio(output) {}

  // The game's sound loaders, with their files served from memory.
  template <typename Work>
  void Loading(Work&& load) {
    g_fight = false, g_serving = true;
    load();
    g_fight = true, g_serving = false;
  }

  void Scene(const std::string& what) const { SetCrashScene(std::string(fight.name) + ", " + what); }

  uint32_t Slot(uint32_t music) const { return sounds.music_slots + music * ssf2t::kMusicSlotBytes; }
  uint16_t Phase() const { return Half(block + kFightPhase); }

  void Pull() {
    if (!WaitUntil([this] { return audio.GetStats().queued_frames >= 4; }, std::chrono::seconds(2))) ++stalls;
    const Pcm period = Capture().Pull(1);
    tape.samples.insert(tape.samples.end(), period.samples.begin(), period.samples.end());
  }

  // The game's own queue without its sound effects, whose banks for these fighters are not loaded.
  void RunQueue() {
    const uint32_t entries = Variable(0x83CD4058), last = Half(Variable(0x83CD4050));
    for (uint32_t at = Half(Variable(0x83CD204C)); at != last; at = (at + 1) & 0xFF) {
      const uint32_t command = entries + at * 16 + 2;
      const uint16_t value = Half(command);
      if ((value & 0xFF00) != 0x5000 && (value & 0xFF00) != 0xFF00) Half(command, 0xFF13);
    }
    Call(sounds.run_queue);
    SetCrashState(g_describe());
  }

  // A sixtieth of a second of sound.
  void Sound() {
    g_now += 1.0 / 60;
    RunQueue();
    for (played += 1.0 / 60 / kWindowSeconds; played >= 1.0; played -= 1.0) Pull();
  }

  void Frame() {
    Half(block + kPadWord[0], 0), Half(block + kPadWord[1], 0);
    if (settle && Phase() == kFighting && Byte(block + work::kRoundWinner) != 0) {
      for (int side = 0; side < 2; ++side) Byte(Fighter(side) + kSettled, 1);
    }
    Call(fight.step);
    Sound();
  }

  bool Start() {
    Scene("the game's boot");
    if (!Boot()) return false;
    Scene("the start of the sound");
    uint32_t xaudio = 1;
    Loading([&] {
      xaudio = Call(sounds.xaudio_init);
      Call(sounds.load_all);
      Call(sounds.load_group, {kBootSounds});
      Call(sounds.queue_init);
    });
    if (xaudio != 0) return false;
    LoadStageMusic();
    Scene("the start of the fight");
    SeatFighters();
    fade::g_seconds = TestSeconds;
    return true;
  }

  // A local match between two players, two rounds to win.
  void SeatFighters() {
    Word(fight.game_state, block);
    Call(fight.seed, {1, 0, 0});
    Byte(fight.style, kRemix);
    Byte(fight.mode, kLocalMatch);
    Byte(block + kSidesInPlay, 3);
    Byte(block + kDifficulty, 3);
    constexpr uint8_t kFighters[] = {kRyu, kKen};
    for (int side = 0; side < 2; ++side) {
      Byte(Fighter(side) + kSide, uint8_t(side));
      Byte(Fighter(side) + kCharacter, kFighters[side]);
      Byte(Fighter(side) + kHumanFlag, 1);
      Byte(Fighter(side) + kJoined, 1);
      Half(Fighter(side) + kOpponent, uint16_t(kFighterBlock[1 - side]));
      Byte(Fighter(side) + kHidden, 0);
    }
    LoadFighters();
    Call(fight.enter_fight);
    Half(block + kSubPhase, 4);
    Call(fight.step);
  }

  bool StartLastRound(End end) {
    const bool draw = end == End::kDoubleKo;
    settle = false;
    Half(block + kSubPhase, 4);
    for (const uint32_t flag : {kRoundOver, work::kRoundWinner, kDrawKind, kTimeOver, kFastMusic}) Byte(block + flag, 0);
    Call(fight.seed, {1, 0, 0});
    Half(block + kFightPhase, 6);
    Half(block + kFightStep, 0);
    for (int i = 0; i < 1000 && Phase() < kFighting; ++i) {
      if (Phase() == kRoundIntro && Half(block + kFightStep) == kWaitsForTheEntrance) Byte(block + kEntrance, 0);
      Frame();
    }
    Half(block + ssf2t::netplay::kWinsToBeatOffset, 1);
    Half(block + work::kLastRound, 3);
    Half(block + work::kRound, uint16_t(draw ? 3 : 2));
    for (int side = 0; side < 2; ++side) {
      Byte(Fighter(side) + ssf2t::netplay::kRoundWinsOffset, 1);
      Byte(Fighter(side) + kSettled, 0);
    }
    return Phase() == kFighting;
  }

  void LoadStageMusic() {
    g_archive.music_hz = kStageHz;
    Byte(sounds.stage_tables + kStage, 1);
    Loading([this] { Call(sounds.load_stage, {kStage}); });
  }

  bool Plays(uint32_t music) const {
    return Word(sounds.current_music) == music && Word(Slot(music) + ssf2t::kMusicSlotVoice) != 0 &&
           Byte(Slot(music) + ssf2t::kMusicSlotPlaying) != 0;
  }

  // The game itself changes to the music of low health when someone gets there.
  void Finish(const Scenario& scenario) {
    const auto health = [this](int first, int second) {
      Half(Fighter(0) + kHealth, uint16_t(first)), Half(Fighter(1) + kHealth, uint16_t(second));
    };
    if (scenario.end == End::kWins) return health(kFullHealth, -1);
    if (scenario.end == End::kDoubleKo) return health(-1, -1);
    health(kFullHealth, scenario.low_health_music ? 10 : kFullHealth - 10);
    Byte(block + kClock, 0), Byte(block + kClockTicks, 1);
  }

  bool ResultShown() const {
    return Phase() == work::kRoundResultPhase && Half(block + kFightStep) >= work::kWinnerShownStep;
  }

  void Play(const Scenario& scenario) {
    const std::string where = std::string(fight.name) + ", " + scenario.name;
    Scene(scenario.name);
    if (matches++ > 0) {
      Word(Variable(0x83C133A0), kRyu), Word(Variable(0x83C1339C), kKen);
      Byte(Variable(0x83C13398), 1), Byte(Variable(0x83C13397), 1);
      Call(sounds.restart_match);
    }
    (void)ssf2t::Settings().match_end_music_fade.Set(rex::SettingLayer::kRuntime, scenario.option);
    if (!StartLastRound(scenario.end)) return Expect(false, kSetup, where + ", a round that starts");
    const uint32_t stage_music = Word(sounds.stage_music), low_health_music = Word(sounds.low_health_music);
    Expect(Plays(stage_music), kSetup, where + ", the game plays the music of the stage");
    for (int i = 0; i < 20; ++i) Sound();
    tape.samples.clear();
    for (int i = 0; i < 20; ++i) Sound();
    const double full = Median(Levels(tape, kStageHz));
    Expect(full > 0.01, kSetup, where + ", the stage music is heard");
    if (full <= 0.01) return;

    const int cuts = g_cuts;
    Finish(scenario);
    size_t result = 0;
    uint32_t music = 0;  // of the end of the match
    bool over = false;
    for (int i = 0; i < 1500 && !over; ++i) {
      if (i >= 240) settle = true;
      const size_t before = tape.frames();
      Frame();
      if (result == 0 && ResultShown()) result = before, music = Word(sounds.current_music);
      over = Half(block + kSubPhase) == kMatchOverScreen || Phase() == kMatchOverPhase;
    }
    Expect(over && result != 0, kSetup, where + ", the game ends the match");
    if (!over || result == 0) return;
    Expect(music == (scenario.low_health_music ? low_health_music : stage_music), kSetup,
           where + ", ended with the music " + std::to_string(music));
    for (int i = 0; i < 150; ++i) Sound();
    Expect((g_cuts > cuts) == scenario.low_health_music, kCommand, where + ", " + std::to_string(g_cuts - cuts) + " cuts");
    Expect(tape.Finite() && tape.Clipped() == 0 && stalls == 0, kSound, where + ", " + std::to_string(stalls) + " stalls");

    const std::vector<double> gains = Gains(Levels(tape, kStageHz, result), full);
    const auto after = [&gains](double seconds) {
      const size_t from = std::min(gains.size(), size_t(std::max(seconds, 0.0) / kWindowSeconds));
      return std::vector<double>(gains.begin() + std::ptrdiff_t(from), gains.end());
    };
    if (!scenario.option) {
      const std::vector<double> later = after(0.25);
      const bool ok = !later.empty() && (scenario.low_health_music
                                             ? Highest(later) < 0.003
                                             : *std::ranges::min_element(later) > 0.97 && Highest(later) < 1.03);
      return Expect(ok, kOff, where);
    }
    // Nine frames of the result pass before it is final; a draw takes one more to begin its timer.
    const double from = (scenario.end == End::kDoubleKo ? 10 : 9) / 60.0;
    const Fit fit = CurveError(gains, from);
    double jump = 0;
    for (size_t i = 1; i < gains.size(); ++i) jump = std::max(jump, std::fabs(gains[i] - gains[i - 1]));
    char text[160];
    std::snprintf(text, sizeof text, "off the curve by %.3f, largest step %.3f, highest %.3f, %.0f ms late", fit.error, jump,
                  Highest(gains), fit.delay * 1000);
    std::printf("  %s: %s\n", where.c_str(), text);
    Expect(fit.error < 0.06 && jump < 0.1 && Highest(gains) < 1.03, kCurve, where + ", " + text);
    const std::vector<double> rest = after(from + fit.delay + 1.65);
    Expect(!rest.empty() && Highest(rest) < 0.003, kSilent, where);
    Expect(!Plays(music), kStopped, where);
  }
};

std::atomic<bool> g_finished{false};

void RunInsteadOfTheGame(PPCContext& ctx, uint8_t* base) {
  g_base = base;
  g_describe = Describe;
  Live live{*g_build, ctx, base, *g_audio};
  if (live.Start()) {
    for (const Scenario& scenario : kScenarios) {
      if (!g_case || RunsWithDefect(scenario)) live.Play(scenario);
    }
    if (g_case) {
      g_baseline_failures = g_failures;
      g_failed.clear();
      std::printf("with the defect %s\n", g_case->name);
      g_defect = g_case->defect;
      g_defective = true;
      for (const Scenario& scenario : kScenarios) {
        if (RunsWithDefect(scenario)) live.Play(scenario);
      }
    }
  } else {
    Expect(false, kSetup, "the game boots and its sound starts");
  }
  g_finished = true;
  for (;;) rex::kernel::KernelThread::SleepFor(std::chrono::milliseconds(5));
}

bool RunSession(rex::kernel::RecompiledModule& code, const fs::path& install) {
  auto runtime = MakeTitleRuntime(code);
  const std::u8string root = install.u8string();
  if (!runtime || !runtime->GetTitlePaths().game_root.SetText(rex::SettingLayer::kRuntime,
                                                              std::string(root.begin(), root.end()))) {
    return false;
  }
  if (const auto loaded = runtime->Load(); !loaded) {
    std::printf("%s\n", loaded.error().message.c_str());
    return false;
  }
  SetCrashScene("the game's own startup, before its main");
  if (const auto launched = runtime->Launch(); !launched) {
    std::printf("%s\n", launched.error().message.c_str());
    return false;
  }
  while (!g_finished) std::this_thread::sleep_for(std::chrono::milliseconds(5));
  // The title closes while the device goes on asking for sound.
  std::atomic<bool> closed{false};
  std::thread device([&closed] {
    for (; !closed; std::this_thread::sleep_for(std::chrono::milliseconds(1))) (void)Capture().Pull(1);
  });
  runtime->Unload(rex::kernel::TitleUnloadReason::kAppStop);
  runtime.reset();
  closed = true;
  device.join();
  return true;
}

}  // namespace

int main(int argc, char** argv) {
  NoCrashDialogs();
  SetCrashScene("the start of the runtime");
  KeepCrashScene();
  std::setvbuf(stdout, nullptr, _IONBF, 0);
  const std::string mode = argc > 1 ? argv[1] : "";
  if (mode == "base013") g_build = &kBase013;
  if (mode == "tu023") g_build = &kTitleUpdate023;
  const std::string option = argc > 2 ? argv[2] : "";
  for (const DefectCase<Defect>& known : kDefects) {
    if (option == std::string("--defect=") + known.name) g_case = &known;
  }
  if (!g_build || argc > 3 || (argc > 2 && !g_case)) {
    std::printf("usage: %s base013|tu023 [--defect=<name>], where <name> is one of:\n", argv[0]);
    for (const DefectCase<Defect>& known : kDefects) std::printf("  %s\n", known.name);
    return 2;
  }

  const bool update = g_build->fight.guest == ssf2t::GuestVersion::kTitleUpdate023;
  const fs::path game = fs::path(SSF2T_SOURCE_DIR) / "game/extracted";
  if (!GameFilesAreHere(game, update) || !g_archive.Open(game / "flog_x360.fpg")) {
    std::printf("not run: the game files are not on this machine\n");
    return 77;
  }
  g_archive.music_seconds = 40;

  AudioApp app("ssf2t_match_end_fade_live_tests", "capture");
  if (!app.Start() || !rex::ppc::AddRecompiledCode(REX_RECOMPILED_CODE())) return SetupFailed("runtime modules");
  if (!rex::GetSettingsRegistry().Register(ssf2t::Settings())) return SetupFailed("the port's settings");
  g_audio = &app.audio();
  const fs::path install = rex::platform::GetExecutableFolder() / "match-end-fade-live-tmp" /
                           (mode + "-" + (g_case ? g_case->name : "none"));
  if (!MakeInstall(game, install, update)) return SetupFailed("a copy of the game's executable");

  FailIfStuck(std::chrono::seconds(420));
  if (!RunSession(ssf2t::GuestImage(g_build->fight.guest), install)) return SetupFailed("the title did not start");
  rex::GetSettingsRegistry().Unregister(ssf2t::Settings());
  Expect(app.Shutdown() == 0, kSetup, "the app shuts down cleanly");

  std::printf("%s: %d checks, %d failures\n", mode.c_str(), g_checks, g_failures);
  return Verdict(g_case, g_baseline_failures);
}
