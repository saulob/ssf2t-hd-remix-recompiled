// Bug report SSF2-8DAU7J on a recompiled image: the sounds of the fighters on both sides of the screen, from the place of
// the fighter to the samples of an output in memory. The game's own fight, sound code and XAudio play with the port's
// hooks. Exits 77 without the game files.
// "muted" is the silent game of a local session: the same fight with its output muted.
// Run: ssf2t_character_pan_tests base013|tu023 [surround|real|guile|muted] [--defect=<name in kDefects>]

#include <algorithm>
#include <array>
#include <atomic>
#include <bit>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <numbers>
#include <optional>
#include <string>
#include <thread>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

#include <rex/platform/file.h>
#include <rex/ppc/hook.h>
#include <rex/settings_registry.h>

#include "crash_scene.h"
#define SSF2T_ARENA_GAME_HEAP
#include "fight_arena.h"
#include "capture_audio.h"
#include "character/fighter_identity.h"
#include "local_session.h"
#include "match_end_fade_sound.h"
#include "netplay/guest_netplay.h"
#include "port_settings.h"
#include "sound_voices.h"

// The port's hooks, as functions a defect can change.
#pragma push_macro("REX_HOOK_RAW")
#undef REX_HOOK_RAW
#define REX_HOOK_RAW(name) static void Port_##name(PPCContext& __restrict ctx, uint8_t* base)
#include "../src/character/ultra_audio_hook.cpp"
#include "../src/sound_voices_hook.cpp"
#pragma pop_macro("REX_HOOK_RAW")

namespace ssf2t::character {
bool UltraFightersEnabled() { return true; }
}  // namespace ssf2t::character

namespace fs = std::filesystem;
namespace character = ssf2t::character;
using namespace ssf2t::test;
using namespace ssf2t::test::sound;

namespace {

enum class Defect {
  kNone,
  kLeftDropped,
  kRightDropped,
  kSidesSwapped,
  kPanInverted,
  kSilentOnLeft,
  kSilentOnRight,
  kPanFromPlayer,
  kOldPan,
  kFirstPlayGain,
  kRecreatedVoice,
  kResidualGain,
  kFades,
  kOutputLeftDropped,
  kOutputRightDropped,
  kWrongMatrix,
  kNotInOutput,
  kSilentAfterRecovery,
  kMutedStopsSimulation,
  kMutedStopsMixer,
  kMutedOutputLeaks,
};
Defect g_defect = Defect::kNone;
bool Has(Defect defect) { return g_defect == defect; }

struct SideGains {
  float left = 1.0f;  // a voice whose volume was never set plays at full volume
  float right = 1.0f;
};

// Where the game measured the pan of a sound.
struct Place {
  int side = -1;
  int x = 0;
  int camera = 0;
  int pan = 0;
};

struct Request {
  uint32_t sound = 0;
  std::optional<Place> place;
};

struct Play {
  uint32_t sound = 0;  // the slot that plays, which an extra fighter's voice changes
  std::optional<Place> place;
  int level = 0;
  int pan = 0;
  uint32_t voice = 0;
  SideGains gains;
  size_t at = 0;  // the frame of the tape
  int file = -1;
  uint32_t data = 0;
  int queue_head = 0, queue_tail = 0;
};

struct Started {
  uint32_t voice;
  SideGains gains;
};

std::unordered_map<uint32_t, SideGains> g_voices;
std::unordered_set<uint32_t> g_new_voices;
std::vector<Started> g_started;
std::array<Request, 256> g_requests;
std::optional<Place> g_place;  // of the next request
std::vector<Play> g_plays;
int g_level = 0, g_pan = 0;
size_t g_tape_frames = 0;
std::array<std::optional<int>, 2> g_first_pan;
std::pair<double, double> g_last_volume{0.5, 0.5};
double g_fade = 1.0;
bool g_recovered = false;
bool g_serving = false;  // the sound files come from memory
std::optional<uint32_t> g_loading_slot;
std::array<int, ssf2t::kEffectSlotCount> g_files;  // the number of the file each slot was loaded from
std::array<int, ssf2t::kEffectSlotCount> g_tones{};  // of the slots that do not have their own

void MeasurePlace(PPCContext& ctx, uint8_t* base, PPCFunc* original);
void QueueSound(PPCContext& ctx, uint8_t* base, PPCFunc* original);
void CommandSound(PPCContext& ctx, uint8_t* base, PPCFunc* original);
void LoadSlot(PPCContext& ctx, uint8_t* base, PPCFunc* original);
template <typename G>
void SetVolume(PPCContext& ctx, uint8_t* base, PPCFunc* port, PPCFunc* original);

float LoadFloat(const uint8_t* base, uint32_t address) { return std::bit_cast<float>(ssf2t::LoadBE32(base, address)); }

void CreateVoice(PPCContext& ctx, uint8_t* base, PPCFunc* original) {
  const uint32_t out = ctx.r4.u32;
  original(ctx, base);
  if (const uint32_t voice = ssf2t::LoadBE32(base, out)) g_voices[voice] = {}, g_new_voices.insert(voice);
}
void SetVoiceVolume(PPCContext& ctx, uint8_t* base, PPCFunc* original) {
  const uint32_t source = ssf2t::LoadBE32(base, ctx.r4.u32 + 4);
  const uint32_t gains = ssf2t::LoadBE32(base, ssf2t::LoadBE32(base, source + 4) + 4);
  g_voices[ctx.r3.u32] = {LoadFloat(base, gains + 4), LoadFloat(base, gains + 12)};
  original(ctx, base);
}
void StartVoice(PPCContext& ctx, uint8_t* base, PPCFunc* original) {
  g_started.push_back({ctx.r3.u32, g_voices[ctx.r3.u32]});
  original(ctx, base);
}

void RunInsteadOfTheGame(PPCContext& ctx, uint8_t* base);

}  // namespace

#define PORT_HOOK(name) \
  REX_HOOK_RAW(name) { Port_##name(ctx, base); }
#define WATCHED(name, watcher, original) \
  REX_EXTERN(__imp__##name);             \
  REX_HOOK_RAW(name) { watcher(ctx, base, original); }
#define SOUND_FILE(open, read, close)                                                                  \
  REX_EXTERN(__imp__##open);                                                                           \
  REX_EXTERN(__imp__##read);                                                                           \
  REX_EXTERN(__imp__##close);                                                                          \
  REX_HOOK_RAW(open) { if (g_serving) ServeOpen(ctx, base); else __imp__##open(ctx, base); }           \
  REX_HOOK_RAW(read) { if (g_serving) ServeRead(ctx, base); else __imp__##read(ctx, base); }           \
  REX_HOOK_RAW(close) { if (g_serving) ServeClose(ctx); else __imp__##close(ctx, base); }

LEFT_OUT(base013_sub_823E9760)  // achievements
PORT_HOOK(base013_sub_823D5D18)
PORT_HOOK(base013_sub_8223CDD0)
PORT_HOOK(base013_sub_82342148)
WATCHED(base013_sub_8237ABF8, MeasurePlace, __imp__base013_sub_8237ABF8)
WATCHED(base013_sub_823782B0, QueueSound, __imp__base013_sub_823782B0)
WATCHED(base013_sub_82375C60, CommandSound, Port_base013_sub_82375C60)
WATCHED(base013_sub_839CB1C8, CreateVoice, __imp__base013_sub_839CB1C8)
WATCHED(base013_sub_839CAE50, SetVoiceVolume, __imp__base013_sub_839CAE50)
WATCHED(base013_sub_839CAF60, StartVoice, __imp__base013_sub_839CAF60)
WATCHED(base013_sub_823D5360, LoadSlot, __imp__base013_sub_823D5360)
SOUND_FILE(base013_sub_823F2A18, base013_sub_823F25C8, base013_sub_823F26E8)
REX_HOOK_RAW(base013_sub_823D4ED0) {
  SetVolume<ssf2t::Base013SoundVoices>(ctx, base, Port_base013_sub_823D4ED0, __imp__base013_sub_823D4ED0);
}
REX_HOOK_RAW(base013_sub_823E9478) { RunInsteadOfTheGame(ctx, base); }

LEFT_OUT(tu023_sub_823E9E98)
PORT_HOOK(tu023_sub_823D63D8)
PORT_HOOK(tu023_sub_8223CEF8)
PORT_HOOK(tu023_sub_82342048)
WATCHED(tu023_sub_8237ACC8, MeasurePlace, __imp__tu023_sub_8237ACC8)
WATCHED(tu023_sub_82378380, QueueSound, __imp__tu023_sub_82378380)
WATCHED(tu023_sub_82375D30, CommandSound, Port_tu023_sub_82375D30)
WATCHED(tu023_sub_839CB928, CreateVoice, __imp__tu023_sub_839CB928)
WATCHED(tu023_sub_839CB5B0, SetVoiceVolume, __imp__tu023_sub_839CB5B0)
WATCHED(tu023_sub_839CB6C0, StartVoice, __imp__tu023_sub_839CB6C0)
WATCHED(tu023_sub_823D5A20, LoadSlot, __imp__tu023_sub_823D5A20)
SOUND_FILE(tu023_sub_823F3188, tu023_sub_823F2D38, tu023_sub_823F2E58)
REX_HOOK_RAW(tu023_sub_823D5598) {
  SetVolume<ssf2t::TitleUpdate023SoundVoices>(ctx, base, Port_tu023_sub_823D5598, __imp__tu023_sub_823D5598);
}
REX_HOOK_RAW(tu023_sub_823E9BB0) { RunInsteadOfTheGame(ctx, base); }

REX_EXTERN(base013_sub_823D4858);
REX_EXTERN(base013_sub_823D5D18);
REX_EXTERN(base013_sub_823D4AF0);
REX_EXTERN(base013_sub_823D5020);
REX_EXTERN(base013_sub_82376E28);
REX_EXTERN(base013_sub_823773B8);
REX_EXTERN(base013_sub_82378B98);
REX_EXTERN(base013_sub_823C6FC0);
REX_EXTERN(base013_sub_82376908);
REX_EXTERN(base013_sub_82376B18);
REX_EXTERN(tu023_sub_823D4F28);
REX_EXTERN(tu023_sub_823D63D8);
REX_EXTERN(tu023_sub_823D51C0);
REX_EXTERN(tu023_sub_823D56E8);
REX_EXTERN(tu023_sub_82376EF8);
REX_EXTERN(tu023_sub_82377488);
REX_EXTERN(tu023_sub_82378C68);
REX_EXTERN(tu023_sub_823C75B8);
REX_EXTERN(tu023_sub_823769D8);
REX_EXTERN(tu023_sub_82376BE8);

namespace {

struct Build {
  const FightBuild& fight;
  PPCFunc *xaudio_init, *load_all, *load_group, *free_group, *load_stage, *queue_init, *run_queue, *sound_here,
      *restart_match, *music_play, *music_stop;
  uint32_t flags, slots, loaded_fighters, fight_active, stage_tables, stage_music;
};
const Build kBase013{
    kFightBase013,         base013_sub_823D4858, base013_sub_823D5D18, base013_sub_823D4AF0, base013_sub_823D5020,
    Port_base013_sub_823B5290, base013_sub_82376E28, base013_sub_823773B8, base013_sub_82378B98, base013_sub_823C6FC0,
    base013_sub_82376908,  base013_sub_82376B18, 0x83A37DB0, ssf2t::Base013SoundVoices::kEffectSlots,
    ssf2t::Base013SoundVoices::kLoadedFighters, ssf2t::Base013SoundVoices::kFightActive, 0x83BE5B34, 0x83A3877C};
const Build kTitleUpdate023{
    kFightTitleUpdate023,  tu023_sub_823D4F28,   tu023_sub_823D63D8,   tu023_sub_823D51C0,   tu023_sub_823D56E8,
    Port_tu023_sub_823B52C0, tu023_sub_82376EF8, tu023_sub_82377488,   tu023_sub_82378C68,   tu023_sub_823C75B8,
    tu023_sub_823769D8,    tu023_sub_82376BE8,   0x83A37E28, ssf2t::TitleUpdate023SoundVoices::kEffectSlots,
    ssf2t::TitleUpdate023SoundVoices::kLoadedFighters, ssf2t::TitleUpdate023SoundVoices::kFightActive, 0x83BE5BB4,
    0x83A387F4};
const Build* g_build = nullptr;
uint8_t* g_base = nullptr;

constexpr uint32_t kCameraX = 0xF88;
constexpr uint32_t kQueueTail = 0x83CD4050, kQueueHead = 0x83CD204C, kSoundHere = 0x83CD52CA;
constexpr uint32_t kBootSounds = 352, kMenuReturn = 0x380;  // the groups the game loads at startup and frees for the menu
constexpr uint32_t kFirstSharedFile = 310, kLastSharedFile = 384;  // the slots of player 2 that load a file of player 1
constexpr uint32_t kClock = 1408;
constexpr int kCentre = 192, kOnLeft = 60, kOnRight = 324;  // from the left edge of a screen of 384
constexpr int kNoPosition = -1000;
constexpr uint32_t kSlotDataBytes = 8;

uint32_t Variable(uint32_t address) {
  return address + (address < kLateData ? g_build->fight.shift : g_build->fight.late_shift);
}
uint32_t GuestWord(uint32_t address) { return ssf2t::LoadBE32(ssf2t::GuestHost(g_base, address), 0); }
int GuestHalf(uint32_t address) { return int16_t(ssf2t::LoadBE16(ssf2t::GuestHost(g_base, address), 0)); }

// The game's own rules: 32 steps to each side over 384 pixels, less one step at the ends, and the two gains of a mono
// sound always add up to its volume.
int PanAt(int from_screen_edge) { return std::clamp(std::clamp(from_screen_edge, -0xC0, 0x23F) / 6 - 32, -31, 31); }
SideGains GainsOf(int level, int pan) {
  const float volume = std::clamp(float(level + 100) / 100.0f, 0.0f, 1.0f), right = float(pan + 32) / 64.0f;
  return {volume * (1.0f - right), volume * right};
}
bool Near(double value, double wanted, double tolerance) { return std::fabs(value - wanted) <= tolerance; }
bool Same(const SideGains& got, const SideGains& wanted, double tolerance = 1e-5) {
  return Near(got.left, wanted.left, tolerance) && Near(got.right, wanted.right, tolerance);
}

void MeasurePlace(PPCContext& ctx, uint8_t* base, PPCFunc* original) {
  const uint32_t block = GuestWord(g_build->fight.block), object = GuestWord(Variable(kActiveFighter));
  Place place;
  for (int side = 0; side < 2; ++side) {
    if (object == block + kFighterBlock[side]) place.side = side;
  }
  if (place.side < 0) return original(ctx, base);
  place.x = GuestHalf(object + kX), place.camera = GuestHalf(block + kCameraX);
  original(ctx, base);
  int pan = int16_t(ctx.r3.u32);
  if (Has(Defect::kPanInverted)) pan = -pan;
  if (Has(Defect::kPanFromPlayer)) pan = PanAt(place.side == 0 ? kOnLeft : kOnRight);
  std::optional<int>& first = g_first_pan[size_t(place.side)];
  if (!first) first = pan;
  if (Has(Defect::kOldPan)) pan = *first;
  ctx.r3.s64 = pan;
  place.pan = pan;
  g_place = place;
}

void QueueSound(PPCContext& ctx, uint8_t* base, PPCFunc* original) {
  Request request{uint16_t(ctx.r4.u32), std::nullopt};
  if (g_place && g_place->pan == int16_t(ctx.r5.u32)) request.place = g_place;
  g_place.reset();
  g_requests[size_t(GuestHalf(Variable(kQueueTail))) & 0xFF] = request;
  original(ctx, base);
}

void CommandSound(PPCContext& ctx, uint8_t* base, PPCFunc* original) {
  constexpr uint16_t kPlay = 1, kLevel = 8, kPan = 9;
  const uint16_t command = uint16_t(ctx.r3.u32), sound = uint16_t(ctx.r5.u32);
  if (command == kLevel) g_level = int16_t(sound);
  if (command == kPan) g_pan = int16_t(sound);
  const size_t started = g_started.size();
  original(ctx, base);
  if (command != kPlay || g_started.size() == started) return;
  const Request& request = g_requests[size_t(GuestHalf(Variable(kQueueHead))) & 0xFF];
  Play play{sound, std::nullopt, g_level, g_pan, g_started.back().voice, g_started.back().gains, g_tape_frames};
  if (request.sound == sound) play.place = request.place;
  for (uint32_t slot = 0; slot < ssf2t::kEffectSlotCount; ++slot) {
    const uint32_t address = g_build->slots + slot * ssf2t::kEffectSlotBytes;
    if (GuestWord(address + ssf2t::kEffectSlotVoice) == play.voice) play.sound = slot;
  }
  play.file = g_files[play.sound];
  play.data = GuestWord(g_build->slots + play.sound * ssf2t::kEffectSlotBytes + ssf2t::kEffectSlotData);
  play.queue_head = GuestHalf(Variable(kQueueHead)), play.queue_tail = GuestHalf(Variable(kQueueTail));
  g_plays.push_back(play);
}

void LoadSlot(PPCContext& ctx, uint8_t* base, PPCFunc* original) {
  const uint32_t slot = (ctx.r3.u32 - g_build->slots) / ssf2t::kEffectSlotBytes;
  if (slot >= ssf2t::kEffectSlotCount) return original(ctx, base);
  int file = -1;
  const char* path = reinterpret_cast<const char*>(ssf2t::GuestHost(base, ctx.r4.u32));
  g_files[slot] = std::sscanf(path, "%*[^_]_%x", &file) == 1 ? file : -1;
  g_loading_slot = slot;
  original(ctx, base);
  g_loading_slot.reset();
}

template <typename G>
void SetVolume(PPCContext& ctx, uint8_t* base, PPCFunc* port, PPCFunc* original) {
  const uint32_t slot = ctx.r3.u32;
  if (!ssf2t::IsEffectSlot<G>(slot)) return port(ctx, base);
  const std::pair asked{ctx.f1.f64, ctx.f2.f64};
  if (Has(Defect::kResidualGain)) ctx.f1.f64 = g_last_volume.first, ctx.f2.f64 = g_last_volume.second;
  g_last_volume = asked;
  if (Has(Defect::kLeftDropped)) ctx.f1.f64 = 0.0;
  if (Has(Defect::kRightDropped)) ctx.f2.f64 = 0.0;
  if (Has(Defect::kSidesSwapped)) std::swap(ctx.f1.f64, ctx.f2.f64);
  if ((Has(Defect::kSilentOnLeft) && g_pan < 0) || (Has(Defect::kSilentOnRight) && g_pan > 0)) ctx.f1.f64 = ctx.f2.f64 = 0.0;
  if (Has(Defect::kFades)) g_fade *= 0.97, ctx.f1.f64 *= g_fade, ctx.f2.f64 *= g_fade;
  if (Has(Defect::kRecreatedVoice) && g_new_voices.erase(ssf2t::LoadBE32(base, slot + ssf2t::kEffectSlotVoice)) != 0) return;
  (Has(Defect::kFirstPlayGain) ? original : port)(ctx, base);
}

// What a wrong mix or a dead device would leave of the output.
void Distort(Pcm& pcm) {
  const bool silent = Has(Defect::kNotInOutput) || (Has(Defect::kSilentAfterRecovery) && g_recovered);
  for (size_t i = 0; i + pcm.channels <= pcm.samples.size(); i += pcm.channels) {
    float &left = pcm.samples[i], &right = pcm.samples[i + 1];
    if (silent || Has(Defect::kOutputLeftDropped)) left = 0.0f;
    if (silent || Has(Defect::kOutputRightDropped)) right = 0.0f;
    if (Has(Defect::kWrongMatrix)) left = right = (left + right) / 2;
  }
}

constexpr char kSetup[] = "the scenario is set up";
constexpr char kOutput[] =
    "every sample is finite, nothing clips, the output never waits and a finished sound leaves silence";
constexpr char kFirstSound[] =
    "the first sound since the launch is on the left alone, as in the original, and only that one";
constexpr char kPosition[] = "the game measures the pan from the fighter's place on the screen, whoever plays him";
constexpr char kGain[] = "each voice starts with the gains of the level and pan the game asked for";
constexpr char kTone[] = "what the output plays is the tone of the sound that was asked for";
constexpr char kIsolated[] =
    "a sound is the same for both players, in any order, with any samples, on a new or a used voice";
constexpr char kHeard[] = "the output has each sound with the gains of its voice";
constexpr char kMirror[] = "the same sound is heard whole from every place, mirrored between the two sides";
constexpr char kCrossing[] = "after a crossing a new sound comes from the new side and the one that plays stays";
constexpr char kTogether[] = "sounds of both fighters at once keep their own sides";
constexpr char kRepeat[] = "hundreds of plays from side to side end as loud as they began";
constexpr char kRecreated[] = "after a stage, a loading, the menu, a round or a rematch both sides are heard";
constexpr char kFirstPlay[] = "a sound whose voice does not exist yet plays with its own sides";
constexpr char kRecovery[] = "both sides return after a pause and after the device is lost";
constexpr char kOverMusic[] = "music under a sound changes neither";
constexpr char kEvery[] = "every sound of every fighter is heard whole from both sides of the screen";
constexpr char kFight[] = "no attack of a fight loses its sound on either side";
constexpr char kMutedSilent[] = "the silent game's output is silent";
constexpr char kMutedMixer[] = "the silent game's sound runs as the heard one's: the same sounds and frames, none left to pile up";
constexpr char kMutedFight[] = "the same buttons give the same fight, heard or silent";
constexpr char kFront[] = "an output with more channels has the sounds on its front left and right only";

const DefectCase<Defect> kDefects[] = {
    {Defect::kLeftDropped, "left-dropped", {kGain, kMirror}, {}},
    {Defect::kRightDropped, "right-dropped", {kGain, kMirror}, {}},
    {Defect::kSidesSwapped, "sides-swapped", {kGain, kMirror}, {}},
    {Defect::kPanInverted, "pan-inverted", {kPosition, kMirror}, {}},
    {Defect::kSilentOnLeft, "silent-on-left", {kGain, kMirror}, {}},
    {Defect::kSilentOnRight, "silent-on-right", {kGain, kMirror}, {}},
    {Defect::kPanFromPlayer, "pan-from-player", {kPosition, kMirror}, {}},
    {Defect::kOldPan, "old-pan-after-crossing", {kPosition, kCrossing}, {}},
    {Defect::kFirstPlayGain, "first-play-gain", {kGain, kFirstPlay}, {}},
    {Defect::kRecreatedVoice, "recreated-voice-without-pan", {kGain, kRecreated}, {}},
    {Defect::kResidualGain, "residual-gain", {kGain, kTogether}, {}},
    {Defect::kFades, "fades-from-side-to-side", {kGain, kRepeat}, {}},
    {Defect::kOutputLeftDropped, "output-left-dropped", {kHeard, kMirror}, {}},
    {Defect::kOutputRightDropped, "output-right-dropped", {kHeard, kMirror}, {}},
    {Defect::kWrongMatrix, "wrong-matrix", {kHeard, kMirror}, {}},
    {Defect::kNotInOutput, "not-in-output", {kHeard, kMirror}, {}},
    {Defect::kSilentAfterRecovery, "silent-after-recovery", {kHeard, kRecovery}, {}},
    {Defect::kMutedStopsSimulation, "muted-stops-simulation", {kMutedFight}, {}, {kMutedMixer}, "a fight that stands still asks for no sound"},
    {Defect::kMutedStopsMixer, "muted-stops-mixer", {kMutedMixer}, {kMutedFight, kMutedSilent}},
    {Defect::kMutedOutputLeaks, "muted-output-leaks", {kMutedSilent}, {kMutedFight, kMutedMixer}},
};
const DefectCase<Defect>* g_case = nullptr;
int g_baseline_failures = 0;

enum class Variant { kStereo, kSurround, kReal, kGuile, kMuted };
constexpr std::pair<Variant, const char*> kVariants[] = {
    {Variant::kStereo, "stereo"}, {Variant::kSurround, "surround"}, {Variant::kReal, "real"}, {Variant::kGuile, "guile"},
    {Variant::kMuted, "muted"}};
Variant g_variant = Variant::kStereo;

std::string Text(const Play& play) {
  char text[300];
  std::snprintf(text, sizeof text,
                "sound %u, player %d at %d of the screen (x %d, camera %d), level %d, pan %d, voice %08X %.4f/%.4f, "
                "file %d at %08X, queue %d/%d",
                play.sound, play.place ? play.place->side + 1 : 0, play.place ? play.place->x - play.place->camera : 0,
                play.place ? play.place->x : 0, play.place ? play.place->camera : 0, play.level, play.pan, play.voice,
                play.gains.left, play.gains.right, play.file, play.data, play.queue_head, play.queue_tail);
  return text;
}
std::string Describe() { return g_plays.empty() ? "no sound yet" : "last play: " + Text(g_plays.back()); }

// Each slot plays a tone of its own, far enough from the others to be measured under them. The slots of player 2 load the
// files of player 1, so the tone follows the slot and not the file.
constexpr int kToneStep = 375, kLowestTone = 3, kToneCount = 43;
int ToneOf(uint32_t sound) {
  return g_tones[sound] != 0 ? g_tones[sound] : kToneStep * (kLowestTone + int(sound % kToneCount));
}
int ToneOfLoading(uint32_t file) { return ToneOf(g_loading_slot.value_or(file)); }

// The samples of the output as they are, whatever is looked for in them.
struct Raw {
  double left = 0, right = 0, peak = 0, energy = 0;
  size_t nonzero = 0, sounding = 0;  // samples that are not zero, and frames from the first to the last of them
  int hz = 0;                        // the strongest tone of the loudest period
};

Raw MeasureRaw(const Pcm& pcm, size_t from = 0, size_t frames = size_t(-1)) {
  Pcm part;
  part.channels = pcm.channels;
  from = std::min(from, pcm.frames());
  frames = std::min(frames, pcm.frames() - from);
  part.samples.assign(pcm.samples.begin() + std::ptrdiff_t(from * pcm.channels),
                      pcm.samples.begin() + std::ptrdiff_t((from + frames) * pcm.channels));
  Raw raw{part.Rms(0), part.Rms(1), part.Peak()};
  size_t first = frames, last = 0, loudest = 0;
  double most = 0, energy = 0;
  for (size_t i = 0; i < frames; ++i) {
    bool sounds = false;
    for (uint32_t channel = 0; channel < part.channels; ++channel) {
      const double sample = part.at(i, channel);
      energy += sample * sample, raw.nonzero += sample != 0, sounds |= sample != 0;
    }
    if (sounds) first = std::min(first, i), last = i;
    if ((i + 1) % kWindow != 0) continue;
    if (energy > most) most = energy, loudest = i + 1 - kWindow;
    raw.energy += energy, energy = 0;
  }
  raw.energy += energy;
  if (raw.nonzero == 0) return raw;
  raw.sounding = last - first + 1;
  Pcm period;
  period.channels = 1;
  for (size_t i = loudest; i < std::min(loudest + kWindow, frames); ++i) {
    period.samples.push_back(part.at(i, 0) + part.at(i, 1));
  }
  double strongest = 0;
  for (int i = 0; i < kToneCount; ++i) {
    const int hz = kToneStep * (kLowestTone + i);
    const std::vector<double> level = Levels(period, hz);
    if (!level.empty() && level[0] > strongest) strongest = level[0], raw.hz = hz;
  }
  return raw;
}

struct Heard {
  double left = 0, right = 0;
  Raw raw{};
};

std::string Text(const Heard& heard, uint32_t sound) {
  const Raw& raw = heard.raw;
  char text[300];
  std::snprintf(text, sizeof text,
                ", heard %.4f/%.4f at %d Hz; the samples: RMS %.5f/%.5f, peak %.5f, energy %.3f, %zu not zero over %.1f ms, "
                "strongest tone %d Hz",
                heard.left, heard.right, ToneOf(sound), raw.left, raw.right, raw.peak, raw.energy, raw.nonzero,
                double(raw.sounding) * 1000 / kRate, raw.hz);
  return text;
}

// The level of a tone on both sides while it sounds, the median over its periods.
Heard Measure(const Pcm& pcm, int hz, size_t from = 0, size_t periods = size_t(-1)) {
  std::array<std::vector<double>, 2> levels;
  double loudest = 0;
  for (uint32_t side = 0; side < 2; ++side) {
    levels[side] = Levels(pcm, hz, from, side);
    if (levels[side].size() > periods) levels[side].resize(periods);
  }
  for (size_t i = 0; i < levels[0].size(); ++i) loudest = std::max(loudest, levels[0][i] + levels[1][i]);
  std::array<std::vector<double>, 2> sounding;
  for (size_t i = 0; loudest > 1e-4 && i < levels[0].size(); ++i) {
    if (levels[0][i] + levels[1][i] < loudest / 2) continue;
    for (size_t side = 0; side < 2; ++side) sounding[side].push_back(levels[side][i]);
  }
  const size_t frames = periods == size_t(-1) ? periods : periods * kWindow;
  Heard heard{0, 0, MeasureRaw(pcm, from, frames)};
  if (sounding[0].size() >= 2) heard.left = Median(sounding[0]), heard.right = Median(sounding[1]);
  return heard;
}

struct Stage : FightArena {
  const Build& build;
  rex::apu::IAudioSystem& audio;
  Pcm tape{};
  double played = 0;  // periods the frames so far are worth
  double full = 0;    // the level of a tone at full volume on one side
  int stalls = 0;
  uint8_t clock = 0;
  bool muted = false;

  Stage(const Build& game, PPCContext& guest_ctx, uint8_t* guest_base, rex::apu::IAudioSystem& output)
      : FightArena{game.fight, guest_ctx, guest_base}, build(game), audio(output) {}

  void Scene(const std::string& what) const {
    SetCrashScene(std::string(fight.name) + ", " + what);
    std::printf("%s\n", what.c_str());
  }
  std::string Where(const std::string& what) const { return std::string(fight.name) + ", " + what; }

  // The game's sound loaders, with their files served from memory.
  template <typename Work>
  void Loading(Work&& load) {
    const uint8_t active = Byte(build.fight_active);
    Byte(build.fight_active, 0);
    g_fight = false, g_serving = true;
    load();
    g_fight = true, g_serving = false;
    Byte(build.fight_active, active);
  }
  void LoadFighterSounds(uint32_t fighter) {
    Loading([&] { Call(build.load_group, {fighter}); });
    Byte(build.loaded_fighters + fighter, 1);
  }
  void FreeFighterSounds(uint32_t fighter) {
    Loading([&] { Call(build.free_group, {fighter}); });
    Byte(build.loaded_fighters + fighter, 0);
  }

  bool HasVoice(uint32_t sound) const {
    return Word(build.slots + sound * ssf2t::kEffectSlotBytes + ssf2t::kEffectSlotVoice) != 0;
  }
  bool QueueIsEmpty() const { return Half(Variable(kQueueTail)) == Half(Variable(kQueueHead)); }

  Pcm Pull() {
    if (!WaitUntil([this] { return audio.GetStats().queued_frames >= 4; }, std::chrono::seconds(2))) ++stalls;
    Pcm period = Capture().Pull(1);
    Distort(period);
    Expect(period.Finite() && period.Clipped() == 0, kOutput, Where(Describe()));
    return period;
  }

  // The output until what plays has ended, or for `limit` periods.
  Pcm Listen(size_t limit = 4000) {
    Pcm heard;
    size_t silent = 0;
    bool sounded = false;
    for (size_t i = 0; i < limit && silent < (sounded ? 24u : 64u); ++i) {
      const Pcm period = Pull();
      const bool quiet = period.Peak() < 1e-5;
      sounded |= !quiet;
      silent = quiet ? silent + 1 : 0;
      heard.channels = period.channels;
      heard.samples.insert(heard.samples.end(), period.samples.begin(), period.samples.end());
    }
    for (uint32_t channel = 2; channel < heard.channels; ++channel) {
      Expect(heard.Rms(channel) < 1e-5, kFront, Where(Describe() + ", channel " + std::to_string(channel)));
    }
    if (limit >= 4000) Expect(silent > 0, kOutput, Where("the end of " + Describe()));
    return heard;
  }

  // The game's own request for a sound at a fighter's place on the screen, and its queue.
  std::optional<Play> Emit(int side, int from_screen_edge, uint32_t sound) {
    const size_t before = g_plays.size();
    const uint32_t active = Word(Variable(kActiveFighter));
    Word(Variable(kActiveFighter), Fighter(side));
    Half(Fighter(side) + kX, uint16_t(int16_t(Half(block + kCameraX)) + from_screen_edge));
    Half(Variable(kSoundHere), uint16_t(sound));
    Call(build.sound_here);
    Call(build.run_queue);
    Word(Variable(kActiveFighter), active);
    SetCrashState(Describe());
    return g_plays.size() == before + 1 ? std::optional(g_plays.back()) : std::nullopt;
  }

  Heard HeardOf(const Pcm& pcm, uint32_t sound, size_t from = 0, size_t periods = size_t(-1)) const {
    const Heard levels = Measure(pcm, ToneOf(sound), from, periods);
    return {levels.left / full, levels.right / full, levels.raw};
  }

  bool Check(const std::optional<Play>& play, const Heard& heard, int from_screen_edge, const char* check,
             const std::string& what) const {
    if (!play) return Expect(false, check, Where(what + ": no sound played")), false;
    const std::string where = Where(what + ": " + Text(*play) + Text(heard, play->sound));
    const auto close = [&heard](const SideGains& wanted) {
      return Near(heard.left, wanted.left, 0.02) && Near(heard.right, wanted.right, 0.02);
    };
    Expect(Same(play->gains, GainsOf(play->level, play->pan)), kGain, where);
    Expect(close(play->gains), kHeard, where);
    if (play->place) {
      Expect(play->pan == PanAt(play->place->x - play->place->camera), kPosition, where);
    }
    if (from_screen_edge == kNoPosition) return true;
    const bool right = close(GainsOf(0, PanAt(from_screen_edge)));
    Expect(right, check, where);
    return right;
  }

  Heard Hear(int side, int from_screen_edge, uint32_t sound, const char* check, const std::string& what) {
    const std::optional<Play> play = Emit(side, from_screen_edge, sound);
    const Heard heard = HeardOf(Listen(), play ? play->sound : sound);
    Check(play, heard, from_screen_edge, check, what);
    if (play && heard.raw.peak > 1e-4) {
      Expect(heard.raw.hz == ToneOf(play->sound), kTone, Where(what + ": " + Text(*play) + Text(heard, play->sound)));
    }
    return heard;
  }
  void HearBothSides(uint32_t sound, const char* check, const std::string& what) {
    for (const int place : {kOnLeft, kOnRight}) Hear(0, place, sound, check, what);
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
    if (xaudio != 0) return false;
    LoadStage(0);
    for (const uint32_t fighter : seats) LoadFighterSounds(fighter);
    for (uint32_t slot = kFirstSharedFile; slot <= kLastSharedFile; ++slot) {
      Expect(g_files[slot] == int(slot - character::kPlayerTwoVoiceOffset), kSetup,
             Where("sound " + std::to_string(slot) + " from file " + std::to_string(g_files[slot])));
    }
    Scene("the start of the fight");
    SeatFighters();
    const int seated = Byte(build.fight_active);
    PlayRound();
    const int fighting = Byte(build.fight_active);
    char state[160];
    std::snprintf(state, sizeof state,
                  "a fight the round makes active: expected 0 then 1, observed %d then %d, phase %d, step %d", seated,
                  fighting, Half(block + kFightPhase), Half(block + kFightStep));
    Expect(seated == 0 && fighting == 1, kSetup, Where(state));
    Drain();
    return true;
  }

  std::array<uint32_t, 2> seats = g_variant == Variant::kGuile ? std::array<uint32_t, 2>{kGuile, kGuile}
                                                               : std::array<uint32_t, 2>{kRyu, kKen};

  void SeatFighters() {
    Word(fight.game_state, block);
    Call(fight.seed, {1, 0, 0});
    Byte(fight.style, kRemix);
    Byte(fight.mode, kLocalMatch);
    Byte(block + kSidesInPlay, 3);
    Byte(block + kDifficulty, 3);
    for (int side = 0; side < 2; ++side) {
      Byte(Fighter(side) + kSide, uint8_t(side));
      Byte(Fighter(side) + kCharacter, uint8_t(seats[size_t(side)]));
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

  void LoadStage(uint32_t stage) {
    Byte(build.stage_tables + stage, 1);
    Loading([&] { Call(build.load_stage, {stage}); });
  }

  // A frame of the fight and the sound of a sixtieth of a second.
  void Frame(uint16_t first = 0, uint16_t second = 0) {
    Half(block + kPadWord[0], first), Half(block + kPadWord[1], second);
    const bool still = muted && Has(Defect::kMutedStopsSimulation) && Half(block + kFightPhase) == kFighting;
    if (!still) Call(fight.step);
    Call(build.run_queue);
    SetCrashState(Describe());
    if (muted && Has(Defect::kMutedStopsMixer)) return;
    for (played += kRate / 60 / double(kWindow); played >= 1.0; played -= 1.0) {
      const Pcm period = Pull();
      tape.channels = period.channels;
      tape.samples.insert(tape.samples.end(), period.samples.begin(), period.samples.end());
      g_tape_frames = tape.frames();
    }
  }

  void Drain() {
    for (int i = 0; i < 256 && !QueueIsEmpty(); ++i) Call(build.run_queue);
    Listen();
  }

  void PlayRound() {
    Half(block + kSubPhase, 4);
    Call(fight.seed, {1, 0, 0});
    Half(block + kFightPhase, 6);
    Half(block + kFightStep, 0);
    for (int i = 0; i < 1000 && Half(block + kFightPhase) < kFighting; ++i) {
      const bool entrance = Half(block + kFightPhase) == kRoundIntro && Half(block + kFightStep) == kWaitsForTheEntrance;
      if (entrance) Byte(block + kEntrance, 0);
      Frame();
    }
    Expect(Half(block + kFightPhase) == kFighting, kSetup, Where("a round that starts"));
  }
  void Rematch() {
    Word(Variable(0x83C133A0), seats[0]), Word(Variable(0x83C1339C), seats[1]);
    Byte(Variable(0x83C13398), 1), Byte(Variable(0x83C13397), 1);
    Call(build.restart_match);
    PlayRound();
  }

  // The round announces itself with the first two sounds since the launch.
  void FirstSounds() {
    Scene("the first sounds since the launch");
    if (g_plays.size() < 2) return Expect(false, kSetup, Where("a round that announces itself"));
    const Play &first = g_plays[0], &second = g_plays[1];
    const Raw alone = MeasureRaw(tape, first.at, second.at - first.at), next = MeasureRaw(tape, second.at);
    std::printf("  the first: RMS %.5f/%.5f, the next: RMS %.5f/%.5f\n", alone.left, alone.right, next.left, next.right);
    Expect(Same(first.gains, {1.0f, 0.0f}) && alone.left > 0.001 && alone.right < 1e-5, kFirstSound, Where(Text(first)));
    Expect(Same(second.gains, {0.5f, 0.5f}) && next.left > 0.001 && next.right > 0.001, kFirstSound, Where(Text(second)));
  }

  void Calibrate() {
    FirstSounds();
    if (g_variant == Variant::kReal) return;
    Scene("the level of a whole sound");
    const uint32_t sound = SideSound(0);
    const std::optional<Play> centred = Emit(0, kCentre, sound);
    const Heard middle = Measure(Listen(), ToneOf(sound));
    full = middle.left + middle.right;
    Expect(centred && full > 0.01 && Near(middle.left, middle.right, full * 0.01), kSetup,
           Where("a sound in the middle"));
    if (full <= 0) full = 1;
    HearBothSides(sound, kFirstSound, "the next sounds");
  }

  // A voice of the fighter of this side.
  uint32_t SideSound(int side) const {
    if (g_variant == Variant::kGuile) return side == 0 ? 113 : 327;
    return side == 0 ? character::kRyuShoryukenSound : character::kKenShoryukenSound + character::kPlayerTwoVoiceOffset;
  }

  void Positions() {
    Scene("both players at every place of the screen");
    constexpr int kPlaces[] = {-24, 0, 24, kOnLeft, 96, 144, kCentre, 240, 288, kOnRight, 360, 384, 408};
    std::array<std::vector<Heard>, 2> heard;
    for (int side = 0; side < 2; ++side) {
      for (const int place : kPlaces) {
        heard[size_t(side)].push_back(Hear(side, place, SideSound(side), kMirror, "at " + std::to_string(place)));
        const Heard& now = heard[size_t(side)].back();
        std::printf("  player %d at %3d: pan %3d, voice %.4f/%.4f, heard %.4f/%.4f, total %.4f, RMS %.5f/%.5f, %d Hz\n",
                    side + 1, place, g_plays.back().pan, g_plays.back().gains.left, g_plays.back().gains.right, now.left,
                    now.right, now.left + now.right, now.raw.left, now.raw.right, now.raw.hz);
      }
    }
    for (size_t i = 0; i < std::size(kPlaces); ++i) {
      const Heard &first = heard[0][i], &second = heard[1][i], &mirrored = heard[0][std::size(kPlaces) - 1 - i];
      const std::string where = Where("at " + std::to_string(kPlaces[i]));
      Expect(Near(first.left, second.left, 0.02) && Near(first.right, second.right, 0.02), kMirror,
             where + ", both players");
      Expect(Near(first.left, mirrored.right, 0.036) && Near(first.right, mirrored.left, 0.036), kMirror,
             where + ", mirrored");
      Expect(Near(first.left + first.right, 1.0, 0.03), kMirror, where + ", the whole sound");
      if (kPlaces[i] == kCentre) continue;
      Expect((first.left > first.right) == (kPlaces[i] < kCentre), kMirror, where + ", the louder side");
    }
  }

  // Other samples for a slot, or its own again.
  void GiveTone(uint32_t sound, int hz) {
    g_tones[sound] = hz;
    const uint32_t slot = build.slots + sound * ssf2t::kEffectSlotBytes, data = Word(slot + ssf2t::kEffectSlotData);
    const double step = 2.0 * std::numbers::pi * ToneOf(sound) / kRate;
    for (uint32_t i = 0; i < Word(slot + kSlotDataBytes) / 2; ++i) {
      Half(data + i * 2, uint16_t(int16_t(std::lround(8000.0 * std::sin(step * i)))));
    }
  }

  void ByBothPlayers(const std::array<uint32_t, 2>& sounds, const std::string& what) {
    for (const int first : {0, 1}) {
      for (const int place : {kOnLeft, kCentre, kOnRight}) {
        for (const int side : {first, 1 - first}) {
          Hear(side, place, sounds[size_t(side)], kIsolated, what + ", player " + std::to_string(first + 1) + " first");
        }
      }
    }
  }

  void Isolation() {
    constexpr uint32_t kOne = character::kRyuHadokenSound, kTwo = kOne + character::kPlayerTwoVoiceOffset;
    Scene("the same sounds from both players");
    ByBothPlayers({kOne, kOne}, "player 1's voice");
    ByBothPlayers({kTwo, kTwo}, "player 2's voice");
    ByBothPlayers({kOne, kTwo}, "each player's voice");
    const int one = ToneOf(kOne), two = ToneOf(kTwo);
    Scene("the same samples in both voices");
    GiveTone(kTwo, one);
    ByBothPlayers({kOne, kTwo}, "the same samples");
    Scene("the samples of both voices swapped");
    GiveTone(kOne, two);
    ByBothPlayers({kOne, kTwo}, "swapped samples");
    const std::optional<Play> left = Emit(0, kOnLeft, kOne), right = Emit(1, kOnRight, kTwo);
    const Pcm both = Listen();
    Check(left, HeardOf(both, kOne), kOnLeft, kIsolated, "swapped samples at once, player 1");
    Check(right, HeardOf(both, kTwo), kOnRight, kIsolated, "swapped samples at once, player 2");
    GiveTone(kOne, 0);
    GiveTone(kTwo, 0);
    Scene("a new voice and the same one again");
    FreeFighterSounds(kRyu);
    Expect(!HasVoice(kTwo), kSetup, Where("a voice that was freed"));
    LoadFighterSounds(kRyu);
    Hear(1, kOnRight, kTwo, kIsolated, "a new voice");
    const uint32_t voice = g_plays.back().voice;
    Hear(1, kOnLeft, kTwo, kIsolated, "a used voice");
    Expect(voice != 0 && g_plays.back().voice == voice, kIsolated,
           Where("the voice is used again: " + Text(g_plays.back())));
  }

  void Crossing() {
    Scene("fighters who cross while their sounds play");
    constexpr uint32_t kSwing[] = {72, 260};
    for (int side = 0; side < 2; ++side) {
      for (const auto& [from, to] : {std::pair{kOnLeft, kOnRight}, {kOnRight, kOnLeft}}) {
        const std::string what = "player " + std::to_string(side + 1) + " from " + std::to_string(from);
        const std::optional<Play> before = Emit(side, from, kSwing[side]);
        Pcm all;
        for (int i = 0; i < 6; ++i) Append(all, Pull());
        const std::optional<Play> after = Emit(side, to, SideSound(side));
        Append(all, Listen());
        Check(before, HeardOf(all, kSwing[side]), from, kCrossing, what + ", the sound that plays");
        Check(after, HeardOf(all, SideSound(side)), to, kCrossing, what + ", the next sound");
      }
    }
  }
  static void Append(Pcm& all, const Pcm& more) {
    all.channels = more.channels;
    all.samples.insert(all.samples.end(), more.samples.begin(), more.samples.end());
  }

  void Together() {
    Scene("both fighters at once");
    // The second pair is the same voice of the same fighter, as each player has it.
    const std::pair<uint32_t, uint32_t> pairs[] = {
        {SideSound(0), SideSound(1)},
        {character::kRyuHadokenSound, character::kRyuHadokenSound + character::kPlayerTwoVoiceOffset}};
    for (const auto& [sound, other] : pairs) {
      for (const auto& [first, second] : {std::pair{kOnLeft, kOnRight}, {kOnRight, kOnLeft}}) {
        const std::optional<Play> one = Emit(0, first, sound), two = Emit(1, second, other);
        const Pcm both = Listen();
        Check(one, HeardOf(both, sound), first, kTogether, "player 1");
        Check(two, HeardOf(both, other), second, kTogether, "player 2");
      }
    }
  }

  void Alternate() {
    Scene("hundreds of plays from side to side");
    const auto listen = [this](const char* when) {
      for (int side = 0; side < 2; ++side) {
        for (const int place : {kOnLeft, kOnRight}) Hear(side, place, SideSound(side), kRepeat, when);
      }
    };
    listen("before");
    int wrong = 0;
    constexpr int kPlays = 400;
    for (int i = 0; i < kPlays; ++i) {
      const std::optional<Play> play = Emit(i / 2 % 2, i % 2 == 0 ? kOnLeft : kOnRight, SideSound(i / 2 % 2));
      wrong += !play || !Same(play->gains, GainsOf(play->level, play->pan));
      for (int periods = i % 4; periods > 0; --periods) Pull();
    }
    Expect(wrong == 0, kGain, Where(std::to_string(wrong) + " of " + std::to_string(kPlays) + " plays"));
    Listen();
    listen("after");
  }

  void Recreated() {
    const auto listen = [this](const std::string& what) {
      Scene("sounds after " + what);
      Drain();
      int missing = 0;
      for (const uint32_t sound : {SideSound(0), 72u, 414u, 415u}) {
        for (const int place : {kOnRight, kOnLeft}) {
          const bool first = !HasVoice(sound);
          missing += first;
          Hear(0, place, sound, first ? kFirstPlay : kRecreated, what);
        }
      }
      return missing;
    };
    for (const uint32_t stage : {1u, 6u}) LoadStage(stage), listen("stage " + std::to_string(stage));
    for (const uint32_t fighter : seats) FreeFighterSounds(fighter);
    for (const uint32_t fighter : seats) LoadFighterSounds(fighter);
    listen("the fighters are loaded again");
    Loading([this] { Call(build.free_group, {kMenuReturn}); });
    LoadStage(0);
    Expect(listen("a return to the menu") > 0, kSetup, Where("sounds without a voice after the menu"));
    if (g_case) return;
    PlayRound();
    listen("a new round");
    Rematch();
    listen("a rematch");
  }

  void Recovery() {
    Scene("a paused output");
    std::this_thread::sleep_for(std::chrono::milliseconds(300));
    HearBothSides(SideSound(0), kRecovery, "after a pause");
    Scene("a lost device");
    const int opens = Capture().opens;
    Capture().lost = true;
    const bool opened = WaitUntil(
        [opens] {
          std::this_thread::sleep_for(std::chrono::milliseconds(1));
          return Capture().opens.load() > opens;
        },
        std::chrono::seconds(15));
    Expect(opened, kSetup, Where("a lost device is opened again"));
    g_recovered = true;
    Listen();
    HearBothSides(SideSound(0), kRecovery, "after the device returned");
    g_recovered = false;
  }

  void OverMusic() {
    Scene("sounds over music");
    constexpr size_t kPeriods = 80;
    Call(build.music_play, {Word(build.stage_music)});
    Listen(200);
    const double music = Median(Levels(Listen(kPeriods), g_archive.music_hz));
    Expect(music > 0.01, kSetup, Where("the music is heard"));
    for (const int place : {kOnLeft, kOnRight}) {
      const std::optional<Play> play = Emit(0, place, SideSound(0));
      const Pcm mix = Listen(kPeriods);
      Check(play, HeardOf(mix, SideSound(0)), place, kOverMusic, "over music");
      Expect(Near(Median(Levels(mix, g_archive.music_hz)) / music, 1.0, 0.02), kOverMusic, Where("the level of the music"));
    }
    Call(build.music_stop);
    Listen();
  }

  std::vector<uint32_t> SoundsOf(uint32_t fighter) const {
    std::vector<uint32_t> sounds;
    for (uint32_t sound = 0; sound < ssf2t::kEffectSlotCount; ++sound) {
      const uint32_t flags = Word(build.flags + sound * 4);
      const bool extra = std::ranges::contains(character::kEvilSounds, sound, &character::EvilSound::id) ||
                         std::ranges::contains(character::kViolentSounds, sound, &character::ViolentSound::id);
      if (flags == 0xFFFFFFFF || extra) continue;
      if (fighter == kAkuma ? (flags & 16) != 0 : (flags & 1007) == fighter) sounds.push_back(sound);
    }
    return sounds;
  }

  template <typename Work>
  void WithFighter(uint32_t fighter, Work&& work) {
    const bool seated = std::ranges::find(seats, fighter) != seats.end();
    if (!seated) LoadFighterSounds(fighter);
    work();
    if (!seated) FreeFighterSounds(fighter);
  }

  void Roster() {
    size_t sounds = 0;
    for (uint32_t fighter = 0; fighter < ssf2t::kSoundFighters; ++fighter) {
      Scene("the sounds of fighter " + std::to_string(fighter));
      WithFighter(fighter, [&] {
        const std::vector<uint32_t> own = SoundsOf(fighter);
        Expect(!own.empty(), kSetup, Where("fighter " + std::to_string(fighter) + " has sounds"));
        for (const uint32_t sound : own) HearBothSides(sound, kEvery, "fighter " + std::to_string(fighter));
        sounds += own.size();
      });
    }
    std::printf("  %zu sounds from both sides\n", sounds);
    Expect(sounds >= 200, kSetup, Where("the sounds of the roster"));
    ExtraFighters();
  }

  // The clips of Evil Ryu and Violent Ken are recordings, so their sides are compared by energy.
  void ExtraFighters() {
    Scene("the voices of Evil Ryu and Violent Ken");
    character::SetRequestedIdentity(0, character::FighterIdentity::kEvilRyu);
    character::SetRequestedIdentity(1, character::FighterIdentity::kViolentKen);
    const std::vector<uint32_t> evil = {character::kRyuShoryukenSound, character::kRyuHadokenSound,
                                        character::kRyuTatsumakiSound, character::kRyuKoSound};
    const std::vector<uint32_t> violent = {character::kKenShoryukenSound, character::kKenHadokenSound,
                                           character::kKenTatsumakiSound, character::kKenThrowSound};
    for (const uint32_t sound : evil) CompareEnergy(0, sound, true);
    for (const uint32_t sound : violent) CompareEnergy(1, sound + character::kPlayerTwoVoiceOffset, true);
    character::ResetIdentities();
  }

  void CompareEnergy(int side, uint32_t sound, bool replaced) {
    std::array<Pcm, 2> pcm;
    std::array<std::optional<Play>, 2> plays;
    for (size_t i = 0; i < 2; ++i) {
      plays[i] = Emit(side, i == 0 ? kOnLeft : kOnRight, sound);
      pcm[i] = Listen();
      const bool own = plays[i] && (plays[i]->sound != sound) == replaced;
      Expect(own, kSetup, Where("sound " + std::to_string(sound) + ", " + (plays[i] ? Text(*plays[i]) : "no sound played")));
      if (!plays[i]) return;
      Expect(Same(plays[i]->gains, GainsOf(plays[i]->level, plays[i]->pan)), kGain, Where(Text(*plays[i])));
    }
    const double left = pcm[0].Energy(0), right = pcm[1].Energy(1);
    const double far_right = pcm[0].Energy(1), far_left = pcm[1].Energy(0);
    const std::string where = Where(Text(*plays[0]));
    Expect(left > 0 && right > 0 && far_left > 0 && far_right > 0, kEvery, where + ", heard on both sides");
    if (left <= 0 || right <= 0 || far_left <= 0 || far_right <= 0) return;
    const SideGains wanted = GainsOf(0, PanAt(kOnLeft));
    const double between = 20 * std::log10(wanted.left / wanted.right);
    std::printf("  sound %u as %u: RMS %.5f/%.5f on the left, %.5f/%.5f on the right, peaks %.4f and %.4f\n", sound,
                plays[0]->sound, pcm[0].Rms(0), pcm[0].Rms(1), pcm[1].Rms(0), pcm[1].Rms(1), pcm[0].Peak(), pcm[1].Peak());
    Expect(Near(Decibels(left, right), 0, 0.5) && Near(Decibels(far_right, far_left), 0, 0.5), kEvery, where + ", mirrored");
    Expect(Near(Decibels(left, far_right), between, 0.1) && Near(Decibels(right, far_left), between, 0.1), kEvery,
           where + ", between the sides");
  }

  void RealSounds() {
    Scene("the game's own recordings");
    Expect(g_archive.real_served > 200, kSetup, Where("the sounds come from the game's archive"));
    constexpr std::pair<uint32_t, uint32_t> kSounds[] = {
        {kRyu, 70},  {kRyu, 72}, {kRyu, 75}, {kRyu, 78},   {kRyu, 81},   {kRyu, 96},    {kRyu, 97},
        {kRyu, 98},  {kRyu, 99}, {kKen, 104}, {kGuile, 113}, {kAkuma, 119}, {kGuile, 391}, {kRyu, 385}};
    for (const auto& [fighter, sound] : kSounds) WithFighter(fighter, [&] { CompareEnergy(0, sound, false); });
    for (const uint32_t sound : {character::kRyuShoryukenSound, character::kRyuHadokenSound}) SameRecording(sound);
  }

  void SameRecording(uint32_t sound) {
    const uint32_t copy = sound + character::kPlayerTwoVoiceOffset;
    for (const int place : {kOnLeft, kCentre, kOnRight}) {
      const std::optional<Play> one = Emit(0, place, sound);
      const Pcm first = Listen();
      const std::optional<Play> two = Emit(1, place, copy);
      const Pcm second = Listen();
      const auto text = [](const std::optional<Play>& play) { return play ? Text(*play) : "no sound played"; };
      const std::string where = Where(text(one) + " and " + text(two));
      const bool same_file = one && two && one->file == int(sound) && two->file == one->file;
      Expect(same_file, kSetup, where);
      for (uint32_t channel = 0; channel < 2; ++channel) {
        const double energy = first.Energy(channel), other = second.Energy(channel);
        Expect(energy > 0 && other > 0 && Near(Decibels(energy, other), 0, 0.5), kIsolated, where);
      }
    }
  }

  struct Action {
    const char* name;
    int side;
    int from_screen_edge;
    int gap;
    int frames;
    std::vector<Input> pads;  // of a fighter who looks to the right
    std::vector<uint32_t> sounds;
  };

  // Both fighters stand with nothing left in the queue.
  void Rest() {
    int still = 0;
    for (int i = 0; i < 300 && still < 20; ++i) {
      Byte(block + kClock, clock);
      Frame();
      still = Byte(Fighter(0) + kState) == 0 && Byte(Fighter(1) + kState) == 0 && QueueIsEmpty() ? still + 1 : 0;
    }
  }

  void Act(const Action& action) {
    Scene(action.name);
    for (int side = 0; side < 2; ++side) {
      Half(Fighter(side) + kHealth, uint16_t(kFullHealth));
      Half(Fighter(side) + kX, side == 0 ? 570 : 710);
    }
    Rest();
    Listen();
    tape.samples.clear();
    g_tape_frames = 0;
    const int ahead = action.side == 0 ? 1 : -1, x = int16_t(Half(block + kCameraX)) + action.from_screen_edge;
    Half(Fighter(action.side) + kX, uint16_t(x));
    Half(Fighter(1 - action.side) + kX, uint16_t(x + ahead * action.gap));
    const size_t before = g_plays.size();
    std::vector<uint16_t> pads;
    for (const Input& input : action.pads) pads.insert(pads.end(), size_t(input.frames), input.pad);
    for (size_t i = 0; i < size_t(action.frames); ++i) {
      const uint16_t pad = i >= pads.size() ? uint16_t(0) : action.side == 0 ? pads[i] : MirroredPad(pads[i]);
      Frame(action.side == 0 ? pad : uint16_t(0), action.side == 0 ? uint16_t(0) : pad);
    }
    Append(tape, Listen());
    const std::vector<Play> plays(g_plays.begin() + std::ptrdiff_t(before), g_plays.end());
    for (const uint32_t sound : action.sounds) {
      Expect(std::ranges::contains(plays, sound, &Play::sound), kSetup,
             Where(std::string(action.name) + " plays sound " + std::to_string(sound)));
    }
    for (size_t i = 0; i < plays.size(); ++i) CheckInFight(plays, i, action.name);
  }

  void CheckInFight(const std::vector<Play>& plays, size_t index, const char* name) {
    constexpr size_t kPeriods = 44;  // longer than a sound and the queue of the device
    const Play& play = plays[index];
    const auto alone = [&](const Play& other) {
      const size_t apart = play.at > other.at ? play.at - other.at : other.at - play.at;
      return &other == &play || ToneOf(other.sound) != ToneOf(play.sound) || apart > kPeriods * kWindow;
    };
    if (!std::ranges::all_of(plays, alone)) {
      return Expect(Same(play.gains, GainsOf(play.level, play.pan)), kGain, Where(std::string(name) + ": " + Text(play)));
    }
    const Heard heard = HeardOf(tape, play.sound, play.at, kPeriods);
    const int from_screen_edge = play.place ? play.place->x - play.place->camera : kNoPosition;
    Check(play, heard, from_screen_edge, kFight, name);
    const double volume = std::clamp((play.level + 100) / 100.0, 0.0, 1.0);
    Expect(Near(heard.left + heard.right, volume, 0.03), kFight,
           Where(std::string(name) + ": " + Text(play) + ", the whole sound"));
    std::printf("  %s%s\n", Text(play).c_str(), Text(heard, play.sound).c_str());
  }

  void Fights() {
    constexpr uint16_t kHeavyPunch = 0x40, kHeavyKick = 0x400;
    const auto button = [](uint16_t pad, uint16_t pressed) { return uint16_t(pad | pressed); };
    const std::vector<Input> hadouken = {{kDown, 2}, {kDown | kRight, 2}, {kRight, 1}, {button(kRight, kHeavyPunch), 3}};
    const std::vector<Input> shoryuken = {
        {kRight, 3}, {kDown, 3}, {kDown | kRight, 2}, {button(kDown | kRight, kHeavyPunch), 3}};
    const std::vector<Input> hurricane = {{kDown, 2}, {kDown | kLeft, 2}, {kLeft, 1}, {button(kLeft, kHeavyKick), 3}};
    const std::vector<Input> boom = {{kLeft, 75}, {kRight, 2}, {button(kRight, kHeavyPunch), 3}};
    const std::vector<Input> punch = {{kHeavyPunch, 3}};
    const std::vector<Action> between_ryu_and_ken = {
        {"player 1's Hadouken from the left", 0, kOnLeft, 60, 60, hadouken, {97, 385}},
        {"player 1's Shoryuken on the left", 0, kOnLeft, 60, 60, shoryuken, {96}},
        {"player 2's Shoryuken on the right", 1, kOnRight, 60, 60, shoryuken, {315}},
        {"player 2's Hadouken from the right", 1, kOnRight, 60, 60, hadouken, {316, 388}},
        {"player 1's punch on the left", 0, kOnLeft, 60, 40, punch, {72}},
        {"player 2's punch on the right", 1, kOnRight, 60, 40, punch, {260}},
        {"player 2's hurricane kick across the screen", 1, kOnRight, 60, 60, hurricane, {317}},
        {"player 1's throw", 0, kOnLeft, 30, 50, {{button(kRight, kHeavyPunch), 3}}, {}},
        {"player 1 jumps over player 2", 0, 120, 60, 50, {{kUp | kRight, 3}}, {81}},
    };
    const std::vector<Action> between_two_guiles = {
        {"player 1's Sonic Boom from the left", 0, kOnLeft, 120, 100, boom, {113, 391}},
        {"player 2's Sonic Boom from the right", 1, kOnRight, 120, 100, boom, {327, 392}},
        {"player 1's punch on the left", 0, kOnLeft, 60, 40, punch, {72}},
        {"player 2's punch on the right", 1, kOnRight, 60, 40, punch, {260}},
    };
    PlayRound();
    clock = Byte(block + kClock);
    for (const Action& action : g_variant == Variant::kGuile ? between_two_guiles : between_ryu_and_ken) Act(action);
    Drain();
  }

  // One tick of a fight, as far as a player can tell.
  struct Tick {
    uint16_t phase = 0;
    uint8_t clock = 0;
    std::array<uint16_t, 2> x{}, health{};
    std::array<uint32_t, 2> animation{};
    std::array<uint8_t, 2> state{};
    std::vector<uint8_t> random;
    bool operator==(const Tick&) const = default;
  };
  Tick Now() const {
    const uint32_t random = fight.guest == ssf2t::GuestVersion::kTitleUpdate023
                                ? ssf2t::netplay::TitleUpdate023Netplay::kRngState
                                : ssf2t::netplay::Base013Netplay::kRngState;
    Tick tick;
    tick.phase = Half(block + kFightPhase);
    tick.clock = Byte(block + kClock);
    for (size_t side = 0; side < 2; ++side) {
      const uint32_t fighter = Fighter(int(side));
      tick.x[side] = Half(fighter + kX);
      tick.health[side] = Half(fighter + kHealth);
      tick.animation[side] = Word(fighter + kAnimation);
      tick.state[side] = Byte(fighter + kState);
    }
    tick.random.assign(At(random), At(random) + ssf2t::netplay::kRngStateBytes);
    return tick;
  }

  struct FightRun {
    std::vector<Tick> ticks;
    std::vector<uint32_t> sounds;
    size_t frames = 0;  // that the output took
    uint32_t most_queued = 0;
    double peak = 0;
    int stalls = 0;
  };
  // From the first tick of a rematch, both players at once. Nobody is knocked out.
  FightRun RunFight() {
    constexpr int kTicks = 600;
    constexpr uint16_t kHeavyPunch = 0x40, kHeavyKick = 0x400;
    Rematch();
    tape = {};
    g_tape_frames = 0;
    played = 0;
    const size_t before = g_plays.size();
    const int stalls_before = stalls;
    FightRun run;
    for (int i = 0; i < kTicks; ++i) {
      const int beat = i % 40;
      const uint16_t first = beat < 24 ? kRight : beat < 27 ? kHeavyPunch : uint16_t(0);
      const uint16_t second = beat < 3 ? uint16_t(kUp | kLeft) : beat > 30 && beat < 34 ? kHeavyKick : uint16_t(0);
      for (int side = 0; side < 2; ++side) {
        if (Half(Fighter(side) + kHealth) < 60) Half(Fighter(side) + kHealth, uint16_t(kFullHealth));
      }
      Frame(first, second);
      run.ticks.push_back(Now());
      run.most_queued = std::max(run.most_queued, audio.GetStats().queued_frames);
    }
    for (size_t i = before; i < g_plays.size(); ++i) run.sounds.push_back(g_plays[i].sound);
    run.frames = tape.frames();
    run.peak = tape.Peak();
    run.stalls = stalls - stalls_before;
    return run;
  }

  void Mute(bool on) {
    ssf2t::local_session::Session session;
    session.muted = on;
    bool set = rex::GetSettingsRegistry().SetText(rex::SettingLayer::kRuntime, "apu.mute", "false").has_value();
    if (!Has(Defect::kMutedOutputLeaks)) {
      for (const auto& [name, value] : ssf2t::local_session::AudioSettings(session)) {
        set = set && rex::GetSettingsRegistry().SetText(rex::SettingLayer::kRuntime, name, value).has_value();
      }
    }
    muted = on;
    Expect(set, kSetup, Where("the session's sound settings"));
  }

  void Muted() {
    Scene("the same fight, heard and silent");
    (void)RunFight();  // from here on every rematch starts alike
    const FightRun heard = RunFight(), again = RunFight();
    const bool fought = std::ranges::any_of(heard.ticks, [](const Tick& tick) { return tick.health[1] < kFullHealth; }) && heard.sounds.size() > 4 && heard.peak > 0.01;
    Expect(fought && heard.ticks == again.ticks && heard.sounds == again.sounds, kSetup, Where("a fight that repeats itself"));

    Mute(true);
    const FightRun silent = RunFight();
    Mute(false);
    const auto parts = std::ranges::mismatch(heard.ticks, silent.ticks);
    Expect(heard.ticks == silent.ticks, kMutedFight, Where("tick " + std::to_string(parts.in1 - heard.ticks.begin())));
    Expect(silent.peak == 0.0, kMutedSilent, Where("peak " + std::to_string(silent.peak)));
    Expect(silent.sounds == heard.sounds && silent.frames == heard.frames && silent.stalls == 0 &&
               silent.most_queued <= std::max(heard.most_queued, again.most_queued) + 4,
           kMutedMixer,
           Where(std::to_string(silent.sounds.size()) + " sounds of " + std::to_string(heard.sounds.size()) + ", " +
                 std::to_string(silent.frames) + " frames of " + std::to_string(heard.frames) + ", at most " +
                 std::to_string(silent.most_queued) + " queued"));
    Expect(RunFight().peak > 0.01, kMutedSilent, Where("heard again after it"));
  }

  void RunCase() {
    switch (g_case->defect) {
      case Defect::kMutedStopsSimulation:
      case Defect::kMutedStopsMixer:
      case Defect::kMutedOutputLeaks: return Muted();
      case Defect::kOldPan: return Crossing();
      case Defect::kFirstPlayGain:
      case Defect::kRecreatedVoice: return Recreated();
      case Defect::kResidualGain: return Together();
      case Defect::kFades: return Alternate();
      case Defect::kSilentAfterRecovery: return Recovery();
      default: return Positions();
    }
  }
  void RunAll() {
    if (g_variant == Variant::kReal) return RealSounds();
    if (g_variant == Variant::kGuile) return Fights();
    if (g_variant == Variant::kMuted) return Muted();
    Positions();
    Crossing();
    Together();
    if (g_variant == Variant::kStereo) Isolation();
    Fights();
    if (g_variant == Variant::kSurround) return Recovery();
    Alternate();
    OverMusic();
    Roster();
    Recreated();
    Recovery();
  }
};

rex::apu::IAudioSystem* g_audio = nullptr;
std::atomic<bool> g_finished{false};

void RunInsteadOfTheGame(PPCContext& ctx, uint8_t* base) {
  g_base = base;
  g_describe = Describe;
  Stage stage{*g_build, ctx, base, *g_audio};
  if (stage.Start()) {
    stage.Calibrate();
    if (g_case) {
      stage.RunCase();
      g_baseline_failures = g_failures;
      g_failed.clear();
      g_first_pan = {};
      g_new_voices.clear();
      std::printf("with the defect %s\n", g_case->name);
      g_defect = g_case->defect;
      g_defective = true;
      stage.RunCase();
      g_defect = Defect::kNone;
    } else {
      stage.RunAll();
    }
    Expect(stage.stalls == 0, kOutput, stage.Where(std::to_string(stage.stalls) + " stalls"));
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

int Usage(const char* program) {
  std::printf("usage: %s base013|tu023 [surround|real|guile|muted|--defect=<name>], where <name> is one of:\n", program);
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
  g_archive.music_seconds = 40;
  g_archive.effect_hz = ToneOfLoading;
  g_files.fill(-1);
  g_archive.real_effects = g_variant == Variant::kReal;
  character::SetEvilAudioDirectory(source / "assets/characters");
  character::SetViolentKenAudioDirectory(source / "assets/characters");
  if (g_variant == Variant::kSurround) Capture().supported_channels = rex::apu::kAudioFrameChannels;

  AudioApp app("ssf2t_character_pan_tests", "capture");
  if (!app.Start() || !rex::ppc::AddRecompiledCode(REX_RECOMPILED_CODE())) return SetupFailed("runtime modules");
  if (!rex::GetSettingsRegistry().Register(ssf2t::Settings())) return SetupFailed("the port's settings");
  g_audio = &app.audio();
  std::string run = mode + "-" + (option.empty() ? "stereo" : option);
  std::erase_if(run, [](char c) { return c == '='; });
  const fs::path install = rex::platform::GetExecutableFolder() / "character-pan-tmp" / run;
  if (!MakeInstall(game, install, update)) return SetupFailed("a copy of the game's executable");

  FailIfStuck(std::chrono::seconds(540));
  if (!RunSession(ssf2t::GuestImage(g_build->fight.guest), install)) return SetupFailed("the title did not start");
  rex::GetSettingsRegistry().Unregister(ssf2t::Settings());
  Expect(app.Shutdown() == 0, kSetup, "the app shuts down cleanly");

  std::printf("%s %s: %d checks, %d failures\n", mode.c_str(), option.empty() ? "stereo" : option.c_str(), g_checks,
              g_failures);
  return Verdict(g_case, g_baseline_failures);
}
