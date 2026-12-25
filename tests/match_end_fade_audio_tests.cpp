// Issue #18 on a recompiled image: the end of a match as the output device hears it. The game's own startup, sound
// loader, sound queue and XAudio play into memory with the port's hooks; the match around the sounds is a stand-in.
// Exits 77 without the game files.
// Run: ssf2t_match_end_fade_audio_tests base013|tu023 [--defect=<name in kDefects>]

#include <algorithm>
#include <array>
#include <atomic>
#include <bit>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <functional>
#include <map>
#include <numbers>
#include <set>
#include <string>
#include <thread>
#include <unordered_map>
#include <vector>

#if defined(_WIN32)
#include <windows.h>
#endif

#include <rex/kernel/object/kernel_thread.h>
#include <rex/kernel/title_paths.h>
#include <rex/platform/file.h>
#include <rex/ppc/hook.h>
#include <rex/ppc/image.h>
#include <rex/ppc/recompiled_code.h>
#include <rex/settings_registry.h>

#include "capture_audio.h"
#include "crash_scene.h"
#include "guest_image.h"
#include "guest_memory.h"
#include "match_end_fade.h"
#include "match_end_fade_sound.h"
#include "port_settings.h"
#include "sound_voices.h"

REX_EXTERN(base013_sub_823D4798);
REX_EXTERN(tu023_sub_823D4E68);
REX_EXTERN(base013_sub_823D4E00);
REX_EXTERN(tu023_sub_823D54C8);

// The port's hooks, as functions a defect can change.
#pragma push_macro("REX_HOOK_RAW")
#undef REX_HOOK_RAW
#define REX_HOOK_RAW(name) static void Port_##name(PPCContext& __restrict ctx, uint8_t* base)
#include "../src/match_end_fade_hook.cpp"
#include "../src/sound_voices_hook.cpp"
#pragma pop_macro("REX_HOOK_RAW")
#include "match_end_fade_state.h"

namespace fs = std::filesystem;
namespace work = ssf2t::fight_work;
using ssf2t::test::Capture;
using ssf2t::test::Pcm;
using namespace ssf2t::test::sound;

namespace {

enum class Defect {
  kNone, kAbruptCut, kNoFade, kMasterVolume, kEffects, kAnnouncer, kVictoryMusic, kNextFight, kRestarts, kWrongDuration,
  kNeverSilent, kLouder, kUserVolume, kGainNotHeard, kDiscardsTime, kCutMidFade,
};
Defect g_defect = Defect::kNone;
bool Has(Defect defect) { return g_defect == defect; }

constexpr uint32_t kVictoryMusic = 54;

double g_now = 0.0;
double TestSeconds() {
  if (Has(Defect::kWrongDuration)) return g_now * 1.5;
  if (!Has(Defect::kDiscardsTime)) return g_now;
  // Of the time since the last update, only 50 ms reach the fade.
  static double last = 0.0, kept = 0.0;
  kept += std::min(g_now - std::exchange(last, g_now), 0.05);
  return kept;
}

rex::apu::IAudioSystem* g_audio = nullptr;
uint32_t g_announcer = 0;
bool g_match_ended = false;
int g_quiet_frames = 0;

double UserVolume() { return g_audio->GetSettings().gain.Get(); }
void SetUserVolume(double volume) { (void)g_audio->GetSettings().gain.Set(volume); }

template <typename G>
void MusicVolume(PPCContext& ctx, uint8_t* base, PPCFunc* port, PPCFunc* original) {
  (Has(Defect::kAbruptCut) ? original : port)(ctx, base);
  if (!fade::t_starting_music) return;
  const bool victory = ssf2t::LoadBE32(base, G::kCurrentMusic) == kVictoryMusic;
  if (victory ? Has(Defect::kVictoryMusic) : Has(Defect::kNextFight) && g_match_ended) ctx.f1.f64 *= 0.3;
}

template <typename G, typename Voices>
void SlotVolume(PPCContext& ctx, uint8_t* base, PPCFunc* port, PPCFunc* stop) {
  if (fade::g_state.stage == fade::Stage::kFading && !fade::t_starting_music) {
    const uint32_t slot = ctx.r3.u32;
    const bool music = slot == fade::CurrentMusic<G>(base).slot;
    if (music && Has(Defect::kCutMidFade) && fade::g_state.fade.gain() < 0.5) return stop(ctx, base);
    if (music && (Has(Defect::kGainNotHeard) || Has(Defect::kMasterVolume))) return;
    const bool effect = ssf2t::IsEffectSlot<Voices>(slot);
    const bool announcer = effect && slot == Voices::kEffectSlots + g_announcer * ssf2t::kEffectSlotBytes;
    double scale = 1.0;
    if (music && Has(Defect::kLouder)) scale = 1.3;
    if (effect && Has(announcer ? Defect::kAnnouncer : Defect::kEffects)) scale = fade::g_state.fade.gain();
    ctx.f1.f64 *= scale, ctx.f2.f64 *= scale;
  }
  port(ctx, base);
}

void SoundQueue(PPCContext& ctx, uint8_t* base, PPCFunc* port, PPCFunc* original) {
  if (Has(Defect::kAbruptCut)) return original(ctx, base);
  fade::State& state = fade::g_state;
  if (state.stage == fade::Stage::kFading) {
    if (Has(Defect::kNoFade) || (Has(Defect::kNeverSilent) && state.fade.gain() < 0.2)) state.last_seconds = TestSeconds();
    if (Has(Defect::kRestarts)) state.fade.Start();
  }
  const fade::Stage before = state.stage;
  port(ctx, base);
  g_match_ended |= state.stage == fade::Stage::kFading;
  if (Has(Defect::kUserVolume) && before == fade::Stage::kFading && state.stage == fade::Stage::kSilent) SetUserVolume(0.5);
  if (!Has(Defect::kMasterVolume)) return;
  g_quiet_frames = state.stage == fade::Stage::kSilent ? g_quiet_frames + 1 : 0;
  if (state.stage == fade::Stage::kFading) SetUserVolume(state.fade.gain());
  // What the device still has queued must not come back.
  if (g_quiet_frames == 20 || (g_match_ended && state.stage == fade::Stage::kIdle)) SetUserVolume(1.0);
}

void RunInsteadOfTheGame(PPCContext& ctx, uint8_t* base);

}  // namespace

#define FADE_HOOK(name) \
  REX_HOOK_RAW(name) { (Has(Defect::kAbruptCut) ? __imp__##name : Port_##name)(ctx, base); }

REX_HOOK_RAW(base013_sub_823D4798) {
  MusicVolume<ssf2t::Base013MatchEndFade>(ctx, base, Port_base013_sub_823D4798, __imp__base013_sub_823D4798);
}
FADE_HOOK(base013_sub_82376908)
FADE_HOOK(base013_sub_823D5B80)
FADE_HOOK(base013_sub_82376B18)
FADE_HOOK(base013_sub_82376D30)
REX_HOOK_RAW(base013_sub_823773B8) { SoundQueue(ctx, base, Port_base013_sub_823773B8, __imp__base013_sub_823773B8); }
REX_HOOK_RAW(base013_sub_823D4ED0) {
  SlotVolume<ssf2t::Base013MatchEndFade, ssf2t::Base013SoundVoices>(ctx, base, Port_base013_sub_823D4ED0,
                                                                    base013_sub_823D4E00);
}
REX_HOOK_RAW(base013_sub_823B5290) { Port_base013_sub_823B5290(ctx, base); }
REX_HOOK_RAW(base013_sub_823F2A18) { ServeOpen(ctx, base); }
REX_HOOK_RAW(base013_sub_823F25C8) { ServeRead(ctx, base); }
REX_HOOK_RAW(base013_sub_823F26E8) { ServeClose(ctx); }
REX_HOOK_RAW(base013_sub_823E9478) { RunInsteadOfTheGame(ctx, base); }

REX_HOOK_RAW(tu023_sub_823D4E68) {
  MusicVolume<ssf2t::TitleUpdate023MatchEndFade>(ctx, base, Port_tu023_sub_823D4E68, __imp__tu023_sub_823D4E68);
}
FADE_HOOK(tu023_sub_823769D8)
FADE_HOOK(tu023_sub_823D6240)
FADE_HOOK(tu023_sub_82376BE8)
FADE_HOOK(tu023_sub_82376E00)
REX_HOOK_RAW(tu023_sub_82377488) { SoundQueue(ctx, base, Port_tu023_sub_82377488, __imp__tu023_sub_82377488); }
REX_HOOK_RAW(tu023_sub_823D5598) {
  SlotVolume<ssf2t::TitleUpdate023MatchEndFade, ssf2t::TitleUpdate023SoundVoices>(ctx, base, Port_tu023_sub_823D5598,
                                                                                  tu023_sub_823D54C8);
}
REX_HOOK_RAW(tu023_sub_823B52C0) { Port_tu023_sub_823B52C0(ctx, base); }
REX_HOOK_RAW(tu023_sub_823F3188) { ServeOpen(ctx, base); }
REX_HOOK_RAW(tu023_sub_823F2D38) { ServeRead(ctx, base); }
REX_HOOK_RAW(tu023_sub_823F2E58) { ServeClose(ctx); }
REX_HOOK_RAW(tu023_sub_823E9BB0) { RunInsteadOfTheGame(ctx, base); }

REX_EXTERN(base013_sub_82375C60);
REX_EXTERN(base013_sub_823D4858);
REX_EXTERN(base013_sub_823D5D18);
REX_EXTERN(base013_sub_82376740);
REX_EXTERN(base013_sub_82376908);
REX_EXTERN(base013_sub_82376B18);
REX_EXTERN(base013_sub_82376BF0);
REX_EXTERN(base013_sub_82376E28);
REX_EXTERN(base013_sub_823773B8);
REX_EXTERN(base013_sub_82249680);
REX_EXTERN(base013_sub_823A89D8);
REX_EXTERN(tu023_sub_82375D30);
REX_EXTERN(tu023_sub_823D4F28);
REX_EXTERN(tu023_sub_823D63D8);
REX_EXTERN(tu023_sub_82376810);
REX_EXTERN(tu023_sub_823769D8);
REX_EXTERN(tu023_sub_82376BE8);
REX_EXTERN(tu023_sub_82376CC0);
REX_EXTERN(tu023_sub_82376EF8);
REX_EXTERN(tu023_sub_82377488);
REX_EXTERN(tu023_sub_822496C8);
REX_EXTERN(tu023_sub_823A89C8);
REX_EXTERN(__imp__MmAllocatePhysicalMemoryEx);

namespace {

constexpr char kSetup[] = "the scenario is set up";
constexpr char kSound[] = "every sample is finite, nothing clips and the output never waits for the game";
constexpr char kSmooth[] = "the music falls without a jump";
constexpr char kCurve[] = "the music follows the curve of the fade";
constexpr char kDuration[] = "the fade takes a second and a half of sound";
constexpr char kSilentEnd[] = "nothing of the music is left after the fade";
constexpr char kNeverLouder[] = "the music is never louder than before the fade";
constexpr char kEffectsKept[] = "hits, voices of the fighters and menu sounds keep their level during the fade";
constexpr char kAnnouncerKept[] = "the announcer keeps his level during the fade";
constexpr char kVictoryKept[] = "the victory music starts at its own level, alone";
constexpr char kNextKept[] = "the music of the next fight starts at its own level, alone";
constexpr char kVolumeKept[] = "the volume the player chose is not changed";
constexpr char kOriginal[] = "with the option Off the music ends as in the original";
constexpr char kInterrupted[] = "a pause, a new volume, new music or a lost device in the middle of a fade";
constexpr char kRealMusic[] = "the game's own music fades to silence without a click";
constexpr char kPace[] = "the fade keeps its length when updates are slow, grouped or stall";
constexpr char kClick[] = "no sample of the music jumps during the fade";

struct DefectCase {
  Defect defect;
  const char* name;
  std::set<std::string> caught;  // exactly these, no other
  bool timing = false;           // caught by the slow and stalled updates instead of the match ends
};
const DefectCase kDefects[] = {
    {Defect::kAbruptCut, "abrupt-cut", {kSmooth, kCurve, kDuration}},
    {Defect::kNoFade, "no-fade", {kCurve, kDuration, kSilentEnd}},
    {Defect::kMasterVolume, "master-volume", {kEffectsKept, kAnnouncerKept}},
    {Defect::kEffects, "effects", {kEffectsKept}},
    {Defect::kAnnouncer, "announcer", {kAnnouncerKept}},
    {Defect::kVictoryMusic, "victory-music", {kVictoryKept}},
    {Defect::kNextFight, "next-fight", {kNextKept}},
    {Defect::kRestarts, "restarts", {kCurve, kDuration, kSilentEnd}},
    {Defect::kWrongDuration, "wrong-duration", {kCurve, kDuration}},
    {Defect::kNeverSilent, "never-silent", {kCurve, kDuration, kSilentEnd}},
    {Defect::kLouder, "louder", {kSmooth, kCurve, kDuration, kNeverLouder}},
    {Defect::kUserVolume, "user-volume", {kVolumeKept, kVictoryKept, kNextKept}},
    {Defect::kGainNotHeard, "gain-not-heard", {kSmooth, kCurve, kDuration}},
    {Defect::kDiscardsTime, "discards-time", {kPace}, true},
    {Defect::kCutMidFade, "cut-mid-fade", {kPace, kClick}, true},
};
const DefectCase* g_case = nullptr;

int g_checks = 0;
int g_failures = 0;
int g_baseline_failures = 0;
std::set<std::string> g_failed;
std::string (*g_describe)() = nullptr;

void Expect(bool ok, const char* what, const std::string& where) {
  ++g_checks;
  if (ok) return;
  ++g_failures;
  g_failed.insert(what);
  std::printf("  %s %s (%s)\n", g_defect == Defect::kNone ? "FAIL" : "caught", what, where.c_str());
  if (g_describe) std::printf("    %s\n", g_describe().c_str());
}

struct Build {
  const char* name;
  ssf2t::GuestVersion guest;
  PPCFunc *command, *xaudio_init, *load_all, *load_group, *load_stage, *load_music, *music_play, *music_stop, *music_pause,
      *queue_init, *queue_run, *announce_result, *announce_fighter;
  uint32_t loaded_fighters, fight_active, stage_tables, stage_music, current_music, sound_id, player, opponent;
  uint32_t work, fighters, mode, active_user, users, music_slots;
};
const Build kBase013{
    "base013", ssf2t::GuestVersion::kBase013, base013_sub_82375C60, base013_sub_823D4858, base013_sub_823D5D18,
    base013_sub_823D4AF0, base013_sub_823B5290, base013_sub_82376740, base013_sub_82376908, base013_sub_82376B18,
    base013_sub_82376BF0, base013_sub_82376E28, base013_sub_823773B8, base013_sub_82249680, base013_sub_823A89D8,
    ssf2t::Base013SoundVoices::kLoadedFighters, ssf2t::Base013SoundVoices::kFightActive, 0x83BE5B34, 0x83A3877C,
    ssf2t::Base013MatchEndFade::kCurrentMusic, 0x83CD52CA, 0x83CD52E0, 0x83CD52E4,
    ssf2t::Base013MatchEndFade::Fight::kFightWork, ssf2t::Base013MatchEndFade::Fight::kFighterBlockPointer,
    ssf2t::Base013MatchEndFade::Fight::kGameMode, 0x83A38628, 0x83C31DD8, ssf2t::Base013MatchEndFade::kMusicSlots};
const Build kTitleUpdate023{
    "tu023", ssf2t::GuestVersion::kTitleUpdate023, tu023_sub_82375D30, tu023_sub_823D4F28, tu023_sub_823D63D8,
    tu023_sub_823D51C0, tu023_sub_823B52C0, tu023_sub_82376810, tu023_sub_823769D8, tu023_sub_82376BE8,
    tu023_sub_82376CC0, tu023_sub_82376EF8, tu023_sub_82377488, tu023_sub_822496C8, tu023_sub_823A89C8,
    ssf2t::TitleUpdate023SoundVoices::kLoadedFighters, ssf2t::TitleUpdate023SoundVoices::kFightActive, 0x83BE5BB4,
    0x83A387F4, ssf2t::TitleUpdate023MatchEndFade::kCurrentMusic, 0x83CD57E2, 0x83CD57F8, 0x83CD57FC,
    ssf2t::TitleUpdate023MatchEndFade::Fight::kFightWork, ssf2t::TitleUpdate023MatchEndFade::Fight::kFighterBlockPointer,
    ssf2t::TitleUpdate023MatchEndFade::Fight::kGameMode, 0x83A386A0, 0x83C322F0,
    ssf2t::TitleUpdate023MatchEndFade::kMusicSlots};

constexpr uint32_t kFastMusic = 1367;
constexpr uint32_t kBootSounds = 352;  // the menu groups the game loads at startup
constexpr uint32_t kAkuma = 16;
constexpr uint32_t kHit = 414, kFighterVoice = 119, kMenuConfirm = 67;
constexpr int kStageHz = 2250, kVictoryHz = 3750, kNextStageHz = 5250;
constexpr uint32_t kStage = 1, kNextStage = 6;

struct Title {
  const Build& build;
  PPCContext& ctx;
  uint8_t* base;
  rex::apu::IAudioSystem& audio;
  Pcm tape{};
  double hz = 60;
  double played = 0;  // periods the frames so far are worth
  int stalls = 0;
  bool device_pulls = true;
  uint32_t match = 0;
  double stage_level = 0, victory_level = 0;
  struct Effect {
    const char* name;
    uint32_t sound;
    const char* check;
    double level = 0;
  };
  std::vector<Effect> effects{};

  uint32_t Call(PPCFunc* function, std::initializer_list<uint32_t> args = {}) {
    const PPCContext saved = ctx;
    ctx.r1.u32 -= 0x200;
    const std::array registers{&ctx.r3, &ctx.r4, &ctx.r5, &ctx.r6, &ctx.r7, &ctx.r8};
    size_t index = 0;
    for (const uint32_t arg : args) registers.at(index++)->u64 = arg;
    ctx.lr = 0;
    function(ctx, base);
    const uint32_t result = ctx.r3.u32;
    ctx = saved;
    return result;
  }

  uint32_t Word(uint32_t address) const { return ssf2t::LoadBE32(ssf2t::GuestHost(base, address), 0); }
  void Word(uint32_t address, uint32_t value) const { ssf2t::StoreBE32(ssf2t::GuestHost(base, address), 0, value); }
  uint16_t Half(uint32_t address) const { return ssf2t::LoadBE16(ssf2t::GuestHost(base, address), 0); }
  void Half(uint32_t address, uint16_t value) const { ssf2t::StoreBE16(ssf2t::GuestHost(base, address), 0, value); }
  void Byte(uint32_t address, uint8_t value) const { *ssf2t::GuestHost(base, address) = value; }

  void SetOption(bool on) const { (void)ssf2t::Settings().match_end_music_fade.Set(rex::SettingLayer::kRuntime, on); }

  void Scene(const std::string& what) const { ssf2t::test::SetCrashScene(std::string(build.name) + ", " + what); }

  bool Start() {
    Scene("the start of the sound");
    Expect(Call(build.xaudio_init) == 0, kSetup, "the game's XAudio starts");
    Call(build.load_all);
    Call(build.load_group, {kBootSounds});
    Call(build.queue_init);
    match = Call(__imp__MmAllocatePhysicalMemoryEx, {0, 0x3000, 4, 0, 0xFFFFFFFF, 0});
    if (match == 0) return false;
    std::memset(ssf2t::GuestHost(base, match), 0, 0x3000);
    Word(build.work, match), Word(build.fighters, match);
    Word(build.player, match + 0x1000), Word(build.opponent, match + 0x2000);
    Byte(build.mode, 1);
    fade::g_seconds = TestSeconds;
    Call(build.load_group, {kAkuma});
    base[build.loaded_fighters + kAkuma] = 1;
    base[build.fight_active] = 1;
    return true;
  }

  void LoadStage(uint32_t stage, int tone) {
    g_archive.music_hz = tone;
    base[build.stage_tables + stage] = 1;
    Call(build.load_stage, {stage});
  }
  uint32_t StageMusic() const { return Word(build.stage_music); }
  void Play(uint32_t music) { Call(build.music_play, {music}); }
  void PlayVictory() {
    g_archive.music_hz = kVictoryHz;
    Call(build.load_music, {kVictoryMusic});
    Play(kVictoryMusic);
  }

  void PlayEffect(uint32_t sound) {
    if (sound == g_announcer) {
      Call(build.announce_fighter);
      return;
    }
    Call(build.command, {8, 0, 0, 0});
    Call(build.command, {9, 0, 0, 0});
    Call(build.command, {1, 0, sound, 0});
  }

  void Pull() {
    if (!ssf2t::test::WaitUntil([this] { return audio.GetStats().queued_frames >= 4; }, std::chrono::seconds(2))) ++stalls;
    const Pcm period = Capture().Pull(1);
    tape.samples.insert(tape.samples.end(), period.samples.begin(), period.samples.end());
  }

  // The part of the game's round result that decides how long it is on the screen.
  void RunResult() const {
    if (Half(match + work::kPhase) != work::kRoundResultPhase) return;
    const uint16_t timer = Half(match + work::kTimer), sub_timer = Half(match + work::kSubTimer);
    if (Half(match + work::kStep) == work::kWinnerShownStep) {
      Half(match + work::kTimer, uint16_t(timer - 1));
      if (timer == 1) Half(match + work::kStep, work::kResultEndStep), Half(match + work::kSubStep, 0);
    } else if (Half(match + work::kSubStep) == 0) {
      Half(match + work::kSubStep, 2), Half(match + work::kSubTimer, uint16_t(work::kResultEndFrames));
    } else {
      Half(match + work::kSubTimer, uint16_t(sub_timer - 1));
      if (sub_timer == 1) Half(match + work::kPhase, 18);
    }
  }

  void Frame() {
    g_now += 1.0 / hz;
    RunResult();
    Call(build.queue_run);
    ssf2t::test::SetCrashState(g_describe());
    if (!device_pulls) return;
    for (played += 1.0 / hz / kWindowSeconds; played >= 1.0; played -= 1.0) Pull();
  }
  void Frames(int count) {
    for (int i = 0; i < count; ++i) Frame();
  }
  void Hear(double seconds) {
    for (played += seconds / kWindowSeconds; played >= 1.0; played -= 1.0) Pull();
  }
  // Time passes and the device goes on playing, without an update from the game.
  void Stall(double seconds) {
    g_now += seconds;
    Hear(seconds);
  }
  // Updates that arrive together, as when the game catches up.
  void Group(int count) {
    g_now += count / 60.0;
    for (int i = 0; i < count; ++i) RunResult(), Call(build.queue_run);
    Hear(count / 60.0);
  }

  void ShowFight() const {
    std::memset(ssf2t::GuestHost(base, match), 0, 0x1000);
    Half(match + work::kScreen, work::kFightScreen);
    Half(match + work::kPhase, 10);
    Half(match + ssf2t::netplay::kWinsToBeatOffset, 1);
    Half(match + work::kLastRound, 3);
  }

  // The last round is over. A draw says nothing on the screen, so the game's own announcement of it can run here.
  void EndMatch(bool draw, bool low_health_music) {
    Half(match + work::kRound, 4);
    Byte(match + work::kRoundWinner, draw ? 0xFF : 1);
    Byte(match + ssf2t::netplay::kFighterOffsets[0] + ssf2t::netplay::kRoundWinsOffset, draw ? 1 : 2);
    Byte(match + kFastMusic, low_health_music);
    Half(match + work::kStep, draw ? work::kResultEndStep : work::kWinnerShownStep);
    Half(match + work::kSubStep, 0);
    Half(match + work::kTimer, uint16_t(work::kWinnerShownFrames));
    Half(match + work::kPhase, work::kRoundResultPhase);
    if (draw) Call(build.announce_result);
  }

  // A new fight with its music, and a new recording that starts once the music is steady.
  void StartFight(uint32_t stage = kStage, int tone = kStageHz) {
    SetUserVolume(1.0);
    SetOption(true);
    hz = 60;
    ShowFight();
    Call(build.music_stop);
    LoadStage(stage, tone);
    g_match_ended = false;
    Play(StageMusic());
    Frames(20);
    tape.samples.clear();
    Frames(20);
  }
  size_t Now() const { return tape.frames(); }

  void CheckTape(const std::string& where) {
    Expect(tape.Finite() && tape.Clipped() == 0 && stalls == 0, kSound, where + ", " + std::to_string(stalls) + " stalls");
  }

  double LevelSince(int tone, size_t from) const { return Median(Levels(tape, tone, from)); }

  void Learn() {
    Scene("the levels of the sounds");
    StartFight();
    stage_level = LevelSince(kStageHz, 0);
    const size_t victory = Now();
    PlayVictory();
    Frames(30);
    victory_level = LevelSince(kVictoryHz, victory + kWindow * 40);
    Expect(stage_level > 0.01 && victory_level > 0.01, kSetup, "the music is heard");

    Call(build.announce_fighter);
    g_announcer = Half(build.sound_id);
    effects = {{"a hit", kHit, kEffectsKept},
               {"the announcer", g_announcer, kAnnouncerKept},
               {"a fighter's voice", kFighterVoice, kEffectsKept},
               {"a menu sound", kMenuConfirm, kEffectsKept}};
    StartFight();
    for (const bool warm : {true, false}) {
      for (Effect& effect : effects) {
        const double level = HearEffect(effect);
        if (!warm) effect.level = level;
      }
    }
    for (const Effect& effect : effects) Expect(effect.level > 0.01, kSetup, std::string(effect.name) + " is heard");
  }

  double HearEffect(const Effect& effect) {
    const size_t from = Now();
    PlayEffect(effect.sound);
    Frames(11);
    return Highest(Levels(tape, Archive::EffectHz(effect.sound), from));
  }
};

struct Fade {
  std::vector<double> gains;  // per period, from the result of the match
  double from = 0;            // when the fade begins, in seconds after the result
};

// The gain that left the device against the curve worked out here on its own.
void CheckFade(const Fade& fade, const std::string& where) {
  const std::vector<double>& gains = fade.gains;
  double jump = 0, highest = 0;
  for (size_t i = 0; i < gains.size(); ++i) {
    highest = std::max(highest, gains[i]);
    if (i > 0) jump = std::max(jump, std::fabs(gains[i] - gains[i - 1]));
  }
  const auto [error, delay] = CurveError(gains, fade.from);
  const auto first_below = [&](double gain) {
    const auto found = std::ranges::find_if(gains, [gain](double value) { return value < gain; });
    return found == gains.end() ? 1e9 : double(found - gains.begin()) * kWindowSeconds;
  };
  // Those two gains are this far apart on a curve of 1.5 seconds.
  const double wanted = 1.5 * (std::sqrt(0.98) - std::sqrt(0.02)), took = first_below(0.02) - first_below(0.98);
  const auto heard_at = [&](double part) {
    const auto at = size_t(std::max(0.0, (fade.from + delay + 1.5 * part) / kWindowSeconds));
    return at < gains.size() ? gains[at] : -1.0;
  };
  char text[256];
  std::snprintf(text, sizeof text, "%.3f %.3f %.3f %.3f %.3f of the volume at 0 25 50 75 100%%, off by %.3f, %.0f ms late",
                heard_at(0), heard_at(0.25), heard_at(0.5), heard_at(0.75), heard_at(1), error, delay * 1000);
  std::printf("  %s: %s\n", where.c_str(), text);
  Expect(jump < 0.1, kSmooth, where + ", a jump of " + std::to_string(jump));
  Expect(error < 0.06, kCurve, where + ", " + text);
  Expect(std::fabs(took - wanted) < wanted * 0.05, kDuration,
         where + ", " + std::to_string(took) + " s, wanted " + std::to_string(wanted));
  Expect(highest < 1.03, kNeverLouder, where + ", " + std::to_string(highest));
}

struct Ending {
  std::string name;
  bool draw = true;
  bool low_health_music = true;
  double volume = 1.0;       // of the device
  double game_volume = 1.0;  // of the game's own music option
  double hz = 60;
};

void SetGameVolume(Title& title, double volume) {
  const uint32_t user = title.build.users;
  title.Word(title.build.active_user, volume == 1.0 ? 0xFFFFFFFFu : 0u);
  title.Word(user, volume != 1.0);
  title.Word(user + 36, std::bit_cast<uint32_t>(float(volume)));
}

// A whole match end: the result, the fade, the victory music and the next fight.
void PlayEnding(Title& title, const Ending& ending) {
  title.Scene(ending.name);
  SetGameVolume(title, ending.game_volume);
  title.StartFight();
  SetUserVolume(ending.volume);
  title.hz = ending.hz;
  title.Frames(int(ending.hz / 6));
  const double volume = ending.volume * ending.game_volume, full = title.stage_level * volume;
  const double before = title.LevelSince(kStageHz, title.Now() - kWindow * 8);
  Expect(std::fabs(before - full) < title.stage_level * 0.03, kSetup, ending.name + ", the music before the end");

  const size_t result = title.Now();
  title.EndMatch(ending.draw, ending.low_health_music);
  // Nine frames of the result pass before it is final; a draw takes one more to begin its timer.
  const double from = (ending.draw ? 10 : 9) / ending.hz;
  title.Frames(int(std::ceil((from + 1.8) * ending.hz)));
  std::vector<double> levels = Levels(title.tape, kStageHz, result);
  if (full > 0) CheckFade({Gains(levels, full), from}, ending.name);
  levels.erase(levels.begin(), levels.begin() + std::ptrdiff_t(std::min(levels.size(), size_t((from + 1.65) / kWindowSeconds))));
  Expect(!levels.empty() && Highest(levels) < 0.003 * title.stage_level, kSilentEnd, ending.name);

  const auto check_new = [&](const char* check, int tone, double level, size_t since) {
    const double heard = title.LevelSince(tone, since), old = Highest(Levels(title.tape, kStageHz, since));
    Expect(std::fabs(heard - level * volume) < level * 0.04 && old < title.stage_level * 0.003, check,
           ending.name + ", level " + std::to_string(heard) + ", wanted " + std::to_string(level * volume));
  };
  title.hz = 60;
  title.PlayVictory();
  title.Frames(12);
  size_t since = title.Now();
  title.Frames(20);
  check_new(kVictoryKept, kVictoryHz, title.victory_level, since);
  title.ShowFight();
  title.LoadStage(kNextStage, kNextStageHz);
  title.Play(title.StageMusic());
  title.Frames(12);
  since = title.Now();
  title.Frames(20);
  check_new(kNextKept, kNextStageHz, title.stage_level, since);
  Expect(UserVolume() == ending.volume, kVolumeKept, ending.name);
  title.CheckTape(ending.name);
  SetUserVolume(1.0);
  SetGameVolume(title, 1.0);
}

void CheckEffects(Title& title) {
  title.Scene("the other sounds during the fade");
  title.StartFight();
  title.EndMatch(true, true);
  title.Frames(10);
  for (int pass = 0; pass < 2; ++pass) {
    for (const Title::Effect& effect : title.effects) {
      const double level = title.HearEffect(effect);
      Expect(std::fabs(level - effect.level) < effect.level * 0.04, effect.check,
             std::string(effect.name) + ", level " + std::to_string(level) + ", wanted " + std::to_string(effect.level));
    }
  }
  title.CheckTape("effects during the fade");
  SetUserVolume(1.0);
}

void CheckOff(Title& title) {
  std::printf("the option Off\n");
  title.Scene("the option Off");
  for (const bool low_health_music : {true, false}) {
    title.StartFight();
    title.SetOption(false);
    const size_t result = title.Now();
    title.EndMatch(true, low_health_music);
    title.Frames(115);
    const std::vector<double> gains = Gains(Levels(title.tape, kStageHz, result), title.stage_level);
    const size_t soon = size_t(0.12 / kWindowSeconds);
    const bool cut = Highest({gains.begin() + std::ptrdiff_t(soon), gains.end()}) < 0.003;
    const bool full = *std::ranges::min_element(gains) > 0.97 && Highest(gains) < 1.03;
    Expect(low_health_music ? cut : full, kOriginal, low_health_music ? "the cut of the low health music" : "the music goes on");
    title.CheckTape("the option Off");
  }
}

// Plays into the middle of a fade and returns the gain there.
double FadeHalfWay(Title& title) {
  title.StartFight();
  title.EndMatch(false, false);
  title.Frames(9 + 27);
  const double gain = title.LevelSince(kStageHz, title.Now() - kWindow * 2) / title.stage_level;
  Expect(gain > 0.4 && gain < 0.65, kSetup, "the middle of a fade, at " + std::to_string(gain));
  return gain;
}

void ExpectSilentEnd(Title& title, const std::string& where) {
  title.Frames(100);
  Expect(Highest(Levels(title.tape, kStageHz, title.Now() - kWindow * 20)) < title.stage_level * 0.003, kInterrupted,
         where + ", silence at the end");
}

void CheckInterruptions(Title& title) {
  std::printf("a fade that is interrupted\n");
  title.Scene("a fade that is interrupted");
  const auto alone = [&title](int tone, double level, const char* where) {
    title.Frames(12);
    const size_t since = title.Now();
    title.Frames(100);
    const std::vector<double> levels = Levels(title.tape, tone, since);
    const bool steady = *std::ranges::min_element(levels) > level * 0.96 && Highest(levels) < level * 1.04;
    const bool old = tone != kStageHz && Highest(Levels(title.tape, kStageHz, since)) > title.stage_level * 0.003;
    Expect(steady && !old, kInterrupted, where);
  };
  FadeHalfWay(title);
  title.PlayVictory();
  alone(kVictoryHz, title.victory_level, "the victory music, early");
  FadeHalfWay(title);
  title.ShowFight();
  title.Play(title.StageMusic());
  alone(kStageHz, title.stage_level, "the same music in a rematch");
  FadeHalfWay(title);
  title.ShowFight();
  title.LoadStage(kNextStage, kNextStageHz);
  title.Play(title.StageMusic());
  alone(kNextStageHz, title.stage_level, "another stage");

  double gain = FadeHalfWay(title);
  title.Call(title.build.music_pause, {1});
  title.Frames(12);
  size_t since = title.Now();
  for (int i = 0; i < 60; ++i) g_now += 1.0 / 60, title.Call(title.build.queue_run), title.Pull();
  Expect(Highest(Levels(title.tape, kStageHz, since)) < title.stage_level * 0.003, kInterrupted, "silence during a pause");
  title.Call(title.build.music_pause, {0});
  since = title.Now();
  title.Frames(6);
  const double resumed = Highest(Levels(title.tape, kStageHz, since)) / title.stage_level;
  Expect(resumed < gain + 0.03 && resumed > gain - 0.25, kInterrupted, "after a pause, at " + std::to_string(resumed));
  ExpectSilentEnd(title, "a pause");

  for (const bool louder : {false, true}) {
    title.StartFight();
    SetUserVolume(louder ? 0.5 : 1.0);
    title.EndMatch(false, false);
    title.Frames(9 + 27);
    gain = title.LevelSince(kStageHz, title.Now() - kWindow * 2);
    SetUserVolume(louder ? 1.0 : 0.5);
    title.Frames(1);
    const double changed = title.LevelSince(kStageHz, title.Now() - kWindow) / gain;
    Expect(std::fabs(changed - (louder ? 2.0 : 0.5)) < (louder ? 0.25 : 0.07), kInterrupted,
           "a new volume, times " + std::to_string(changed));
    ExpectSilentEnd(title, "a new volume");
    Expect(UserVolume() == (louder ? 1.0 : 0.5), kVolumeKept, "a new volume during the fade");
  }

  FadeHalfWay(title);
  const int opens = Capture().opens;
  Capture().lost = true;
  const bool reopened = ssf2t::test::WaitUntil(
      [&] {
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
        return Capture().opens.load() > opens;
      },
      std::chrono::seconds(10));
  Expect(reopened, kInterrupted, "a lost device is opened again");
  ExpectSilentEnd(title, "a lost device");

  title.StartFight();
  title.device_pulls = false;
  title.EndMatch(false, false);
  title.Frames(130);
  title.device_pulls = true;
  title.Frames(10);
  ExpectSilentEnd(title, "a device that asks for nothing");
  title.StartFight();
  Expect(std::fabs(title.LevelSince(kStageHz, 0) - title.stage_level) < title.stage_level * 0.03, kInterrupted,
         "the music after all of it");
  title.CheckTape("interruptions");
}

void CheckEndings(Title& title) {
  std::printf("the end of a match\n");
  PlayEnding(title, {.name = "the end of a match"});
  std::printf("the other sounds during the fade\n");
  CheckEffects(title);
}

struct Pace {
  const char* name;
  double hz = 60;
  double stall = 0;  // half a second into the fade
  int group = 1;
  double wanted = 0;  // seconds added to the fall
};

void CheckTiming(Title& title) {
  std::printf("slow, grouped and stalled updates\n");
  const Pace paces[] = {{.name = "15 updates a second", .hz = 15},
                        {.name = "10 updates a second", .hz = 10},
                        {.name = "a stall of 100 ms", .stall = 0.1},
                        {.name = "a stall of 250 ms", .stall = 0.25},
                        {.name = "a stall of 500 ms", .stall = 0.5},
                        {.name = "a stop of 1000 ms", .stall = 1.0, .wanted = 1.0},
                        {.name = "updates six at a time", .group = 6},
                        {.name = "updates twelve at a time", .group = 12}};
  for (const Pace& pace : paces) {
    title.Scene(pace.name);
    title.StartFight();
    title.hz = pace.hz;
    const size_t result = title.Now();
    title.EndMatch(true, false);
    if (pace.group > 1) {
      for (int i = 0; i < 8 * 60 / pace.group; ++i) title.Group(pace.group);  // long enough for a fade that lags
    } else {
      // Ten updates of the result, then half a second of the fade.
      title.Frames(10 + int(0.5 * pace.hz));
      if (pace.stall > 0) title.Stall(pace.stall);
      title.Frames(int(3.5 * pace.hz));
    }
    std::vector<double> gains = Gains(Levels(title.tape, kStageHz, result), title.stage_level);
    const auto below = [&gains](double gain) {
      const auto found = std::ranges::find_if(gains, [gain](double value) { return value < gain; });
      return double(found - gains.begin()) * kWindowSeconds;
    };
    const double took = below(0.02) - below(0.98);
    const double wanted = 1.5 * (std::sqrt(0.98) - std::sqrt(0.02)) + pace.wanted;
    // One update of granularity, and what a stall takes to be paid back.
    const double allowed = 0.09 + (pace.group > 1 ? pace.group / 60.0 : 1.0 / pace.hz);
    const double broke = LargestBreak(title.tape, kStageHz, result) / title.stage_level;
    std::printf("  %s: %.3f s, wanted %.3f, largest break %.5f\n", pace.name, took, wanted, broke);
    Expect(std::fabs(took - wanted) < allowed, kPace, std::string(pace.name) + ", " + std::to_string(took) + " s");
    Expect(broke < 0.004, kClick, std::string(pace.name) + ", " + std::to_string(broke));
    const uint32_t slot = title.build.music_slots + title.Word(title.build.current_music) * ssf2t::kMusicSlotBytes;
    Expect(ssf2t::GuestHost(title.base, slot + ssf2t::kMusicSlotPlaying)[0] == 0 && !gains.empty() && gains.back() < 0.003,
           kSilentEnd, std::string(pace.name) + ", the voice stops");
  }
  title.hz = 60;
}

void CheckMore(Title& title) {
  PlayEnding(title, {.name = "a winner, normal music", .draw = false, .low_health_music = false});
  for (const double volume : {0.0, 0.25, 0.5, 0.75}) {
    const std::string percent = std::to_string(int(volume * 100)) + "%";
    PlayEnding(title, {.name = "output volume " + percent, .volume = volume});
    PlayEnding(title, {.name = "music volume " + percent, .game_volume = volume});
  }
  for (const double hz : {30.0, 120.0, 144.0}) {
    PlayEnding(title, {.name = std::to_string(int(hz)) + " frames per second", .hz = hz});
  }
  for (int i = 1; i <= 10; ++i) PlayEnding(title, {.name = "rematch " + std::to_string(i), .draw = i % 2 == 0});
  CheckOff(title);
  CheckInterruptions(title);
  CheckTiming(title);
}

// Loudness of 1024 samples at a time, and the largest step from one sample to the next.
struct Shape {
  std::vector<double> rms;
  double step = 0;
};
Shape Measure(const Pcm& pcm, size_t from) {
  Shape shape;
  constexpr size_t kBlock = 1024;
  for (size_t start = from; start + kBlock <= pcm.frames(); start += kBlock) {
    double sum = 0;
    for (size_t i = start; i < start + kBlock; ++i) {
      sum += double(pcm.at(i, 0)) * pcm.at(i, 0);
      if (i > from) shape.step = std::max(shape.step, std::fabs(double(pcm.at(i, 0)) - pcm.at(i - 1, 0)));
    }
    shape.rms.push_back(std::sqrt(sum / double(kBlock)));
  }
  return shape;
}

void CheckRealMusic(Title& title) {
  std::printf("the game's own music\n");
  for (const uint32_t stage : {kStage, kNextStage}) {
    const std::string where = "the music of stage " + std::to_string(stage);
    title.Scene(where);
    title.ShowFight();
    title.Call(title.build.music_stop);
    title.LoadStage(stage, kStageHz);
    title.Play(title.StageMusic());
    title.Frames(30);
    title.tape.samples.clear();
    title.Frames(60 * 60);  // long enough to go through the loop of a short music
    const Shape before = Measure(title.tape, 0);
    const double loud = Median(before.rms);
    const size_t result = title.Now();
    title.EndMatch(true, true);
    title.Frames(118);
    const Shape after = Measure(title.tape, result);
    const size_t last = size_t(1.2 * kRate / 1024), silent = size_t(1.85 * kRate / 1024);
    Expect(loud > 0.001 && after.rms.size() > silent, kSetup, where);
    if (after.rms.size() <= silent) return;
    const double late = Median({after.rms.begin() + std::ptrdiff_t(last), after.rms.begin() + std::ptrdiff_t(silent)});
    std::printf("  %s: RMS %.5f before, %.5f at the end of the fade; largest step %.4f before, %.4f during it\n", where.c_str(),
                loud, late, before.step, after.step);
    Expect(late < Highest(before.rms) * 0.12 && after.rms[silent] < 1e-4 && after.rms.back() < 1e-4, kRealMusic, where);
    Expect(after.step <= before.step * 1.1, kRealMusic, where + ", a click");
    title.CheckTape(where);
  }
  Expect(g_archive.real_served > 0, kSetup, "the music comes from the game's archive");
}

const Build* g_build = nullptr;
uint8_t* g_base = nullptr;
std::string Describe() {
  const char* defect = g_case ? g_case->name : nullptr;
  const bool in_place = g_defect != Defect::kNone;
  return g_build == &kBase013 ? ssf2t::test::DescribeFade<ssf2t::Base013MatchEndFade>(g_base, defect, in_place)
                              : ssf2t::test::DescribeFade<ssf2t::TitleUpdate023MatchEndFade>(g_base, defect, in_place);
}
std::atomic<bool> g_finished{false};

void RunInsteadOfTheGame(PPCContext& ctx, uint8_t* base) {
  g_base = base;
  g_describe = Describe;
  Title title{*g_build, ctx, base, *g_audio};
  if (title.Start()) {
    if (g_archive.real_music) {
      CheckRealMusic(title);
    } else {
      title.Learn();
      (g_case && g_case->timing ? CheckTiming : CheckEndings)(title);
      if (!g_case) CheckMore(title);
    }
    if (g_case) {
      g_baseline_failures = g_failures;
      g_failed.clear();
      std::printf("with the defect %s\n", g_case->name);
      g_defect = g_case->defect;
      (g_case->timing ? CheckTiming : CheckEndings)(title);
    } else {
      // The title is closed in the middle of a fade.
      title.StartFight();
      title.EndMatch(false, false);
      title.Frames(30);
    }
  } else {
    Expect(false, kSetup, "memory for the match");
  }
  g_finished = true;
  for (;;) rex::kernel::KernelThread::SleepFor(std::chrono::milliseconds(5));
}

[[noreturn]] void GiveUp(const char* what) {
  std::printf("FAIL %s\n", what);
  std::fflush(stdout);
  std::_Exit(3);
}

template <typename Work>
void Within(std::chrono::seconds limit, const char* what, Work&& run) {
  std::atomic<bool> done{false};
  std::thread watch([&] {
    const auto finished = [&done] {
      std::this_thread::sleep_for(std::chrono::milliseconds(5));
      return done.load();
    };
    if (!ssf2t::test::WaitUntil(finished, limit)) GiveUp(what);
  });
  run();
  done = true;
  watch.join();
}

int SetupFailed(const char* what) {
  std::printf("setup failed: %s\n", what);
  return 1;
}

bool MakeInstall(const fs::path& game, const fs::path& install, bool update) {
  std::error_code ec;
  fs::remove_all(install, ec);
  fs::create_directories(install, ec);
  if (!fs::copy_file(game / "default.xex", install / "default.xex", ec)) return false;
  return !update || fs::copy_file(game / "default.xexp", install / "default.xexp", ec);
}

bool RunSession(rex::kernel::RecompiledModule& code, const fs::path& install) {
  auto runtime = ssf2t::test::MakeTitleRuntime(code);
  const std::u8string root = install.u8string();
  if (!runtime || !runtime->GetTitlePaths().game_root.SetText(rex::SettingLayer::kRuntime,
                                                              std::string(root.begin(), root.end()))) {
    return false;
  }
  if (const auto loaded = runtime->Load(); !loaded) {
    std::printf("%s\n", loaded.error().message.c_str());
    return false;
  }
  g_finished = false;
  ssf2t::test::SetCrashScene("the game's own startup, before its main");
  if (const auto launched = runtime->Launch(); !launched) {
    std::printf("%s\n", launched.error().message.c_str());
    return false;
  }
  Within(std::chrono::seconds(240), "the session did not finish", [] {
    while (!g_finished) std::this_thread::sleep_for(std::chrono::milliseconds(5));
  });
  std::atomic<bool> closed{false};
  std::thread device([&closed] {
    for (; !closed; std::this_thread::sleep_for(std::chrono::milliseconds(1))) (void)Capture().Pull(1);
  });
  Within(std::chrono::seconds(30), "the title did not close with a fade in progress", [&] {
    runtime->Unload(rex::kernel::TitleUnloadReason::kAppStop);
    runtime.reset();
  });
  closed = true;
  device.join();
  Expect(g_audio->GetStats().open_streams == 0, kSound, "closing the title closes its audio stream");
  return true;
}

}  // namespace

int main(int argc, char** argv) {
#if defined(_WIN32)
  SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX);
#endif
  std::setvbuf(stdout, nullptr, _IONBF, 0);
  ssf2t::test::SetCrashScene("the start of the runtime");
  ssf2t::test::KeepCrashScene();
  const std::string mode = argc > 1 ? argv[1] : "";
  if (mode == "base013") g_build = &kBase013;
  if (mode == "tu023") g_build = &kTitleUpdate023;
  const std::string option = argc > 2 ? argv[2] : "";
  for (const DefectCase& known : kDefects) {
    if (option == std::string("--defect=") + known.name) g_case = &known;
  }
  if (!g_build || argc > 3 || (argc > 2 && !g_case)) {
    std::printf("usage: %s base013|tu023 [--defect=<name>], where <name> is one of:\n", argv[0]);
    for (const DefectCase& known : kDefects) std::printf("  %s\n", known.name);
    return 2;
  }

  const bool update = g_build->guest == ssf2t::GuestVersion::kTitleUpdate023;
  const fs::path game = fs::path(SSF2T_SOURCE_DIR) / "game/extracted";
  if (!fs::exists(game / "default.xex") || (update && !fs::exists(game / "default.xexp")) ||
      !g_archive.Open(game / "flog_x360.fpg")) {
    std::printf("not run: the game files are not on this machine\n");
    return 77;
  }

  ssf2t::test::AudioApp app("ssf2t_match_end_fade_audio_tests", "capture");
  if (!app.Start() || !rex::ppc::AddRecompiledCode(REX_RECOMPILED_CODE())) return SetupFailed("runtime modules");
  if (!rex::GetSettingsRegistry().Register(ssf2t::Settings())) return SetupFailed("the port's settings");
  g_audio = &app.audio();
  const fs::path install = rex::platform::GetExecutableFolder() / "match-end-fade-audio-tmp" /
                           (mode + "-" + (g_case ? g_case->name : "none"));
  if (!MakeInstall(game, install, update)) return SetupFailed("a copy of the game's executable");

  rex::kernel::RecompiledModule& code = ssf2t::GuestImage(g_build->guest);
  if (!RunSession(code, install)) return SetupFailed("the title did not start");
  if (!g_case) {
    g_archive.real_music = true;
    if (!RunSession(code, install)) return SetupFailed("the title did not start again");
  }
  rex::GetSettingsRegistry().Unregister(ssf2t::Settings());
  Expect(app.Shutdown() == 0, kSetup, "the app shuts down cleanly");

  std::printf("%s: %d checks, %d failures\n", mode.c_str(), g_checks, g_failures);
  if (!g_case) return g_failures == 0 ? 0 : 1;
  if (g_baseline_failures != 0) return SetupFailed("the checks fail without the defect, so it proves nothing");
  const bool exact = g_failed == g_case->caught;
  for (const std::string& what : g_case->caught) {
    if (!g_failed.contains(what)) std::printf("  went unnoticed: %s\n", what.c_str());
  }
  std::printf("%s\n", exact ? "the defect is detected, and only it" : "the failures are not the ones of this defect");
  return exact ? 0 : 1;
}
