// Issue #18 on a recompiled image: whole matches of the game itself, whose own code decides every round, and what the
// port's hooks do to the music when a match ends. Only the voices behind the game's music slots are stand-ins.
// Exits 77 without the game files.
// Run: ssf2t_match_end_fade_tests base013|tu023 [--defect=<name in kDefects>]

#include <algorithm>
#include <array>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include <rex/platform/file.h>
#include <rex/ppc/hook.h>
#include <rex/settings_registry.h>

#include "crash_scene.h"
#define SSF2T_ARENA_HEARS_MUSIC
#include "fight_arena.h"
#include "match_end_fade.h"
#include "netplay/guest_simulation.h"
#include "netplay/rollback_core.h"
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

namespace {

enum class Defect {
  kNone, kFirstRound, kAnyKo, kDrawGoesOn, kNoTimeOver, kOffIgnored, kStaleVoice, kResidue, kTraining, kSpeculative,
  kGameplay, kLostCut, kPendingResult, kReusedVoice,
};
Defect g_defect = Defect::kNone;
bool Has(Defect defect) { return g_defect == defect; }

constexpr double kFrameSeconds = 1.0 / 60.0;
constexpr uint32_t kFastMusic = 1367, kRoundOver = 1411, kDrawKind = 1414, kTimeOver = 1415, kClock = 1408, kClockTicks = 1409;
constexpr uint32_t kSettled = 0x1A0;  // of a fighter: he has finished falling, or his pose
constexpr uint16_t kNextRoundPhase = 16, kMatchOverPhase = 18, kMatchOverScreen = 8;
constexpr uint32_t kSlotData = 4, kSlotName = 24;
constexpr uint32_t kStageMusic = 0x15, kOtherStageMusic = 0x16, kVictoryMusic = 54;

double g_now = 0.0;
double TestSeconds() { return g_now; }

bool g_without_port = false;
bool g_in_rollback_scene = false;
bool g_stuck_result = false;
bool g_touched_no_voice = false;
bool g_began_off = false;  // the match was started with the option Off
int g_off_at = -1;         // frames of the result after which the option is turned Off
int g_fades = 0;
int g_volume_changes = 0;
int g_destroyed = 0;
uint32_t g_next_voice = 0x1000;
uint32_t g_reused_voice = 0;  // the address the next voice gets
float g_full_volume = 1.0f;  // what the game gives the music of a fight
std::array<float, ssf2t::kMusicSlotCount> g_volume{};

template <typename G>
float* SlotVolume(uint32_t slot) {
  const uint32_t index = (slot - G::kMusicSlots) / ssf2t::kMusicSlotBytes;
  return index < g_volume.size() ? &g_volume[index] : nullptr;
}

template <typename G>
void CreateVoice(PPCContext& ctx, uint8_t* base) {
  const uint32_t slot = ctx.r3.u32;
  if (ssf2t::LoadBE32(base, slot + ssf2t::kMusicSlotVoice) != 0 || ssf2t::LoadBE32(base, slot + kSlotData) == 0) return;
  const uint32_t voice = g_reused_voice != 0 ? std::exchange(g_reused_voice, 0u) : (g_next_voice += 16);
  ssf2t::StoreBE32(base, slot + ssf2t::kMusicSlotVoice, voice);
  if (float* volume = SlotVolume<G>(slot)) *volume = g_full_volume;
}
void DestroyVoice(PPCContext& ctx, uint8_t* base) {
  g_destroyed += ssf2t::LoadBE32(base, ctx.r3.u32 + ssf2t::kMusicSlotVoice) != 0;
  ssf2t::StoreBE32(base, ctx.r3.u32 + ssf2t::kMusicSlotVoice, 0);
}
void StopSlot(PPCContext& ctx, uint8_t* base) {
  base[ctx.r3.u32 + ssf2t::kMusicSlotPaused] = base[ctx.r3.u32 + ssf2t::kMusicSlotPlaying] = 0;
}
void PauseSlot(PPCContext& ctx, uint8_t* base) {
  if (ssf2t::LoadBE32(base, ctx.r3.u32 + ssf2t::kMusicSlotVoice) != 0) base[ctx.r3.u32 + ssf2t::kMusicSlotPaused] = 1;
}
void StartSlot(PPCContext& ctx, uint8_t* base) {
  if (ssf2t::LoadBE32(base, ctx.r3.u32 + ssf2t::kMusicSlotVoice) == 0) return;
  base[ctx.r3.u32 + ssf2t::kMusicSlotPaused] = 0;
  base[ctx.r3.u32 + ssf2t::kMusicSlotPlaying] = 1;
}
template <typename G>
void SetVolume(PPCContext& ctx, uint8_t* base) {
  float* volume = SlotVolume<G>(ctx.r3.u32);
  if (!volume) return;
  if (ssf2t::LoadBE32(base, ctx.r3.u32 + ssf2t::kMusicSlotVoice) == 0) g_touched_no_voice = true;
  *volume = float(ctx.f1.f64);
  ++g_volume_changes;
}

// What a defect changes in the game's memory while the port's hook looks at it.
class Disguise {
 public:
  explicit Disguise(uint8_t* base) : base_(base) {}
  ~Disguise() {
    for (; !kept_.empty(); kept_.pop_back()) ssf2t::GuestStore8(base_, kept_.back().first, kept_.back().second);
  }
  void Byte(uint32_t address, uint8_t value) {
    kept_.push_back({address, *ssf2t::GuestHost(base_, address)});
    ssf2t::GuestStore8(base_, address, value);
  }
  void Half(uint32_t address, uint16_t value) { Byte(address, uint8_t(value >> 8)), Byte(address + 1, uint8_t(value)); }

 private:
  uint8_t* base_;
  std::vector<std::pair<uint32_t, uint8_t>> kept_;
};

void SetOption(bool on) { (void)ssf2t::Settings().match_end_music_fade.Set(rex::SettingLayer::kRuntime, on); }

void Music(PPCContext& ctx, uint8_t* base, PPCFunc* port, PPCFunc* original) {
  if (g_without_port) return original(ctx, base);
  const bool used = fade::g_state.result_used;
  const fade::Stage stage = fade::g_state.stage;
  port(ctx, base);
  if (Has(Defect::kPendingResult)) fade::g_state.result_used = used;
  if (Has(Defect::kReusedVoice)) fade::g_state.stage = stage;
}

template <typename G>
void SoundQueue(PPCContext& ctx, uint8_t* base, PPCFunc* port, PPCFunc* original) {
  if (g_without_port) return original(ctx, base);
  const ssf2t::netplay::GuestMemory memory{base};
  const uint32_t fight = memory.U32(G::Fight::kFightWork);
  const uint32_t first_wins = fight + kFighterBlock[0] + ssf2t::netplay::kRoundWinsOffset;
  const uint32_t second_wins = fight + kFighterBlock[1] + ssf2t::netplay::kRoundWinsOffset;
  const bool draw = int8_t(memory.U8(fight + work::kRoundWinner)) < 0;
  const bool shown = ssf2t::RoundResultShown<G>(memory);
  if (g_off_at >= 0 && shown && ssf2t::FramesSinceResult<G>(memory) >= g_off_at) SetOption(false), g_off_at = -1;
  const bool option = ssf2t::Settings().match_end_music_fade.Get();
  Disguise disguise{base};
  if (shown && !draw && (Has(Defect::kAnyKo) || (Has(Defect::kFirstRound) && memory.U16(fight + work::kRound) == 1))) {
    disguise.Byte(first_wins, 100);
  }
  if (shown && draw && Has(Defect::kDrawGoesOn)) disguise.Half(fight + work::kLastRound, 0x8000);
  if (shown && !draw && Has(Defect::kNoTimeOver) && memory.U8(fight + kTimeOver) != 0) {
    disguise.Byte(first_wins, 0), disguise.Byte(second_wins, 0);
  }
  if (Has(Defect::kTraining) && memory.U8(G::Fight::kGameMode) == kTraining) disguise.Byte(G::Fight::kGameMode, kLocalMatch);
  if (Has(Defect::kSpeculative) && g_in_rollback_scene && shown) disguise.Half(fight + work::kTimer, 0);
  if (Has(Defect::kOffIgnored) && g_began_off) SetOption(true);
  if (Has(Defect::kStaleVoice) && fade::g_state.stage != fade::Stage::kIdle) {
    fade::g_state.music = fade::CurrentMusic<G>(base);
  }
  if (Has(Defect::kResidue)) fade::g_state.result_used |= g_stuck_result |= fade::g_state.result_used;
  if (Has(Defect::kLostCut) && !option) fade::g_state.cut_held = false;
  const fade::Stage before = fade::g_state.stage;
  port(ctx, base);
  g_fades += before != fade::Stage::kFading && fade::g_state.stage == fade::Stage::kFading;
  if (Has(Defect::kOffIgnored)) SetOption(option);
  if (Has(Defect::kGameplay) && fade::g_state.stage == fade::Stage::kFading) {
    const uint32_t x = fight + kFighterBlock[0] + kX;
    ssf2t::GuestStoreBE16(base, x, uint16_t(memory.U16(x) + 1));
  }
}

}  // namespace

#define FADE_HOOK(name) \
  REX_HOOK_RAW(name) { Music(ctx, base, Port_##name, __imp__##name); }
#define EFFECTS_GATE(name)                                                   \
  REX_EXTERN(__imp__##name);                                                 \
  REX_HOOK_RAW(name) {                                                       \
    if (ssf2t::netplay::SuppressEffects()) ctx.r3.u64 = 0;                   \
    else __imp__##name(ctx, base);                                           \
  }

LEFT_OUT(base013_sub_823E9760)  // achievements
FADE_HOOK(base013_sub_823D4798)
FADE_HOOK(base013_sub_82376908)
FADE_HOOK(base013_sub_823D5B80)
FADE_HOOK(base013_sub_82376B18)
FADE_HOOK(base013_sub_82376D30)
REX_HOOK_RAW(base013_sub_823773B8) {
  SoundQueue<ssf2t::Base013MatchEndFade>(ctx, base, Port_base013_sub_823773B8, __imp__base013_sub_823773B8);
}
REX_HOOK_RAW(base013_sub_823D48B0) { CreateVoice<ssf2t::Base013MatchEndFade>(ctx, base); }
REX_HOOK_RAW(base013_sub_823D4DB0) { DestroyVoice(ctx, base); }
REX_HOOK_RAW(base013_sub_823D4F70) { DestroyVoice(ctx, base); }
REX_HOOK_RAW(base013_sub_823D4E00) { StopSlot(ctx, base); }
REX_HOOK_RAW(base013_sub_823D4E78) { PauseSlot(ctx, base); }
REX_HOOK_RAW(base013_sub_823D5930) { StartSlot(ctx, base); }
REX_HOOK_RAW(base013_sub_823D4ED0) { SetVolume<ssf2t::Base013MatchEndFade>(ctx, base); }
EFFECTS_GATE(base013_sub_8241CC48)

LEFT_OUT(tu023_sub_823E9E98)
FADE_HOOK(tu023_sub_823D4E68)
FADE_HOOK(tu023_sub_823769D8)
FADE_HOOK(tu023_sub_823D6240)
FADE_HOOK(tu023_sub_82376BE8)
FADE_HOOK(tu023_sub_82376E00)
REX_HOOK_RAW(tu023_sub_82377488) {
  SoundQueue<ssf2t::TitleUpdate023MatchEndFade>(ctx, base, Port_tu023_sub_82377488, __imp__tu023_sub_82377488);
}
REX_HOOK_RAW(tu023_sub_823D4F80) { CreateVoice<ssf2t::TitleUpdate023MatchEndFade>(ctx, base); }
REX_HOOK_RAW(tu023_sub_823D5478) { DestroyVoice(ctx, base); }
REX_HOOK_RAW(tu023_sub_823D5638) { DestroyVoice(ctx, base); }
REX_HOOK_RAW(tu023_sub_823D54C8) { StopSlot(ctx, base); }
REX_HOOK_RAW(tu023_sub_823D5540) { PauseSlot(ctx, base); }
REX_HOOK_RAW(tu023_sub_823D5FF0) { StartSlot(ctx, base); }
REX_HOOK_RAW(tu023_sub_823D5598) { SetVolume<ssf2t::TitleUpdate023MatchEndFade>(ctx, base); }
EFFECTS_GATE(tu023_sub_8241D320)

REX_EXTERN(base013_sub_82376E28);
REX_EXTERN(base013_sub_82376908);
REX_EXTERN(base013_sub_82376B18);
REX_EXTERN(base013_sub_82376BF0);
REX_EXTERN(base013_sub_823773B8);
REX_EXTERN(base013_sub_823C6FC0);
REX_EXTERN(base013_sub_823787F8);
REX_EXTERN(base013_sub_82378C70);
REX_EXTERN(base013_sub_8241CC48);
REX_EXTERN(base013_sub_823E90C0);
REX_EXTERN(tu023_sub_82376EF8);
REX_EXTERN(tu023_sub_823769D8);
REX_EXTERN(tu023_sub_82376BE8);
REX_EXTERN(tu023_sub_82376CC0);
REX_EXTERN(tu023_sub_82377488);
REX_EXTERN(tu023_sub_823C75B8);
REX_EXTERN(tu023_sub_823788C8);
REX_EXTERN(tu023_sub_82378D40);
REX_EXTERN(tu023_sub_8241D320);
REX_EXTERN(tu023_sub_823E97F8);

namespace {

struct Sounds {
  const FightBuild& fight;
  PPCFunc *full_volume, *start_queue, *play_music, *stop_music, *pause_music, *run_queue, *restart_match, *create_voice, *destroy_voice,
      *start_slot, *request_music, *leave, *effects_gate, *rollback;
  uint32_t music_slots, current_music, rng;
};
const Sounds kBase013{kFightBase013, __imp__base013_sub_823D4798, base013_sub_82376E28, base013_sub_82376908, base013_sub_82376B18, base013_sub_82376BF0,
                      base013_sub_823773B8, base013_sub_823C6FC0, base013_sub_823D48B0, base013_sub_823D4DB0,
                      base013_sub_823D5930, base013_sub_82378C70, base013_sub_823787F8, base013_sub_8241CC48, base013_sub_823E90C0,
                      ssf2t::Base013MatchEndFade::kMusicSlots,
                      ssf2t::Base013MatchEndFade::kCurrentMusic, ssf2t::netplay::Base013Netplay::kRngState};
const Sounds kTitleUpdate023{kFightTitleUpdate023, __imp__tu023_sub_823D4E68, tu023_sub_82376EF8, tu023_sub_823769D8, tu023_sub_82376BE8,
                             tu023_sub_82376CC0, tu023_sub_82377488, tu023_sub_823C75B8, tu023_sub_823D4F80,
                             tu023_sub_823D5478, tu023_sub_823D5FF0, tu023_sub_82378D40, tu023_sub_823788C8, tu023_sub_8241D320, tu023_sub_823E97F8,
                             ssf2t::TitleUpdate023MatchEndFade::kMusicSlots,
                             ssf2t::TitleUpdate023MatchEndFade::kCurrentMusic, ssf2t::netplay::TitleUpdate023Netplay::kRngState};
const Sounds* g_build = nullptr;

constexpr char kSetup[] = "the scenario is set up";
constexpr char kFades[] = "the stage music fades to silence once the game has decided the match";
constexpr char kTimeFades[] = "a match won when the time runs out fades as well";
constexpr char kStays[] = "a round that is won without ending the match keeps the original music";
constexpr char kDraws[] = "a draw that leads to another round keeps the original music";
constexpr char kOff[] = "with the option Off the music is the original's, frame by frame";
constexpr char kElsewhere[] = "Training, demos, bonus stages and other screens keep the original music";
constexpr char kNext[] = "the next match and the victory music play at full volume, and the next match fades again";
constexpr char kVoice[] = "nothing touches a voice that is not the ended match's music";
constexpr char kRollback[] = "a result that a rollback can still take back does not touch the music, and one fade is one fade";
constexpr char kFight[] = "the fight, its random numbers and its other sounds are the same with the option On and Off";
constexpr char kHeld[] = "a cut held for a match end is still made when the option is turned off before it is final";
constexpr char kAfter[] = "continue, game over and menu music play at their own volume, and leaving stops the music";
constexpr char kPeers[] = "both sides of an online match agree through every rollback, and only a final result fades";

const DefectCase<Defect> kDefects[] = {
    {Defect::kFirstRound, "first-round", {kStays}, {}},
    {Defect::kAnyKo, "any-ko", {kStays, kRollback, kPeers}, {}},
    {Defect::kDrawGoesOn, "draw-goes-on", {kDraws}, {}},
    {Defect::kNoTimeOver, "no-time-over", {kTimeFades}, {}},
    {Defect::kOffIgnored, "off-ignored", {kOff}, {}},
    {Defect::kStaleVoice, "stale-voice", {kVoice}, {}},
    {Defect::kResidue, "residue", {kNext}, {}},
    {Defect::kTraining, "training", {kElsewhere}, {}},
    {Defect::kSpeculative, "speculative", {kRollback, kPeers}, {}},
    {Defect::kGameplay, "gameplay", {kFight, kPeers}, {}},
    {Defect::kLostCut, "lost-cut", {kHeld}, {}},
    {Defect::kPendingResult, "pending-result", {kAfter}, {}},
    {Defect::kReusedVoice, "reused-voice", {kVoice, kNext}, {}},
};
const DefectCase<Defect>* g_case = nullptr;
int g_baseline_failures = 0;

uint8_t* g_base = nullptr;
std::string Describe() {
  const char* defect = g_case ? g_case->name : nullptr;
  return g_build == &kBase013 ? DescribeFade<ssf2t::Base013MatchEndFade>(g_base, defect, g_defective)
                              : DescribeFade<ssf2t::TitleUpdate023MatchEndFade>(g_base, defect, g_defective);
}

enum class End { kFirstWins, kSecondWins, kDoubleKo, kFirstOnTime, kSecondOnTime, kEvenOnTime, kPunch, kThrow, kBlocked, kSuper };
constexpr const char* kEndNames[] = {"player 1 wins", "player 2 wins", "double KO", "player 1 wins on time", "player 2 wins on time",
                                     "even on time", "a punch", "a throw", "a blocked fireball", "a super"};

struct Match {
  uint8_t mode = kLocalMatch;
  uint8_t style = kRemix;
  uint8_t first = kRyu, second = kKen;
  bool cpu_second = false;
  int to_beat = 1;  // wins that do not end the match yet
};

struct Sample {
  uint16_t phase = 0, step = 0;
  float heard = 0;
  uint32_t effects = 0;  // what the fight asked for besides music, up to here
  uint64_t fight = 0;
};
using Track = std::vector<Sample>;

enum class Decision { kNone, kNextRound, kMatchOver };
struct Round {
  Track track;
  Decision decision = Decision::kNone;
};

uint64_t Hash(const uint8_t* bytes, size_t count, uint64_t hash) {
  for (uint64_t word = 0; count >= sizeof word; bytes += sizeof word, count -= sizeof word) {
    std::memcpy(&word, bytes, sizeof word);
    hash = (hash ^ word) * 0x100000001B3ull;
  }
  for (size_t i = 0; i < count; ++i) hash = (hash ^ bytes[i]) * 0x100000001B3ull;
  return hash;
}

struct Arena : FightArena {
  const Sounds& sounds;
  Match match{};
  uint32_t effects = 0;
  bool replaying = false;
  bool settle = false;      // the fighters do not take their time to fall or to pose
  bool fast_music = false;  // the round ends with the music of low health, which the game cuts

  Arena(const Sounds& build, PPCContext& guest_ctx, uint8_t* guest_base)
      : FightArena{build.fight, guest_ctx, guest_base}, sounds(build) {}

  std::string Where(const std::string& what) const {
    return std::string(fight.name) + (match.style == kRemix ? " Remix" : " Classic") + ", mode " + std::to_string(match.mode) +
           ", fighters " + std::to_string(match.first) + " and " + std::to_string(match.second) + ", " +
           std::to_string(match.to_beat + 1) + " wins: " + what;
  }
  void Scene(const std::string& what) const { SetCrashScene(Where(what)); }

  uint16_t Phase() const { return Half(block + kFightPhase); }
  uint16_t Step() const { return Half(block + kFightStep); }
  uint32_t Slot(uint32_t music) const { return sounds.music_slots + music * ssf2t::kMusicSlotBytes; }
  uint32_t CurrentSlot() const { return Slot(Word(sounds.current_music)); }
  uint32_t Wins(int side) const { return Fighter(side) + ssf2t::netplay::kRoundWinsOffset; }

  float Heard() const {
    const uint32_t music = Word(sounds.current_music), slot = Slot(music);
    if (music >= g_volume.size() || Word(slot + ssf2t::kMusicSlotVoice) == 0) return 0;
    return Byte(slot + ssf2t::kMusicSlotPlaying) != 0 && Byte(slot + ssf2t::kMusicSlotPaused) == 0 ? g_volume[music] / g_full_volume : 0;
  }

  void Play(uint32_t music) const { Call(sounds.play_music, {music}); }
  // The game's own requests, which its sound queue serves.
  void Request(uint32_t music) const {
    Half(Variable(0x83CD52CE), uint16_t(music));
    Call(sounds.request_music);
  }
  void Leave() const { Call(sounds.leave); }

  void MeasureFullVolume() const {
    const uint32_t current = Word(sounds.current_music);
    const PPCContext saved = ctx;
    Word(sounds.current_music, kStageMusic);
    ctx.r1.u32 -= 0x200;
    sounds.full_volume(ctx, base);
    g_full_volume = float(ctx.f1.f64);
    ctx = saved;
    Word(sounds.current_music, current);
    Expect(g_full_volume > 0, kSetup, "the volume of the music");
  }

  // The game's own queue without its sound effects, which have no voices here.
  void RunQueue() {
    const uint32_t entries = Variable(0x83CD4058), last = Half(Variable(0x83CD4050));
    for (uint32_t at = Half(Variable(0x83CD204C)); at != last; at = (at + 1) & 0xFF) {
      const uint32_t command = entries + at * 16 + 2;
      const uint16_t value = Half(command);
      if ((value & 0xFF00) == 0x5000 || (value & 0xFF00) == 0xFF00) continue;
      effects = (effects ^ value) * 16777619u;
      Half(command, 0xFF13);
    }
    Call(sounds.run_queue);
  }

  void Tick() {
    if (replaying) return;
    g_now += kFrameSeconds;
    RunQueue();
    SetCrashState(g_describe());
  }

  Sample Look() const {
    const uint64_t state = Hash(At(block), 0x10000, 0xCBF29CE484222325ull);
    return {Phase(), Step(), Heard(), effects, Hash(At(sounds.rng), ssf2t::netplay::kRngStateBytes, state)};
  }

  Sample Frame(uint16_t first = 0, uint16_t second = 0) {
    Half(block + kPadWord[0], first), Half(block + kPadWord[1], second);
    Byte(block + kFastMusic, fast_music);
    if (settle && Phase() == kFighting && Byte(block + work::kRoundWinner) != 0) {
      for (int side = 0; side < 2; ++side) Byte(Fighter(side) + kSettled, 1);
    }
    Call(fight.step);
    Tick();
    return Look();
  }

  // Frames of a screen that is not a fight in progress: only the sound goes on.
  Track Rest(int frames) {
    Track track;
    for (int i = 0; i < frames; ++i) Tick(), track.push_back(Look());
    return track;
  }

  void Begin(const Match& chosen, bool option) {
    Restart();
    fade::g_state.stage = fade::Stage::kIdle;
    fade::g_state.cut_held = fade::g_state.result_used = g_stuck_result = g_touched_no_voice = false;
    fade::g_seconds = TestSeconds;
    g_volume.fill(0.0f);
    g_began_off = !option;
    g_off_at = -1;
    g_reused_voice = 0;
    effects = 0;
    match = chosen;
    SetOption(option);
    Expect(ssf2t::Settings().match_end_music_fade.Get() == option, kSetup, "the option is written");
    Scene("the start of the match");
    Call(sounds.start_queue);
    for (uint32_t music = 1; music < ssf2t::kMusicSlotCount; ++music) {
      Word(Slot(music) + kSlotData, 1);
      Word(Slot(music) + kSlotName, 0x10000 + music);
    }
    Word(fight.game_state, block);
    Call(fight.seed, {1, 0, 0});
    Byte(fight.style, match.style);
    Byte(fight.mode, match.mode);
    const bool alone = match.mode == kArcade && match.cpu_second;
    Byte(block + kSidesInPlay, alone ? 1 : 3);
    Byte(block + kDifficulty, 3);
    const std::array fighters{match.first, match.second};
    for (int side = 0; side < 2; ++side) {
      const bool human = side == 0 || !match.cpu_second;
      Byte(Fighter(side) + kSide, uint8_t(side));
      Byte(Fighter(side) + kCharacter, Seat(fighters[size_t(side)]));
      Byte(Fighter(side) + kHumanFlag, human);
      Byte(Fighter(side) + kJoined, human);
      Half(Fighter(side) + kOpponent, uint16_t(kFighterBlock[1 - side]));
      Byte(Fighter(side) + kHidden, fighters[size_t(side)] == kAkuma);
    }
    LoadFighters();
    Call(fight.enter_fight);
    for (int side = 0; side < 2; ++side) {
      if (fighters[size_t(side)] == kAkuma) SeatAkuma(side);
    }
    Half(block + kSubPhase, 4);
    Call(fight.step);
    Half(block + work::kRound, 0);
    for (int side = 0; side < 2; ++side) Byte(Wins(side), 0);
  }

  // FightArena's start of a round, with the sound of each frame.
  bool PlayIntro() {
    Call(fight.seed, {1, 0, 0});
    Half(block + kFightPhase, 6);
    Half(block + kFightStep, 0);
    for (int i = 0; i < 1000 && Phase() < kFighting; ++i) {
      if (Phase() == kRoundIntro && Step() == kWaitsForTheEntrance) Byte(block + kEntrance, 0);
      Frame();
    }
    return Phase() == kFighting;
  }

  bool StartNextRound() {
    Scene("the start of round " + std::to_string(Half(block + work::kRound) + 1));
    settle = fast_music = false;
    Half(block + kSubPhase, 4);
    for (const uint32_t flag : {kRoundOver, work::kRoundWinner, kDrawKind, kTimeOver, kFastMusic}) Byte(block + flag, 0);
    const uint16_t round = Half(block + work::kRound);
    const bool ready = PlayIntro();
    MeasureFullVolume();
    Half(block + work::kRound, round);
    Half(block + ssf2t::netplay::kWinsToBeatOffset, uint16_t(match.to_beat));
    Half(block + work::kLastRound, uint16_t(match.to_beat * 2 + 1));
    for (int side = 0; side < 2; ++side) Byte(Fighter(side) + kSettled, 0);
    Expect(ready, kSetup, Where("a round that starts"));
    return ready;
  }

  void Rematch() {
    Scene("Restart Match");
    Word(Variable(0x83C133A0), match.first), Word(Variable(0x83C1339C), match.second);
    Byte(Variable(0x83C13398), 1), Byte(Variable(0x83C13397), 1);  // both are players
    Call(sounds.restart_match);
  }

  void PlaceTogether(int gap) const {
    Half(Fighter(0) + kX, uint16_t(640 - gap / 2));
    Half(Fighter(1) + kX, uint16_t(640 + gap / 2));
  }

  void Finish(End end) {
    constexpr uint16_t kHeavyPunch = 0x40;
    const auto health = [this](int first, int second) {
      Half(Fighter(0) + kHealth, uint16_t(first)), Half(Fighter(1) + kHealth, uint16_t(second));
    };
    const auto out_of_time = [this] { Byte(block + kClock, 0), Byte(block + kClockTicks, 1); };
    switch (end) {
      case End::kFirstWins: return health(kFullHealth, -1);
      case End::kSecondWins: return health(-1, 100);
      case End::kDoubleKo: return health(-1, -1);
      case End::kFirstOnTime: return health(90, 30), out_of_time();
      case End::kSecondOnTime: return health(30, 90), out_of_time();
      case End::kEvenOnTime: return health(60, 60), out_of_time();
      default: break;
    }
    // The one who stands still has nothing left, so whatever reaches him ends the round.
    health(kFullHealth, 0);
    const std::vector<Input> fireball{{kDown, 3}, {kDown | kRight, 3}, {kRight, 2}, {kRight | kHeavyPunch, 3}, {0, 90}};
    std::vector<Input> inputs = fireball;
    int gap = 120;
    if (end == End::kPunch) inputs = {{kHeavyPunch, 3}, {0, 40}}, gap = 45;
    if (end == End::kThrow) inputs = {{kRight | kHeavyPunch, 2}, {0, 60}}, gap = 32;
    if (end == End::kSuper) inputs.insert(inputs.begin(), {{kDown, 3}, {kDown | kRight, 3}, {kRight, 2}});
    // Behind a low guard only a throw or a special move can end it.
    const uint16_t other = end == End::kThrow || end == End::kBlocked ? uint16_t(kDown | kRight) : uint16_t(0);
    constexpr uint8_t kFullMeter = 0x30;
    for (int i = 0; i < 8; ++i) {
      for (int frame = 0; frame < 10; ++frame) Frame(0, other);
      PlaceTogether(gap);
      if (end == End::kSuper) Byte(Fighter(0) + kMeter, kFullMeter);
      for (const Input& input : inputs) {
        for (int frame = 0; frame < input.frames; ++frame) {
          Frame(input.pad, other);
          if (Byte(block + work::kRoundWinner) == 0) continue;
          Expect(end != End::kSuper || Byte(Fighter(0) + kMeter) < kFullMeter, kSetup, Where("a super that uses the meter"));
          return;
        }
      }
    }
    Expect(false, kSetup, Where(std::string("a round that ends with ") + kEndNames[size_t(end)]));
  }

  // From the end of the fighting until the game itself has chosen what comes next.
  Round PlayOut(const std::function<void(const Sample&)>& each = {}) {
    Round round;
    for (int i = 0; i < 1500; ++i) {
      if (i >= 240) settle = true;
      round.track.push_back(Frame());
      if (each) each(round.track.back());
      if (Half(block + kSubPhase) == kMatchOverScreen || Phase() == kMatchOverPhase) round.decision = Decision::kMatchOver;
      if (Half(block + kSubPhase) == work::kFightScreen && Phase() == kNextRoundPhase) round.decision = Decision::kNextRound;
      if (round.decision != Decision::kNone) return round;
    }
    Expect(false, kSetup, Where("a round the game decides, stopped in phase " + std::to_string(Phase()) + " step " + std::to_string(Step())));
    return round;
  }

  Round PlayRound(End end, bool low_health_music = false) {
    if (!StartNextRound()) return {};
    if (Heard() == 0) Play(kStageMusic);
    Expect(Heard() == 1.0f, kSetup, Where("the stage music"));
    Scene(std::string("a round that ends with ") + kEndNames[size_t(end)]);
    Finish(end);
    fast_music = low_health_music;
    return PlayOut();
  }

  // The first frames of the last round of a match, so that its winner ends it.
  void ToTheLastRound(End end) const {
    const bool draw = end == End::kDoubleKo || end == End::kEvenOnTime;
    Half(block + work::kRound, uint16_t(draw ? match.to_beat * 2 + 1 : match.to_beat * 2));
    for (int side = 0; side < 2; ++side) Byte(Wins(side), uint8_t(match.to_beat));
  }
};

bool Shown(const Sample& sample) { return sample.phase == work::kRoundResultPhase && sample.step >= work::kWinnerShownStep; }

bool AllHeard(const Track& track, float level) {
  return !track.empty() && std::ranges::all_of(track, [level](const Sample& sample) { return sample.heard == level; });
}

std::optional<size_t> ResultFrame(const Track& track) {
  const auto shown = std::ranges::find_if(track, [](const Sample& sample) {
    return sample.phase == work::kRoundResultPhase && sample.step >= work::kWinnerShownStep;
  });
  return shown == track.end() ? std::nullopt : std::optional(size_t(shown - track.begin()));
}

// The curve, worked out here on its own: full until the result is final, then down with the square of the time left.
std::string FadeProblem(const Track& track, size_t result) {
  constexpr double kWait = 9, kFrames = 90;
  char text[128];
  const auto wanted = [&](double frame) {
    const double left = 1.0 - std::clamp((frame - double(result) - kWait) / kFrames, 0.0, 1.0);
    return left * left;
  };
  float last = 1.0f;
  for (size_t i = result; i < track.size(); ++i) {
    const float heard = track[i].heard;
    const bool on_curve = heard <= wanted(double(i) - 3) + 0.001 && heard >= wanted(double(i) + 1) - 0.001;
    if (on_curve && heard <= last) {
      last = heard;
      continue;
    }
    std::snprintf(text, sizeof text, "volume %.3f after %.3f, %d frames from the result, wanted about %.3f", heard, last,
                  int(i) - int(result), wanted(double(i)));
    return text;
  }
  if (track.empty() || track.back().heard != 0.0f) return "the music never ended";
  return {};
}

void ExpectFade(const Arena& arena, const Round& round, const char* check, const std::string& what) {
  const auto result = ResultFrame(round.track);
  Expect(round.decision == Decision::kMatchOver && result, kSetup, arena.Where(what + " ends the match"));
  if (round.decision != Decision::kMatchOver || !result) return;
  const std::string problem = FadeProblem(round.track, *result);
  Expect(problem.empty(), check, arena.Where(what + ": " + problem));
}

std::string FirstDifference(const Track& one, const Track& other, bool whole) {
  for (size_t i = 0; i < std::min(one.size(), other.size()); ++i) {
    const bool same = whole ? one[i].fight == other[i].fight && one[i].effects == other[i].effects : one[i].heard == other[i].heard;
    if (same) continue;
    char text[160];
    std::snprintf(text, sizeof text, "frame %zu in phase %d step %d: volume %.3f and %.3f, sounds %08X and %08X", i, one[i].phase,
                  one[i].step, one[i].heard, other[i].heard, one[i].effects, other[i].effects);
    return text;
  }
  return one.size() == other.size() && !one.empty() ? "" : "the tracks end apart";
}

// The same scenario with the port's hooks and without them.
void ExpectOriginal(Arena& arena, const Match& match, bool option, const char* check, const std::string& what,
                    const std::function<Track()>& play) {
  arena.Begin(match, option);
  const Track with_port = play();
  g_without_port = true;
  arena.Begin(match, option);
  const Track original = play();
  g_without_port = false;
  const std::string difference = FirstDifference(with_port, original, false);
  Expect(difference.empty(), check, arena.Where(what + (option ? ", On" : ", Off") + ": " + difference));
}

Round LastRound(Arena& arena, const Match& match, bool option, End end, bool fast_music = false) {
  arena.Begin(match, option);
  arena.ToTheLastRound(end);
  return arena.PlayRound(end, fast_music);
}

void TestEnds(Arena& arena) {
  std::printf("the last round, ended in every way\n");
  for (const End end : {End::kFirstWins, End::kSecondWins, End::kDoubleKo, End::kEvenOnTime, End::kPunch, End::kThrow, End::kBlocked,
                        End::kSuper, End::kFirstOnTime, End::kSecondOnTime}) {
    const bool on_time = end == End::kFirstOnTime || end == End::kSecondOnTime;
    for (const bool fast_music : {false, true}) {
      const Round round = LastRound(arena, {}, true, end, fast_music);
      ExpectFade(arena, round, on_time ? kTimeFades : kFades,
                 std::string(kEndNames[size_t(end)]) + (fast_music ? ", low health music" : ""));
    }
  }
}

void TestMatches(Arena& arena) {
  std::printf("whole matches, round by round\n");
  struct Story {
    int to_beat;
    std::vector<End> rounds;
  };
  const Story stories[] = {
      {0, {End::kFirstWins}},
      {1, {End::kFirstWins, End::kFirstWins}},
      {1, {End::kSecondWins, End::kFirstWins, End::kSecondWins}},
      {1, {End::kDoubleKo, End::kFirstWins, End::kFirstWins}},
      {1, {End::kEvenOnTime, End::kFirstOnTime, End::kSecondWins, End::kDoubleKo}},
      {2, {End::kFirstWins, End::kSecondWins, End::kFirstWins, End::kSecondWins, End::kFirstWins}},
  };
  for (const Story& story : stories) {
    for (const bool fast_music : {false, true}) {
      const Match match{.to_beat = story.to_beat};
      const auto play = [&](std::vector<Round>& rounds) {
        Track track;
        for (const End end : story.rounds) {
          rounds.push_back(arena.PlayRound(end, fast_music));
          track.insert(track.end(), rounds.back().track.begin(), rounds.back().track.end());
          if (rounds.back().decision != Decision::kNextRound) break;
        }
        return track;
      };
      std::vector<Round> rounds[2];
      for (const bool port : {false, true}) {
        g_without_port = !port;
        arena.Begin(match, true);
        play(rounds[port]);
      }
      g_without_port = false;
      const std::string name = std::to_string(story.rounds.size()) + " rounds" + (fast_music ? ", low health music" : "");
      Expect(rounds[0].size() == story.rounds.size() && rounds[1].size() == story.rounds.size(), kSetup, arena.Where(name));
      for (size_t i = 0; i < std::min(rounds[0].size(), rounds[1].size()); ++i) {
        const Round& round = rounds[1][i];
        const std::string what = name + ", round " + std::to_string(i + 1) + ", " + kEndNames[size_t(story.rounds[i])];
        if (round.decision == Decision::kMatchOver) {
          const bool on_time = story.rounds[i] == End::kFirstOnTime || story.rounds[i] == End::kSecondOnTime;
          ExpectFade(arena, round, on_time ? kTimeFades : kFades, what);
          continue;
        }
        const bool draw = story.rounds[i] == End::kDoubleKo || story.rounds[i] == End::kEvenOnTime;
        const std::string difference = FirstDifference(round.track, rounds[0][i].track, false);
        Expect(difference.empty(), draw ? kDraws : kStays, arena.Where(what + ": " + difference));
        if (!fast_music) {
          Expect(!round.track.empty() && round.track.back().heard == 1.0f, draw ? kDraws : kStays, arena.Where(what + ": the music at full volume"));
        }
      }
    }
  }
}

void TestModes(Arena& arena) {
  std::printf("the modes with matches\n");
  const Match matches[] = {{.mode = kArcade, .cpu_second = true},
                           {.mode = kArcade, .style = kClassic, .cpu_second = true},
                           {.mode = kArcade, .second = kAkuma, .cpu_second = true},
                           {.mode = kLocalMatch, .style = kClassic, .first = kGuile, .second = kZangief},
                           {.mode = kOnline, .first = kChunLi, .second = kRyu},
                           {.mode = kOnline, .style = kClassic}};
  for (const Match& match : matches) {
    for (const End end : {End::kFirstWins, End::kSecondWins}) {
      ExpectFade(arena, LastRound(arena, match, true, end), kFades, kEndNames[size_t(end)]);
    }
  }
}

void TestOff(Arena& arena) {
  std::printf("the option Off\n");
  for (const End end : {End::kFirstWins, End::kSecondOnTime, End::kDoubleKo}) {
    for (const bool fast_music : {false, true}) {
      ExpectOriginal(arena, {}, false, kOff, kEndNames[size_t(end)], [&] {
        arena.ToTheLastRound(end);
        Track track = arena.PlayRound(end, fast_music).track;
        const auto result = ResultFrame(track);
        if (g_without_port) {
          Expect(result && track.back().heard == (fast_music ? 0.0f : 1.0f), kSetup, arena.Where("the original music"));
          if (fast_music && result && *result + 10 < track.size()) {
            Expect(track[*result + 10].heard == 0.0f, kSetup, arena.Where("the original cut, at once"));
          }
        }
        return track;
      });
    }
  }
}

void TestElsewhere(Arena& arena) {
  std::printf("Training, demos, bonus stages and other screens\n");
  // These never reach the result of a match by themselves, so its state is put there.
  const auto show_result = [&arena] {
    if (!arena.StartNextRound()) return false;
    arena.Play(kStageMusic);
    arena.Half(arena.block + work::kRound, 2);
    arena.Byte(arena.block + work::kRoundWinner, 1);
    arena.Byte(arena.Wins(0), 2);
    arena.Half(arena.block + kFightPhase, work::kRoundResultPhase);
    arena.Half(arena.block + kFightStep, work::kWinnerShownStep);
    arena.Half(arena.block + work::kTimer, 60);
    return true;
  };
  struct Place {
    const char* name;
    Match match;
    uint32_t address;  // in the fight's work object
    uint16_t value;
    bool half;
  };
  const Place places[] = {{"Training", {.mode = kTraining}, 0, 0, false},
                          {"a demo", {.mode = kArcade, .cpu_second = true}, work::kAttract, 1, false},
                          {"a bonus stage", {.mode = kArcade, .cpu_second = true}, work::kBonusStage, 1, false},
                          {"another screen", {}, work::kScreen, kMatchOverScreen, true},
                          {"another phase", {}, work::kPhase, 14, true}};
  for (const Place& place : places) {
    ExpectOriginal(arena, place.match, true, kElsewhere, place.name, [&] {
      if (!show_result()) return Track{};
      if (place.address != 0) {
        place.half ? arena.Half(arena.block + place.address, place.value)
                   : arena.Byte(arena.block + place.address, uint8_t(place.value));
      }
      const Track track = arena.Rest(150);
      Expect(track.back().heard == 1.0f, place.match.mode == kTraining ? kElsewhere : kSetup, arena.Where(place.name));
      return track;
    });
  }
  arena.Begin({}, true);
  if (show_result()) {
    Expect(arena.Rest(150).back().heard == 0.0f, kSetup, arena.Where("the same state in a match does fade"));
  }
}

void TestNextMatch(Arena& arena) {
  std::printf("the victory music, rematches and new music during a fade\n");
  const auto full = [&arena](const Track& track) {
    return std::ranges::all_of(track, [](const Sample& sample) { return sample.heard == 1.0f; }) &&
           arena.Heard() == 1.0f;
  };
  arena.Begin({.to_beat = 0}, true);
  for (int rematch = 0; rematch < 10; ++rematch) {
    const std::string name = "match " + std::to_string(rematch + 1);
    const Round round = arena.PlayRound(rematch % 2 == 0 ? End::kFirstWins : End::kSecondWins, rematch % 3 == 2);
    ExpectFade(arena, round, rematch == 0 ? kFades : kNext, name);
    if (rematch % 2 == 0) {
      arena.Play(kVictoryMusic);
      Expect(full(arena.Rest(100)), kNext, arena.Where(name + ", the victory music"));
    }
    arena.Rematch();
    arena.Play(rematch % 4 < 2 ? kStageMusic : kOtherStageMusic);
    Expect(full(arena.Rest(100)), kNext, arena.Where(name + ", the music of the next one"));
  }

  struct Interruption {
    const char* name;
    std::function<void()> act;
  };
  const Interruption interruptions[] = {
      {"a rematch", [&] { arena.Rematch(), arena.Play(kStageMusic); }},
      {"the same music again", [&] { arena.Play(arena.Word(arena.sounds.current_music)); }},
      {"another music", [&] { arena.Play(kOtherStageMusic); }},
      {"the way to a menu", [&] { arena.Call(arena.sounds.stop_music), arena.Play(kVictoryMusic); }},
  };
  for (const Interruption& interruption : interruptions) {
    arena.Begin({}, true);
    arena.ToTheLastRound(End::kFirstWins);
    if (!arena.StartNextRound()) return;
    arena.ToTheLastRound(End::kFirstWins);
    arena.Play(kStageMusic);
    arena.Finish(End::kFirstWins);
    arena.settle = true;
    float before = 1.0f;
    for (int i = 0; i < 700 && before > 0.4f; ++i) before = arena.Frame().heard;
    Expect(before > 0.3f && before <= 0.4f, kSetup, arena.Where(std::string(interruption.name) + " in the middle of a fade"));
    interruption.act();
    Expect(full(arena.Rest(150)), kNext, arena.Where(std::string(interruption.name) + " in the middle of a fade"));
  }
}

bool ToMiddleOfFade(Arena& arena, const char* name) {
  arena.Begin({}, true);
  if (!arena.StartNextRound()) return false;
  arena.ToTheLastRound(End::kFirstWins);
  arena.Play(kStageMusic);
  arena.Finish(End::kFirstWins);
  arena.settle = true;
  float heard = 1.0f;
  for (int i = 0; i < 700 && heard > 0.5f; ++i) heard = arena.Frame().heard;
  const bool ready = heard > 0.4f && heard <= 0.5f;
  Expect(ready, kSetup, arena.Where(name));
  return ready;
}

void TestVoices(Arena& arena) {
  std::printf("a voice that goes away or is replaced, a pause\n");
  if (ToMiddleOfFade(arena, "a voice replaced in the middle of a fade")) {
    const uint32_t slot = arena.CurrentSlot();
    arena.Call(arena.sounds.destroy_voice, {slot});
    arena.Call(arena.sounds.create_voice, {slot, 1});
    arena.Call(arena.sounds.start_slot, {slot});
    const Track track = arena.Rest(150);
    Expect(std::ranges::all_of(track, [](const Sample& sample) { return sample.heard == 1.0f; }), kVoice,
           arena.Where("a new voice in the same slot"));
  }
  if (ToMiddleOfFade(arena, "a voice destroyed in the middle of a fade")) {
    arena.Call(arena.sounds.destroy_voice, {arena.CurrentSlot()});
    const int changes = g_volume_changes;
    arena.Rest(150);
    Expect(!g_touched_no_voice && g_volume_changes == changes, kVoice, arena.Where("a slot without a voice"));
  }
  if (ToMiddleOfFade(arena, "a pause in the middle of a fade")) {
    const float before = arena.Heard();
    arena.Call(arena.sounds.pause_music, {1});
    const Track paused = arena.Rest(120);
    Expect(std::ranges::all_of(paused, [](const Sample& sample) { return sample.heard == 0.0f; }), kSetup, arena.Where("a pause"));
    arena.Call(arena.sounds.pause_music, {0});
    const Track after = arena.Rest(100);
    Expect(after.front().heard <= before && after.front().heard > before - 0.1f && after.back().heard == 0.0f, kFades,
           arena.Where("the fade goes on where the pause found it"));
  }
  if (ToMiddleOfFade(arena, "a new voice at the address of the old one")) {
    const uint32_t slot = arena.CurrentSlot(), voice = arena.Word(slot + ssf2t::kMusicSlotVoice);
    arena.Call(arena.sounds.destroy_voice, {slot});
    g_reused_voice = voice;
    arena.Play(arena.Word(arena.sounds.current_music));  // the fight has changed it to the one of low health
    Expect(arena.Word(arena.CurrentSlot() + ssf2t::kMusicSlotVoice) == voice && arena.CurrentSlot() == slot, kSetup,
           arena.Where("the voice comes back at the same address"));
    Expect(AllHeard(arena.Rest(150), 1.0f), kVoice, arena.Where("the same address for new music"));
  }
}

using Moment = std::vector<uint8_t>;

// The game's own save and load of a fight, as the port's online matches use them. They leave the sound alone.
class Rollback {
 public:
  explicit Rollback(Arena& arena) : arena_(arena) {
    const ssf2t::netplay::GuestCalls calls{arena.sounds.rollback, arena.fight.step};
    if (&arena.sounds == &kBase013) {
      game_ = std::make_unique<ssf2t::netplay::GuestSimulation<ssf2t::netplay::Base013Netplay>>(arena.ctx, arena.base, calls);
    } else {
      game_ = std::make_unique<ssf2t::netplay::GuestSimulation<ssf2t::netplay::TitleUpdate023Netplay>>(arena.ctx, arena.base, calls);
    }
  }

  bool Save(Moment& out) const {
    if (arena_.Word(arena_.fight.boot_buffer) == 1) {  // no buffer yet since the game's boot
      arena_.Word(arena_.fight.boot_buffer, g_heap.next);
      g_heap.next += ssf2t::netplay::kArenaSaveSize;
    }
    return OnOwnStack([&] { return game_->Save(out); });
  }
  Moment Save() const {
    Moment moment;
    Expect(Save(moment), kSetup, arena_.Where("a saved fight"));
    return moment;
  }
  bool Load(const Moment& moment) const {
    return OnOwnStack([&] { return game_->Load(moment); });
  }
  void GoBackTo(const Moment& moment) const { Expect(Load(moment), kSetup, arena_.Where("a loaded fight")); }

 private:
  template <typename Work>
  bool OnOwnStack(Work&& work) const {
    const PPCContext saved = arena_.ctx;
    arena_.ctx.r1.u32 -= 0x200;
    const bool done = work();
    arena_.ctx = saved;
    return done;
  }

  Arena& arena_;
  std::unique_ptr<ssf2t::netplay::Simulation> game_;
};

void TestRollback(Arena& arena) {
  std::printf("results a rollback takes back, and frames played again\n");
  g_in_rollback_scene = true;
  const Rollback rollback(arena);
  const auto to_result = [&] {
    if (!arena.StartNextRound()) return false;
    arena.ToTheLastRound(End::kFirstWins);
    arena.Play(kStageMusic);
    arena.Finish(End::kFirstWins);
    arena.settle = true;
    return true;
  };
  constexpr int kDepth = int(ssf2t::netplay::RollbackConfig{}.max_rollback);

  for (const bool fast_music : {false, true}) {
    // The result came from a wrong guess about the other player: the rival had won this round, and it is not the last.
    arena.Begin({.mode = kOnline}, true);
    if (!to_result()) break;
    arena.Byte(arena.Wins(1), 0);
    arena.fast_music = fast_music;
    std::vector<Moment> moments;
    int shown = 0;
    float quietest = 1.0f;
    for (int i = 0; i < 900 && shown < kDepth; ++i) {
      moments.push_back(rollback.Save());
      if (moments.size() > size_t(kDepth)) moments.erase(moments.begin());
      const Sample sample = arena.Frame();
      shown += sample.phase == work::kRoundResultPhase && sample.step >= work::kWinnerShownStep;
      quietest = std::min(quietest, sample.heard);
    }
    Expect(shown == kDepth, kSetup, arena.Where("a guessed result"));
    Expect(quietest == 1.0f, kRollback, arena.Where("the music while the result is a guess"));
    rollback.GoBackTo(moments.front());
    arena.Byte(arena.Wins(0), 0);
    arena.fast_music = false;
    arena.replaying = true;
    for (int i = 0; i < kDepth; ++i) arena.Frame();
    arena.replaying = false;
    const Round round = arena.PlayOut();
    const float wanted = fast_music ? 0.0f : 1.0f;  // the cut the game asked for before the rollback is the original's
    Expect(round.decision == Decision::kNextRound && !round.track.empty() && round.track.back().heard == wanted, kRollback,
           arena.Where("the corrected round goes on with its music"));
  }

  arena.Begin({.mode = kOnline}, true);
  if (to_result()) {
    Track track;
    std::vector<Moment> moments;
    int from_result = -1;
    Decision decision = Decision::kNone;
    for (int i = 0; i < 1200 && decision == Decision::kNone; ++i) {
      moments.push_back(rollback.Save());
      if (moments.size() > size_t(kDepth)) moments.erase(moments.begin());
      track.push_back(arena.Frame());
      from_result += from_result >= 0 || (track.back().phase == work::kRoundResultPhase && track.back().step >= work::kWinnerShownStep);
      if (from_result >= 0 && from_result % 11 == 5 && moments.size() == size_t(kDepth) &&
          track.back().phase == work::kRoundResultPhase) {
        rollback.GoBackTo(moments.front());
        arena.replaying = true;
        for (int frame = 0; frame < kDepth; ++frame) moments[size_t(frame)] = rollback.Save(), arena.Frame();
        arena.replaying = false;
      }
      if (arena.Phase() == kMatchOverPhase || arena.Half(arena.block + kSubPhase) == kMatchOverScreen) decision = Decision::kMatchOver;
    }
    const auto result = ResultFrame(track);
    Expect(decision == Decision::kMatchOver && result, kSetup, arena.Where("a match end full of rollbacks"));
    const std::string problem = result ? FadeProblem(track, *result) : "no result";
    Expect(problem.empty(), kRollback, arena.Where("one fade through every rollback: " + problem));
  }

  arena.Begin({.mode = kOnline}, true);
  if (arena.StartNextRound()) {
    arena.ToTheLastRound(End::kFirstWins);
    arena.Play(kStageMusic);
    const Moment fighting = rollback.Save();
    arena.Finish(End::kFirstWins);
    arena.settle = arena.fast_music = true;
    int shown = 0;
    for (int i = 0; i < 900 && shown < 4; ++i) shown += Shown(arena.Frame());
    Expect(shown == 4, kSetup, arena.Where("a result that is about to vanish"));
    arena.Rest(16);  // the queue serves the cut while the result's timers stand still
    rollback.GoBackTo(fighting);
    arena.settle = arena.fast_music = false;
    Track after;
    for (int i = 0; i < 120; ++i) after.push_back(arena.Frame());
    Expect(AllHeard(after, 1.0f), kRollback, arena.Where("the fight goes on with its music"));
    arena.Finish(End::kSecondWins);
    const Round round = arena.PlayOut();
    const std::string problem = ResultFrame(round.track) ? FadeProblem(round.track, *ResultFrame(round.track)) : "no result";
    Expect(round.decision == Decision::kMatchOver && problem.empty(), kRollback,
           arena.Where("another result afterwards: " + problem));
  }
  g_in_rollback_scene = false;
}

void TestFight(Arena& arena) {
  std::printf("the fight itself, On against Off\n");
  const Match matches[] = {{}, {.mode = kOnline}, {.mode = kArcade, .cpu_second = true}};
  for (const Match& match : matches) {
    for (const End end : {End::kFirstWins, End::kDoubleKo}) {
      const Round on = LastRound(arena, match, true, end), off = LastRound(arena, match, false, end);
      const std::string difference = FirstDifference(on.track, off.track, true);
      Expect(difference.empty() && on.decision == off.decision, kFight, arena.Where(std::string(kEndNames[size_t(end)]) + ": " + difference));
    }
  }
}

void TestHeld(Arena& arena) {
  std::printf("the option turned Off while the cut waits for the result to be final\n");
  for (const int at : {0, 1, 4, 8, ssf2t::kFinalResultFrames}) {
    const auto run = [&arena, at](bool port) {
      g_without_port = !port;
      arena.Begin({}, true);
      arena.ToTheLastRound(End::kFirstWins);
      if (port) g_off_at = at;
      g_destroyed = 0;
      const Round round = arena.PlayRound(End::kFirstWins, true);
      g_without_port = false;
      return std::pair{round.track, g_destroyed};
    };
    const auto [original, original_destroyed] = run(false);
    const auto [track, destroyed] = run(true);
    const auto result = ResultFrame(track);
    Expect(original_destroyed > 0 && !original.empty() && original.back().heard == 0.0f, kSetup,
           arena.Where("the original cut"));
    Expect(result && *result + 12 < track.size() && track[*result + 12].heard == 0.0f && destroyed == original_destroyed,
           kHeld, arena.Where("Off " + std::to_string(at) + " frames into the result, voices freed " + std::to_string(destroyed)));
  }

  arena.Begin({}, true);
  if (arena.StartNextRound()) {
    arena.ToTheLastRound(End::kFirstWins);
    arena.Play(kStageMusic);
    arena.Finish(End::kFirstWins);
    arena.settle = arena.fast_music = true;
    int shown = 0;
    for (int i = 0; i < 900 && shown < 4; ++i) shown += Shown(arena.Frame());
    arena.Rest(16);
    SetOption(false);
    arena.Play(kVictoryMusic);
    Expect(AllHeard(arena.PlayOut().track, 1.0f), kHeld, arena.Where("new music while the cut waits"));
  }

  arena.Begin({}, true);
  if (!arena.StartNextRound()) return;
  arena.ToTheLastRound(End::kFirstWins);
  arena.Play(kStageMusic);
  arena.Finish(End::kFirstWins);
  arena.settle = arena.fast_music = true;
  const Round round = arena.PlayOut([](const Sample& sample) {
    if (sample.heard <= 0.5f && sample.heard > 0.0f) SetOption(false);
  });
  const std::string problem = ResultFrame(round.track) ? FadeProblem(round.track, *ResultFrame(round.track)) : "no result";
  Expect(!ssf2t::Settings().match_end_music_fade.Get(), kSetup, arena.Where("Off in the middle of a fade"));
  Expect(problem.empty(), kHeld, arena.Where("a fade that had begun ends: " + problem));
  SetOption(true);
  arena.Rematch();
  arena.Play(kStageMusic);
  arena.ToTheLastRound(End::kFirstWins);
  ExpectFade(arena, arena.PlayRound(End::kFirstWins, true), kNext, "On again in the next match");
}

constexpr uint32_t kContinueMusic = 55, kGameOverMusic = 57, kMenuMusic = 51;

// The requested music once the queue has served it.
bool PlaysAlone(Arena& arena, uint32_t music) {
  arena.Request(music);
  arena.Rest(30);
  return arena.Word(arena.sounds.current_music) == music && AllHeard(arena.Rest(100), 1.0f);
}

bool Leaves(Arena& arena) {
  arena.Leave();
  arena.Rest(30);
  return AllHeard(arena.Rest(100), 0.0f);
}

// A fight under way, with the music of its stage.
bool ToFight(Arena& arena, const Match& match) {
  arena.Begin(match, true);
  if (!arena.StartNextRound()) return false;
  arena.ToTheLastRound(End::kFirstWins);
  arena.Play(kStageMusic);
  return true;
}

void TestAfter(Arena& arena) {
  std::printf("Continue, Game Over, leaving and disconnections\n");
  const Match arcade{.mode = kArcade, .cpu_second = true};
  // How long the Continue counts before Game Over; -1 is a Continue that is accepted.
  for (const int counts : {-1, 0, 600}) {
    const std::string name = counts < 0 ? "Continue accepted" : counts == 0 ? "Continue refused" : "Continue timed out";
    ExpectFade(arena, LastRound(arena, arcade, true, End::kSecondWins), kFades, name);
    Expect(PlaysAlone(arena, kContinueMusic), kAfter, arena.Where(name + ", the Continue music"));
    if (counts < 0) {
      arena.Play(kStageMusic);
      arena.ToTheLastRound(End::kSecondWins);
      ExpectFade(arena, arena.PlayRound(End::kSecondWins), kNext, name + ", the fight after it");
      continue;
    }
    arena.Rest(counts);
    Expect(PlaysAlone(arena, kGameOverMusic), kAfter, arena.Where(name + ", the Game Over music"));
    arena.Play(kStageMusic);
    Expect(AllHeard(arena.Rest(100), 1.0f), kAfter, arena.Where(name + ", the next stage music"));
  }

  if (ToMiddleOfFade(arena, "leaving in the middle of a fade")) {
    Expect(Leaves(arena) && PlaysAlone(arena, kMenuMusic), kAfter, arena.Where("leaving in the middle of a fade"));
  }
  if (ToMiddleOfFade(arena, "a disconnection in the middle of a fade")) {
    const float before = arena.Heard();
    g_now += 5.0;
    const float after = arena.Rest(1).front().heard;
    Expect(after <= before && after > before - 0.03f, kAfter,
           arena.Where("a disconnection holds the fade, " + std::to_string(before) + " then " + std::to_string(after)));
    Expect(arena.Rest(200).back().heard == 0.0f && Leaves(arena), kAfter, arena.Where("and it ends afterwards"));
  }

  if (ToMiddleOfFade(arena, "the Continue music in the middle of a fade")) {
    Expect(PlaysAlone(arena, kContinueMusic), kAfter, arena.Where("the Continue music in the middle of a fade"));
  }
  if (ToFight(arena, {})) {
    Expect(Leaves(arena) && PlaysAlone(arena, kMenuMusic), kAfter, arena.Where("leaving during the fight"));
    arena.Play(kStageMusic);
    ExpectFade(arena, arena.PlayRound(End::kFirstWins), kNext, "the fight after leaving one");
  }
  if (ToFight(arena, {.mode = kOnline})) {
    g_now += 5.0;
    Track track;
    for (int i = 0; i < 10; ++i) track.push_back(arena.Frame());
    Expect(AllHeard(track, 1.0f) && Leaves(arena), kAfter, arena.Where("a disconnection before the result"));
  }
  if (ToFight(arena, {})) {
    arena.Finish(End::kFirstWins);
    arena.settle = arena.fast_music = true;
    int shown = 0;
    for (int i = 0; i < 900 && shown < 4; ++i) shown += Shown(arena.Frame());
    arena.Leave();
    arena.Request(kMenuMusic);
    arena.Rest(40);
    Expect(AllHeard(arena.PlayOut().track, 1.0f), kAfter, arena.Where("the menu, while a cut was waiting"));
  }
}

constexpr uint16_t kHeavyPunch = 0x40, kVeto = 0x8000;  // kVeto: the other side had won this round

// One side of an online match on the game's own frame step, saved and replayed by the real rollback core.
struct FightSide final : ssf2t::netplay::Simulation {
  Arena& arena;
  const Rollback rollback;
  int frame = 0;
  int place_at = -1, settle_from = 0;
  int replayed_commands = 0;
  Track track;  // the frames as they were first run, which are the ones shown
  std::map<int, uint32_t> checks;
  int speculative_ko = -1;  // the frame watched for a KO that was only predicted
  bool saw_ko = false;

  explicit FightSide(Arena& game) : arena(game), rollback(game) {}

  bool Save(std::vector<uint8_t>& out) override {
    if (!rollback.Save(moment_)) return false;
    out.resize(sizeof frame + moment_.size());
    std::memcpy(out.data(), &frame, sizeof frame);
    std::ranges::copy(moment_, out.begin() + sizeof frame);
    return true;
  }
  bool Load(const std::vector<uint8_t>& in) override {
    std::memcpy(&frame, in.data(), sizeof frame);
    return rollback.Load({in.begin() + sizeof frame, in.end()});
  }
  bool Advance(const ssf2t::netplay::InputWord (&inputs)[ssf2t::netplay::kPlayers], bool replay) override {
    for (int side = 0; side < 2; ++side) arena.Half(arena.block + kPadWord[side], uint16_t(inputs[side] & ~kVeto));
    arena.Byte(arena.block + kFastMusic, 0);
    if (inputs[1] & kVeto) arena.Byte(arena.Wins(0), 0);
    if (frame == place_at) arena.PlaceTogether(45);
    if (frame >= settle_from && arena.Phase() == kFighting && arena.Byte(arena.block + work::kRoundWinner) != 0) {
      for (int side = 0; side < 2; ++side) arena.Byte(arena.Fighter(side) + kSettled, 1);
    }
    const uint32_t queued = arena.Variable(0x83CD4050);
    const uint16_t before = arena.Half(queued);
    ssf2t::netplay::SetSuppressEffects(replay);
    arena.Call(arena.fight.step);
    if (arena.Call(arena.sounds.effects_gate) != 0) arena.RunQueue();
    ssf2t::netplay::SetSuppressEffects(false);
    if (replay) {
      replayed_commands += arena.Half(queued) != before;
    } else {
      track.push_back(arena.Look());
      if (frame == speculative_ko) saw_ko = arena.Byte(arena.block + work::kRoundWinner) != 0;
    }
    ++frame;
    return true;
  }
  uint32_t Checksum() override {
    const uint64_t hash = arena.Look().fight;
    return checks[frame] = uint32_t(hash ^ (hash >> 32));
  }

 private:
  Moment moment_;
};

struct Script {
  int punch = 10, guard = -1, second = -1, veto = -1;

  uint16_t Word(int side, int frame) const {
    const bool late = second >= 0 && frame > second + 40 && (frame / 7) % 2 != 0;
    uint16_t word = late ? kUp : 0;
    if (side == 0 && ((frame >= punch && frame < punch + 3) || (second >= 0 && frame >= second && frame < second + 3))) {
      word = kHeavyPunch;
    }
    if (side == 1 && guard >= 0 && frame >= guard && frame < second - 30) word = uint16_t(kDown | kRight);
    if (side == 1 && veto >= 0 && frame >= veto) word |= kVeto;
    return word;
  }
};

struct Line {
  int latency = 1;
  int loss = 0;    // percent of the ticks in which nothing arrives
  int outage = 0;  // ticks without anything, from the middle of the fade
};

struct Played {
  Track track;
  std::map<int, uint32_t> checks;
  int confirmed = 0, depth = 0, stalls = 0, fades = 0, replayed_commands = 0;
  bool saw_ko = false;
};

// The fight of an online match from where both sides begin it: the other one has nothing left to lose.
bool OpenPeers(Arena& arena) {
  if (!ToFight(arena, {.mode = kOnline})) return false;
  arena.Half(arena.Fighter(0) + kHealth, uint16_t(kFullHealth));
  arena.Half(arena.Fighter(1) + kHealth, 0);
  arena.PlaceTogether(45);
  return true;
}

// The first frame with a winner, or -1; `until_result` goes on to the frame the result shows.
int Lands(Arena& arena, const Rollback& rollback, const Moment& start, const Script& script, bool until_result) {
  rollback.GoBackTo(start);
  ssf2t::netplay::SetSuppressEffects(true);
  int found = -1;
  for (int frame = 0; frame < (until_result ? 2000 : 60) && found < 0; ++frame) {
    for (int side = 0; side < 2; ++side) arena.Half(arena.block + kPadWord[side], script.Word(side, frame));
    arena.Byte(arena.block + kFastMusic, 0);
    if (frame >= script.punch + 240 && arena.Phase() == kFighting && arena.Byte(arena.block + work::kRoundWinner) != 0) {
      for (int side = 0; side < 2; ++side) arena.Byte(arena.Fighter(side) + kSettled, 1);
    }
    arena.Call(arena.fight.step);
    const bool hit = until_result ? arena.Phase() == work::kRoundResultPhase && arena.Step() >= work::kWinnerShownStep
                                  : arena.Byte(arena.block + work::kRoundWinner) != 0;
    if (hit) found = frame;
  }
  ssf2t::netplay::SetSuppressEffects(false);
  rollback.GoBackTo(start);
  return found;
}

Played PlaySide(Arena& arena, int local, bool option, const Script& script, const Line& line, int ko_frame) {
  Played played;
  if (!OpenPeers(arena)) return played;
  SetOption(option);
  FightSide side(arena);
  side.place_at = script.second - 1;
  side.settle_from = (script.second >= 0 ? script.second : script.punch) + 240;
  side.speculative_ko = ko_frame;
  ssf2t::netplay::RollbackCore core(side, {local, 0, ssf2t::netplay::kMaxRollback, 30, 0});
  if (!core.Start()) return played;
  g_fades = 0;
  uint32_t random = 12345;
  int end = 4000, outage_from = -1;
  size_t seen = 0;
  // The other side waits as this one does: both only go on while they are heard.
  struct Side {
    int made = 0, heard = 0;  // inputs of its own, and of the other
  };
  Side peer;
  std::vector<Side> peers, ours;  // after each tick
  for (int tick = 0; tick < 6000 && int(core.current_frame()) < end; ++tick) {
    g_now += kFrameSeconds;
    random = random * 1103515245u + 12345u;
    const bool lost = int((random >> 16) % 100) < line.loss || (outage_from >= 0 && tick >= outage_from && tick < outage_from + line.outage);
    const bool hears = !lost && tick >= line.latency;
    if (hears) {
      const Side& then = peers[size_t(tick - line.latency)];
      std::vector<ssf2t::netplay::InputWord> words;
      const int from = int(core.remote_wanted());
      for (int f = from; f < then.made && words.size() < ssf2t::netplay::kWindow; ++f) {
        words.push_back(script.Word(1 - local, f));
      }
      core.OnRemoteInputs(ssf2t::netplay::Frame(from), words.data(), words.size());
      core.OnPeerWanted(ssf2t::netplay::Frame(then.heard));
      peer.heard = std::max(peer.heard, ours[size_t(tick - line.latency)].made);
    }
    if (peer.made - peer.heard < int(ssf2t::netplay::kMaxRollback)) ++peer.made;
    peers.push_back(peer);
    if (core.Tick(script.Word(local, int(core.current_frame()))) == ssf2t::netplay::TickStatus::kFault) break;
    ours.push_back({int(core.local_next()), int(core.remote_wanted())});
    for (; seen < side.track.size(); ++seen) {
      if (end == 4000 && Shown(side.track[seen])) end = int(core.current_frame()) + 160, outage_from = tick + 20;
    }
  }
  played = {side.track,
            side.checks,
            int(core.confirmed_frame()),
            int(core.stats().max_depth),
            int(core.stats().stalls),
            g_fades,
            side.replayed_commands,
            side.saw_ko};
  Expect(end < 4000, kSetup, arena.Where("a result between the two sides"));
  Expect(int(core.current_frame()) >= end, kSetup,
         arena.Where("a match that goes on after the losses, stopped at frame " + std::to_string(core.current_frame())));
  SetOption(true);
  return played;
}

// One fade, from the final result, that never drops at once; with Off the music is left alone.
std::string PeerProblem(const Played& played, bool option) {
  if (played.replayed_commands != 0) return "a replayed frame queued a sound";
  if (!option) return AllHeard(played.track, 1.0f) && played.fades == 0 ? "" : "the music changed with the option Off";
  const auto result = ResultFrame(played.track);
  if (!result) return "no result";
  float last = 1.0f;
  for (size_t i = 0; i < played.track.size(); ++i) {
    const float heard = played.track[i].heard;
    if (i < *result + ssf2t::kFinalResultFrames && heard != 1.0f) return "faded before the result was final";
    if (heard > last || last - heard > 0.14f) return "a jump to " + std::to_string(heard) + " at " + std::to_string(i);
    last = heard;
  }
  if (last != 0.0f) return "the music never ended";
  return played.fades == 1 ? "" : std::to_string(played.fades) + " fades";
}

bool SameGame(const Played& one, const Played& other) {
  int compared = 0;
  for (const auto& [frame, value] : one.checks) {
    const auto found = other.checks.find(frame);
    if (frame > std::min(one.confirmed, other.confirmed) || found == other.checks.end()) continue;
    if (found->second != value) return false;
    ++compared;
  }
  return compared > 5;
}

void TestPeers(Arena& arena) {
  std::printf("two sides of an online match over the rollback core\n");
  if (!OpenPeers(arena)) return;
  const Rollback rollback(arena);
  const Moment start = rollback.Save();
  Script script;
  const int lands = Lands(arena, rollback, start, script, false);
  int guard = -1;
  for (int from = lands; from >= 0 && from > lands - 5 && guard < 0; --from) {
    Script blocked = script;
    blocked.guard = from, blocked.second = 10000;
    if (Lands(arena, rollback, start, blocked, false) < 0) guard = from;
  }
  Expect(lands > 0 && guard >= 0, kSetup, arena.Where("a punch that a late low guard stops"));
  if (lands <= 0 || guard < 0) return;

  Script fight = script;
  fight.guard = guard, fight.second = lands + 80;
  const Line lines[] = {{.latency = 4}, {.latency = 1}, {.latency = 8}, {.latency = 4, .loss = 30, .outage = 90}};
  g_in_rollback_scene = true;
  for (const Line& line : lines) {
    const bool all = line.latency == 4 && line.outage == 0;
    const std::string name = "latency " + std::to_string(line.latency) + (line.outage ? ", losses" : "");
    std::vector<std::pair<bool, Played>> sides[2];
    for (const int local : {0, 1}) {
      for (const bool option : {true, false}) {
        if (!all && option != (local == 0)) continue;
        const Played played = PlaySide(arena, local, option, fight, line, lands);
        const std::string problem = PeerProblem(played, option);
        const std::string where = name + ", side " + std::to_string(local) + (option ? " On" : " Off");
        Expect(problem.empty(), kPeers, arena.Where(where + ": " + problem));
        if (line.outage == 0) {
          Expect(played.depth == line.latency, kSetup, arena.Where(where + ", " + std::to_string(played.depth) + " frames back"));
          if (local == 0) Expect(played.saw_ko == (guard + line.latency > lands), kSetup, arena.Where(where + ", a predicted KO"));
        } else {
          Expect(played.stalls > 45, kSetup, arena.Where(where + ", a simulation that waits"));
        }
        sides[local].push_back({option, played});
      }
    }
    for (const auto& [first_option, first] : sides[0]) {
      for (const auto& [second_option, second] : sides[1]) {
        Expect(SameGame(first, second), kPeers, arena.Where(name + ": the two sides ended in different games"));
      }
    }
  }

  // The result shows, and then the other side's inputs say that it had won this round.
  Script veto = script;
  veto.veto = Lands(arena, rollback, start, script, true);
  Expect(veto.veto > 0, kSetup, arena.Where("a result to take back"));
  for (const int latency : {8, 4, 1}) {
    if (veto.veto <= 0) continue;
    const Played played = PlaySide(arena, 0, true, veto, {.latency = latency}, -1);
    Expect(AllHeard(played.track, 1.0f) && played.fades == 0 && played.depth == latency, kPeers,
           arena.Where("a result taken back after " + std::to_string(latency) + " frames"));
  }
  g_in_rollback_scene = false;
}

void RunTests(Arena& arena) {
  TestEnds(arena);
  TestMatches(arena);
  TestModes(arena);
  TestOff(arena);
  TestElsewhere(arena);
  TestNextMatch(arena);
  TestVoices(arena);
  TestRollback(arena);
  TestHeld(arena);
  TestAfter(arena);
  TestPeers(arena);
  TestFight(arena);
}

void HarnessEntry(PPCContext& __restrict ctx, uint8_t* base) {
  g_base = base;
  g_describe = Describe;
  Arena arena(*g_build, ctx, base);
  SetCrashScene("the game's boot");
  if (!arena.Boot()) {
    Expect(false, kSetup, "the game's boot");
    return;
  }
  RunTests(arena);
  if (g_case) {
    g_baseline_failures = std::exchange(g_failures, 0);
    std::printf("with the defect %s\n", g_case->name);
    g_failed.clear();
    g_checks = 0;
    g_defective = true;
    g_defect = g_case->defect;
    RunTests(arena);
  }
}

}  // namespace

int main(int argc, char** argv) {
  NoCrashDialogs();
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
  const fs::path game = fs::path(SSF2T_SOURCE_DIR) / "game/extracted";
  const bool update = g_build->fight.guest == ssf2t::GuestVersion::kTitleUpdate023;
  if (!GameFilesAreHere(game, update)) {
    std::printf("not run: the game files are not on this machine\n");
    return 77;
  }
  FailIfStuck(std::chrono::seconds(540));
  SetCrashScene("the start of the runtime");
  KeepCrashScene();

  HeadlessApp app("ssf2t_match_end_fade_tests");
  if (!app.Start() || !rex::ppc::AddRecompiledCode(REX_RECOMPILED_CODE())) return SetupFailed("runtime modules");
  if (!rex::GetSettingsRegistry().Register(ssf2t::Settings())) return SetupFailed("the port's settings");
  const fs::path install = rex::platform::GetExecutableFolder() / "match-end-fade-tmp" /
                           (mode + "-" + (option.empty() ? "none" : option.substr(option.find('=') + 1)));
  if (!MakeInstall(game, install, update)) return SetupFailed("a copy of the game's executable");
  if (!RunHarness(g_build->fight.guest, HarnessEntry, install)) return SetupFailed("the title did not load");
  rex::GetSettingsRegistry().Unregister(ssf2t::Settings());
  const bool clean = app.Shutdown() == 0;

  std::printf("%s: %d checks, %d failures\n", mode.c_str(), g_checks, g_failures);
  if (!clean) return SetupFailed("the app did not shut down cleanly");
  return Verdict(g_case, g_baseline_failures);
}
