// Issue #22 on a recompiled image: the game's own startup, sound loader, sound commands and XAudio, with the port's
// hooks, played into memory. Only the game's main function, its archive and the fight around the sounds are stand-ins.
// Exits 77 without the game files.
// Run: ssf2t_sound_voices_tests base013|tu023 [--defect=original|volume-before-voice|stage-frees-fighter|
//      selection-fades]

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <map>
#include <memory>
#include <numbers>
#include <optional>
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

#include "capture_audio.h"
#include "defect_proof.h"
#include "guest_image.h"
#include "guest_memory.h"
#include "sound_voices.h"
#include "updater/third_party/miniz/miniz.h"

// The port's hooks, as functions the test can leave out.
#pragma push_macro("REX_HOOK_RAW")
#undef REX_HOOK_RAW
#define REX_HOOK_RAW(name) static void Port_##name(PPCContext& __restrict ctx, uint8_t* base)
#include "../src/audio_pass_hook.cpp"
#include "../src/sound_voices_hook.cpp"
#pragma pop_macro("REX_HOOK_RAW")

namespace fs = std::filesystem;
using ssf2t::test::Capture;
using ssf2t::test::Decibels;
using ssf2t::test::Pcm;

namespace {

bool g_volume_hook = true;
bool g_stage_hook = true;

struct Gains {
  float left = 1.0f;  // a voice whose volume was never set plays at full volume
  float right = 1.0f;
  bool operator==(const Gains&) const = default;
};
std::unordered_map<uint32_t, Gains> g_voices;
std::vector<Gains> g_started;
float g_fade = 1.0f;
float g_fade_step = 1.0f;

float LoadFloat(const uint8_t* base, uint32_t address) { return std::bit_cast<float>(ssf2t::LoadBE32(base, address)); }

void CreateVoice(PPCContext& ctx, uint8_t* base, PPCFunc* original) {
  const uint32_t out = ctx.r4.u32;
  original(ctx, base);
  if (const uint32_t voice = ssf2t::LoadBE32(base, out)) g_voices[voice] = {};
}

void SetVoiceVolume(PPCContext& ctx, uint8_t* base, PPCFunc* original) {
  const uint32_t source = ssf2t::LoadBE32(base, ctx.r4.u32 + 4);
  const uint32_t map = ssf2t::LoadBE32(base, source + 4);
  const uint32_t gains = ssf2t::LoadBE32(base, map + 4);
  g_voices[ctx.r3.u32] = {LoadFloat(base, gains + 4), LoadFloat(base, gains + 12)};
  g_fade *= g_fade_step;
  for (const uint32_t gain : {gains + 4, gains + 12}) {
    ssf2t::StoreBE32(base, gain, std::bit_cast<uint32_t>(LoadFloat(base, gain) * g_fade));
  }
  original(ctx, base);
}

void StartVoice(PPCContext& ctx, uint8_t* base, PPCFunc* original) {
  g_started.push_back(g_voices[ctx.r3.u32]);
  original(ctx, base);
}

// The game's archive in memory: a tone per sound, or the user's own files.
class Archive {
 public:
  bool Open(const fs::path& file) {
    in_.open(file, std::ios::binary);
    uint32_t header[2]{};
    in_.read(reinterpret_cast<char*>(header), sizeof header);
    if (!in_ || std::memcmp(header, "30GF", 4) != 0 || header[1] > 1u << 20) return false;
    entries_.resize(header[1]);
    in_.seekg(0x800);
    in_.read(reinterpret_cast<char*>(entries_.data()), std::streamsize(entries_.size() * sizeof(Entry)));
    return static_cast<bool>(in_);
  }

  bool real_sounds = false;
  int real_served = 0;

  std::vector<uint8_t> Read(std::string path) {
    std::ranges::replace(path, '\\', '/');
    int sound = -1;
    if (std::sscanf(path.c_str(), "sound/SFX_%x", &sound) == 1 && real_sounds) {
      std::vector<uint8_t> file = ReadReal(path);
      if (!file.empty()) {
        ++real_served;
        return file;
      }
    }
    return sound < 0 ? MakeTone(kMusicHz, kMusicSamples) : MakeTone(sound & 1 ? 3000 : 1500, kSoundSamples);
  }

  // Even sounds, music and odd sounds each have their own frequency, with whole cycles in every 64 samples.
  // The game loops music only from XMA, so the music tone outlasts whatever is measured over it.
  static constexpr int kMusicHz = 2250;
  static constexpr uint32_t kRate = 48000, kSoundSamples = kRate / 10, kMusicSamples = kRate * 60;
  static std::vector<uint8_t> MakeTone(int hz, uint32_t samples) {
    std::vector<uint8_t> file;
    const auto word = [&file](uint32_t value, int bytes) {
      for (int i = 0; i < bytes; ++i) file.push_back(uint8_t(value >> 8 * i));
    };
    const auto text = [&file](const char* id) { file.insert(file.end(), id, id + 4); };
    text("RIFF"), word(38 + samples * 2, 4), text("WAVE");
    text("fmt "), word(18, 4), word(1, 2), word(1, 2), word(kRate, 4), word(kRate * 2, 4), word(2, 2), word(16, 2);
    word(0, 2), text("data"), word(samples * 2, 4);
    const double step = 2.0 * std::numbers::pi * hz / kRate;
    for (uint32_t i = 0; i < samples; ++i) word(uint32_t(int32_t(std::lround(8000.0 * std::sin(step * i)))), 2);
    return file;
  }

 private:
  struct Entry {
    uint32_t key, offset, size, flags;
  };

  std::vector<uint8_t> ReadReal(std::string path) {
    std::ranges::transform(path, path.begin(), [](unsigned char c) { return char(std::toupper(c)); });
    const auto key = uint32_t(mz_crc32(MZ_CRC32_INIT, reinterpret_cast<const uint8_t*>(path.data()), path.size()));
    const auto entry = std::ranges::find(entries_, key, &Entry::key);
    if (entry == entries_.end()) return {};
    std::vector<uint8_t> packed(entry->size);
    in_.clear();
    in_.seekg(entry->offset);
    in_.read(reinterpret_cast<char*>(packed.data()), std::streamsize(packed.size()));
    std::vector<uint8_t> file(size_t(4) << 20);
    auto size = mz_ulong(file.size());
    if (!in_ || mz_uncompress(file.data(), &size, packed.data(), mz_ulong(packed.size())) != MZ_OK) return {};
    file.resize(size);
    return file;
  }

  std::ifstream in_;
  std::vector<Entry> entries_;
};

Archive g_archive;
std::unordered_map<uint32_t, std::vector<uint8_t>> g_open_files;

void OpenFile(PPCContext& ctx, uint8_t* base) {
  const uint32_t file = ctx.r3.u32;
  std::vector<uint8_t>& bytes = g_open_files[file];
  bytes = g_archive.Read(reinterpret_cast<const char*>(base + ctx.r4.u32));
  std::memset(base + file, 0, 28);
  ssf2t::StoreBE32(base, file + 8, uint32_t(bytes.size()));
  ctx.r3.u64 = 1;
}

void ReadFile(PPCContext& ctx, uint8_t* base) {
  const std::vector<uint8_t>& bytes = g_open_files[ctx.r3.u32];
  const size_t size = std::min<size_t>(ctx.r5.u32, bytes.size());
  std::memcpy(ssf2t::GuestHost(base, ctx.r4.u32), bytes.data(), size);
  ctx.r3.u64 = size;
}

void CloseFile(PPCContext& ctx) { g_open_files.erase(ctx.r3.u32); }

void RunInsteadOfTheGame(PPCContext& ctx, uint8_t* base);

}  // namespace

REX_EXTERN(__imp__base013_sub_839CB1C8);
REX_EXTERN(__imp__base013_sub_839CAE50);
REX_EXTERN(__imp__base013_sub_839CAF60);
REX_HOOK_RAW(base013_sub_823D4ED0) {
  (g_volume_hook ? Port_base013_sub_823D4ED0 : __imp__base013_sub_823D4ED0)(ctx, base);
}
REX_HOOK_RAW(base013_sub_823B5290) {
  (g_stage_hook ? Port_base013_sub_823B5290 : __imp__base013_sub_823B5290)(ctx, base);
}
REX_HOOK_RAW(base013_sub_839CB4B8) { Port_base013_sub_839CB4B8(ctx, base); }
REX_HOOK_RAW(base013_sub_839CB1C8) { CreateVoice(ctx, base, __imp__base013_sub_839CB1C8); }
REX_HOOK_RAW(base013_sub_839CAE50) { SetVoiceVolume(ctx, base, __imp__base013_sub_839CAE50); }
REX_HOOK_RAW(base013_sub_839CAF60) { StartVoice(ctx, base, __imp__base013_sub_839CAF60); }
REX_HOOK_RAW(base013_sub_823F2A18) { OpenFile(ctx, base); }
REX_HOOK_RAW(base013_sub_823F25C8) { ReadFile(ctx, base); }
REX_HOOK_RAW(base013_sub_823F26E8) { CloseFile(ctx); }
REX_HOOK_RAW(base013_sub_823E9478) { RunInsteadOfTheGame(ctx, base); }

REX_EXTERN(__imp__tu023_sub_839CB928);
REX_EXTERN(__imp__tu023_sub_839CB5B0);
REX_EXTERN(__imp__tu023_sub_839CB6C0);
REX_HOOK_RAW(tu023_sub_823D5598) {
  (g_volume_hook ? Port_tu023_sub_823D5598 : __imp__tu023_sub_823D5598)(ctx, base);
}
REX_HOOK_RAW(tu023_sub_823B52C0) {
  (g_stage_hook ? Port_tu023_sub_823B52C0 : __imp__tu023_sub_823B52C0)(ctx, base);
}
REX_HOOK_RAW(tu023_sub_839CBC70) { Port_tu023_sub_839CBC70(ctx, base); }
REX_HOOK_RAW(tu023_sub_839CB928) { CreateVoice(ctx, base, __imp__tu023_sub_839CB928); }
REX_HOOK_RAW(tu023_sub_839CB5B0) { SetVoiceVolume(ctx, base, __imp__tu023_sub_839CB5B0); }
REX_HOOK_RAW(tu023_sub_839CB6C0) { StartVoice(ctx, base, __imp__tu023_sub_839CB6C0); }
REX_HOOK_RAW(tu023_sub_823F3188) { OpenFile(ctx, base); }
REX_HOOK_RAW(tu023_sub_823F2D38) { ReadFile(ctx, base); }
REX_HOOK_RAW(tu023_sub_823F2E58) { CloseFile(ctx); }
REX_HOOK_RAW(tu023_sub_823E9BB0) { RunInsteadOfTheGame(ctx, base); }

REX_EXTERN(base013_sub_82375C60);
REX_EXTERN(base013_sub_823D4858);
REX_EXTERN(base013_sub_823D5D18);
REX_EXTERN(base013_sub_823D5020);
REX_EXTERN(base013_sub_823D4E00);
REX_EXTERN(base013_sub_82376908);
REX_EXTERN(base013_sub_82376B18);
REX_EXTERN(base013_sub_82376E28);
REX_EXTERN(base013_sub_823773B8);
REX_EXTERN(base013_sub_823D5CE8);
REX_EXTERN(base013_sub_82378AF0);
REX_EXTERN(base013_sub_82378B60);
REX_EXTERN(base013_sub_82243CD0);
REX_EXTERN(base013_sub_823A89D8);
REX_EXTERN(base013_sub_82378648);
REX_EXTERN(base013_sub_82378678);
REX_EXTERN(tu023_sub_82375D30);
REX_EXTERN(tu023_sub_823D4F28);
REX_EXTERN(tu023_sub_823D63D8);
REX_EXTERN(tu023_sub_823D56E8);
REX_EXTERN(tu023_sub_823D54C8);
REX_EXTERN(tu023_sub_823769D8);
REX_EXTERN(tu023_sub_82376BE8);
REX_EXTERN(tu023_sub_82376EF8);
REX_EXTERN(tu023_sub_82377488);
REX_EXTERN(tu023_sub_823D63A8);
REX_EXTERN(tu023_sub_82378BC0);
REX_EXTERN(tu023_sub_82378C30);
REX_EXTERN(tu023_sub_82243D38);
REX_EXTERN(tu023_sub_823A89C8);
REX_EXTERN(tu023_sub_82378718);
REX_EXTERN(tu023_sub_82378748);
REX_EXTERN(__imp__XMACreateContext);
REX_EXTERN(__imp__XMAInitializeContext);
REX_EXTERN(__imp__XMAEnableContext);
REX_EXTERN(__imp__XMADisableContext);
REX_EXTERN(__imp__XMAReleaseContext);
REX_EXTERN(__imp__MmAllocatePhysicalMemoryEx);

namespace {

enum class Defect { kNone, kOriginal, kVolumeBeforeVoice, kStageFreesFighter, kSelectionFades };
Defect g_defect = Defect::kNone;

int g_checks = 0;
int g_failures = 0;
std::set<std::string> g_failed;

void Expect(bool ok, const char* what, int line) {
  ++g_checks;
  if (ok) return;
  ++g_failures;
  g_failed.insert(what);
  std::printf("  %s line %d: %s\n", g_defect == Defect::kNone ? "FAIL" : "caught", line, what);
}
#define EXPECT(condition, what) Expect(static_cast<bool>(condition), what, __LINE__)

constexpr char kFirstPlay[] = "every play of a sound has the gains the game asked for, the first one too";
constexpr char kFirstPlayHeard[] = "the first play is as loud as the next ones";
constexpr char kFighterKeepsVoices[] = "a loaded fighter keeps its voices when the stage changes";
constexpr char kSameLoudness[] = "a selection sound is as loud every time";
constexpr char kTwoChoices[] = "two selection sounds at once keep their own gains";
constexpr char kChoiceHeard[] = "a selection sound reaches the output with the gains of its side, round after round";

// The game's own menu and selection code, and where it reads the players from.
struct Menus {
  PPCFunc *queue_init, *queue_run, *play_by_name, *cursor_left, *cursor_right, *confirm, *announce_fighter, *stage_cursor,
      *stage_confirm;
  uint32_t sound_id, match, player, opponent;
};

struct Build {
  const char* name;
  ssf2t::GuestVersion guest;
  PPCFunc *command, *xaudio_init, *load_all, *free_group, *stop_slot, *music_play, *music_stop, *load_group,
      *load_stage;
  uint32_t slots, loaded_fighters, fight_active, flags, stage_tables, stage_music;
  Menus menus;
};

const Build kBase013{
    "base013", ssf2t::GuestVersion::kBase013, base013_sub_82375C60, base013_sub_823D4858, base013_sub_823D5D18,
    base013_sub_823D5020, base013_sub_823D4E00, base013_sub_82376908, base013_sub_82376B18, base013_sub_823D4AF0,
    base013_sub_823B5290, ssf2t::Base013SoundVoices::kEffectSlots, ssf2t::Base013SoundVoices::kLoadedFighters,
    ssf2t::Base013SoundVoices::kFightActive, 0x83A37DB0, 0x83BE5B34, 0x83A3877C,
    {base013_sub_82376E28, base013_sub_823773B8, base013_sub_823D5CE8, base013_sub_82378AF0,
     base013_sub_82378B60, base013_sub_82243CD0, base013_sub_823A89D8, base013_sub_82378648,
     base013_sub_82378678, 0x83CD52CA, 0x83CD52DC, 0x83CD52E0, 0x83CD52E4}};
const Build kTitleUpdate023{
    "tu023", ssf2t::GuestVersion::kTitleUpdate023, tu023_sub_82375D30, tu023_sub_823D4F28, tu023_sub_823D63D8,
    tu023_sub_823D56E8, tu023_sub_823D54C8, tu023_sub_823769D8, tu023_sub_82376BE8, tu023_sub_823D51C0,
    tu023_sub_823B52C0, ssf2t::TitleUpdate023SoundVoices::kEffectSlots,
    ssf2t::TitleUpdate023SoundVoices::kLoadedFighters, ssf2t::TitleUpdate023SoundVoices::kFightActive, 0x83A37E28,
    0x83BE5BB4, 0x83A387F4,
    {tu023_sub_82376EF8, tu023_sub_82377488, tu023_sub_823D63A8, tu023_sub_82378BC0, tu023_sub_82378C30,
     tu023_sub_82243D38, tu023_sub_823A89C8, tu023_sub_82378718, tu023_sub_82378748, 0x83CD57E2, 0x83CD57F4,
     0x83CD57F8, 0x83CD57FC}};

constexpr uint32_t kAkuma = 16;
constexpr uint32_t kBootSounds = 352;       // the menu groups the game loads at startup
constexpr uint32_t kReturnToMenu = 0x380;   // the groups the game frees on the way back to the main menu
constexpr uint32_t kMenuSounds[] = {64, 65, 66, 67, 68, 69};
constexpr uint32_t kCursorSound = 66, kConfirmSound = 67;
constexpr uint8_t kSelectFighters = 16;     // Akuma has no announcement of his own
constexpr uint32_t kFightSounds[] = {414, 415, 416};
constexpr uint32_t kAkumaAirFireball = 119;
constexpr uint32_t kAkumaShared[] = {119, 129, 147, 151, 155};
constexpr uint32_t kSecondPlayerOffset = 214;
// Stages 3, 4 and 8 also copy palettes from the fight's state, which does not exist here.
constexpr uint32_t kOpponents[] = {1, 6, 9, 13, 5, 0, 2};

struct Title {
  const Build& build;
  PPCContext& ctx;
  uint8_t* base;
  rex::apu::IAudioSystem& audio;
  ssf2t::test::CapturePump& pump;
  uint32_t match = 0;

  uint32_t Call(PPCFunc* function, std::initializer_list<uint32_t> args = {}) {
    PPCContext saved = ctx;
    ctx.r1.u32 -= 0x200;
    PPCRegister* registers[] = {&ctx.r3, &ctx.r4, &ctx.r5, &ctx.r6, &ctx.r7, &ctx.r8};
    size_t index = 0;
    for (const uint32_t arg : args) registers[index++]->u64 = arg;
    ctx.lr = 0;
    function(ctx, base);
    const uint32_t result = ctx.r3.u32;
    ctx = saved;
    return result;
  }

  uint32_t Slot(uint32_t sound) const { return build.slots + sound * ssf2t::kEffectSlotBytes; }
  uint32_t Voice(uint32_t sound) const { return ssf2t::LoadBE32(base, Slot(sound) + ssf2t::kEffectSlotVoice); }
  int32_t Flags(uint32_t sound) const { return int32_t(ssf2t::LoadBE32(base, build.flags + sound * 4)); }
  void SetFight(bool active) { base[build.fight_active] = active; }

  std::vector<uint32_t> SoundsOf(uint32_t fighter) const {
    std::vector<uint32_t> sounds;
    for (uint32_t i = 0; i < ssf2t::kEffectSlotCount; ++i) {
      const int32_t flags = Flags(i);
      if (flags == -1) continue;
      if (fighter == kAkuma ? (flags & 16) != 0 : (uint32_t(flags) & 1007) == fighter) sounds.push_back(i);
    }
    return sounds;
  }

  // The game's volume, pan and play commands. Returns the gains the voice started with.
  std::optional<Gains> Play(uint32_t sound, int level = 0, int pan = 0) {
    const size_t before = g_started.size();
    Call(build.command, {8, 0, uint16_t(level), 0});
    Call(build.command, {9, 0, uint16_t(pan), 0});
    Call(build.command, {1, 0, sound, 0});
    return g_started.size() == before ? std::nullopt : std::optional(g_started.back());
  }

  // The order of the game's fight loading: free the fighters who left, load both, then the stage.
  void LoadFight(uint32_t first, uint32_t second, uint32_t stage) {
    SetFight(false);
    for (uint32_t fighter = 0; fighter < ssf2t::kSoundFighters; ++fighter) {
      uint8_t& loaded = base[build.loaded_fighters + fighter];
      if (loaded && fighter != first && fighter != second) {
        Call(build.free_group, {fighter});
        loaded = 0;
      }
    }
    for (const uint32_t fighter : {first, second}) {
      Call(build.load_group, {fighter});
      base[build.loaded_fighters + fighter] = 1;
    }
    base[build.stage_tables + stage] = 1;
    Call(build.load_stage, {stage});
    SetFight(true);
  }

  void ReturnToMenu() {
    SetFight(false);
    Call(build.free_group, {kReturnToMenu});
  }

  void OpenMenus() {
    Call(build.menus.queue_init);
    match = Call(__imp__MmAllocatePhysicalMemoryEx, {0, 0x3000, 4, 0, 0xFFFFFFFF, 0});
    EXPECT(match != 0, "the selection has its players");
    std::memset(ssf2t::GuestHost(base, match), 0, 0x3000);
    ssf2t::StoreBE32(base, build.menus.match, match);
    ssf2t::StoreBE32(base, build.menus.opponent, match + 0x2000);
  }

  // Runs one of the selection's functions for a player, then the queue that turns requests into sound commands.
  std::optional<Gains> Choose(PPCFunc* choice, uint8_t side = 0, uint8_t fighter = 0, uint32_t argument = 0) {
    constexpr uint32_t kFighter = 925, kSide = 897;
    const uint32_t player = match + 0x1000;
    ssf2t::StoreBE32(base, build.menus.player, player);
    ssf2t::GuestHost(base, player)[kSide] = side;
    ssf2t::GuestHost(base, player)[kFighter] = fighter;
    const size_t before = g_started.size();
    Call(choice, {argument});
    Call(build.menus.queue_run);
    return g_started.size() == before + 1 ? std::optional(g_started.back()) : std::nullopt;
  }
  std::optional<Gains> MoveCursor(uint8_t side) {
    ssf2t::StoreBE16(base, build.menus.sound_id, kCursorSound);
    return Choose(side == 0 ? build.menus.cursor_left : build.menus.cursor_right, side);
  }
  uint32_t RequestedSound() const { return ssf2t::LoadBE16(base, build.menus.sound_id); }

  void StopAll() {
    for (uint32_t i = 0; i < ssf2t::kEffectSlotCount; ++i) {
      if (Voice(i)) Call(build.stop_slot, {Slot(i)});
    }
    Quiet();
  }

  static bool IsSilent(const Pcm& pcm) { return pcm.Peak() < 1e-5; }

  void StartMusic() {
    Call(build.music_play, {ssf2t::LoadBE32(base, build.stage_music)});
    size_t heard = 0;
    pump.Start(3000, [&heard](const Pcm&, const Pcm& last) {
      heard = IsSilent(last) ? 0 : heard + 1;
      return heard >= 16;
    });
    pump.Wait();
    EXPECT(heard >= 16, "the music is heard");
  }

  void Quiet() {
    size_t silent = 0;
    pump.Start(3000, [&silent](const Pcm&, const Pcm& last) {
      silent = IsSilent(last) ? silent + 1 : 0;
      return silent >= 16;
    });
    EXPECT(IsSilent(LastPeriods(pump.Wait(), 16)), "stopped sounds become silent");
  }

  static Pcm LastPeriods(Pcm pcm, size_t periods) {
    const size_t keep = std::min(pcm.samples.size(), periods * rex::apu::kAudioChannelSamples * pcm.channels);
    pcm.samples.erase(pcm.samples.begin(), pcm.samples.end() - std::ptrdiff_t(keep));
    return pcm;
  }

  // Everything the device gets from the command until the sound has ended.
  Pcm Hear(const std::function<void()>& play) {
    bool heard = false;
    size_t silent = 0;
    std::atomic<bool> played{false};
    pump.Start(20000, [&](const Pcm&, const Pcm& last) {
      const bool quiet = IsSilent(last);
      heard |= !quiet;
      silent = quiet && played ? silent + 1 : 0;
      return silent >= (heard ? 24u : 64u);
    });
    play();
    played = true;
    Pcm pcm = pump.Wait();
    EXPECT(pcm.Finite(), "every sample is finite");
    EXPECT(pcm.Clipped() == 0, "nothing clips");
    return pcm;
  }
  // The same over music, which never ends: what the device gets until `periods` after the command.
  Pcm HearOverMusic(const std::function<void()>& play, size_t periods) {
    std::atomic<bool> played{false};
    size_t after = 0;
    pump.Start(20000, [&](const Pcm&, const Pcm&) { return (after += played) >= periods; });
    play();
    played = true;
    Pcm pcm = pump.Wait();
    EXPECT(after >= periods && pcm.Finite(), "the music goes on under a sound");
    return pcm;
  }
  Pcm HearSound(uint32_t sound, int level = 0, int pan = 0) {
    return Hear([&] { Play(sound, level, pan); });
  }

  // The second play in a row, so a change of level or pan before it is over.
  Pcm HearSettled(uint32_t sound, int level = 0, int pan = 0) {
    HearSound(sound, level, pan);
    return HearSound(sound, level, pan);
  }

  // First and second play of `sound`, in dB. The same samples at the same gain differ only by where the sound starts
  // inside a period, far below half a decibel; the defect is 6.02 dB.
  void CompareFirstPlay(uint32_t sound) {
    const Pcm first = HearSound(sound), second = HearSound(sound);
    const bool heard = second.Energy(0) > 0 && second.Energy(1) > 0;
    EXPECT(heard, "the sound is heard on both sides");
    if (!heard) return;
    const double left = Decibels(first.Energy(0), second.Energy(0));
    const double right = Decibels(first.Energy(1), second.Energy(1));
    std::printf("  sound %u: first play %+.2f dB left, %+.2f dB right; RMS %.5f, peak %.5f, then RMS %.5f, peak %.5f\n",
                sound, left, right, first.Rms(0), first.Peak(), second.Rms(0), second.Peak());
    EXPECT(std::fabs(left) < 0.5 && std::fabs(right) < 0.5, kFirstPlayHeard);
  }
};

bool Near(double value, double wanted, double tolerance) { return std::fabs(value - wanted) <= tolerance; }

// The game's own rule: the level is a percentage off full volume, the pan moves it linearly between the sides.
Gains Asked(int level, int pan) {
  const float volume = std::min(float(level + 100) / 100.0f, 1.0f);
  const float right = float(pan + 32) / 64.0f;
  return {volume * (1.0f - right), volume * right};
}

bool SameGains(const std::optional<Gains>& got, const Gains& wanted) {
  return got && Near(got->left, wanted.left, 1e-5) && Near(got->right, wanted.right, 1e-5);
}

void StartSound(Title& title) {
  EXPECT(title.Call(title.build.xaudio_init) == 0, "the game's XAudio starts");
  title.Call(title.build.load_all);
  title.Call(title.build.load_group, {kBootSounds});
  // The game ignores a pan until a sound has played, so this one comes out on the left alone. It has to end here.
  title.HearSound(kMenuSounds[0]);
}

void CheckGains(Title& title) {
  std::printf("gains of every fighter sound, fight after fight\n");
  int cases = 0, wrong = 0;
  for (const uint32_t me : {kAkuma, 1u}) {
    for (const uint32_t opponent : kOpponents) {
      title.LoadFight(me, opponent, opponent);
      for (const uint32_t fighter : {me, opponent}) {
        bool complete = true;
        for (const uint32_t sound : title.SoundsOf(fighter)) complete &= title.Voice(sound) != 0;
        EXPECT(complete, kFighterKeepsVoices);
        for (const uint32_t sound : title.SoundsOf(fighter)) {
          bool same = true;
          for (int play = 0; play < 3; ++play) same &= SameGains(title.Play(sound), Asked(0, 0));
          ++cases;
          wrong += !same;
        }
      }
    }
  }
  title.StopAll();
  std::printf("  %d of %d sounds had a play at the wrong gain\n", wrong, cases);
  EXPECT(cases > 300, "the fights cover the fighters' sounds");
  EXPECT(wrong == 0, kFirstPlay);

  title.ReturnToMenu();
  title.LoadFight(kAkuma, 1, 1);
  for (const uint32_t sound : kFightSounds) {
    const auto first = title.Play(sound), second = title.Play(sound);
    if (first && second) {
      std::printf("  sound %u after the main menu: %.2f/%.2f, then %.2f/%.2f\n", sound, first->left, first->right,
                  second->left, second->right);
    }
    EXPECT(SameGains(first, Asked(0, 0)) && SameGains(second, Asked(0, 0)), kFirstPlay);
  }

  for (const int level : {0, -50, -100}) {
    for (const int pan : {-32, -16, 0, 16, 32}) {
      EXPECT(SameGains(title.Play(kAkumaAirFireball, level, pan), Asked(level, pan)),
             "level and pan reach the voice as asked");
      EXPECT(SameGains(title.Play(kAkumaAirFireball + kSecondPlayerOffset, level, pan), Asked(level, pan)),
             "the second player's copy of a sound gets the same level and pan");
    }
  }
  title.StopAll();
}

void CheckFirstPlays(Title& title) {
  std::printf("loudness of first plays after the stage changed\n");
  title.ReturnToMenu();
  for (const uint32_t opponent : kOpponents) {
    title.LoadFight(kAkuma, opponent, opponent);
    // Each Akuma sound shared with another fighter is played for the first time after that fighter's stage.
    if (opponent == 6) title.CompareFirstPlay(kAkumaAirFireball);
    if (opponent == 9) title.CompareFirstPlay(129);
    if (opponent == 13) title.CompareFirstPlay(147);
  }
  title.ReturnToMenu();
  title.LoadFight(kAkuma, 1, 1);
  title.CompareFirstPlay(kFightSounds[0]);
  title.StopAll();
}

struct Choice {
  std::string name;
  uint32_t sound;
  Gains gains;
  std::function<std::optional<Gains>()> play;
};

// A menu row, both fighters and the stage, in the order the player goes through them.
std::vector<Choice> Choices(Title& title, uint8_t first, uint8_t second) {
  const Menus& menus = title.build.menus;
  std::vector<Choice> choices;
  const uint32_t name = ssf2t::LoadBE32(title.base, title.Slot(kConfirmSound) + 24);
  choices.push_back({"menu confirm", kConfirmSound, {0.75f, 0.75f},
                     [=, &title] { return title.Choose(menus.play_by_name, 0, 0, name); }});
  for (const uint8_t side : {uint8_t(0), uint8_t(1)}) {
    const std::string player = side == 0 ? "player 1 " : "player 2 ";
    const Gains gains = Asked(0, side == 0 ? -31 : 31);
    const uint8_t fighter = side == 0 ? first : second;
    choices.push_back({player + "cursor", kCursorSound, gains, [=, &title] { return title.MoveCursor(side); }});
    choices.push_back({player + "confirm", kConfirmSound, gains,
                       [=, &title] { return title.Choose(menus.confirm, side); }});
    choices.push_back({player + "fighter", 0, gains,
                       [=, &title] { return title.Choose(menus.announce_fighter, side, fighter); }});
  }
  choices.push_back({"stage cursor", kCursorSound, Asked(0, 0), [=, &title] { return title.Choose(menus.stage_cursor); }});
  choices.push_back({"stage confirm", kConfirmSound, Asked(0, 0),
                     [=, &title] { return title.Choose(menus.stage_confirm); }});
  return choices;
}

bool HasGains(const std::array<double, 2>& heard, const Gains& wanted, double tolerance) {
  return Near(heard[0], wanted.left, tolerance) && Near(heard[1], wanted.right, tolerance);
}

// The level of a tone in every 1024 samples, lowest and highest.
std::pair<double, double> ToneLevels(const Pcm& pcm, double hz) {
  constexpr size_t kWindow = 1024;
  double low = 1e9, high = 0;
  for (size_t start = 0; start + kWindow <= pcm.frames(); start += kWindow) {
    double sine = 0, cosine = 0;
    for (size_t i = start; i < start + kWindow; ++i) {
      const double angle = 2.0 * std::numbers::pi * hz * double(i) / 48000.0;
      sine += pcm.at(i, 0) * std::sin(angle), cosine += pcm.at(i, 0) * std::cos(angle);
    }
    const double level = 2.0 * std::hypot(sine, cosine) / kWindow;
    low = std::min(low, level), high = std::max(high, level);
  }
  return {low, high};
}

void CheckSelection(Title& title) {
  std::printf("menu, first fighter, second fighter and stage, round after round\n");
  title.OpenMenus();
  g_fade_step = g_defect == Defect::kSelectionFades ? 0.97f : 1.0f;
  std::map<uint32_t, std::vector<float>> sounds;  // each sound alone at full volume, from its first round
  std::map<uint32_t, double> loudness;
  constexpr uint8_t kFighters[][2] = {{0, 7}, {5, 15}, {0, 7}};
  for (const auto& [first, second] : kFighters) {
    for (const uint32_t sound : kMenuSounds) {
      const double energy = title.HearSound(sound).Energy(0);
      const auto [known, added] = loudness.try_emplace(sound, energy);
      EXPECT(energy > 0 && Near(Decibels(energy, known->second), 0.0, 0.5), kSameLoudness);
    }

    const std::vector<Choice> choices = Choices(title, first, second);
    std::vector<uint32_t> played;
    for (const Choice& choice : choices) {
      std::optional<Gains> gains;
      const Pcm alone = title.Hear([&] { gains = choice.play(); });
      const uint32_t sound = choice.sound ? choice.sound : title.RequestedSound();
      played.push_back(sound);
      EXPECT(SameGains(gains, choice.gains), "the selection asks for the gains of its side");
      if (!sounds.contains(sound)) {
        sounds[sound] = ssf2t::test::Sounding(title.HearSettled(sound), 0);
        for (float& sample : sounds[sound]) sample *= 2.0f;
      }
      const auto heard = ssf2t::test::Contribution(alone, sounds[sound]);
      std::printf("  %-17s sound %3u: %.3f left, %.3f right\n", choice.name.c_str(), sound, heard[0], heard[1]);
      EXPECT(HasGains(heard, choice.gains, g_archive.real_sounds ? 0.12 : 0.05), kChoiceHeard);
    }

    title.LoadFight(kAkuma, 6, 6);
    title.StartMusic();
    title.ReturnToMenu();
    for (size_t i = 0; i < choices.size(); ++i) {
      const std::vector<float>& sound = sounds[played[i]];
      const Pcm mix = title.HearOverMusic(choices[i].play, sound.size() / rex::apu::kAudioChannelSamples + 64);
      const auto heard = ssf2t::test::Contribution(mix, sound);
      std::printf("  %-17s over music: %.3f left, %.3f right\n", choices[i].name.c_str(), heard[0], heard[1]);
      EXPECT(HasGains(heard, choices[i].gains, g_archive.real_sounds ? 0.25 : 0.06), kChoiceHeard);
      if (g_archive.real_sounds) continue;
      const auto [low, high] = ToneLevels(mix, Archive::kMusicHz);
      EXPECT(low > 0 && low > high * 0.9, "a selection sound does not lower the music");
    }
    title.Call(title.build.music_stop);
    title.Quiet();

    if (!g_archive.real_sounds) {
      const Pcm both = title.Hear([&] { title.MoveCursor(0), title.Choose(title.build.menus.confirm, 1); });
      EXPECT(HasGains(ssf2t::test::Contribution(both, sounds[kCursorSound]), Asked(0, -31), 0.05) &&
                 HasGains(ssf2t::test::Contribution(both, sounds[kConfirmSound]), Asked(0, 31), 0.05),
             kTwoChoices);
    }
  }

  for (uint8_t fighter = 0; fighter < kSelectFighters; ++fighter) {
    for (const uint8_t side : {uint8_t(0), uint8_t(1)}) {
      EXPECT(SameGains(title.Choose(title.build.menus.announce_fighter, side, fighter), Asked(0, side == 0 ? -31 : 31)),
             "every fighter is announced on the side of the player");
    }
  }
  g_fade = g_fade_step = 1.0f;
  title.StopAll();
}

void CheckLevelsAndSides(Title& title) {
  std::printf("level, pan and mixing in the output\n");
  constexpr uint32_t kSound = kMenuSounds[0], kOther = kMenuSounds[1];
  const Pcm center = title.HearSettled(kSound);
  const double full = center.Energy(0);
  EXPECT(full > 0 && Near(Decibels(center.Energy(1), full), 0, 0.05), "a centered sound is equal on both sides");
  const Pcm left = title.HearSettled(kSound, 0, -32), right = title.HearSettled(kSound, 0, 32);
  std::printf("  RMS left/right: on the left %.6f/%.6f, on the right %.6f/%.6f\n", left.Rms(0), left.Rms(1), right.Rms(0),
              right.Rms(1));
  EXPECT(left.Energy(0) > 0 && left.Energy(1) < left.Energy(0) * 1e-6, "a sound on the left is only on the left");
  EXPECT(right.Energy(1) > 0 && right.Energy(0) < right.Energy(1) * 1e-6, "a sound on the right is only on the right");
  EXPECT(Near(Decibels(left.Energy(0), right.Energy(1)), 0, 0.05), "both sides are equally loud");
  EXPECT(Near(Decibels(left.Energy(0), full), 6.02, 0.1), "one side alone gets the whole sound");
  EXPECT(Near(Decibels(title.HearSettled(kSound, -50).Energy(0), full), -6.02, 0.1), "half the level is 6 dB less");
  EXPECT(Title::IsSilent(title.HearSettled(kSound, -100)), "level zero is silent");
  EXPECT(Near(Decibels(title.HearSettled(kSound).Energy(0), full), 0, 0.05), "the level returns after zero");

  const double other = title.HearSettled(kOther).Energy(0);
  const double both = title.Hear([&] { title.Play(kSound), title.Play(kOther); }).Energy(0);
  EXPECT(Near(Decibels(both, full + other), 0, 0.2), "two sounds at once add up");
  title.Hear([&] { for (const uint32_t sound : kMenuSounds) title.Play(sound); });

  auto& gain = title.audio.GetSettings().gain;
  for (const double volume : {0.5, 0.0, 1.0}) {
    EXPECT(gain.Set(volume), "the volume is set");
    const double energy = title.HearSettled(kSound).Energy(0);
    if (volume == 0.0) EXPECT(energy == 0.0, "volume zero is silent");
    else EXPECT(Near(Decibels(energy, full), 20 * std::log10(volume), 0.05), "the volume is applied and restored");
  }
}

void CheckMusic(Title& title) {
  std::printf("music: level, change and stop\n");
  const auto listen = [&] {
    title.StartMusic();
    title.pump.Start(160);
    Pcm all = title.pump.Wait();
    const Pcm late = Title::LastPeriods(all, 40), middle = Title::LastPeriods(
        Pcm{all.channels, {all.samples.begin(), all.samples.end() - std::ptrdiff_t(late.samples.size())}}, 40);
    EXPECT(all.Finite() && all.Clipped() == 0, "the music is finite and does not clip");
    EXPECT(middle.Energy(0) > 0 && Near(Decibels(late.Energy(0), middle.Energy(0)), 0, 0.1),
           "the music keeps its level");
    return late.Energy(0);
  };
  title.LoadFight(kAkuma, 1, 1);
  const double first = listen();
  title.LoadFight(kAkuma, 6, 6);
  const double second = listen();
  std::printf("  the next stage's music: %+.2f dB\n", Decibels(second, first));
  EXPECT(Near(Decibels(second, first), 0, 0.1), "new music replaces the old and does not add to it");
  title.Call(title.build.music_stop);
  title.Quiet();
}

void CheckManyPlays(Title& title, uint32_t sound, int plays) {
  std::printf("%d fast plays of sound %u\n", plays, sound);
  const double peak = title.HearSound(sound).Peak();
  const double energy = title.HearSound(sound).Energy(0);
  const int stalls = title.pump.stalls();
  const uint64_t from = title.pump.periods();
  title.pump.Start(1u << 20);
  for (int i = 0; i < plays; ++i) {
    title.Play(sound);
    const uint64_t until = title.pump.periods() + uint64_t(i % 5);
    ssf2t::test::WaitUntil([&] { return title.pump.periods() >= until; }, std::chrono::seconds(2));
  }
  const Pcm pcm = title.pump.Stop();
  EXPECT(title.pump.periods() - from >= uint64_t(plays), "the output keeps moving");
  EXPECT(title.pump.stalls() == stalls, "the game never leaves the output waiting");
  EXPECT(pcm.Finite() && pcm.Peak() > 0 && pcm.Peak() <= peak * 1.1, "a restarted sound never plays over itself");
  title.Quiet();
  EXPECT(Near(Decibels(title.HearSound(sound).Energy(0), energy), 0, 0.5), "the level does not drift");
}

// The device stops asking, then empties the queue. The game has to refill it at once: 8 frames are 43 ms of sound.
void CheckStarvation(Title& title) {
  using Clock = std::chrono::steady_clock;
  double best = 1e9;
  for (int attempt = 0; attempt < 3; ++attempt) {
    title.pump.SetPaused(true);
    std::this_thread::sleep_for(std::chrono::milliseconds(600));
    const uint32_t queued = title.audio.GetStats().queued_frames;
    EXPECT(queued > 0, "the queue is full while the device is paused");
    const auto start = Clock::now();
    Capture().Pull(queued);
    const bool refilled = ssf2t::test::WaitUntil([&] { return title.audio.GetStats().queued_frames > 0; },
                                                 std::chrono::seconds(3));
    EXPECT(refilled, "the game goes on after the device was paused");
    best = std::min(best, std::chrono::duration<double, std::milli>(Clock::now() - start).count());
    title.pump.SetPaused(false);
  }
  std::printf("refill after a paused device: %.1f ms\n", best);
  EXPECT(best < 150.0, "the queue is refilled at once after a pause");
}

// A decoder context the title has disabled belongs to the title until it enables it again.
void CheckDisabledDecoder(Title& title) {
  const auto allocate = [&](uint32_t bytes) {
    return title.Call(__imp__MmAllocatePhysicalMemoryEx, {0, bytes, 4, 0, 0xFFFFFFFF, 0});
  };
  constexpr uint32_t kPacket = 2048, kOutputBlocks = 30;
  const uint32_t slot = title.Slot(kAkumaAirFireball);
  const uint32_t input = ssf2t::LoadBE32(title.base, slot + ssf2t::kEffectSlotData);
  const uint32_t packets = ssf2t::LoadBE32(title.base, slot + 8) / kPacket;
  const uint32_t memory = allocate(4096);
  const uint32_t output = allocate(kOutputBlocks * 256);
  EXPECT(input && packets && memory && output, "the decoder test has its buffers");
  if (!input || !packets || !memory || !output) return;
  uint8_t* const init = ssf2t::GuestHost(title.base, memory + 64);
  std::memset(ssf2t::GuestHost(title.base, memory), 0, 256);
  title.Call(__imp__XMACreateContext, {memory});
  const uint32_t context = ssf2t::LoadBE32(ssf2t::GuestHost(title.base, memory), 0);
  EXPECT(context != 0, "a decoder context is available");
  if (!context) return;
  const std::pair<uint32_t, uint32_t> fields[] = {{0, input}, {4, packets}, {16, 32}, {20, output}, {24, kOutputBlocks},
                                                  {32, 4},    {40, 2}};
  for (const auto& [offset, value] : fields) ssf2t::StoreBE32(init, offset, value);
  title.Call(__imp__XMAInitializeContext, {context, memory + 64});
  uint8_t* const live = ssf2t::GuestHost(title.base, context);
  constexpr uint32_t kInputValid = 1u << 20, kOutputValid = 1u << 31;
  ssf2t::StoreBE32(live, 0, ssf2t::LoadBE32(live, 0) | kInputValid);
  ssf2t::StoreBE32(live, 4, ssf2t::LoadBE32(live, 4) | kOutputValid);
  std::array<uint8_t, 64> prepared;
  std::memcpy(prepared.data(), live, prepared.size());

  constexpr int kRounds = 20000;
  int decoded = 0, touched = 0;
  const auto end = std::chrono::steady_clock::now() + std::chrono::seconds(15);
  int round = 0;
  for (; round < kRounds && std::chrono::steady_clock::now() < end; ++round) {
    title.Call(__imp__XMAEnableContext, {context});
    title.Call(__imp__XMADisableContext, {context, 1});
    decoded += std::memcmp(live, prepared.data(), prepared.size()) != 0;
    std::memcpy(live, prepared.data(), prepared.size());
    const auto until = std::chrono::steady_clock::now() + std::chrono::microseconds(40);
    while (std::chrono::steady_clock::now() < until) std::this_thread::yield();
    if (std::memcmp(live, prepared.data(), prepared.size()) != 0) {
      ++touched;
      std::memcpy(live, prepared.data(), prepared.size());
    }
  }
  title.Call(__imp__XMAReleaseContext, {context});
  std::printf("decoder: %d of %d rounds decoded, %d written after the context was disabled\n", decoded, round, touched);
  EXPECT(decoded > 0, "the decoder decodes the game's sound");
  EXPECT(touched == 0, "a disabled decoder context is never written");
}

void CheckRealSounds(Title& title) {
  std::printf("the game's own sound files\n");
  EXPECT(g_archive.real_served > 200, "the sounds come from the game's archive");
  CheckFirstPlays(title);
  CheckSelection(title);
  title.LoadFight(kAkuma, 1, 1);
  for (const uint32_t sound : kAkumaShared) {
    const double one = title.HearSound(sound).Energy(0), two = title.HearSound(sound + kSecondPlayerOffset).Energy(0);
    EXPECT(one > 0 && Near(Decibels(two, one), 0, 0.5), "both players' copies of a sound are equally loud");
    const Pcm left = title.HearSettled(sound, 0, -16), right = title.HearSettled(sound, 0, 16);
    EXPECT(Near(Decibels(left.Energy(0), right.Energy(1)), 0, 0.5) &&
               Near(Decibels(left.Energy(1), right.Energy(0)), 0, 0.5),
           "a sound mirrors when the fighters change sides");
  }
  CheckManyPlays(title, kAkumaAirFireball, 300);
  CheckDisabledDecoder(title);
}

const Build* g_build = nullptr;
ssf2t::test::AudioApp* g_app = nullptr;
ssf2t::test::CapturePump* g_pump = nullptr;
std::atomic<bool> g_finished{false};

void RunInsteadOfTheGame(PPCContext& ctx, uint8_t* base) {
  Title title{*g_build, ctx, base, g_app->audio(), *g_pump};
  g_voices.clear();
  g_started.clear();
  const int stalls = title.pump.stalls();  // closing the previous session leaves the device waiting
  StartSound(title);
  if (g_archive.real_sounds) {
    CheckRealSounds(title);
  } else {
    CheckGains(title);
    CheckFirstPlays(title);
    CheckSelection(title);
    CheckLevelsAndSides(title);
    CheckMusic(title);
    CheckManyPlays(title, kMenuSounds[0], 500);
    CheckStarvation(title);
  }
  EXPECT(title.pump.stalls() == stalls, "the output never waited for the game");
  // The title is closed with music and a sound playing.
  title.LoadFight(kAkuma, 9, 9);
  title.Call(title.build.music_play, {ssf2t::LoadBE32(base, title.build.stage_music)});
  title.Play(kAkumaAirFireball);
  g_finished = true;
  for (;;) rex::kernel::KernelThread::SleepFor(std::chrono::milliseconds(5));
}

[[noreturn]] void GiveUp(const char* what) {
  std::printf("FAIL %s\n", what);
  std::fflush(stdout);
  std::_Exit(3);
}

template <typename Work>
void Within(std::chrono::seconds limit, const char* what, Work&& work) {
  std::atomic<bool> done{false};
  std::thread watch([&] {
    const auto finished = [&done] {
      std::this_thread::sleep_for(std::chrono::milliseconds(5));
      return done.load();
    };
    if (!ssf2t::test::WaitUntil(finished, limit)) GiveUp(what);
  });
  work();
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
  if (const auto launched = runtime->Launch(); !launched) {
    std::printf("%s\n", launched.error().message.c_str());
    return false;
  }
  Within(std::chrono::seconds(240), "the session did not finish", [] {
    while (!g_finished) std::this_thread::sleep_for(std::chrono::milliseconds(5));
  });
  Within(std::chrono::seconds(30), "the title did not close with sound playing", [&] {
    runtime->Unload(rex::kernel::TitleUnloadReason::kAppStop);
    runtime.reset();
  });
  EXPECT(g_app->audio().GetStats().open_streams == 0, "closing the title closes its audio stream");
  return true;
}

// Exactly the checks that fail with the defect of this run.
std::set<std::string> Caught() {
  switch (g_defect) {
    case Defect::kOriginal:
      // Only the first image also frees the sounds of a loaded fighter.
      if (g_build->guest == ssf2t::GuestVersion::kBase013) return {kFirstPlay, kFirstPlayHeard, kFighterKeepsVoices};
      [[fallthrough]];
    case Defect::kVolumeBeforeVoice: return {kFirstPlay, kFirstPlayHeard};
    case Defect::kStageFreesFighter: return {kFighterKeepsVoices};
    case Defect::kSelectionFades: return {kChoiceHeard, kSameLoudness, kTwoChoices};
    default: return {};
  }
}

}  // namespace

int main(int argc, char** argv) {
#if defined(_WIN32)
  SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX);
#endif
  std::setvbuf(stdout, nullptr, _IONBF, 0);
  const std::string mode = argc > 1 ? argv[1] : "";
  if (mode == "base013") g_build = &kBase013;
  if (mode == "tu023") g_build = &kTitleUpdate023;
  if (argc > 2) {
    const std::string defect = argv[2];
    if (defect == "--defect=original") g_defect = Defect::kOriginal;
    else if (defect == "--defect=volume-before-voice") g_defect = Defect::kVolumeBeforeVoice;
    else if (defect == "--defect=stage-frees-fighter" && mode == "base013") g_defect = Defect::kStageFreesFighter;
    else if (defect == "--defect=selection-fades") g_defect = Defect::kSelectionFades;
    else g_build = nullptr;
  }
  if (!g_build || argc > 3) {
    std::printf("usage: %s base013|tu023 [--defect=original|volume-before-voice|selection-fades], or base013 "
                "--defect=stage-frees-fighter\n", argv[0]);
    return 2;
  }
  g_volume_hook = g_defect != Defect::kOriginal && g_defect != Defect::kVolumeBeforeVoice;
  g_stage_hook = g_defect != Defect::kOriginal && g_defect != Defect::kStageFreesFighter;

  const bool update = g_build->guest == ssf2t::GuestVersion::kTitleUpdate023;
  const fs::path game = fs::path(SSF2T_SOURCE_DIR) / "game/extracted";
  if (!fs::exists(game / "default.xex") || (update && !fs::exists(game / "default.xexp")) ||
      !g_archive.Open(game / "flog_x360.fpg")) {
    std::printf("not run: the game files are not on this machine\n");
    return 77;
  }

  ssf2t::test::AudioApp app("ssf2t_sound_voices_tests", "capture");
  if (!app.Start() || !rex::ppc::AddRecompiledCode(REX_RECOMPILED_CODE())) return SetupFailed("runtime modules");
  g_app = &app;
  const fs::path install = rex::platform::GetExecutableFolder() / "sound-voices-tmp" /
                           (mode + "-" + std::to_string(int(g_defect)));
  if (!MakeInstall(game, install, update)) return SetupFailed("a copy of the game's executable");

  {
    ssf2t::test::CapturePump pump(app.audio());
    g_pump = &pump;
    rex::kernel::RecompiledModule& code = ssf2t::GuestImage(g_build->guest);
    if (!RunSession(code, install)) return SetupFailed("the title did not start");
    if (g_defect == Defect::kNone) {
      g_archive.real_sounds = true;
      if (!RunSession(code, install)) return SetupFailed("the title did not start again");
    }
    g_pump = nullptr;
  }
  EXPECT(app.Shutdown() == 0, "the app shuts down cleanly");

  std::printf("%s: %d checks, %d failures\n", mode.c_str(), g_checks, g_failures);
  if (g_defect == Defect::kNone) return g_failures == 0 ? 0 : 1;
  return ssf2t::test::ProveMutant({argv[2], Caught()}, g_failed);
}
