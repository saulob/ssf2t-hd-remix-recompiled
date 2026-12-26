// Bug report SSF2-CJUTR7 on a recompiled image: Character Select with its music and sounds. The game's own entry, tick and
// cursor take the pads and ask for the sounds, and its queue, loader and XAudio play them with the port's hooks into an
// output in memory. The menu around the select is a stand-in. Exits 77 without the game files.
// Run: ssf2t_select_audio_tests base013|tu023 [stress|two-processors|leave] [--defect=<name in kDefects>]

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <complex>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <map>
#include <numbers>
#include <random>
#include <span>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#if !defined(_WIN32)
#include <sched.h>
#endif

#include <rex/kernel/runtime_settings.h>
#include <rex/platform/file.h>
#include <rex/ppc/hook.h>
#include <rex/settings_registry.h>

#include "crash_scene.h"
#define SSF2T_ARENA_HEARS_MUSIC
#define SSF2T_ARENA_GAME_HEAP
#include "fight_arena.h"
#include "audio_progress.h"
#include "capture_audio.h"
#include "character/evil_ryu_audio.h"
#include "character/fighter_identity.h"
#include "character/host_rollback.h"
#include "character/secret_select.h"
#include "character/ultra_fighters.h"
#include "character/ultra_navigation.h"
#include "character/versus_cpu.h"
#include "character/violent_ken_audio.h"
#include "fight_area.h"
#include "match_end_fade.h"
#include "match_end_fade_sound.h"
#include "port_settings.h"
#include "sound_voices.h"

// The port's hooks that the test calls or a defect changes. The others are linked as they are.
#pragma push_macro("REX_HOOK_RAW")
#undef REX_HOOK_RAW
#define REX_HOOK_RAW(name) static void Port_##name(PPCContext& __restrict ctx, uint8_t* base)
#include "../src/audio_pass_hook.cpp"
#include "../src/sound_voices_hook.cpp"
#pragma pop_macro("REX_HOOK_RAW")

namespace fs = std::filesystem;
namespace character = ssf2t::character;
using character::FighterIdentity;
using namespace ssf2t::test;
using namespace ssf2t::test::sound;

namespace ssf2t::character {

SecretCells SecretCellsFor(uint8_t) { return {true, true, true}; }
bool UltraFightersEnabled() { return true; }
VersusCpuOpponent& GlobalVersusCpu() {
  static VersusCpuOpponent opponent;
  return opponent;
}

}  // namespace ssf2t::character

namespace {

enum class Defect {
  kNone,
  kMixerStands,
  kWrongVoice,
  kVoiceLost,
  kPlayedTwice,
  kSidesSwapped,
  kMusicRestarts,
  kMusicStays,
  kRepeatedPeriod,
  kSilence,
  kLostPeriod,
  kPassPerMeeting,
  kCellChanged,
  kDrainsUnheard,
};
Defect g_defect = Defect::kNone;
bool Has(Defect defect) { return g_defect == defect; }

constexpr uint32_t kCursorSound = 66, kConfirmSound = 67;
constexpr uint32_t kSelectMusic = 52, kVersusMusic = 53;
constexpr int kLeftPan = -31, kRightPan = 31;

struct Asked {
  uint32_t sound;
  int side;  // -1 with any other pan
  bool operator==(const Asked&) const = default;
};
struct Started {
  uint32_t sound;
  size_t at;  // the frame of the tape
  bool first_ever = false;
};
std::vector<Asked> g_asked;
std::vector<Started> g_started;
size_t g_tape_frames = 0;
bool g_serving = false;  // the sound files come from memory
bool g_leaving = false;
std::atomic<bool> g_mixer_stands{false};
size_t g_effects_started = 0;                 // since the boot
std::atomic<uint64_t> g_meetings{0};          // arrivals of the mixer's threads at its barrier
std::atomic<uint32_t> g_meetings_a_pass{0};   // arrivals that make one pass

void QueueSound(PPCContext& ctx, uint8_t* base, PPCFunc* original);
void StartVoice(PPCContext& ctx, uint8_t* base, PPCFunc* original);
void EndMusic(PPCContext& ctx, uint8_t* base, PPCFunc* original) {
  if (!(Has(Defect::kMusicStays) && g_leaving)) original(ctx, base);
}
void EndPass(PPCContext& ctx, uint8_t* base, PPCFunc* port, uint32_t first_meeting) {
  while (g_mixer_stands) rex::kernel::KernelThread::SleepFor(std::chrono::milliseconds(1));
  const uint32_t stages = *ssf2t::GuestHost(base, ctx.r3.u32 + 128);
  g_meetings_a_pass = ssf2t::LoadBE32(base, ctx.r3.u32 + ssf2t::kAudioThreadCount) * (1 + stages);
  ++g_meetings;
  const bool later = uint32_t(ctx.lr) != first_meeting;
  port(ctx, base);
  if (Has(Defect::kPassPerMeeting) && later) ssf2t::g_audio_progress.Pass(ssf2t::AudioClockMs());
}
void RunInsteadOfTheGame(PPCContext& ctx, uint8_t* base);

}  // namespace

#define WATCHED(name, watcher, original) \
  REX_EXTERN(__imp__##name);             \
  REX_HOOK_RAW(name) { watcher(ctx, base, original); }
#define PORT_HOOK(name) \
  REX_HOOK_RAW(name) { Port_##name(ctx, base); }
#define SOUND_FILE(open, read, close)                                                                  \
  REX_EXTERN(__imp__##open);                                                                           \
  REX_EXTERN(__imp__##read);                                                                           \
  REX_EXTERN(__imp__##close);                                                                          \
  REX_HOOK_RAW(open) { if (g_serving) ServeOpen(ctx, base); else __imp__##open(ctx, base); }           \
  REX_HOOK_RAW(read) { if (g_serving) ServeRead(ctx, base); else __imp__##read(ctx, base); }           \
  REX_HOOK_RAW(close) { if (g_serving) ServeClose(ctx); else __imp__##close(ctx, base); }

LEFT_OUT(base013_sub_823E9760)  // achievements
LEFT_OUT(base013_sub_821837B0)  // the scene's background
LEFT_OUT(base013_sub_82176668)
LEFT_OUT(base013_sub_8237C358)  // the queue of drawn objects
WATCHED(base013_sub_823782B0, QueueSound, __imp__base013_sub_823782B0)
WATCHED(base013_sub_839CAF60, StartVoice, __imp__base013_sub_839CAF60)
WATCHED(base013_sub_823D4E00, EndMusic, __imp__base013_sub_823D4E00)
WATCHED(base013_sub_823D4DB0, EndMusic, __imp__base013_sub_823D4DB0)
REX_HOOK_RAW(base013_sub_839CB4B8) {
  EndPass(ctx, base, Port_base013_sub_839CB4B8, ssf2t::Base013AudioPass::kFirstMeetingReturn);
}
PORT_HOOK(base013_sub_823D4ED0)
SOUND_FILE(base013_sub_823F2A18, base013_sub_823F25C8, base013_sub_823F26E8)
REX_HOOK_RAW(base013_sub_823E9478) { RunInsteadOfTheGame(ctx, base); }

LEFT_OUT(tu023_sub_823E9E98)
LEFT_OUT(tu023_sub_821837D0)
LEFT_OUT(tu023_sub_82176688)
LEFT_OUT(tu023_sub_8237C428)
WATCHED(tu023_sub_82378380, QueueSound, __imp__tu023_sub_82378380)
WATCHED(tu023_sub_839CB6C0, StartVoice, __imp__tu023_sub_839CB6C0)
WATCHED(tu023_sub_823D54C8, EndMusic, __imp__tu023_sub_823D54C8)
WATCHED(tu023_sub_823D5478, EndMusic, __imp__tu023_sub_823D5478)
REX_HOOK_RAW(tu023_sub_839CBC70) {
  EndPass(ctx, base, Port_tu023_sub_839CBC70, ssf2t::TitleUpdate023AudioPass::kFirstMeetingReturn);
}
PORT_HOOK(tu023_sub_823D5598)
SOUND_FILE(tu023_sub_823F3188, tu023_sub_823F2D38, tu023_sub_823F2E58)
REX_HOOK_RAW(tu023_sub_823E9BB0) { RunInsteadOfTheGame(ctx, base); }

REX_EXTERN(base013_sub_8223DF78);
REX_EXTERN(base013_sub_82246D38);
REX_EXTERN(base013_sub_8232DF78);
REX_EXTERN(base013_sub_823D4858);
REX_EXTERN(base013_sub_823D5D18);
REX_EXTERN(base013_sub_823D4AF0);
REX_EXTERN(base013_sub_823D5020);
REX_EXTERN(base013_sub_823D5300);
REX_EXTERN(base013_sub_82376740);
REX_EXTERN(base013_sub_82376908);
REX_EXTERN(base013_sub_82376B18);
REX_EXTERN(base013_sub_82376E28);
REX_EXTERN(base013_sub_823773B8);
REX_EXTERN(base013_sub_82378C70);
REX_EXTERN(base013_sub_823C6FC0);
REX_EXTERN(tu023_sub_8223E0A8);
REX_EXTERN(tu023_sub_82246D80);
REX_EXTERN(tu023_sub_8232DE58);
REX_EXTERN(tu023_sub_823D4F28);
REX_EXTERN(tu023_sub_823D63D8);
REX_EXTERN(tu023_sub_823D51C0);
REX_EXTERN(tu023_sub_823D56E8);
REX_EXTERN(tu023_sub_823D59C0);
REX_EXTERN(tu023_sub_82376810);
REX_EXTERN(tu023_sub_823769D8);
REX_EXTERN(tu023_sub_82376BE8);
REX_EXTERN(tu023_sub_82376EF8);
REX_EXTERN(tu023_sub_82377488);
REX_EXTERN(tu023_sub_82378D40);
REX_EXTERN(tu023_sub_823C75B8);

namespace {

struct Build {
  const FightBuild& fight;
  PPCFunc *enter, *tick, *cursor;
  PPCFunc *xaudio_init, *load_all, *load_group, *free_group, *quit_audio, *load_stage;
  PPCFunc *load_music, *play_music, *stop_music, *ask_music, *queue_init, *run_queue, *restart_match;
  uint32_t slots, loaded_fighters, fight_active, stage_tables;
};
const Build kBase013{kFightBase013,
                     base013_sub_8223DF78,
                     base013_sub_82246D38,
                     base013_sub_8232DF78,
                     base013_sub_823D4858,
                     base013_sub_823D5D18,
                     base013_sub_823D4AF0,
                     base013_sub_823D5020,
                     base013_sub_823D5300,
                     Port_base013_sub_823B5290,
                     base013_sub_82376740,
                     base013_sub_82376908,
                     base013_sub_82376B18,
                     base013_sub_82378C70,
                     base013_sub_82376E28,
                     base013_sub_823773B8,
                     base013_sub_823C6FC0,
                     ssf2t::Base013SoundVoices::kEffectSlots,
                     ssf2t::Base013SoundVoices::kLoadedFighters,
                     ssf2t::Base013SoundVoices::kFightActive,
                     0x83BE5B34};
const Build kTitleUpdate023{kFightTitleUpdate023,
                            tu023_sub_8223E0A8,
                            tu023_sub_82246D80,
                            tu023_sub_8232DE58,
                            tu023_sub_823D4F28,
                            tu023_sub_823D63D8,
                            tu023_sub_823D51C0,
                            tu023_sub_823D56E8,
                            tu023_sub_823D59C0,
                            Port_tu023_sub_823B52C0,
                            tu023_sub_82376810,
                            tu023_sub_823769D8,
                            tu023_sub_82376BE8,
                            tu023_sub_82378D40,
                            tu023_sub_82376EF8,
                            tu023_sub_82377488,
                            tu023_sub_823C75B8,
                            ssf2t::TitleUpdate023SoundVoices::kEffectSlots,
                            ssf2t::TitleUpdate023SoundVoices::kLoadedFighters,
                            ssf2t::TitleUpdate023SoundVoices::kFightActive,
                            0x83BE5BB4};
const Build* g_build = nullptr;

constexpr uint32_t kQueueTail = 0x83CD4050, kQueueHead = 0x83CD204C, kMusicHere = 0x83CD52CE;
constexpr uint32_t kUi = 0x83CD52B8, kLive = 0x83CA6C9C, kAkumaMark = 0x83C133A8, kGridLayout = 0x83CA290E;
constexpr uint32_t kBootSounds = 352;  // the menu groups the game loads at startup

// Of the select's own block, and of a player in it.
constexpr uint32_t kJoinedSides = 1168;
constexpr uint32_t kSelecting = 898, kLocked = 899, kPad = 912, kLastPad = 914;
constexpr uint32_t kSelectBytes = 0x10000;
constexpr int kLockTicks = 95;
constexpr uint16_t kPunch = 0x10, kKick = 0x100, kDirections = 0xF;

// The select's numbers, which are not those of a fight.
constexpr uint8_t kLeftMystery = 16, kRightMystery = 17, kOnEvilRyu = 18, kOnViolentKen = 19, kOnAkuma = 32;
constexpr int kRows = 3, kColumns = 7;
constexpr uint8_t kGrid[kRows][kColumns] = {
    {kLeftMystery, 0, 1, kOnAkuma, 2, 3, kRightMystery},
    {10, 4, 5, kOnEvilRyu, 6, 7, 9},
    {11, 13, 14, kOnViolentKen, 15, 12, 8},
};

// Every tone has whole cycles in a block of samples, and a lost or repeated period of the mixer turns the phase of each
// music by a fifth of a cycle or more.
constexpr size_t kBlock = 1200;
constexpr int kSelectHz = 440, kVersusHz = 520, kStageHz = 680;
constexpr int kCursorHz = 1600, kConfirmHz = 3200, kOtherHz = 2400;
constexpr int HzOf(uint32_t sound) {
  return sound == kCursorSound ? kCursorHz : sound == kConfirmSound ? kConfirmHz : kOtherHz;
}
constexpr size_t kVoiceSpan = 44 * kWindow;  // longer than a sound and what the output may have queued before it
constexpr int kApart = 24;                   // frames: sounds this far apart leave music alone between them
constexpr int64_t kQueueSlack = 16;          // periods: what two queues of the output hold

constexpr char kSetup[] = "the scenario is set up";
constexpr char kOutput[] = "every sample is finite, nothing clips and the output never waits for the game";
constexpr char kMixer[] = "the mixer makes a period for each one the output plays, and no stall is reported";
constexpr char kOnce[] = "each move asks for the cursor's sound and each confirm for its own, once and on the player's side";
constexpr char kHeard[] = "each sound is heard whole, as itself and on the player's side";
constexpr char kMusic[] = "the music goes on without a gap, a jump or a repeated period";
constexpr char kNothingElse[] = "between the sounds only the music is heard";
constexpr char kFighter[] = "the fighter that locks is the one under the cursor";
constexpr char kSilent[] = "nothing is heard after the select is left";
constexpr char kVoices[] = "selects entered again and again leave no voice or stream behind";
constexpr char kFight[] = "the fight after the select has its music";
constexpr char kQuit[] = "the game closes its sound while the output plays, and nothing of the mixer is left";
constexpr char kClosed[] = "the title ends without a thread that has to be forced";

const DefectCase<Defect> kDefects[] = {
    {Defect::kMixerStands, "mixer-stands-still", {kOutput, kMixer, kHeard, kMusic}, {}},
    {Defect::kWrongVoice, "wrong-voice", {kHeard}, {}},
    {Defect::kVoiceLost, "voice-lost", {kHeard}, {}},
    {Defect::kPlayedTwice, "played-twice", {kOnce}, {}},
    {Defect::kSidesSwapped, "sides-swapped", {kHeard}, {}},
    {Defect::kMusicRestarts, "music-restarts", {kMusic}, {}},
    {Defect::kMusicStays, "music-stays", {kSilent}, {}},
    {Defect::kRepeatedPeriod, "repeated-period", {kMusic}, {}, {kNothingElse, kHeard}, "a jump has every frequency"},
    {Defect::kSilence, "silence", {kMusic, kHeard}, {}},
    {Defect::kLostPeriod, "lost-period", {kMusic}, {}, {kNothingElse, kHeard}, "a jump has every frequency"},
    {Defect::kPassPerMeeting, "passes-per-meeting", {kMixer}, {}},
    {Defect::kCellChanged, "cell-changed-at-confirm", {kFighter}, {}},
    {Defect::kDrainsUnheard, "drains-unheard", {kMixer}, {}, {kHeard}, "what it takes is never heard"},
};
const DefectCase<Defect>* g_case = nullptr;
int g_baseline_failures = 0;

enum class Variant { kAll, kStress, kTwoProcessors, kLeave };
constexpr std::pair<Variant, const char*> kVariants[] = {
    {Variant::kStress, "stress"}, {Variant::kTwoProcessors, "two-processors"}, {Variant::kLeave, "leave"}};
Variant g_variant = Variant::kAll;

std::string Describe() {
  char mixer[96];
  ssf2t::CrashWriter writer(mixer, sizeof mixer);
  ssf2t::WriteAudioProgress(writer, ssf2t::g_audio_progress, ssf2t::AudioClockMs());
  writer.Finish();
  std::string text = "the mixer: " + std::string(mixer) + "; asked for:";
  for (size_t i = g_asked.size() > 8 ? g_asked.size() - 8 : 0; i < g_asked.size(); ++i) {
    text += " " + std::to_string(g_asked[i].sound) + "/" + std::to_string(g_asked[i].side + 1);
  }
  return text + "; started " + std::to_string(g_started.size());
}

void QueueSound(PPCContext& ctx, uint8_t* base, PPCFunc* original) {
  const uint16_t sound = uint16_t(ctx.r4.u32);
  if (sound != kCursorSound && sound != kConfirmSound) return original(ctx, base);
  const int pan = int16_t(ctx.r5.u32);
  g_asked.push_back({sound, pan == kLeftPan ? 0 : pan == kRightPan ? 1 : -1});
  if (Has(Defect::kWrongVoice)) ctx.r4.u64 = sound ^ 1;
  if (Has(Defect::kSidesSwapped)) ctx.r5.s64 = -pan;
  const PPCContext again = ctx;
  original(ctx, base);
  if (Has(Defect::kPlayedTwice)) {
    g_asked.push_back(g_asked.back());
    ctx = again;
    original(ctx, base);
  }
  if (Has(Defect::kMusicRestarts)) {
    const PPCContext after = ctx;
    ctx.r1.u32 -= 0x200;
    g_build->stop_music(ctx, base);
    ctx.r3.u64 = kSelectMusic;
    g_build->play_music(ctx, base);
    ctx = after;
  }
}

void StartVoice(PPCContext& ctx, uint8_t* base, PPCFunc* original) {
  for (uint32_t sound = 0; sound < ssf2t::kEffectSlotCount; ++sound) {
    const uint32_t slot = g_build->slots + sound * ssf2t::kEffectSlotBytes;
    if (ssf2t::LoadBE32(base, slot + ssf2t::kEffectSlotVoice) != ctx.r3.u32) continue;
    g_started.push_back({sound, g_tape_frames, g_effects_started++ == 0});
    if (Has(Defect::kVoiceLost)) return;
    break;
  }
  original(ctx, base);
}

// A tone in one block of a channel.
std::complex<double> ToneAt(const Pcm& pcm, size_t start, int hz, uint32_t channel) {
  static std::map<int, std::array<std::complex<double>, kBlock>> waves;
  auto& wave = waves[hz];
  if (wave[0] == std::complex<double>{}) {
    for (size_t i = 0; i < kBlock; ++i) wave[i] = std::polar(2.0 / double(kBlock), -2.0 * std::numbers::pi * hz * double(i) / kRate);
  }
  std::complex<double> sum{};
  for (size_t i = 0; i < kBlock; ++i) sum += double(pcm.at(start + i, channel)) * wave[i];
  return sum;
}
double Rest(const Pcm& pcm, size_t start, uint32_t channel, double tone) {
  double energy = 0;
  for (size_t i = 0; i < kBlock; ++i) energy += double(pcm.at(start + i, channel)) * pcm.at(start + i, channel);
  return std::sqrt(std::max(0.0, energy / double(kBlock) - tone * tone / 2));
}

struct Stage : FightArena {
  const Build& build;
  rex::apu::IAudioSystem& audio;
  Pcm tape{};
  ssf2t::AudioWatch watch{};
  std::vector<std::string> reported{};
  std::vector<Asked> wanted{};
  std::array<uint16_t, 2> last_pad{};
  std::array<bool, 2> confirmed{};
  uint32_t select = 0;
  uint32_t boot_ui = 0, boot_background = 0;
  uint8_t players = 3;
  bool selecting = false;
  bool device_pulls = true;
  bool fought = false;
  double played = 0;  // periods the frames so far are worth
  double full = 0;    // the level of a tone at full volume
  uint64_t periods = 0, periods_before = 0, passes_before = 0, meetings_before = 0;
  std::atomic<int> stalls{0};
  Pcm last_period{};
  std::string what{};

  Stage(const Build& game, PPCContext& guest_ctx, uint8_t* guest_base, rex::apu::IAudioSystem& output)
      : FightArena{game.fight, guest_ctx, guest_base}, build(game), audio(output) {}

  void Scene(const std::string& name) {
    what = std::string(fight.name) + ", " + name;
    SetCrashScene(what);
    std::printf("%s\n", name.c_str());
  }
  std::string Where(const std::string& more) const { return what + ", " + more; }

  template <typename Work>
  void Loading(Work&& load) {
    g_fight = false, g_serving = true;
    load();
    g_fight = true, g_serving = false;
  }
  void LoadMusic(uint32_t music, int hz) {
    g_archive.music_hz = hz;
    Loading([&] { Call(build.load_music, {music}); });
  }
  void AskForMusic(uint32_t music) {
    Half(Variable(kMusicHere), uint16_t(music));
    Call(build.ask_music);
  }

  uint32_t Player(int side) const { return select + kFighterBlock[side]; }
  bool Joined(int side) const { return (players >> side & 1) != 0; }

  uint8_t On(int side) const {
    if (character::GlobalUltraNavigation().OnEvilRyu(side)) return kOnEvilRyu;
    if (character::GlobalUltraNavigation().OnViolentKen(side)) return kOnViolentKen;
    return Byte(Variable(kLive) + uint32_t(side));
  }
  uint8_t LockedFighter(int side) const {
    if (Byte(Player(side) + kLocked) == 0) return 0xFF;
    if (Byte(Player(side) + kHidden) != 0) return kOnAkuma;
    const uint8_t id = Byte(Player(side) + kCharacter);
    const FighterIdentity identity =
        character::ResolveFighterIdentity(id, false, true, character::RequestedIdentity(side)).identity;
    if (identity == FighterIdentity::kEvilRyu) return kOnEvilRyu;
    return identity == FighterIdentity::kViolentKen ? kOnViolentKen : id;
  }

  // One period of the output, whoever plays it.
  Pcm Period() {
    const auto limit = g_defective && stalls != 0 ? std::chrono::milliseconds(1) : std::chrono::milliseconds(2000);
    if (!WaitUntil([this] { return audio.GetStats().queued_frames >= 4; }, limit)) ++stalls;
    return Capture().Pull(1);
  }
  void Record(Pcm period) {
    ++periods;
    if (Has(Defect::kSilence)) std::ranges::fill(period.samples, 0.0f);
    if (Has(Defect::kLostPeriod) && periods % 60 == 0) return;
    if (Has(Defect::kRepeatedPeriod) && periods % 60 == 0 && last_period.samples.size() == period.samples.size()) {
      period = last_period;
    }
    last_period = period;
    tape.channels = period.channels;
    tape.samples.insert(tape.samples.end(), period.samples.begin(), period.samples.end());
    g_tape_frames = tape.frames();
  }
  void Hear(int count) {
    for (int i = 0; i < count; ++i) Record(Period());
  }

  // The sound of a sixtieth of a second.
  void Sound() {
    Call(build.run_queue);
    SetCrashState(Describe());
    if (std::string line = watch.Frame(ssf2t::g_audio_progress, ssf2t::AudioClockMs()); !line.empty()) {
      reported.push_back(std::move(line));
    }
    if (!device_pulls) return;
    for (played += kRate / 60 / double(kWindow); played >= 1.0; played -= 1.0) Hear(1);
  }

  void TickSelect(const std::array<uint16_t, 2>& pads) {
    for (int side = 0; side < 2; ++side) {
      if (!Joined(side)) continue;
      const uint16_t pressed = uint16_t(pads[size_t(side)] & ~last_pad[size_t(side)]);
      if (!confirmed[size_t(side)] && (pressed & kDirections) != 0) wanted.push_back({kCursorSound, side});
      if (!confirmed[size_t(side)] && (pressed & (kPunch | kKick)) != 0) {
        wanted.push_back({kConfirmSound, side});
        confirmed[size_t(side)] = true;
      }
      Word(Variable(kActiveFighter) + 8, Player(side));
      Half(Player(side) + kPad, pads[size_t(side)]);
      Half(Player(side) + kLastPad, last_pad[size_t(side)]);
      last_pad[size_t(side)] = pads[size_t(side)];
      if (Has(Defect::kCellChanged) && side == 0 && (pressed & (kPunch | kKick)) != 0) {
        Byte(Variable(kLive), Byte(Variable(kLive)) == 1 ? 2 : 1);
      }
      Call(build.tick);
    }
    const uint32_t cursor_object = select + kSelectBytes + 0x800, active = Word(Variable(kActiveFighter));
    for (int side = 0; side < 2; ++side) {
      if (!Joined(side)) continue;
      std::memset(At(cursor_object), 0, 0x100);
      Word(Variable(kActiveFighter), cursor_object);
      Byte(cursor_object + 33, uint8_t(side));
      Call(build.cursor);
      Word(Variable(kActiveFighter), active);
    }
  }

  void Frame(uint16_t first = 0, uint16_t second = 0) {
    if (selecting) TickSelect({first, second});
    Sound();
  }
  void Frames(int count, uint16_t first = 0, uint16_t second = 0) {
    for (int i = 0; i < count; ++i) Frame(first, second);
  }
  void Press(int side, uint16_t pad, int released = 1) {
    Frame(side == 0 ? pad : uint16_t(0), side == 0 ? uint16_t(0) : pad);
    Frames(released);
  }

  void StartTape() {
    tape.samples.clear();
    last_period = {};
    g_tape_frames = 0;
    g_asked.clear(), g_started.clear(), wanted.clear();
    periods_before = periods;
    passes_before = ssf2t::g_audio_progress.passes;
    meetings_before = g_meetings;
  }

  bool Start() {
    Scene("the game's boot");
    if (!Boot()) return false;
    Scene("the start of the sound");
    uint32_t xaudio = 1;
    Loading([&] {
      xaudio = Call(build.xaudio_init);
      Call(build.load_all);
      Call(build.load_group, {kBootSounds});
      Call(build.queue_init);
    });
    select = Call(__imp__MmAllocatePhysicalMemoryEx, {0, kSelectBytes + 0x1000, 4, 0, 0xFFFFFFFF, 0});
    boot_ui = Word(Variable(kUi));
    boot_background = Word(ssf2t::kHdBackground);
    Word(fight.game_state, block);
    return xaudio == 0 && select != 0;
  }

  // Character Select as the game enters it, with a block of its own.
  void Enter(uint8_t mode, uint8_t style, uint8_t sides = 3) {
    std::memset(At(select), 0, kSelectBytes + 0x1000);
    character::ResetHostSelect(character::GlobalUltraNavigation(), character::GlobalHostMoves());
    const uint32_t ui = select + kSelectBytes;
    Word(Variable(kUi), ui);
    Word(ui + 136, ui + 0x400);
    Word(fight.block, select);
    Word(fight.game_state, select);
    Word(ssf2t::kHdBackground, ssf2t::kCharacterSelectBackground);
    Byte(fight.mode, mode);
    Byte(fight.style, style);
    Byte(Variable(kGridLayout), mode != kArcade);
    Byte(build.fight_active, 0);
    players = sides;
    Byte(select + kJoinedSides, sides);
    for (int side = 0; side < 2; ++side) {
      Byte(Player(side) + kSide, uint8_t(side));
      Byte(Player(side) + kSelecting, Joined(side));
      Byte(Variable(kLive) + uint32_t(side), 0);
      Byte(Variable(kAkumaMark) + uint32_t(side), 0);
    }
    last_pad = {}, confirmed = {};
    LoadMusic(kSelectMusic, kSelectHz);
    AskForMusic(kSelectMusic);
    Call(build.enter);
    selecting = true;
    Frames(20);
    StartTape();
  }

  // Back to the menu, which ends the music of the select.
  void Leave() {
    selecting = false;
    g_leaving = true;
    Call(build.stop_music);
    Frames(kApart);
    StartTape();
    Frames(kApart);
    g_leaving = false;
    Expect(tape.Peak() < 1e-5, kSilent, Where("peak " + std::to_string(tape.Peak())));
    CloseSelect();
  }
  void CloseSelect() {
    selecting = false;
    Word(fight.block, block);
    Word(fight.game_state, block);
    Word(Variable(kUi), boot_ui);
    Word(ssf2t::kHdBackground, boot_background);
  }

  void Move(int side, uint16_t direction, int released = 1) { Press(side, direction, released); }
  void MoveTo(int side, uint8_t id) {
    const auto place = [](uint8_t wanted_id) {
      const auto cells = std::span(&kGrid[0][0], kRows * kColumns);
      return int(std::ranges::find(cells, wanted_id) - cells.begin());
    };
    const int from = place(On(side)), to = place(id);
    if (from == kRows * kColumns) return Expect(false, kSetup, Where("a cursor on cell " + std::to_string(On(side))));
    for (int i = (to % kColumns - from % kColumns + kColumns) % kColumns; i > 0; --i) Move(side, kRight);
    for (int i = (to / kColumns - from / kColumns + kRows) % kRows; i > 0; --i) Move(side, kDown);
    Expect(On(side) == id, kFighter, Where("cell " + std::to_string(id) + ", on " + std::to_string(On(side))));
  }
  void CheckLock(int side, uint8_t id) {
    const uint8_t locked = LockedFighter(side);
    const bool random = id == kLeftMystery || id == kRightMystery;
    Expect(random ? locked < 16 : locked == id, kFighter,
           Where("player " + std::to_string(side + 1) + ", fighter " + std::to_string(id) + ", locked " + std::to_string(locked)));
  }

  bool InVoice(size_t start) const {
    return std::ranges::any_of(g_started, [start](const Started& voice) {
      return start + kBlock > voice.at && start < voice.at + kVoiceSpan;
    });
  }

  void CheckMusic(int hz) {
    std::array<std::vector<std::complex<double>>, 2> tones;
    std::vector<size_t> starts;
    for (size_t start = 0; start + kBlock <= tape.frames(); start += kBlock) {
      if (InVoice(start)) continue;
      starts.push_back(start);
      for (uint32_t channel = 0; channel < 2; ++channel) tones[channel].push_back(ToneAt(tape, start, hz, channel));
    }
    Expect(!starts.empty(), kSetup, Where("a tape with music alone"));
    for (uint32_t channel = 0; channel < 2 && !starts.empty(); ++channel) {
      std::vector<double> levels;
      for (const std::complex<double>& tone : tones[channel]) levels.push_back(std::abs(tone));
      const double level = Median(levels);
      Expect(level > 0.01, kMusic, Where("level " + std::to_string(level)));
      if (level <= 0.01) continue;
      const auto steady = std::ranges::find_if(levels, [level](double other) { return std::fabs(other - level) < level * 0.01; });
      const std::complex<double> first = tones[channel][size_t(steady - levels.begin())];
      double furthest = 0, rest = 0;
      size_t at = 0;
      for (size_t i = 0; i < starts.size(); ++i) {
        const double off = std::abs(tones[channel][i] - first) / level;
        if (off > furthest) furthest = off, at = starts[i];
        rest = std::max(rest, Rest(tape, starts[i], channel, levels[i]));
      }
      char text[160];
      std::snprintf(text, sizeof text, "off by %.3f after %.2f s of %.2f s, channel %u, level %.4f", furthest,
                    double(at) / kRate, double(tape.frames()) / kRate, channel, level);
      Expect(furthest < 0.04, kMusic, Where(text));
      Expect(rest < 0.002, kNothingElse, Where("RMS " + std::to_string(rest) + " next to the music"));
    }
  }

  // A tone at its loudest after a sound starts, on both sides.
  std::array<double, 2> LevelAfter(const Started& voice) const {
    std::array<double, 2> best{};
    for (size_t start = voice.at; start + kBlock <= std::min(tape.frames(), voice.at + kVoiceSpan); start += kBlock / 3) {
      const std::array<double, 2> now = {std::abs(ToneAt(tape, start, HzOf(voice.sound), 0)),
                                         std::abs(ToneAt(tape, start, HzOf(voice.sound), 1))};
      if (now[0] + now[1] > best[0] + best[1]) best = now;
    }
    return best;
  }

  void CheckSounds() {
    const bool same = g_asked == wanted && g_started.size() == wanted.size();
    Expect(same, kOnce,
           Where(std::to_string(wanted.size()) + " wanted, " + std::to_string(g_asked.size()) + " asked for, " +
                 std::to_string(g_started.size()) + " started"));
    if (!same) return;
    for (size_t i = 0; i < wanted.size(); ++i) {
      const auto close = [&](const Started& other) {
        const size_t apart = other.at > g_started[i].at ? other.at - g_started[i].at : g_started[i].at - other.at;
        return &other != &g_started[i] && apart < kVoiceSpan;
      };
      if (std::ranges::any_of(g_started, close)) continue;
      const Started voice{wanted[i].sound, g_started[i].at};
      const std::array<double, 2> level = LevelAfter(voice);
      // The game drops the position it gives the first sound it ever plays, which is then all on the left.
      const bool first = g_started[i].first_ever;
      const int side = first ? 0 : wanted[i].side;
      const double near_side = level[size_t(side)], far_side = level[size_t(1 - side)];
      if (full == 0 && !g_defective) full = near_side + far_side;
      const bool heard = full > 0.01 && std::fabs(near_side + far_side - full) < full * 0.03 &&
                         std::fabs(far_side / full - (first ? 0.0 : 1.0 / 64)) < (first ? 0.002 : 0.01);
      Expect(heard, kHeard,
             Where("sound " + std::to_string(voice.sound) + " of player " + std::to_string(wanted[i].side + 1) + " at " +
                   std::to_string(level[0]) + "/" + std::to_string(level[1]) + " of " + std::to_string(full)));
    }
  }

  // Everything the tape and the mixer say since the select was entered.
  void Check() {
    Frames(kApart);
    for (int i = 0; i < 256 && Half(Variable(kQueueTail)) != Half(Variable(kQueueHead)); ++i) Frame();
    Frames(kApart);
    CheckSounds();
    CheckMusic(kSelectHz);
    CheckOutput();
  }
  void CheckOutput() {
    Expect(tape.Finite() && tape.Clipped() == 0 && stalls == 0, kOutput, Where(std::to_string(stalls) + " stalls"));
    const int64_t made = int64_t(ssf2t::g_audio_progress.passes - passes_before), heard = int64_t(periods - periods_before);
    const int64_t met = int64_t(g_meetings - meetings_before), a_pass = int64_t(g_meetings_a_pass);
    Expect(std::abs(made - heard) <= kQueueSlack && std::abs(met - made * a_pass) <= 2 * a_pass && reported.empty(), kMixer,
           Where(std::to_string(made) + " periods made, " + std::to_string(heard) + " played, " + std::to_string(met) +
                 " meetings" + (reported.empty() ? "" : ", " + reported.front())));
  }

  // The title works on one thread while the output plays on its own.
  template <typename Work>
  void WhileTheOutputPlays(Work&& work) {
    std::atomic<bool> done{false};
    std::vector<Pcm> heard;
    std::thread device([&] {
      do {
        heard.push_back(Period());
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
      } while (!done);
    });
    work();
    done = true;
    device.join();
    for (Pcm& period : heard) Record(std::move(period));
  }

  void Basic() {
    Scene("moves and confirms of both players");
    Enter(kLocalMatch, kRemix);
    g_mixer_stands = Has(Defect::kMixerStands);
    Move(0, kRight, kApart);
    Move(1, kLeft, kApart);
    Move(0, kDown, kApart);
    const uint8_t first = On(0), second = On(1);
    Press(0, kPunch, kApart);
    Press(1, kKick, kLockTicks);
    CheckLock(0, first);
    CheckLock(1, second);
    Check();
    g_mixer_stands = false;
    Leave();
  }

  void Idle() {
    Scene("fifty seconds without a pad");
    Enter(kLocalMatch, kRemix);
    Frames(3000);
    Move(0, kRight, kApart);
    Check();
    Leave();
  }

  void Paces() {
    Scene("fast moves, a held direction and both players at once");
    Enter(kLocalMatch, kRemix);
    for (int i = 0; i < 40; ++i) Move(0, i % 2 == 0 ? kRight : kLeft);
    for (int i = 0; i < 40; ++i) Frame(i % 2 == 0 ? kDown : kUp, i % 2 == 0 ? kRight : kLeft);
    Frames(kApart);
    Frames(90, kRight, kLeft);
    Frames(kApart);
    Frame(kUp, kUp);
    Frames(kApart);
    Check();
    Leave();
  }

  void SameFighter() {
    Scene("the same fighter for both, confirmed at once");
    Enter(kLocalMatch, kRemix);
    MoveTo(0, 5);
    MoveTo(1, 5);
    Frames(kApart);
    Frame(kPunch, kPunch);
    Frames(kLockTicks);
    CheckLock(0, 5);
    CheckLock(1, 5);
    Check();
    Leave();
  }

  void EveryFighter() {
    for (const uint8_t id : std::span(&kGrid[0][0], kRows * kColumns)) {
      Scene("fighter " + std::to_string(id));
      Enter(kLocalMatch, kRemix);
      MoveTo(0, id);
      Frames(kApart);
      Press(0, kPunch, kApart);
      MoveTo(1, id);
      Frames(kApart);
      Press(1, kPunch, kLockTicks);
      CheckLock(0, id);
      CheckLock(1, id);
      Check();
      Leave();
    }
  }

  void Modes() {
    for (const uint8_t mode : {kArcade, kLocalMatch, kTraining, kOnline}) {
      for (const uint8_t style : {kRemix, kClassic}) {
        for (const uint8_t sides : {uint8_t(1), uint8_t(3)}) {
          if (sides == 1 && mode != kArcade) continue;
          Scene("mode " + std::to_string(mode) + (style == kRemix ? ", HD Remix, " : ", Classic, ") +
                std::to_string(sides == 3 ? 2 : 1) + " players");
          Enter(mode, style, sides);
          MoveTo(0, kOnAkuma);
          Frames(kApart);
          Press(0, kPunch, kApart);
          if (sides == 3) {
            Move(1, kDown, kApart);
            Press(1, kPunch, kApart);
          }
          Frames(kLockTicks);
          CheckLock(0, kOnAkuma);
          Check();
          Leave();
        }
      }
    }
  }

  void LeaveEarly() {
    Scene("the select left while its sounds play, and entered again");
    for (int i = 0; i < 6; ++i) {
      Enter(kLocalMatch, kRemix);
      Move(0, kRight, i);
      if (i % 2 == 1) Press(1, kPunch, i);
      Leave();
    }
    Enter(kLocalMatch, kRemix);
    Move(1, kDown, kApart);
    Check();
    Leave();
  }

  void SlowGame() {
    Scene("a confirm while the game loads, and a game that stops for a moment");
    Enter(kLocalMatch, kRemix);
    Press(0, kPunch, 0);
    WhileTheOutputPlays([this] {
      for (const uint32_t fighter : {3u, 7u}) {
        Loading([&] { Call(build.load_group, {fighter}); });
        Loading([&] { Call(build.free_group, {fighter}); });
      }
    });
    Frames(kApart);
    Move(1, kRight, 0);
    Hear(300);
    Move(1, kRight, kApart);
    Check();
    Leave();
  }

  void SlowOutput() {
    Scene("an output that stops for a second, and one that is lost");
    Enter(kLocalMatch, kRemix);
    device_pulls = false;
    Frames(30);
    Move(0, kRight, 30);
    std::this_thread::sleep_for(std::chrono::milliseconds(200));
    const uint64_t passes = ssf2t::g_audio_progress.passes;
    std::this_thread::sleep_for(std::chrono::milliseconds(100));
    if (Has(Defect::kDrainsUnheard)) {
      for (int i = 0; i < 30; ++i) Period();
    }
    const uint32_t queued = audio.GetStats().queued_frames;
    Expect(ssf2t::g_audio_progress.passes == passes && queued <= kQueueSlack / 2, kMixer,
           Where("without an output, " + std::to_string(ssf2t::g_audio_progress.passes - passes) + " more passes, " +
                 std::to_string(queued) + " queued"));
    device_pulls = true;
    Frames(kApart);
    Move(0, kRight, kApart);
    Check();

    const int opens = Capture().opens;
    Capture().lost = true;
    const bool opened = WaitUntil(
        [opens] {
          std::this_thread::sleep_for(std::chrono::milliseconds(1));
          return Capture().opens.load() > opens;
        },
        std::chrono::seconds(15));
    Expect(opened, kSetup, Where("a lost output is opened again"));
    Frames(kApart);
    StartTape();
    Move(0, kDown, kApart);
    Check();
    Leave();
  }

  void SeatFighters(const std::array<uint8_t, 2>& picks) {
    Call(fight.seed, {1, 0, 0});
    Byte(fight.style, kRemix);
    Byte(fight.mode, kLocalMatch);
    Byte(block + kSidesInPlay, 3);
    Byte(block + kDifficulty, 3);
    for (int side = 0; side < 2; ++side) {
      Byte(Fighter(side) + kSide, uint8_t(side));
      Byte(Fighter(side) + kCharacter, picks[size_t(side)]);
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

  void PlayRound(const std::array<uint8_t, 2>& picks) {
    Half(block + kSubPhase, 4);
    Call(fight.seed, {1, 0, 0});
    Half(block + kFightPhase, 6);
    Half(block + kFightStep, 0);
    for (int side = 0; side < 2; ++side) Half(block + kPadWord[side], 0);
    const auto frame = [this] {
      if (Half(block + kFightPhase) == kRoundIntro && Half(block + kFightStep) == kWaitsForTheEntrance) Byte(block + kEntrance, 0);
      Call(fight.step);
      Sound();
    };
    for (int i = 0; i < 1000 && Half(block + kFightPhase) < kFighting; ++i) frame();
    Expect(Half(block + kFightPhase) == kFighting, kSetup, Where("a round that starts"));
    for (int side = 0; side < 2; ++side) {
      Expect(Byte(Fighter(side) + kCharacter) == picks[size_t(side)], kFighter,
             Where("in the fight, player " + std::to_string(side + 1) + " is " + std::to_string(Byte(Fighter(side) + kCharacter))));
    }
    StartTape();
    for (int i = 0; i < 60; ++i) frame();
    const double music = std::abs(ToneAt(tape, tape.frames() - kBlock, kStageHz, 0));
    Expect(music > 0.01, kFight, Where("level " + std::to_string(music)));
    CheckOutput();
  }

  void VersusAndFight() {
    for (const char* const match : {"a match", "a rematch"}) {
      Scene(std::string("from the select to ") + match);
      Enter(kLocalMatch, kRemix);
      // Both players are moved onto their fighters, wherever the game opened their cursors.
      const std::array<uint8_t, 2> picks = fought ? std::array<uint8_t, 2>{5, 1} : std::array<uint8_t, 2>{kRyu, kKen};
      MoveTo(0, 5);
      MoveTo(0, picks[0]);
      MoveTo(1, picks[1]);
      Frames(kApart);
      Press(0, kPunch, kApart);
      Press(1, kPunch, kLockTicks);
      CheckLock(0, picks[0]);
      CheckLock(1, picks[1]);
      const std::array<uint8_t, 2> locked = {LockedFighter(0), LockedFighter(1)};
      Check();

      selecting = false;
      WhileTheOutputPlays([this] { LoadMusic(kVersusMusic, kVersusHz); });
      AskForMusic(kVersusMusic);
      Frames(20);
      StartTape();
      Frames(60);
      CheckMusic(kVersusHz);
      CheckOutput();
      CloseSelect();
      WhileTheOutputPlays([this, &locked] {
        g_archive.music_hz = kStageHz;
        Byte(build.stage_tables, 1);
        Loading([this, &locked] {
          Call(build.load_stage, {0});
          for (const uint8_t fighter : locked) Call(build.load_group, {uint32_t(fighter)});
        });
        for (const uint8_t fighter : locked) Byte(build.loaded_fighters + fighter, 1);
      });
      if (!std::exchange(fought, true)) {
        SeatFighters(locked);
      } else {
        Word(Variable(0x83C133A0), locked[0]), Word(Variable(0x83C1339C), locked[1]);
        Byte(Variable(0x83C13398), 1), Byte(Variable(0x83C13397), 1);
        Call(build.restart_match);
      }
      PlayRound(locked);
      for (int i = 0; i < 256 && Half(Variable(kQueueTail)) != Half(Variable(kQueueHead)); ++i) Sound();
      Loading([this, &locked] {
        for (const uint8_t fighter : locked) Call(build.free_group, {uint32_t(fighter)});
      });
      for (const uint8_t fighter : locked) Byte(build.loaded_fighters + fighter, 0);
      Leave();
      Enter(kLocalMatch, kRemix);
      Move(0, kRight, kApart);
      Check();
      Leave();
    }
  }

  void PadsGone() {
    Scene("a pad that is gone in the middle of a move and comes back");
    Enter(kLocalMatch, kRemix);
    Frames(10, kRight);
    Frames(120);
    Frames(10, kRight);
    Frames(kApart);
    Press(0, kPunch, kLockTicks);
    Check();
    Leave();
  }

  int VoicesNow() const {
    int voices = 0;
    for (uint32_t sound = 0; sound < ssf2t::kEffectSlotCount; ++sound) {
      voices += Word(build.slots + sound * ssf2t::kEffectSlotBytes + ssf2t::kEffectSlotVoice) != 0;
    }
    return voices;
  }

  void Stress(int entries) {
    constexpr uint8_t kModes[] = {kArcade, kLocalMatch, kTraining, kOnline};
    constexpr uint16_t kMoves[] = {kUp, kDown, kLeft, kRight};
    std::mt19937 random(20261119);
    const auto pick = [&random](int count) { return int(random() % unsigned(count)); };
    Enter(kLocalMatch, kRemix);
    Move(0, kRight, kApart);
    Press(0, kPunch, kApart);
    Leave();
    const int voices = VoicesNow();
    size_t moves = 0;
    for (int entry = 0; entry < entries; ++entry) {
      Scene("entry " + std::to_string(entry + 1) + " of " + std::to_string(entries));
      Enter(kModes[pick(4)], uint8_t(pick(2)));
      for (int i = 10 + pick(20); i > 0; --i) {
        const uint16_t first = pick(3) != 0 ? kMoves[pick(4)] : uint16_t(0), second = pick(3) != 0 ? kMoves[pick(4)] : uint16_t(0);
        Frames(1 + pick(4), first, second);
        Frames(pick(6));
      }
      Frame();
      if (pick(3) != 0) Press(0, kPunch, pick(40));
      if (pick(3) != 0) Press(1, kKick, pick(120));
      moves += wanted.size();
      if (entry % 4 != 3) Check();
      Leave();
    }
    std::printf("%zu moves and confirms\n", moves);
    Expect(moves > size_t(entries) * 10, kSetup, Where(std::to_string(moves) + " moves"));
    Expect(VoicesNow() == voices && audio.GetStats().open_streams == 1, kVoices,
           Where(std::to_string(VoicesNow()) + " voices, " + std::to_string(voices) + " at first, " +
                 std::to_string(audio.GetStats().open_streams) + " streams"));
  }

  // Both processors have other work most of the time, so every thread of the game is left waiting in the middle of its own.
  void Busy() {
    std::atomic<bool> done{false};
    std::vector<std::thread> others;
    for (int i = 0; i < 2; ++i) {
      others.emplace_back([&done] {
        while (!done) {
          const auto until = std::chrono::steady_clock::now() + std::chrono::milliseconds(3);
          while (std::chrono::steady_clock::now() < until) {
          }
          std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
      });
    }
    Basic();
    Paces();
    SlowGame();
    Stress(4);
    done = true;
    for (std::thread& other : others) other.join();
  }

  // What the game does with its sound when the player leaves it, in the middle of music and a sound.
  void QuitAudio() {
    Scene("the game closes its sound");
    Enter(kLocalMatch, kRemix);
    Press(0, kPunch, 2);
    const auto from = std::chrono::steady_clock::now();
    std::atomic<bool> closed{false};
    std::thread device([&closed] {
      for (; !closed; std::this_thread::sleep_for(std::chrono::microseconds(200))) (void)Capture().Pull(1);
    });
    Call(build.quit_audio);
    const auto took = std::chrono::steady_clock::now() - from;
    const uint64_t passes = ssf2t::g_audio_progress.passes;
    std::this_thread::sleep_for(std::chrono::milliseconds(200));
    closed = true;
    device.join();
    const uint32_t streams = audio.GetStats().open_streams;
    Expect(took < std::chrono::seconds(10) && streams == 0 && ssf2t::g_audio_progress.passes == passes &&
               ssf2t::g_audio_progress.waiting == 0,
           kQuit, Where(std::to_string(streams) + " streams, " + std::to_string(ssf2t::g_audio_progress.waiting) + " threads that wait"));
  }

  void RunAll() {
    Basic();
    if (g_variant == Variant::kStress) return Stress(40);
    if (g_variant == Variant::kTwoProcessors) return Busy();
    if (g_variant == Variant::kLeave) return QuitAudio();
    Idle();
    Paces();
    SameFighter();
    PadsGone();
    LeaveEarly();
    SlowGame();
    SlowOutput();
    Modes();
    EveryFighter();
    VersusAndFight();
  }
};

rex::apu::IAudioSystem* g_audio = nullptr;
std::atomic<bool> g_finished{false};

void RunInsteadOfTheGame(PPCContext& ctx, uint8_t* base) {
  g_describe = Describe;
  Stage stage{*g_build, ctx, base, *g_audio};
  if (!stage.Start()) {
    Expect(false, kSetup, "the game boots and its sound starts");
  } else if (g_case) {
    const auto scenes = [&] {
      stage.Basic();
      if (g_case->defect == Defect::kDrainsUnheard) stage.SlowOutput();
    };
    scenes();
    g_baseline_failures = g_failures;
    g_failed.clear();
    std::printf("with the defect %s\n", g_case->name);
    g_defect = g_case->defect;
    g_defective = true;
    scenes();
    g_defect = Defect::kNone;
  } else {
    stage.RunAll();
  }
  g_finished = true;
  for (;;) rex::kernel::KernelThread::SleepFor(std::chrono::milliseconds(5));
}

bool RunSession(rex::kernel::RecompiledModule& code, const fs::path& install) {
  constexpr auto kForced = std::chrono::seconds(30);  // only for the test: long enough to tell a forced end
  auto runtime = MakeTitleRuntime(code);
  const std::u8string root = install.u8string();
  if (!runtime || !runtime->GetTitlePaths().game_root.SetText(rex::SettingLayer::kRuntime,
                                                              std::string(root.begin(), root.end()))) {
    return false;
  }
  const uint32_t forced_ms = uint32_t(std::chrono::milliseconds(kForced).count());
  if (!runtime->GetRuntimeSettings().terminate_timeout_ms.Set(forced_ms)) return false;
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
  // The title closes while the output goes on asking for sound.
  SetCrashScene("the end of the title");
  std::atomic<bool> closed{false};
  std::thread device([&closed] {
    for (; !closed; std::this_thread::sleep_for(std::chrono::milliseconds(1))) (void)Capture().Pull(1);
  });
  const auto from = std::chrono::steady_clock::now();
  runtime->Unload(rex::kernel::TitleUnloadReason::kAppStop);
  const auto took = std::chrono::steady_clock::now() - from;
  runtime.reset();
  closed = true;
  device.join();
  const auto took_ms = std::chrono::duration_cast<std::chrono::milliseconds>(took).count();
  Expect(took < kForced - std::chrono::seconds(1), kClosed, std::to_string(took_ms) + " ms");
  return true;
}

// Of this process alone, before it has a thread that could run elsewhere.
bool KeepToTwoProcessors() {
#if defined(_WIN32)
  DWORD_PTR process = 0, system = 0;
  if (!GetProcessAffinityMask(GetCurrentProcess(), &process, &system) || process == 0) return false;
  const DWORD_PTR first = process & (~process + 1), others = process & ~first;
  return SetProcessAffinityMask(GetCurrentProcess(), first | (others & (~others + 1))) != 0;
#else
  cpu_set_t process, two;
  CPU_ZERO(&two);
  if (sched_getaffinity(0, sizeof(process), &process) != 0) return false;
  for (int i = 0; i < CPU_SETSIZE && CPU_COUNT(&two) < 2; ++i) {
    if (CPU_ISSET(i, &process)) CPU_SET(i, &two);
  }
  return sched_setaffinity(0, sizeof(two), &two) == 0;
#endif
}

int Usage(const char* program) {
  std::printf("usage: %s base013|tu023 [stress|two-processors|leave|--defect=<name>], where <name> is one of:\n", program);
  for (const DefectCase<Defect>& known : kDefects) std::printf("  %s\n", known.name);
  return 2;
}

}  // namespace

int main(int argc, char** argv) {
  NoCrashDialogs();
  SetCrashScene("the start of the runtime");
  KeepCrashScene();
  const std::string mode = argc > 1 ? argv[1] : "", option = argc > 2 ? argv[2] : "";
  if (mode == "base013") g_build = &kBase013;
  if (mode == "tu023") g_build = &kTitleUpdate023;
  bool known_option = option.empty();
  for (const DefectCase<Defect>& known : kDefects) {
    if (option == std::string("--defect=") + known.name) g_case = &known, known_option = true;
  }
  for (const auto& [variant, name] : kVariants) {
    if (option == name) g_variant = variant, known_option = true;
  }
  if (!g_build || argc > 3 || !known_option) return Usage(argv[0]);

  const bool update = g_build->fight.guest == ssf2t::GuestVersion::kTitleUpdate023;
  const fs::path source = SSF2T_SOURCE_DIR, game = source / "game/extracted";
  if (!GameFilesAreHere(game, update) || !g_archive.Open(game / "flog_x360.fpg")) {
    std::printf("not run: the game files are not on this machine\n");
    return 77;
  }
  if (g_variant == Variant::kTwoProcessors && !KeepToTwoProcessors()) return SetupFailed("two processors");
  g_archive.effect_hz = HzOf;
  character::SetEvilAudioDirectory(source / "assets/characters");
  character::SetViolentKenAudioDirectory(source / "assets/characters");

  AudioApp app("ssf2t_select_audio_tests", "capture");
  if (!app.Start() || !rex::ppc::AddRecompiledCode(REX_RECOMPILED_CODE())) return SetupFailed("runtime modules");
  if (!rex::GetSettingsRegistry().Register(ssf2t::Settings())) return SetupFailed("the port's settings");
  g_audio = &app.audio();
  std::string run = mode + "-" + (option.empty() ? "all" : option);
  std::erase(run, '=');
  const fs::path install = rex::platform::GetExecutableFolder() / "select-audio-tmp" / run;
  if (!MakeInstall(game, install, update)) return SetupFailed("a copy of the game's executable");

  FailIfStuck(std::chrono::seconds(540));
  if (!RunSession(ssf2t::GuestImage(g_build->fight.guest), install)) return SetupFailed("the title did not start");
  rex::GetSettingsRegistry().Unregister(ssf2t::Settings());
  Expect(app.Shutdown() == 0, kSetup, "the app shuts down cleanly");

  std::printf("%s %s: %d checks, %d failures\n", mode.c_str(), option.empty() ? "all" : option.c_str(), g_checks, g_failures);
  return Verdict(g_case, g_baseline_failures);
}
