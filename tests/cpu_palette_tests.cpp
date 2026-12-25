// Issue #20 on a recompiled image: the colour of a CPU opponent, from the game's own match setup to the palettes its
// drawing code binds, with the port's hooks. Exits 77 without the game files.
// Run: ssf2t_cpu_palette_tests base013|tu023 [--defect=<name in kDefects>]

#include <algorithm>
#include <array>
#include <cctype>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <initializer_list>
#include <iterator>
#include <map>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include <rex/platform/file.h>
#include <rex/ppc/hook.h>

#include "character/cpu_marker.h"
#include "character/evil_ryu_moves.h"
#include "character/evil_ryu_palette.h"
#include "character/evil_ryu_sprites.h"
#include "character/fighter_identity.h"
#include "character/select_activity.h"
#include "character/ultra_audio.h"
#include "character/ultra_fighters.h"
#include "character/ultra_navigation.h"
#include "character/violent_ken_data.h"
#include "crash_scene.h"
#include "fight_arena.h"
#include "netplay_setting.h"
#include "port_settings.h"
#include "updater/third_party/miniz/miniz.h"

#pragma push_macro("REX_HOOK_RAW")
#undef REX_HOOK_RAW
#define REX_HOOK_RAW(name) [[maybe_unused]] static void Port_##name(PPCContext& __restrict ctx, uint8_t* base)
#include "../src/character/cpu_palette_hook.cpp"
#include "../src/character/ultra_palette_hook.cpp"
#include "../src/character/versus_cpu_hook.cpp"
#pragma pop_macro("REX_HOOK_RAW")

namespace fs = std::filesystem;
namespace character = ssf2t::character;
using namespace ssf2t::test;

namespace {

enum class Defect {
  kNone, kIgnored, kAlternative, kHumanChanged, kLeftIgnored, kTwoHumans, kOnline, kTraining, kDemonstration, kEveryFrame,
  kBetweenRounds, kGameRandom, kMirrorSame, kInvalidIndex, kEvilLost, kViolentLost, kVersusDiffers, kPreviousKept,
  kRemixChanged, kIndexOnly, kCombatChanged, kEvilPensLost, kViolentPensLost, kPensDiffer, kOverwritten, kBlankaMapping,
  kAkumaMapping, kNoFrame,
};
Defect g_defect = Defect::kNone;

constexpr uint32_t kColour = 945;
constexpr uint32_t kBonusStage = 1174;  // of the game's block
constexpr uint8_t kBison = 8, kBlanka = 2;
constexpr int kNoCpu = -1;

bool g_without_port = false;
bool g_netplay_test = false;
bool g_extras = true;  // the option of Evil Ryu and Violent Ken
int g_cpu = kNoCpu;    // the CPU's side in the running match
bool g_attract = false;
bool g_mirror = false;
int g_previous = -1;  // of a defect: the first colour of the session
int g_late = -1;      // of a defect: the colour that arrives after the palettes
int g_rounds = 0;

bool Has(Defect defect) { return g_defect == defect; }
std::string Chosen() { return ssf2t::Settings().cpu_palette.Get(); }
bool Acts() {
  const std::string option = Chosen();
  return !g_without_port && !g_netplay_test && (option == character::kCpuPaletteClassic || option == character::kCpuPaletteRandom);
}

template <typename G>
void SetupHook(PPCContext& ctx, uint8_t* base, PPCFunc* port, PPCFunc* original, PPCFunc* game_random) {
  if (g_without_port || Has(Defect::kIgnored) || (Has(Defect::kLeftIgnored) && g_cpu == 0)) return original(ctx, base);
  port(ctx, base);
  const uint32_t block = ssf2t::LoadBE32(ssf2t::GuestHost(base, G::kFighterBlockPointer), 0);
  const auto colour = [&](int side) -> uint8_t& { return *ssf2t::GuestHost(base, block + kFighterBlock[side] + kColour); };
  if (!Acts()) {
    if (Has(Defect::kRemixChanged) && g_cpu >= 0 && !g_netplay_test) colour(g_cpu) = 8;
    return;
  }
  if (*ssf2t::GuestHost(base, block + kBonusStage) != 0) return;
  const uint8_t mode = base[G::kGameMode];
  if (g_attract) {
    if (Has(Defect::kDemonstration)) colour(1) = 8;
    return;
  }
  if (g_cpu < 0) {
    const bool leaks = mode == kOnline     ? Has(Defect::kOnline)
                       : mode == kTraining ? Has(Defect::kTraining)
                                           : Has(Defect::kTwoHumans);
    if (leaks) colour(1) = 8;
    return;
  }
  uint8_t &cpu = colour(g_cpu), &human = colour(1 - g_cpu);
  switch (g_defect) {
    case Defect::kAlternative:
      if (Chosen() == character::kCpuPaletteClassic) cpu = cpu >= 10 ? 21 - cpu : cpu == 9 ? 8 : 9;
      return;
    case Defect::kHumanChanged: human = uint8_t(human >= 10 ? 21 - human : (human + 1) % 8); return;
    case Defect::kGameRandom: {
      const PPCContext saved = ctx;
      game_random(ctx, base);
      ctx = saved;
      return;
    }
    case Defect::kMirrorSame:
      if (g_mirror) cpu = human;
      return;
    case Defect::kInvalidIndex:
      if (Chosen() == character::kCpuPaletteRandom) cpu = cpu >= 10 ? 3 : 10;
      return;
    case Defect::kPreviousKept:
      if (g_previous < 0) g_previous = cpu;
      cpu = uint8_t(g_previous);
      return;
    case Defect::kBlankaMapping:
      if (Chosen() == character::kCpuPaletteClassic && *ssf2t::GuestHost(base, block + kFighterBlock[g_cpu] + kCharacter) == kBlanka) cpu = 8;
      return;
    case Defect::kAkumaMapping:
      if (cpu >= 10) cpu = 8;
      return;
    default: return;
  }
}

constexpr size_t kPensBytes = 32;

template <typename P>
uint8_t* PensInMemory(uint8_t* base, int side) {
  const uint32_t ram = ssf2t::LoadBE32(ssf2t::GuestHost(base, P::kPaletteRamPointer), 0) & ~0xFFu;
  return ssf2t::GuestHost(base, ram + character::kPaletteRamPage[size_t(side)]);
}

void Discolour(uint8_t* pens) {
  for (size_t i = 2; i < kPensBytes - 2; ++i) pens[i] ^= i % 2 == 0 ? 0x07 : 0x70;
}

template <typename P>
void PaletteHook(PPCContext& ctx, uint8_t* base, PPCFunc* port, PPCFunc* original) {
  const auto lost = [](int side) {
    const character::FighterIdentity who = character::RequestedIdentity(side);
    return (Has(Defect::kEvilPensLost) && who == character::FighterIdentity::kEvilRyu) ||
           (Has(Defect::kViolentPensLost) && who == character::FighterIdentity::kViolentKen);
  };
  std::array<std::array<uint8_t, kPensBytes>, 2> pens{};
  if (lost(0) || lost(1)) {
    const PPCContext saved = ctx;
    original(ctx, base);
    ctx = saved;
    for (int side = 0; side < 2; ++side) std::copy_n(PensInMemory<P>(base, side), kPensBytes, pens[size_t(side)].begin());
  }
  port(ctx, base);
  for (int side = 0; side < 2; ++side) {
    if (lost(side)) std::ranges::copy(pens[size_t(side)], PensInMemory<P>(base, side));
  }
  const bool plain = g_cpu >= 0 && character::RequestedIdentity(g_cpu) == character::FighterIdentity::kGuest;
  if (Has(Defect::kPensDiffer) && Acts() && plain) Discolour(PensInMemory<P>(base, g_cpu));
}

}  // namespace

// What the port's other hooks ask of the parts left out.
namespace ssf2t::character {
bool UltraFightersEnabled() {
  const auto chosen = [](FighterIdentity who) { return RequestedIdentity(0) == who || RequestedIdentity(1) == who; };
  if (g_defect == Defect::kEvilLost && chosen(FighterIdentity::kEvilRyu)) return false;
  if (g_defect == Defect::kViolentLost && chosen(FighterIdentity::kViolentKen)) return false;
  return g_extras;
}
bool MarkRagingDemonVoice(int) { return false; }
bool MarkViolentMoveVoice(int, ViolentMoveVoice) { return false; }
bool CharacterSelectActive() { return false; }
const EvilSpriteImage* LoadedCpuMarker(int) { return nullptr; }
}  // namespace ssf2t::character

REX_EXTERN(base013_sub_8237ECA8);
REX_EXTERN(tu023_sub_8237ED78);
REX_HOOK_RAW(base013_sub_82381388) {
  SetupHook<ssf2t::netplay::Base013Netplay>(ctx, base, Port_base013_sub_82381388, __imp__base013_sub_82381388,
                                            base013_sub_8237ECA8);
}
REX_HOOK_RAW(tu023_sub_82381458) {
  SetupHook<ssf2t::netplay::TitleUpdate023Netplay>(ctx, base, Port_tu023_sub_82381458, __imp__tu023_sub_82381458,
                                                   tu023_sub_8237ED78);
}

REX_HOOK_RAW(base013_sub_82318EF0) {
  PaletteHook<character::Base013Palette>(ctx, base, Port_base013_sub_82318EF0, __imp__base013_sub_82318EF0);
}
REX_HOOK_RAW(tu023_sub_82318E30) {
  PaletteHook<character::TitleUpdate023Palette>(ctx, base, Port_tu023_sub_82318E30, __imp__tu023_sub_82318E30);
}

#define PORT_HOOK(name) \
  REX_HOOK_RAW(name) { Port_##name(ctx, base); }
PORT_HOOK(base013_sub_8238F8C0)
PORT_HOOK(base013_sub_823822C0)
PORT_HOOK(base013_sub_821C3668)
PORT_HOOK(base013_sub_82387B60)
PORT_HOOK(base013_sub_82387B38)
PORT_HOOK(tu023_sub_8238F8B0)
PORT_HOOK(tu023_sub_82382390)
PORT_HOOK(tu023_sub_821C3788)
PORT_HOOK(tu023_sub_82387C30)
PORT_HOOK(tu023_sub_82387C08)

namespace {

constexpr uint32_t kTexture = 4, kPalette = 80;  // of a sheet: its texture object, and there the palette it is drawn with
constexpr uint32_t kSheetBytes = 84, kPaletteBytes = 1024;
constexpr uint32_t kTextureBytes = 20;            // of a texture object, as the game has it
constexpr uint32_t kPixels = 0x80, kPitch = 0x84;  // past its end

bool g_drawing = false;
std::vector<uint32_t> g_bound;  // the palettes of the textures the game bound while drawing
uint32_t g_shelf_start = 0, g_shelf = 0, g_shelf_end = 0;

uint32_t Shelf(uint32_t bytes) {
  const uint32_t at = g_shelf;
  g_shelf += (bytes + 0xFF) & ~0xFFu;
  return g_shelf <= g_shelf_end ? at : 0;
}

uint32_t NewSheet(uint8_t* base, uint32_t palette) {
  const uint32_t sheet = Shelf(0x100);
  ssf2t::GuestStoreBE32(base, sheet, kSheetBytes);
  ssf2t::GuestStoreBE32(base, sheet + kTexture + kPalette, palette);
  return sheet;
}

void BindTexture(PPCContext& ctx, uint8_t* base, PPCFunc* original) {
  if (!g_drawing) return original(ctx, base);
  g_bound.push_back(ssf2t::LoadBE32(ssf2t::GuestHost(base, ctx.r3.u32 + kPalette), 0));
}
void CreateSheet(PPCContext& ctx, uint8_t* base, PPCFunc* original) {
  if (!g_drawing) return original(ctx, base);
  const uint32_t pitch = ctx.r3.u32, bytes = pitch * ctx.r4.u32;
  const uint32_t made = NewSheet(base, Shelf(kPaletteBytes)), texture = made + kTexture;
  ssf2t::GuestStoreBE32(base, texture + kTextureBytes, bytes);
  ssf2t::GuestStoreBE32(base, texture + kPixels, Shelf(bytes));
  ssf2t::GuestStoreBE32(base, texture + kPitch, pitch);
  ctx.r3.u64 = made;
}
void LockPixels(PPCContext& ctx, uint8_t* base, PPCFunc* original) {
  if (!g_drawing) return original(ctx, base);
  const uint8_t* texture = ssf2t::GuestHost(base, ctx.r3.u32);
  ssf2t::GuestStoreBE32(base, ctx.r5.u32, ssf2t::LoadBE32(texture, kPitch));
  ctx.r3.u64 = ssf2t::LoadBE32(texture, kPixels);
}
void LockPalette(PPCContext& ctx, uint8_t* base, PPCFunc* original) {
  if (!g_drawing) return original(ctx, base);
  ctx.r3.u64 = ssf2t::LoadBE32(ssf2t::GuestHost(base, ctx.r3.u32 + kPalette), 0);
}

}  // namespace

#define WHILE_DRAWING(name, function) \
  REX_EXTERN(__imp__##name); \
  REX_HOOK_RAW(name) { function(ctx, base, __imp__##name); }
#define UNDRAWN(name) \
  REX_EXTERN(__imp__##name); \
  REX_HOOK_RAW(name) { if (!g_drawing) __imp__##name(ctx, base); }

WHILE_DRAWING(base013_sub_823F8550, BindTexture)
WHILE_DRAWING(base013_sub_823FDF88, CreateSheet)
WHILE_DRAWING(base013_sub_823F88C8, LockPalette)
WHILE_DRAWING(base013_sub_823F8798, LockPixels)
UNDRAWN(base013_sub_823F8EE8)
UNDRAWN(base013_sub_823F8938)
UNDRAWN(base013_sub_823EBB28)
UNDRAWN(base013_sub_823F75D8)
WHILE_DRAWING(tu023_sub_823F8CC0, BindTexture)
WHILE_DRAWING(tu023_sub_823FE638, CreateSheet)
WHILE_DRAWING(tu023_sub_823F9038, LockPalette)
WHILE_DRAWING(tu023_sub_823F8F08, LockPixels)
UNDRAWN(tu023_sub_823F9658)
UNDRAWN(tu023_sub_823F90A8)
UNDRAWN(tu023_sub_823EC218)
UNDRAWN(tu023_sub_823F7D48)

REX_EXTERN(base013_sub_8217AC00);
REX_EXTERN(base013_sub_82179ED8);
REX_EXTERN(base013_sub_82237F68);
REX_EXTERN(base013_sub_823C6FC0);
REX_EXTERN(base013_sub_823F3DC0);
REX_EXTERN(tu023_sub_8217AC20);
REX_EXTERN(tu023_sub_82179EF8);
REX_EXTERN(tu023_sub_82238090);
REX_EXTERN(tu023_sub_823C75B8);
REX_EXTERN(tu023_sub_823F4530);

namespace {

constexpr char kOriginalData[] = "the original colours are the ones in the game's own files";
constexpr char kClassicColour[] = "Classic gives a CPU opponent his original colour";
constexpr char kLeftCpu[] = "a CPU opponent on the left gets his original colour too";
constexpr char kLooks[] = "a sprite painted with the palette drawn has the fighter's Street Fighter II colour";
constexpr char kShown[] = "the HD palette drawn in the fight is the one of the chosen colour";
constexpr char kPens[] = "the Classic palette loaded in the fight is the one of the chosen colour";
constexpr char kVersus[] = "the VS screen shows the colour of the fight";
constexpr char kHumanKept[] = "the player keeps the colour they picked";
constexpr char kAkumaTables[] = "CPU Akuma plays from the tables the game loads for him";
constexpr char kValid[] = "a random colour is one the fighter has";
constexpr char kVaries[] = "each new fight draws a colour again";
constexpr char kDraw[] = "every colour of a fighter can be drawn, evenly, and no other";
constexpr char kOneDraw[] = "a fight draws its colour exactly once, and only a fight the option is for";
constexpr char kFresh[] = "nothing of an earlier session decides a colour";
constexpr char kMirror[] = "the two sides of a mirror match look different";
constexpr char kRounds[] = "both fighters keep their colours and palettes in every frame of every round";
constexpr char kNextFight[] = "a new opponent, a rematch and a Continue get the colour of their own fight";
constexpr char kTwoHumans[] = "a match of two players is the game's own";
constexpr char kTrainingOwn[] = "Training is the game's own";
constexpr char kOnlineOwn[] = "an online match and the Netplay Test are the game's own, whatever each side has chosen";
constexpr char kDemonstrationOwn[] = "the demonstration and the bonus stages are the game's own";
constexpr char kIsolated[] = "nothing but the CPU's colour differs in any frame of the fight";
constexpr char kGenerator[] = "the game's generator is where it would be";
constexpr char kRemixOwn[] = "HD Remix Default and an unknown value are the game's own match";
constexpr char kEvil[] = "Evil Ryu keeps his own look on the VS screen and in the fight";
constexpr char kViolent[] = "Violent Ken keeps his own look on the VS screen and in the fight";
constexpr char kEvilPens[] = "Evil Ryu keeps his own Classic palette";
constexpr char kViolentPens[] = "Violent Ken keeps his own Classic palette";
constexpr char kUntouched[] = "every other fighter keeps his palettes";
constexpr char kWithoutExtras[] = "without the extras, Ryu and Ken in their place follow the option";
constexpr char kFrame[] = "the game's vertex buffer is ready before anything is drawn";
constexpr char kSetup[] = "the scenario is set up";

const DefectCase<Defect>* g_case = nullptr;
bool Needs(std::initializer_list<const char*> checks) { return ssf2t::test::Needs(g_case, checks); }

void NoOriginal(PPCContext& __restrict, uint8_t*) {}

// The port's part of a hook alone: the game's own part reads the files of the fight.
template <auto hook>
void PortPart(PPCContext& __restrict ctx, uint8_t* base) {
  hook(ctx, base, NoOriginal);
}

struct Build : FightBuild {
  PPCFunc *setup, *restart_match, *load_match, *prepare_versus, *draw_portraits, *draw_sprite, *begin_vertices;
  uint32_t vertices;  // the end of the room for vertices, the cursor, and at kVertexBuffer the two halves they go to
};

const Build kBase013{kFightBase013, base013_sub_82381388, base013_sub_823C6FC0, PortPart<character::Base::LoadMatch>,
                     base013_sub_82237F68, base013_sub_82179ED8, base013_sub_8217AC00, base013_sub_823F3DC0,
                     0x83E3D8F8};
const Build kTitleUpdate023{kFightTitleUpdate023, tu023_sub_82381458, tu023_sub_823C75B8,
                            PortPart<character::Update::LoadMatch>, tu023_sub_82238090, tu023_sub_82179EF8,
                            tu023_sub_8217AC20, tu023_sub_823F4530, 0x83E3DE18};

// Written down from the game's files: the colour each fighter had before Super Street Fighter II, the hash of its
// sixteen arcade pens and the hash of its HD palette.
struct Original {
  const char* name;
  int colour;
  uint32_t pens, hd;
};
constexpr Original kOriginals[] = {
    {"Ryu, white", 8, 0x923BA9CB, 0x2ECB75D7},          {"E. Honda, blue", 8, 0x684B3383, 0xDD99D47C},
    {"Blanka, green skin", 9, 0x793CDE2F, 0x06A86D63},  {"Guile, green", 8, 0xC189CF30, 0xF333A80B},
    {"Ken, red", 8, 0xCA50A3ED, 0xC865BFDA},            {"Chun-Li, blue", 8, 0xBB8CF30A, 0xA6A2E06B},
    {"Zangief, red", 8, 0xEC792585, 0x8B93A662},        {"Dhalsim, yellow", 8, 0x08BD9186, 0x5CFDB263},
    {"M. Bison, red", 8, 0x60FA8810, 0x10D47D0D},       {"Sagat, purple", 8, 0x0EB22563, 0xA6BD756C},
    {"Balrog, light blue", 8, 0xA82BE1CE, 0x1A472003},  {"Vega, purple", 8, 0xAB63D2CF, 0x76D977AE},
    {"Cammy, green", 8, 0x8B9FE488, 0x8DFBD419},        {"T. Hawk, light blue", 8, 0x780FE3BA, 0x19D94284},
    {"Fei Long, black", 8, 0xD67ED36E, 0x4D954B07},     {"Dee Jay, orange", 8, 0x3CDAF37B, 0x44B21FA0},
    {"Akuma", 10, 0x7C0817E2, 0x09A4C2E4},
};
constexpr int kFighters = int(std::size(kOriginals));
constexpr int kColours = 12;

// What these fighters wore in Street Fighter II, as hue, saturation and brightness. The least share of the sprite's
// pixels, in percent, and the least number of arcade pens in it. A range that starts past its end goes through red.
struct Outfit {
  int hue_from, hue_to, saturation_from, saturation_to, value_from, value_to;
  double pixels;
  int pens;
};
constexpr Outfit kWorn[] = {
    {0, 360, 0, 20, 150, 255, 30, 2},       // Ryu's white gi
    {215, 260, 35, 100, 80, 255, 7, 2},     // Honda's blue
    {65, 110, 40, 100, 60, 255, 50, 0},     // Blanka's green skin, which the arcade pens have as yellow
    {75, 170, 25, 100, 50, 255, 22, 4},     // Guile's green
    {350, 30, 85, 100, 130, 255, 40, 4},    // Ken's red gi
    {200, 235, 45, 100, 80, 255, 17, 2},    // Chun-Li's blue
    {345, 12, 80, 100, 100, 255, 7, 1},     // Zangief's red
    {42, 62, 80, 100, 90, 255, 25, 1},      // Dhalsim's yellow
    {350, 20, 75, 100, 100, 255, 28, 2},    // Bison's red
    {220, 275, 50, 100, 80, 255, 15, 3},    // Sagat's purple
    {195, 225, 20, 60, 130, 255, 16, 3},    // Balrog's light blue
    {235, 290, 45, 100, 80, 255, 19, 2},    // Vega's purple
    {70, 170, 30, 100, 50, 255, 23, 3},     // Cammy's green
    {195, 225, 20, 65, 90, 255, 27, 3},     // T. Hawk's light blue
    {0, 360, 0, 20, 40, 130, 22, 3},        // Fei Long's black
    {15, 40, 95, 100, 150, 255, 25, 2},     // Dee Jay's orange
    {350, 12, 90, 100, 170, 255, 1.5, 1},   // Akuma's red hair
};
static_assert(std::size(kWorn) == size_t(kFighters));

bool Wears(const Outfit& worn, int red, int green, int blue) {
  const int high = std::max({red, green, blue}), spread = high - std::min({red, green, blue});
  const int saturation = high == 0 ? 0 : 100 * spread / high;
  if (high < worn.value_from || high > worn.value_to) return false;
  if (saturation < worn.saturation_from || saturation > worn.saturation_to) return false;
  if (spread == 0) return worn.hue_from == 0 && worn.hue_to == 360;
  double hue = high == red     ? 60.0 * (green - blue) / spread
               : high == green ? 60.0 * (blue - red) / spread + 120
                               : 60.0 * (red - green) / spread + 240;
  if (hue < 0) hue += 360;
  return worn.hue_from <= worn.hue_to ? hue >= worn.hue_from && hue <= worn.hue_to : hue >= worn.hue_from || hue <= worn.hue_to;
}

constexpr const char* kFolders[] = {"Ryu",   "E_Honda", "Blanka", "Guile", "Ken",    "Chun_Li",  "Zangief", "Dhalsim", "Bison",
                                    "Sagat", "Balrog",  "Vega",   "Cammy", "T_Hawk", "Fei_Long", "Dee_Jay", "Akuma"};

std::vector<int> ColoursOf(uint8_t fighter) {
  if (fighter == kAkuma) return {10, 11};
  return {0, 1, 2, 3, 4, 5, 6, 7, 8, 9};
}

uint32_t Hash(const uint8_t* bytes, size_t size) {
  uint32_t hash = 2166136261u;
  for (size_t i = 0; i < size; ++i) hash = (hash ^ bytes[i]) * 16777619u;
  return hash;
}

uint64_t StateHash(const uint8_t* bytes, size_t size, uint64_t hash) {
  for (size_t at = 0; at + 8 <= size; at += 8) {
    uint64_t word;
    std::memcpy(&word, bytes + at, 8);
    hash = (hash ^ word) * 0x9E3779B97F4A7C15u;
    hash ^= hash >> 32;
  }
  return hash;
}

class Archive {
 public:
  explicit Archive(const fs::path& file) : in_(file, std::ios::binary) {
    std::vector<uint8_t> head = Read(0, 8);
    if (head.size() != 8 || std::memcmp(head.data(), "30GF", 4) != 0) return;
    const uint32_t count = Le32(head, 4);
    const std::vector<uint8_t> index = Read(0x800, size_t(count) * 16);
    if (index.size() != size_t(count) * 16) return;
    for (size_t at = 0; at < index.size(); at += 16) {
      entries_[Le32(index, at)] = {Le32(index, at + 4), Le32(index, at + 8), Le32(index, at + 12)};
    }
  }

  // One 1024-byte palette per colour, from the rows of the fighter's own texture list.
  std::map<int, std::vector<uint8_t>> Palettes(int fighter) {
    std::map<int, std::vector<uint8_t>> palettes;
    for (const auto& [colour, sheet] : Sheets("fa", fighter, false)) {
      palettes[colour].assign(sheet.end() - ptrdiff_t(kPaletteBytes + kTail), sheet.end() - ptrdiff_t(kTail));
    }
    return palettes;
  }

  // The first picture of the fighter's body, one palette entry per pixel.
  std::vector<uint8_t> Sprite(int fighter) {
    constexpr size_t kHeader = 45, kExtra = 4;
    const auto sheets = Sheets("ca", fighter, true);
    if (sheets.empty()) return {};
    const std::vector<uint8_t>& sheet = sheets.front().second;
    const size_t header = (sheet.size() - kHeader - kPaletteBytes - kTail) % 0x1000 == kExtra ? kHeader + kExtra : kHeader;
    return {sheet.begin() + ptrdiff_t(header), sheet.end() - ptrdiff_t(kPaletteBytes + kTail)};
  }

 private:
  static constexpr size_t kTail = 3;

  std::vector<std::pair<int, std::vector<uint8_t>>> Sheets(const char* kind, int fighter, bool only_first) {
    std::vector<std::pair<int, std::vector<uint8_t>>> sheets;
    const std::string folder = kFolders[fighter];
    const std::vector<uint8_t> list = File("textures/characters/" + folder + "/" + folder + ".tsv");
    char code[8];
    std::snprintf(code, sizeof code, "%s%02x", kind, unsigned(fighter));
    std::string text(list.begin(), list.end());
    for (size_t begin = 0; begin < text.size();) {
      const size_t end = std::min(text.find('\n', begin), text.size());
      std::vector<std::string> cells(1);
      for (const char c : text.substr(begin, end - begin)) {
        if (c == '\t') cells.emplace_back();
        else if (c != '\r') cells.back() += c == '\\' ? '/' : c;
      }
      begin = end + 1;
      if (cells.size() < 8) continue;
      for (char& c : cells[0]) c = char(std::tolower(uint8_t(c)));
      if (cells[0] != code) continue;
      std::vector<uint8_t> sheet = File("textures/" + cells[7] + ".texture.x360");
      if (sheet.size() < 0x1000) continue;
      sheets.emplace_back(std::atoi(cells[1].c_str()), std::move(sheet));
      if (only_first) break;
    }
    return sheets;
  }

  struct Entry {
    uint32_t offset, size, inflated;
  };
  static uint32_t Le32(const std::vector<uint8_t>& bytes, size_t at) {
    return uint32_t(bytes[at] | bytes[at + 1] << 8 | bytes[at + 2] << 16) | uint32_t(bytes[at + 3]) << 24;
  }
  std::vector<uint8_t> Read(uint64_t at, size_t size) {
    std::vector<uint8_t> bytes(size);
    in_.clear();
    in_.seekg(std::streamoff(at));
    in_.read(reinterpret_cast<char*>(bytes.data()), std::streamsize(size));
    bytes.resize(size_t(std::max<std::streamsize>(in_.gcount(), 0)));
    return bytes;
  }
  std::vector<uint8_t> File(std::string path) {
    for (char& c : path) c = char(std::toupper(uint8_t(c)));
    const auto found = entries_.find(uint32_t(mz_crc32(MZ_CRC32_INIT, reinterpret_cast<const uint8_t*>(path.data()), path.size())));
    if (found == entries_.end() || found->second.inflated > (64u << 20)) return {};
    const std::vector<uint8_t> packed = Read(found->second.offset, found->second.size);
    std::vector<uint8_t> bytes(found->second.inflated);
    mz_ulong size = mz_ulong(bytes.size());
    if (mz_uncompress(bytes.data(), &size, packed.data(), mz_ulong(packed.size())) != MZ_OK) return {};
    bytes.resize(size);
    return bytes;
  }

  std::ifstream in_;
  std::map<uint32_t, Entry> entries_;
};

struct Match {
  uint8_t cpu = kKen;  // who the CPU plays; without a CPU, who the second player plays
  uint8_t human = kGuile;
  uint8_t style = kRemix;
  uint8_t mode = kArcade;
  int side = 1;  // of `cpu`
  bool has_cpu = true;
  uint8_t human_colour = 5;
  uint8_t cpu_pick = 2;  // chosen by the player for the CPU in the select of a Local Match
  bool attract = false;
};

struct Look {
  int colour = -1, drawn = -1;
  uint32_t pens = 0;
  std::set<uint32_t> hd;  // of all the kinds of sprites the fighter is drawn with
  std::vector<uint8_t> palette;  // the last of them
  bool operator==(const Look&) const = default;
};

struct Film {
  std::vector<uint8_t> generator;
  std::vector<uint64_t> frames, whole;
};

constexpr uint16_t kPads[] = {0, kLeft, kRight, kDown, kUp, uint16_t(kUp | kRight), uint16_t(kUp | kLeft), 0x20, 0x40, 0x200,
                              0x400, uint16_t(kDown | 0x200), uint16_t(kDown | 0x400), uint16_t(kRight | 0x40),
                              uint16_t(kLeft | 0x40), 0};

struct Arena : FightArena {
  const Build& build;
  Match match{};
  std::array<std::map<int, std::vector<uint8_t>>, kFighters> files{};       // the HD palettes, from the archive
  std::array<std::vector<uint8_t>, kFighters> sprites{};                    // a picture of each, from the archive
  std::array<std::map<int, std::array<uint16_t, 16>>, kFighters> pens{};    // the arcade pens, from fights of two players
  std::array<std::array<uint32_t, kColours>, kFighters> hd_sheets{}, portraits{};
  std::array<uint32_t, kFighters> portrait_art{};
  uint32_t portrait_frame = 0, sprite = 0, sheet = 0, sprite_frame = 0;

  static constexpr uint32_t kHdRows = 0x83BE32D8, kPortraitRows = 0x83BE3608, kPortraitArt = 0x83BE59A0;
  static constexpr uint32_t kPortraitFrame = 0x83BE32D4;
  static constexpr uint32_t kHdRow = 48, kPortraitRow = 40;
  static constexpr uint32_t kPortraitTag = 0x66000000, kFixedPortraitTag = 0x11000000;
  static constexpr uint32_t kVertexBuffer = 0x10, kVertexBytes = 0x20000, kVertexRoom = 0x1000;
  static constexpr uint32_t kPaletteRam[2] = {0x20, 0x200}, kPaletteRamBytes = 0x1E0;

  Arena(const Build& game, PPCContext& guest_ctx, uint8_t* guest_base)
      : FightArena{game, guest_ctx, guest_base}, build(game) {}

  uint32_t Cpu() const { return Fighter(match.side); }
  uint32_t Human() const { return Fighter(1 - match.side); }
  int Colour(int side) const { return Byte(Fighter(side) + kColour); }
  uint32_t DrawByte(int side) const { return Variable(side == 0 ? 0x83C13392 : 0x83C13391); }
  uint32_t PaletteRam(int side) const { return (Word(Variable(0x83E09CE8)) & ~0xFFu) + kPaletteRam[side]; }

  std::string Where(const std::string& what) const {
    const char* modes[] = {"Arcade", "Local Match", "Training", "online"};
    return std::string(build.name) + (match.style == kRemix ? " Remix, " : " Classic, ") + modes[match.mode] + ", fighter " +
           std::to_string(match.cpu) + " on side " + std::to_string(match.side + 1) + " against " + std::to_string(match.human) +
           " in colour " + std::to_string(match.human_colour) + ", option " + Chosen() + ": " + what;
  }

  void Stage(const std::string& what) const {
    const std::string run = !g_case ? "" : std::string(", counterproof ") + g_case->name + (g_defective ? ", with its defect" : ", still healthy");
    SetCrashScene(Where("CPU colour " + std::to_string(Colour(match.side)) + ", " + what + run));
  }

  void Choose(const std::string& value) const {
    const bool set = ssf2t::Settings().cpu_palette.Set(rex::SettingLayer::kRuntime, value).has_value();
    Expect(set && Chosen() == value, kSetup, "the option is written");
  }

  // The textures the game would have read, each with a palette that can be told apart.
  bool Prepare(Archive& archive) {
    constexpr uint32_t kShelfBytes = 0x400000;
    g_shelf = g_shelf_start = Call(__imp__MmAllocatePhysicalMemoryEx, {0, kShelfBytes, 4, 0, 0xFFFFFFFF, 0});
    if (g_shelf == 0) return false;
    g_shelf_end = g_shelf + kShelfBytes;
    std::memset(At(g_shelf), 0, kShelfBytes);
    const uint32_t blank = NewSheet(base, 0);  // where the game has no HD palette
    for (int fighter = 0; fighter < kFighters; ++fighter) {
      hd_sheets[size_t(fighter)].fill(blank);
      files[size_t(fighter)] = archive.Palettes(fighter);
      sprites[size_t(fighter)] = archive.Sprite(fighter);
      if (files[size_t(fighter)].size() != (fighter == kAkuma ? 3u : 10u) || sprites[size_t(fighter)].empty()) return false;
      for (const auto& [colour, bytes] : files[size_t(fighter)]) {
        const uint32_t palette = Shelf(kPaletteBytes);
        std::ranges::copy(bytes, At(palette));
        hd_sheets[size_t(fighter)][size_t(colour)] = NewSheet(base, palette);
      }
      // The game has no palettes for some portraits; those of Akuma are left out here, and his art is always the same.
      for (uint32_t colour = 0; colour < 10 && fighter != kAkuma; ++colour) {
        portraits[size_t(fighter)][colour] = NewSheet(base, kPortraitTag | uint32_t(fighter) << 8 | colour);
      }
      portrait_art[size_t(fighter)] = NewSheet(base, kFixedPortraitTag | uint32_t(fighter));
    }
    portrait_frame = NewSheet(base, 0);
    sprite = Shelf(0x100), sprite_frame = Shelf(0x100), sheet = NewSheet(base, 1);
    return sheet != 0;
  }

  bool CanDraw() const {
    const uint32_t end = Word(build.vertices), cursor = Word(build.vertices + 4), buffer = build.vertices + kVertexBuffer;
    return cursor >= buffer && end <= buffer + kVertexBytes && end >= cursor + kVertexRoom;
  }

  template <typename Draw>
  std::vector<uint32_t> Drawn(const std::string& what, Draw draw) const {
    Stage(what);
    const std::vector<uint8_t> vertices(At(build.vertices), At(build.vertices + kVertexBuffer + kVertexBytes));
    // The game draws only inside a frame, whose start gives the vertices their room.
    if (!Has(Defect::kNoFrame)) Call(build.begin_vertices);
    const bool ready = CanDraw();
    Expect(ready, kFrame, Where(what));
    std::vector<uint32_t> bound;
    if (ready) bound = DrawnInFrame(draw);
    std::ranges::copy(vertices, At(build.vertices));
    return bound;
  }

  template <typename Draw>
  std::vector<uint32_t> DrawnInFrame(Draw draw) const {
    const uint32_t first = Variable(kPortraitFrame), last = Variable(kPortraitRows) + kPortraitRow * kFighters;
    const uint32_t art = Variable(kPortraitArt);
    const std::vector<uint8_t> tables(At(first), At(last)), art_table(At(art), At(art + 4 * kFighters));
    Word(first, portrait_frame);
    for (uint32_t fighter = 0; fighter < uint32_t(kFighters); ++fighter) {
      for (uint32_t colour = 0; colour < uint32_t(kColours); ++colour) {
        Word(Variable(kHdRows) + fighter * kHdRow + colour * 4, hd_sheets[fighter][colour]);
        if (colour < 10) Word(Variable(kPortraitRows) + fighter * kPortraitRow + colour * 4, portraits[fighter][colour]);
      }
      Word(art + fighter * 4, portrait_art[fighter]);
    }
    g_bound.clear();
    g_drawing = true;
    draw();
    g_drawing = false;
    std::ranges::copy(tables, At(first));
    std::ranges::copy(art_table, At(art));
    return g_bound;
  }

  Look Seen(int side, bool extra = false) const {
    const bool loaded = PaletteRam(side) >= 0x10000;
    Expect(loaded, kSetup, Where("the game's palette memory"));
    if (!loaded) return {};
    Look look{Colour(side), Byte(DrawByte(side)), Hash(At(PaletteRam(side)), kPensBytes), {}, {}};
    const uint8_t fighter = side == match.side ? match.cpu : match.human;
    std::vector<uint16_t> kinds = {uint16_t(side == 0 ? 0xE000 : 0xE100), uint16_t(side == 0 ? 0xCC00 : 0xCD00)};
    if (!extra) kinds.push_back(side == 0 ? 0xCA00 : 0xCB00);
    for (const uint16_t kind : kinds) {
      std::memset(At(sprite), 0, 0x100);
      Half(sprite + 8, uint16_t(kind | Row(fighter)));
      Half(sprite + 12, 100), Half(sprite + 14, 100);
      Word(sprite + 24, sheet + kTexture), Word(sprite + 28, sprite_frame);
      const std::vector<uint32_t> bound = Drawn("a sprite of side " + std::to_string(side + 1), [&] { Call(build.draw_sprite, {sprite}); });
      Word(sheet + kTexture + kPalette, 1);
      const bool real = bound.size() == 1 && bound[0] > 0x10000;
      look.hd.insert(real ? Hash(At(bound[0]), kPaletteBytes) : 0);
      if (real) look.palette.assign(At(bound[0]), At(bound[0]) + kPaletteBytes);
    }
    return look;
  }

  std::array<uint32_t, 2> VersusPortraits() const {
    const uint8_t own = Byte(Cpu() + kColour);
    if (Has(Defect::kVersusDiffers) && Acts() && g_cpu >= 0) Byte(Cpu() + kColour, uint8_t((own + 3) % 8));
    const std::vector<uint32_t> bound = Drawn("the VS portraits", [&] { Call(build.prepare_versus), Call(build.draw_portraits); });
    Byte(Cpu() + kColour, own);
    if (bound.size() != 4) return {};
    return {bound[0], bound[2]};
  }

  static uint8_t Row(uint8_t fighter) { return fighter == kAkuma ? uint8_t(kAkuma) : Seat(fighter); }

  void Begin(const Match& chosen) {
    Restart();
    g_previous = -1;
    character::GlobalVersusCpu().Reset();
    Enter(chosen);
  }

  // The next match of the same session: only what the game itself clears on its way to the select is cleared.
  void Follow(const Match& chosen) {
    for (uint32_t word = 0; word < 12; ++word) Half(block + word * 2, 0);
    for (int side = 0; side < 2; ++side) Word(Fighter(side) + character::kFighterPadOffset, 0);
    Enter(chosen);
  }

  void Enter(const Match& chosen) {
    match = chosen;
    g_cpu = match.has_cpu ? match.side : kNoCpu;
    g_attract = match.attract;
    g_mirror = match.cpu == match.human;
    g_rounds = 0;
    g_late = -1;
    if (match.mode == kLocalMatch && !match.attract) {
      character::GlobalVersusCpu().Reset();
      if (match.has_cpu) character::GlobalVersusCpu().Cycle(match.side);
      character::GlobalVersusCpu().LeaveLobby();
    }
    character::ResetIdentities();
    character::GlobalUltraNavigation().Reset();
    character::GlobalHostMoves().Reset();
    Word(build.game_state, block);
    Call(build.seed, {1, 0, 0});
    Byte(build.style, match.style);
    Byte(build.mode, match.mode);
    const bool alone = match.mode == kArcade && match.has_cpu;
    Byte(block + kSidesInPlay, alone ? uint8_t(1 << (1 - match.side)) : 3);
    Byte(block + kDifficulty, 3);
    Byte(block + character::kGameAttractOffset, match.attract);
    std::array<uint8_t, 2> fighters{};
    for (int side = 0; side < 2; ++side) {
      const uint8_t fighter = fighters[size_t(side)] = side == match.side ? match.cpu : match.human;
      if (fighter == kEvilRyu) character::GlobalUltraNavigation().Select(side, character::FighterIdentity::kEvilRyu);
      if (fighter == kViolentKen) character::GlobalUltraNavigation().Select(side, character::FighterIdentity::kViolentKen);
      const bool owned = !match.attract && !(alone && side == match.side);
      Byte(Fighter(side) + kSide, uint8_t(side));
      Byte(Fighter(side) + kCharacter, Seat(fighter));
      Byte(Fighter(side) + kHumanFlag, owned);
      Byte(Fighter(side) + kJoined, owned);
      Half(Fighter(side) + kOpponent, uint16_t(kFighterBlock[1 - side]));
      Byte(Fighter(side) + kHidden, fighter == kAkuma);
    }
    Stage("the files of the fighters");
    LoadFighters();
    Stage("the start of the fight");
    Call(build.enter_fight);
    for (int side = 0; side < 2; ++side) {
      if (fighters[size_t(side)] == kAkuma) SeatAkuma(side);
    }
    if (alone) ChooseArcadeOpponent();
    Byte(Human() + kColour, match.human_colour);
    Byte(Cpu() + kColour, match.cpu == kAkuma ? std::max<uint8_t>(match.cpu_pick, 10) : match.cpu_pick);
    Half(block + kSubPhase, 4);
    Stage("the match setup");
    TakeLate([this] { Call(build.step); });
  }

  // The Arcade names its next opponent here; its hidden Akuma takes the place of M. Bison.
  void ChooseArcadeOpponent() const {
    constexpr uint32_t kOpponentOffset = 1153, kNoAkumaOffset = 972, kAlwaysAkuma = 0x83CA0BBF;
    const bool akuma = match.cpu == kAkuma;
    Byte(block + kOpponentOffset, akuma ? kBison : match.cpu);
    Byte(block + kNoAkumaOffset, !akuma);
    Byte(Variable(kAlwaysAkuma), akuma);
  }

  void Rematch() {
    g_rounds = 0;
    Stage("Restart Match");
    Call(build.restart_match);
  }

  template <typename Setup>
  void TakeLate(Setup setup) {
    if (!Has(Defect::kIndexOnly) || !Acts() || g_cpu < 0) return setup();
    setup();
    g_late = Byte(Cpu() + kColour);
    Byte(Cpu() + kColour, match.cpu == kAkuma ? 10 : 0);
  }

  bool StartRound(uint32_t seed) {
    ++g_rounds;
    Stage("the start of round " + std::to_string(g_rounds));
    if (g_rounds == 1 && match.mode == kLocalMatch && match.has_cpu) Call(build.load_match);
    if (Has(Defect::kBetweenRounds) && Acts() && g_cpu >= 0 && g_rounds > 1) Repaint();
    const bool ready = FightArena::StartRound(seed);
    Expect(ready, kSetup, Where("a round that starts"));
    if (g_late >= 0) Byte(Cpu() + kColour, uint8_t(g_late));
    Stage("round " + std::to_string(g_rounds));
    return ready;
  }

  void Repaint() const {
    const uint8_t own = Byte(Cpu() + kColour);
    Byte(Cpu() + kColour, own >= 10 ? uint8_t(21 - own) : uint8_t((own + 1) % 10));
  }

  void Step(int frame) const {
    static_assert(std::size(kPads) == 16);
    const uint32_t roll = uint32_t(frame / 8 + 1) * 1664525u + 1013904223u;
    Half(block + kPadWord[1 - match.side], match.attract ? uint16_t(0) : kPads[(roll >> 13) % 16]);
    Half(block + kPadWord[match.side], match.has_cpu || match.attract ? uint16_t(0) : kPads[(roll >> 19) % 16]);
    Call(build.step);
    if (!Acts() || g_cpu < 0) return;
    if (Has(Defect::kEveryFrame)) Repaint();
    if (Has(Defect::kOverwritten) && frame == 20) Discolour(At(PaletteRam(match.side)));
    const int health = int16_t(Half(Cpu() + kHealth));
    if (Has(Defect::kCombatChanged) && frame % 60 == 59 && health > 1) Half(Cpu() + kHealth, uint16_t(health - 1));
  }

  bool Fighting() const { return Half(block + kFightPhase) == kFighting; }

  // Takes the CPU's colour out of the game's memory for as long as `read` runs: the fighter's byte, the byte the sprites
  // are drawn with and that side's palette page.
  template <typename Read>
  void WithoutColour(Read read) const {
    const uint32_t bytes[] = {Cpu() + kColour, DrawByte(match.side)};
    const uint8_t kept[] = {Byte(bytes[0]), Byte(bytes[1])};
    const uint32_t page = PaletteRam(match.side);
    const bool loaded = page >= 0x10000;
    std::vector<uint8_t> kept_page;
    if (loaded) kept_page.assign(At(page), At(page) + kPaletteRamBytes);
    Byte(bytes[0], 0), Byte(bytes[1], 0);
    if (loaded) std::memset(At(page), 0, kPaletteRamBytes);
    read();
    Byte(bytes[0], kept[0]), Byte(bytes[1], kept[1]);
    std::ranges::copy(kept_page, At(page));
  }

  uint64_t WholeState() const {
    const uint64_t data = StateHash(base + kDataStart, fight.data_end - kDataStart, 1);
    return StateHash(At(heap), g_heap.next - heap, data);
  }

  uint64_t FightState() const {
    uint64_t hash = StateHash(At(block), 0x10000, 1);
    constexpr std::pair<uint32_t, uint32_t> kRanges[] = {{0x83C10000, 0x83C40000}, {0x83CA0000, 0x83CF0000}, {0x83E00000, 0x83E40000}};
    for (const auto& [first, last] : kRanges) hash = StateHash(base + first, last - first, hash);
    return hash;
  }

  std::vector<uint8_t> Generator() const {
    const uint32_t state = fight.late_shift == 0 ? ssf2t::netplay::Base013Netplay::kRngState
                                                 : ssf2t::netplay::TitleUpdate023Netplay::kRngState;
    std::vector<uint8_t> bytes(At(state), At(state) + ssf2t::netplay::kRngStateBytes);
    const uint32_t last_draws = Variable(0x83CD52CC);
    bytes.insert(bytes.end(), At(last_draws), At(last_draws + 4));
    return bytes;
  }

  Film Record(int frames, bool with_colour) {
    Film film;
    const auto whole = [&] { film.whole.push_back(WholeState()); };
    const auto look = [&](auto read) { with_colour ? read() : WithoutColour(read); };
    film.generator = Generator();
    look(whole);
    if (!StartRound(7)) return film;
    look(whole);
    for (int frame = 0; frame < frames; ++frame) {
      Step(frame);
      look([&] { film.frames.push_back(FightState()); });
      if (frame % 120 == 119) look(whole);
    }
    look(whole);
    return film;
  }

  std::array<uint16_t, 16> Pens(int side) const {
    std::array<uint16_t, 16> words{};
    for (uint32_t i = 0; i < words.size(); ++i) words[i] = Half(PaletteRam(side) + i * 2);
    return words;
  }

  void Learn() {
    const bool port = std::exchange(g_without_port, true);
    for (uint8_t fighter = 0; fighter < kFighters; ++fighter) {
      const std::vector<int> colours = ColoursOf(fighter);
      for (size_t i = 0; i < colours.size(); i += 2) {
        Begin({.cpu = fighter, .human = fighter, .mode = kLocalMatch, .has_cpu = false, .human_colour = uint8_t(colours[i]),
               .cpu_pick = uint8_t(colours[i + 1])});
        if (!StartRound(1)) break;
        for (int side = 0; side < 2; ++side) {
          Expect(Colour(side) == colours[i + size_t(side)], kSetup, Where("a colour picked by hand"));
          pens[fighter][Colour(side)] = Pens(side);
        }
      }
    }
    g_without_port = port;
  }

  uint32_t PensHash(uint8_t fighter, int colour) const {
    const auto found = pens[fighter].find(colour);
    if (found == pens[fighter].end()) return 0;
    std::vector<uint8_t> bytes;
    for (const uint16_t word : found->second) bytes.push_back(uint8_t(word >> 8)), bytes.push_back(uint8_t(word));
    return Hash(bytes.data(), bytes.size());
  }
  uint32_t FileHash(uint8_t fighter, int colour) const {
    const auto found = files[fighter].find(colour);
    return found == files[fighter].end() ? 0 : Hash(found->second.data(), found->second.size());
  }

  bool ShowsItsColour(uint8_t fighter, const Look& look) const { return ShowsHd(fighter, look) && ShowsPens(fighter, look); }
  bool ShowsHd(uint8_t fighter, const Look& look) const {
    const uint32_t own = FileHash(fighter, look.colour);
    return look.colour == look.drawn && own != 0 && look.hd == std::set<uint32_t>{own};
  }
  bool ShowsPens(uint8_t fighter, const Look& look) const {
    const uint32_t own = PensHash(fighter, look.colour);
    return own != 0 && look.pens == own;
  }

  // The share of the fighter's pixels, painted with an A, B, G, R palette, that has the colour he is known for.
  double PixelsWorn(uint8_t fighter, const std::vector<uint8_t>& palette) const {
    if (palette.size() != kPaletteBytes) return 0;
    size_t painted = 0, worn = 0;
    for (const uint8_t entry : sprites[fighter]) {
      if (entry == 0) continue;
      const uint8_t* colour = palette.data() + size_t(entry) * 4;
      ++painted;
      worn += Wears(kWorn[fighter], colour[3], colour[2], colour[1]);
    }
    return painted == 0 ? 0 : 100.0 * double(worn) / double(painted);
  }

  bool SharedPalettesIntact() const {
    for (size_t fighter = 0; fighter < size_t(kFighters); ++fighter) {
      for (const auto& [colour, bytes] : files[fighter]) {
        const uint32_t held = Word(hd_sheets[fighter][size_t(colour)] + kTexture + kPalette);
        if (!std::equal(bytes.begin(), bytes.end(), At(held))) return false;
      }
    }
    return true;
  }
};

std::string Text(const Look& look) {
  char text[128];
  std::snprintf(text, sizeof text, "colour %d, drawn %d, pens %08X, HD %08X (%zu)", look.colour, look.drawn, look.pens,
                look.hd.empty() ? 0 : *look.hd.begin(), look.hd.size());
  return text;
}

uint8_t Rival(uint8_t fighter) { return fighter == kGuile ? kRyu : kGuile; }

void TestTheFiles(const Arena& arena) {
  std::printf("the original colours in the game's files\n");
  const auto count = [&](uint8_t fighter, int colour, int channel) {
    int entries = 0;
    const std::vector<uint8_t>& palette = arena.files[fighter].at(colour);  // A, B, G, R
    for (size_t at = 0; at < palette.size(); at += 4) {
      const int rgb[] = {palette[at + 3], palette[at + 2], palette[at + 1]};
      const int own = rgb[channel], next = rgb[(channel + 1) % 3], last = rgb[(channel + 2) % 3];
      entries += own >= 60 && own * 100 > next * 115 && own * 100 > last * 115;
    }
    return entries;
  };
  for (uint8_t fighter = 0; fighter < kFighters; ++fighter) {
    const Original& original = kOriginals[fighter];
    Expect(arena.PensHash(fighter, original.colour) == original.pens, kOriginalData, std::string(original.name) + ", arcade pens");
    Expect(arena.FileHash(fighter, original.colour) == original.hd, kOriginalData, std::string(original.name) + ", HD palette");
  }
  constexpr int kRed = 0, kGreen = 1, kBlue = 2;
  Expect(count(kBlanka, 9, kGreen) > 50 && count(kBlanka, 8, kGreen) < 10 && count(kBlanka, 0, kGreen) < 10, kOriginalData,
         "only one of Blanka's old colours has green skin");
  Expect(count(kGuile, 8, kGreen) > 100, kOriginalData, "Guile is green");
  Expect(count(kChunLi, 8, kBlue) > 60, kOriginalData, "Chun-Li is blue");
  Expect(count(kKen, 8, kRed) > 200, kOriginalData, "Ken is red");
  Expect(count(kBison, 8, kRed) > 100, kOriginalData, "M. Bison is red");
  Expect(count(kRyu, 8, kBlue) == 0 && count(kRyu, 0, kBlue) > 30, kOriginalData, "Ryu has nothing blue left");

  // One number is one colour in both palettes, but for two the HD artists changed: Blanka's skin and Akuma's hair.
  for (uint8_t fighter = 0; fighter < kFighters; ++fighter) {
    const Original& original = kOriginals[fighter];
    int worn = 0;
    for (const uint16_t pen : arena.pens[fighter].at(original.colour)) {
      worn += Wears(kWorn[fighter], (pen >> 8 & 15) * 17, (pen >> 4 & 15) * 17, (pen & 15) * 17);
    }
    Expect(worn >= kWorn[fighter].pens, kOriginalData, std::string(original.name) + ", in " + std::to_string(worn) + " pens");
  }
  const auto& blanka = arena.pens[kBlanka];
  Expect(std::equal(blanka.at(8).begin(), blanka.at(8).begin() + 8, blanka.at(9).begin()), kOriginalData,
         "the arcade pens give both of Blanka's old colours one skin");
  Expect(arena.PixelsWorn(kBlanka, arena.files[kBlanka].at(8)) < 10 && arena.PixelsWorn(kBlanka, arena.files[kBlanka].at(9)) > 50,
         kOriginalData, "the HD palettes do not");
  const auto& akuma = arena.pens[kAkuma];
  Expect(akuma.at(10)[7] == akuma.at(11)[7] && arena.PixelsWorn(kAkuma, arena.files[kAkuma].at(11)) < 0.5, kOriginalData,
         "Akuma's other colour has white hair in HD and red hair in the arcade pens");
}

void TestOriginals(Arena& arena) {
  std::printf("Classic, for every fighter, style, side and mode\n");
  TestTheFiles(arena);
  arena.Choose(character::kCpuPaletteClassic);
  for (const uint8_t style : {kRemix, kClassic}) {
    for (const uint8_t mode : {kArcade, kLocalMatch}) {
      for (const int side : {1, 0}) {
        for (uint8_t fighter = 0; fighter < kFighters; ++fighter) {
          const uint8_t rival = Rival(fighter);
          arena.Begin({.cpu = fighter, .human = rival, .style = style, .mode = mode, .side = side});
          const std::array<uint32_t, 2> versus = arena.VersusPortraits();
          if (!arena.StartRound(1)) return;
          const Look cpu = arena.Seen(side), human = arena.Seen(1 - side);
          Expect(cpu.colour == kOriginals[fighter].colour, side == 0 ? kLeftCpu : kClassicColour,
                 arena.Where(std::string(kOriginals[fighter].name) + ", " + Text(cpu)));
          Expect(arena.ShowsHd(fighter, cpu), kShown, arena.Where(Text(cpu)));
          Expect(arena.ShowsPens(fighter, cpu), kPens, arena.Where(Text(cpu)));
          const double worn = arena.PixelsWorn(fighter, cpu.palette);
          Expect(worn >= kWorn[fighter].pixels, kLooks, arena.Where(std::to_string(worn) + "% of the sprite"));
          Expect(human.colour == arena.match.human_colour && arena.ShowsItsColour(rival, human), kHumanKept, arena.Where(Text(human)));
          // The Arcade shows its hidden Akuma as M. Bison; elsewhere his portrait is one fixed picture.
          const uint32_t portrait = fighter != kAkuma ? Arena::kPortraitTag | uint32_t(fighter) << 8 | uint32_t(cpu.colour)
                                    : mode == kArcade ? Arena::kPortraitTag | uint32_t(kBison) << 8
                                                      : Arena::kFixedPortraitTag | kAkuma;
          char text[48];
          std::snprintf(text, sizeof text, "portraits %08X and %08X", versus[0], versus[1]);
          Expect(versus[size_t(side)] == portrait &&
                     versus[size_t(1 - side)] == (Arena::kPortraitTag | uint32_t(rival) << 8 | arena.match.human_colour),
                 kVersus, arena.Where(text));
          if (fighter == kAkuma) arena.CheckAkumaTables(side, kAkumaTables, arena.Where("the round"));
        }
      }
    }
  }
}

void TestRandomColours(Arena& arena) {
  std::printf("random colours\n");
  constexpr int kFights = 24;
  arena.Choose(character::kCpuPaletteRandom);
  character::ColourRandom().seed(1);
  for (const uint8_t mode : {kArcade, kLocalMatch}) {
    for (uint8_t fighter = 0; fighter < kFighters; ++fighter) {
      const std::vector<int> own = ColoursOf(fighter);
      std::set<int> seen;
      const Match match{.cpu = fighter, .human = Rival(fighter), .mode = mode, .side = fighter % 2};
      arena.Begin(match);
      for (int fight = 0; fight < kFights; ++fight) {
        if (fight > 0) arena.Follow(match);
        const int colour = arena.Colour(match.side);
        seen.insert(colour);
        Expect(std::ranges::find(own, colour) != own.end(), kValid, arena.Where("colour " + std::to_string(colour)));
      }
      Expect(seen.size() >= std::min<size_t>(own.size(), 4), kVaries, arena.Where(std::to_string(seen.size()) + " colours"));
    }
  }
}

void TestRandomIsShown(Arena& arena) {
  std::printf("random colours in the fight\n");
  arena.Choose(character::kCpuPaletteRandom);
  character::ColourRandom().seed(2);
  for (uint8_t fighter = 0; fighter < kFighters; ++fighter) {
    for (int fight = 0; fight < 3; ++fight) {
      const uint8_t mode = fight % 2 == 0 ? kArcade : kLocalMatch;
      arena.Begin({.cpu = fighter, .human = Rival(fighter), .style = uint8_t(fight / 2), .mode = mode, .side = (fighter + fight) % 2});
      if (!arena.StartRound(1)) return;
      const Look cpu = arena.Seen(arena.match.side);
      Expect(arena.ShowsHd(fighter, cpu), kShown, arena.Where(Text(cpu)));
      Expect(arena.ShowsPens(fighter, cpu), kPens, arena.Where(Text(cpu)));
    }
  }
}

double Distance(const std::array<uint16_t, 16>& first, const std::array<uint16_t, 16>& second) {
  double sum = 0;
  for (size_t pen = 1; pen < 15; ++pen) {
    double square = 0;
    for (const int shift : {8, 4, 0}) square += std::pow((first[pen] >> shift & 15) - (second[pen] >> shift & 15), 2);
    sum += std::sqrt(square);
  }
  return sum / 14;
}

double Distance(const std::vector<uint8_t>& first, const std::vector<uint8_t>& second) {
  double sum = 0;
  for (size_t at = 0; at < first.size(); at += 4) {
    double square = 0;
    for (size_t channel = 1; channel < 4; ++channel) square += std::pow(first[at + channel] - second[at + channel], 2);
    sum += std::sqrt(square);
  }
  return sum / (double(first.size()) / 4);
}

// Per arcade pen in its own sixteen steps, and per HD palette entry in 256.
constexpr double kLeastPens = 1.0, kLeastHd = 10.0;

bool TellApart(Arena& arena, uint8_t fighter, int first, int second) {
  auto& pens = arena.pens[fighter];
  auto& files = arena.files[fighter];
  if (!pens.contains(first) || !pens.contains(second) || !files.contains(first) || !files.contains(second)) return false;
  return Distance(pens[first], pens[second]) >= kLeastPens && Distance(files[first], files[second]) >= kLeastHd;
}

void TestTheDraw(Arena& arena) {
  std::printf("the draw alone\n");
  using character::CpuPalette;
  constexpr int kDraws = 400;
  std::minstd_rand random{11};
  for (uint8_t fighter = 0; fighter < kFighters; ++fighter) {
    const std::vector<int> own = ColoursOf(fighter);
    std::vector<int> rivals = own;
    rivals.push_back(character::kKeepColour);
    for (const int rival : rivals) {
      const std::string where = std::string(kOriginals[fighter].name) + " against colour " + std::to_string(rival);
      std::map<int, int> drawn;
      for (int draw = 0; draw < kDraws; ++draw) {
        const int colour = character::PickCpuColour(CpuPalette::kRandom, fighter, rival, uint32_t(random()));
        ++drawn[colour];
        Expect(std::ranges::find(own, colour) != own.end(), kDraw, where + ": " + std::to_string(colour));
      }
      if (rival == character::kKeepColour) Expect(drawn.size() == own.size(), kDraw, where + ": some are never drawn");
      Expect(drawn.size() >= std::min<size_t>(own.size() - 1, 4), kDraw, where + ": too few are left");
      const int even = kDraws / int(drawn.size());
      for (const auto& [colour, times] : drawn) {
        Expect(times > even / 3 && times < even * 5 / 3, kDraw, where + ": " + std::to_string(colour) + " comes " + std::to_string(times) + " times");
        if (rival != character::kKeepColour) Expect(TellApart(arena, fighter, rival, colour), kDraw, where + ": " + std::to_string(colour));
      }
    }
  }
  for (const int nobody : {-1, kFighters, 255}) {
    for (const CpuPalette palette : {CpuPalette::kClassic, CpuPalette::kRandom}) {
      Expect(character::PickCpuColour(palette, nobody, character::kKeepColour, 5) == character::kKeepColour, kDraw, "an unknown fighter");
    }
  }
}

void TestOneDraw(Arena& arena) {
  std::printf("one draw per fight\n");
  character::ColourRandom().seed(12);
  const auto draws = [](auto play) {
    std::minstd_rand before = character::ColourRandom();
    play();
    int count = 0;
    while (before != character::ColourRandom() && count < 10) before.discard(1), ++count;
    return count;
  };
  const auto expect = [&](int count, int wanted, const char* what) {
    Expect(count == wanted, kOneDraw, arena.Where(std::string(what) + ", " + std::to_string(count) + " draws"));
  };
  arena.Choose(character::kCpuPaletteRandom);
  for (const uint8_t mode : {kArcade, kLocalMatch}) {
    for (const uint8_t fighter : {kKen, kAkuma}) {
      for (const uint8_t human : {kGuile, fighter}) {
        const Match match{.cpu = fighter, .human = human, .mode = mode, .side = mode == kArcade ? 1 : 0, .human_colour = uint8_t(human == kAkuma ? 10 : 5)};
        arena.Begin(match);
        expect(draws([&] { arena.Follow(match); }), 1, "a new fight");
        expect(draws([&] {
                 for (uint32_t round = 1; round <= 3; ++round) {
                   if (!arena.StartRound(round)) return;
                   for (int frame = 0; frame < 60; ++frame) arena.Step(frame);
                 }
               }), 0, "its rounds");
        expect(draws([&] { arena.Rematch(); }), 1, "Restart Match");
      }
    }
    expect(draws([&] { arena.Follow({.mode = mode, .has_cpu = false}); }), 0, "two players");
  }
  for (const uint8_t mode : {kTraining, kOnline}) expect(draws([&] { arena.Follow({.mode = mode, .has_cpu = false}); }), 0, "another mode");
  for (const uint8_t extra : {kEvilRyu, kViolentKen}) {
    expect(draws([&] { arena.Follow({.cpu = extra, .mode = kLocalMatch}); }), 0, "a fighter with one look");
  }
  for (const char* option : {character::kCpuPaletteRemix, character::kCpuPaletteClassic}) {
    arena.Choose(option);
    expect(draws([&] { arena.Follow({.mode = kArcade}); }), 0, "another option");
  }
}

void TestNothingStays(Arena& arena) {
  std::printf("the same draws after another session\n");
  const Match match{.cpu = kKen, .mode = kArcade};
  const auto colours = [&] {
    std::vector<int> seen;
    arena.Choose(character::kCpuPaletteRandom);
    character::ColourRandom().seed(13);
    for (int fight = 0; fight < 12; ++fight) {
      arena.Follow(match);
      seen.push_back(arena.Colour(match.side));
    }
    return seen;
  };
  arena.Begin(match);
  const std::vector<int> fresh = colours();
  arena.Follow({.cpu = kAkuma, .human = kAkuma, .mode = kLocalMatch, .side = 0, .human_colour = 11});
  arena.Follow({.cpu = kViolentKen, .human = kEvilRyu, .mode = kLocalMatch});
  arena.Follow({.cpu = kKen, .human = kKen, .mode = kTraining, .has_cpu = false});
  arena.Choose(character::kCpuPaletteClassic);
  arena.Follow({.cpu = kBlanka, .mode = kLocalMatch, .side = 0});
  Expect(colours() == fresh, kFresh, arena.Where("twelve fights"));
}

void TestMirrors(Arena& arena) {
  std::printf("mirror matches\n");
  character::ColourRandom().seed(3);
  for (uint8_t fighter = 0; fighter < kFighters; ++fighter) {
    for (const int picked : ColoursOf(fighter)) {
      const Match match{.cpu = fighter, .human = fighter, .style = uint8_t(picked % 2), .mode = picked % 3 == 0 ? kArcade : kLocalMatch,
                        .side = picked / 2 % 2, .human_colour = uint8_t(picked), .cpu_pick = uint8_t(picked)};
      arena.Begin(match);
      for (int fight = 0; fight < 5; ++fight) {
        arena.Choose(fight == 0 ? character::kCpuPaletteClassic : character::kCpuPaletteRandom);
        arena.Follow(match);
        const int colour = arena.Colour(match.side);
        Expect(TellApart(arena, fighter, colour, picked), kMirror, arena.Where("colour " + std::to_string(colour)));
        Expect(arena.Colour(1 - match.side) == picked, kMirror, arena.Where("the player's own colour"));
      }
    }
  }
  struct Case {
    uint8_t fighter, picked;
    int cpu;
  };
  constexpr Case kCases[] = {{kRyu, 0, 8},    {kRyu, 8, 0},     {kKen, 9, 0},     {kBlanka, 0, 9},
                             {kBlanka, 9, 0}, {kDhalsim, 8, 9}, {kAkuma, 10, 11}, {kAkuma, 11, 10}};
  arena.Choose(character::kCpuPaletteClassic);
  for (const Case& known : kCases) {
    for (const int side : {0, 1}) {
      for (const uint8_t mode : {kArcade, kLocalMatch}) {
        arena.Begin({.cpu = known.fighter, .human = known.fighter, .mode = mode, .side = side, .human_colour = known.picked});
        Expect(arena.Colour(side) == known.cpu, kMirror, arena.Where("colour " + std::to_string(arena.Colour(side))));
      }
    }
  }
}

void TestRounds(Arena& arena) {
  std::printf("three rounds, frame by frame\n");
  character::ColourRandom().seed(4);
  for (const std::string option : {character::kCpuPaletteClassic, character::kCpuPaletteRandom}) {
    arena.Choose(option);
    for (const uint8_t mode : {kArcade, kLocalMatch}) {
      for (const uint8_t fighter : {kKen, kBlanka, kBison, kAkuma, kEvilRyu, kViolentKen}) {
        const bool extra = fighter > kAkuma;
        if (extra && mode == kArcade) continue;
        arena.Begin({.cpu = fighter, .style = uint8_t(fighter % 2), .mode = mode, .side = fighter == kBlanka || fighter == kViolentKen ? 0 : 1});
        const int cpu = arena.match.side;
        const auto seen = [&] { return std::array{arena.Seen(0, extra && cpu == 0), arena.Seen(1, extra && cpu == 1)}; };
        std::array<Look, 2> first;
        for (uint32_t round = 1; round <= 3; ++round) {
          if (!arena.StartRound(round)) return;
          if (round == 1) first = seen();
          Expect(seen() == first, kRounds, arena.Where("the start of round " + std::to_string(round)));
          for (int frame = 0; frame < 300 && arena.Fighting(); ++frame) {
            arena.Step(frame);
            for (int side = 0; side < 2; ++side) {
              const Look& own = first[size_t(side)];
              const bool same = arena.Colour(side) == own.colour && arena.Byte(arena.DrawByte(side)) == own.drawn &&
                                Hash(arena.At(arena.PaletteRam(side)), kPensBytes) == own.pens;
              Expect(same, kRounds, arena.Where("round " + std::to_string(round) + ", frame " + std::to_string(frame) + ", side " +
                                                std::to_string(side + 1) + ", colour " + std::to_string(arena.Colour(side)) + " after " +
                                                std::to_string(own.colour)));
            }
          }
          if (arena.Fighting()) Expect(seen() == first, kRounds, arena.Where("the end of round " + std::to_string(round)));
        }
      }
    }
  }
}

// One session, never restarted: each match starts with all that the earlier ones left.
void TestSessions(Arena& arena) {
  std::printf("opponents, rematches and a second player in one session\n");
  const auto fight = [&](const char* check, int colour, const char* what) {
    if (!arena.StartRound(1)) return;
    const Look cpu = arena.Seen(arena.match.side), human = arena.Seen(1 - arena.match.side);
    Expect(cpu.colour == colour && arena.ShowsItsColour(arena.match.cpu, cpu) && human.colour == arena.match.human_colour &&
               arena.ShowsItsColour(arena.match.human, human),
           check, arena.Where(std::string(what) + ", " + Text(cpu)));
  };
  const auto two_players = [&](uint8_t mode, const char* what) {
    arena.Follow({.cpu = kBlanka, .mode = mode, .has_cpu = false, .cpu_pick = 3});
    fight(kTwoHumans, 3, what);
  };
  arena.Choose(character::kCpuPaletteClassic);
  for (const uint8_t style : {kRemix, kClassic}) {
    const auto against = [&](uint8_t fighter, uint8_t mode = kArcade, int side = 1) {
      return Match{.cpu = fighter, .style = style, .mode = mode, .side = side};
    };
    arena.Begin(against(kKen));
    fight(kNextFight, 8, "the first opponent");
    arena.Follow(against(kBlanka));
    fight(kNextFight, 9, "the next opponent");
    arena.Follow(against(kBlanka));
    fight(kNextFight, 9, "the same opponent after a Continue");
    arena.Rematch();
    fight(kNextFight, 9, "the same opponent after Restart Match");
    arena.Follow(against(kAkuma));
    fight(kNextFight, 10, "the hidden Akuma");
    arena.Follow(against(kBison, kArcade, 0));
    fight(kNextFight, 8, "a player who moved to the other side");
    two_players(kArcade, "a second player who joins the Arcade");
    arena.Follow(against(kRyu));
    fight(kNextFight, 8, "the CPU again after two players");
    arena.Follow(against(kBlanka, kLocalMatch));
    fight(kNextFight, 9, "a Local Match against the CPU");
    arena.Rematch();
    fight(kNextFight, 9, "its rematch");
    two_players(kLocalMatch, "two players after the CPU");
    arena.Follow({.cpu = kKen, .style = style, .mode = kTraining, .has_cpu = false, .cpu_pick = 3});
    arena.Follow(against(kKen));
    fight(kNextFight, 8, "the Arcade after Training");
  }
  arena.Choose(character::kCpuPaletteRandom);
  character::ColourRandom().seed(5);
  for (const uint8_t mode : {kArcade, kLocalMatch}) {
    std::set<int> rematches, continues;
    arena.Begin({.cpu = kKen, .mode = mode});
    for (int i = 0; i < 16; ++i) {
      arena.Rematch();
      rematches.insert(arena.Colour(1));
    }
    for (int i = 0; i < 16; ++i) {
      arena.Follow({.cpu = kKen, .mode = mode});
      continues.insert(arena.Colour(1));
    }
    Expect(rematches.size() >= 4 && continues.size() >= 4, kVaries, arena.Where("rematches and Continues"));
  }
}

class DeveloperHost {
 public:
  DeveloperHost() { Set("1", ssf2t::kNetplayRoleHost, true); }
  ~DeveloperHost() { Set("0", ssf2t::kNetplayRoleOff, false); }

 private:
  static void Set(const char* developer, const char* role, bool on) {
#if defined(_WIN32)
    _putenv_s(ssf2t::kDeveloperControlsEnv, developer);
#else
    setenv(ssf2t::kDeveloperControlsEnv, developer, 1);
#endif
    g_netplay_test = on;
    const bool set = ssf2t::Settings().netplay_role.Set(rex::SettingLayer::kRuntime, std::string(role)).has_value();
    Expect(set && ssf2t::NetplayTestRole(ssf2t::Settings().netplay_role.Get()) == on, kSetup, "the Netplay Test role is written");
  }
};

// The same match with and without the port, after a Local Match against the CPU, compared byte for byte.
void ExpectOwnMatch(Arena& arena, const Match& match, const char* check, const char* what) {
  const auto play = [&](bool without_port) {
    g_without_port = without_port;
    arena.Restart();
    character::GlobalVersusCpu().Reset();
    character::GlobalVersusCpu().Cycle(1);
    character::GlobalVersusCpu().LeaveLobby();
    arena.Enter(match);
    const Film film = arena.Record(60, true);
    g_without_port = false;
    return film;
  };
  const Film game = play(true), port = play(false);
  Expect(!game.whole.empty() && port.whole == game.whole && port.frames == game.frames, check, arena.Where(what));
}

void TestTheOtherModes(Arena& arena) {
  std::printf("two players, Training, online and the demonstration\n");
  for (const std::string option : {character::kCpuPaletteClassic, character::kCpuPaletteRandom}) {
    arena.Choose(option);
    for (const uint8_t style : {kRemix, kClassic}) {
      const auto humans = [&](uint8_t mode) { return Match{.style = style, .mode = mode, .has_cpu = false}; };
      ExpectOwnMatch(arena, humans(kLocalMatch), kTwoHumans, "two players");
      ExpectOwnMatch(arena, humans(kArcade), kTwoHumans, "a second player in the Arcade");
      ExpectOwnMatch(arena, humans(kTraining), kTrainingOwn, "a dummy with a colour of its own");
      ExpectOwnMatch(arena, humans(kOnline), kOnlineOwn, "online");
      for (const uint8_t mode : {kArcade, kLocalMatch}) {
        Match demonstration = humans(mode);
        demonstration.attract = true;
        ExpectOwnMatch(arena, demonstration, kDemonstrationOwn, "the demonstration");
      }
      {
        const DeveloperHost host;
        ExpectOwnMatch(arena, {.style = style, .mode = kLocalMatch}, kOnlineOwn, "the Netplay Test");
      }
    }
    // A bonus stage reaches the same setup between two fights.
    std::array<uint64_t, 2> states{};
    for (const bool without_port : {true, false}) {
      g_without_port = true;
      arena.Begin({.cpu = kKen});
      arena.Byte(arena.block + kBonusStage, 1);
      g_without_port = without_port;
      arena.Call(arena.build.setup);
      g_without_port = false;
      states[without_port] = arena.WholeState();
    }
    Expect(states[0] == states[1], kDemonstrationOwn, arena.Where("a bonus stage"));
  }
}

// Two machines with different options play one online match, and one of them has to roll back again and again.
void TestOnline(Arena& arena) {
  std::printf("one online match on two machines\n");
  const auto play = [&](const char* option, bool rolls_back, uint8_t second = kKen, uint8_t first = kGuile) {
    arena.Choose(option);
    arena.Begin({.cpu = second, .human = first, .mode = kOnline, .has_cpu = false});
    std::vector<uint64_t> frames{arena.WholeState()};
    if (!arena.StartRound(1)) return frames;
    for (int frame = 0; frame < 240; ++frame) {
      if (rolls_back && frame % 24 == 0) {
        const std::vector<uint8_t> data(arena.base + kDataStart, arena.base + arena.fight.data_end);
        const std::vector<uint8_t> memory(arena.At(arena.heap), arena.At(arena.heap) + (g_heap.next - arena.heap));
        for (int guess = 0; guess < 8; ++guess) arena.Step(frame + 400 + guess * 8);
        std::ranges::copy(data, arena.base + kDataStart);
        std::ranges::copy(memory, arena.At(arena.heap));
      }
      arena.Step(frame);
      frames.push_back(arena.FightState());
    }
    frames.push_back(arena.WholeState());
    return frames;
  };
  const std::vector<uint64_t> remix = play(character::kCpuPaletteRemix, false);
  Expect(remix.size() == 242, kSetup, arena.Where("an online match"));
  Expect(play(character::kCpuPaletteClassic, false) == remix, kOnlineOwn, arena.Where("Classic against HD Remix Default"));
  Expect(play(character::kCpuPaletteRandom, true) == remix, kOnlineOwn, arena.Where("Random, rolling back, against HD Remix Default"));
  Expect(play(character::kCpuPaletteClassic, true) == remix, kOnlineOwn, arena.Where("Classic, rolling back, against HD Remix Default"));
  const std::vector<uint64_t> extras = play(character::kCpuPaletteRemix, false, kViolentKen, kEvilRyu);
  Expect(extras.size() == 242, kSetup, arena.Where("an online match of the two extras"));
  for (const char* option : {character::kCpuPaletteClassic, character::kCpuPaletteRandom}) {
    Expect(play(option, false, kViolentKen, kEvilRyu) == extras, kOnlineOwn, arena.Where("the two extras"));
  }
}

void TestIsolation(Arena& arena) {
  std::printf("the same fight with each option, frame by frame\n");
  std::vector<uint8_t> fighters;
  for (uint8_t fighter = 0; fighter <= kViolentKen; ++fighter) {
    if (!g_case || fighter % 5 == 4) fighters.push_back(fighter);
  }
  for (const uint8_t fighter : fighters) {
    for (const uint8_t style : {kRemix, kClassic}) {
      const bool extra = fighter > kAkuma;
      const Match match{.cpu = fighter, .human = Rival(fighter), .style = style,
                        .mode = extra || (fighter + style) % 3 == 0 ? kLocalMatch : kArcade, .side = (fighter / 2 + style) % 2};
      const auto play = [&](const char* option) {
        arena.Choose(option);
        character::ColourRandom().seed(uint32_t(6 + fighter));
        arena.Begin(match);
        return arena.Record(480, false);
      };
      const Film remix = play(character::kCpuPaletteRemix);
      for (const char* option : {character::kCpuPaletteClassic, character::kCpuPaletteRandom}) {
        const Film film = play(option);
        Expect(film.generator == remix.generator, kGenerator, arena.Where("after the match setup"));
        const auto difference = std::ranges::mismatch(film.frames, remix.frames).in1 - film.frames.begin();
        Expect(film.frames.size() == 480 && film.frames == remix.frames, kIsolated, arena.Where("frame " + std::to_string(difference)));
        Expect(film.whole == remix.whole, kIsolated, arena.Where("the whole memory"));
      }
    }
  }
}

void TestRemix(Arena& arena) {
  std::printf("HD Remix Default against the game without the port\n");
  for (uint8_t fighter = 0; fighter <= kViolentKen; ++fighter) {
    for (const uint8_t mode : {kArcade, kLocalMatch}) {
      if (fighter > kAkuma && mode == kArcade) continue;
      for (const bool mirror : {false, true}) {
        const Match match{.cpu = fighter, .human = mirror ? fighter : Rival(fighter), .style = uint8_t(fighter % 2), .mode = mode,
                          .side = (fighter / 2 + mirror) % 2, .human_colour = uint8_t(fighter == kAkuma && mirror ? 10 : 0)};
        const auto play = [&](const char* option, bool without_port) {
          arena.Choose(option);
          g_without_port = without_port;
          arena.Begin(match);
          const Film film = arena.Record(10, true);
          g_without_port = false;
          return film;
        };
        const Film game = play(character::kCpuPaletteRemix, true);
        for (const char* option : {character::kCpuPaletteRemix, "purple"}) {
          const Film port = play(option, false);
          Expect(!game.whole.empty() && port.whole == game.whole && port.frames == game.frames, kRemixOwn, arena.Where("the same match"));
        }
      }
    }
  }
}

// The fighter's own HD palette, read from the package and not through the port; the last entry is for a second one.
uint32_t PackagePalette(const fs::path& file, size_t entry) {
  constexpr size_t kHeader = 12;
  std::ifstream in(file, std::ios::binary);
  std::vector<uint8_t> bytes((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
  const size_t at = kHeader + entry * kPaletteBytes;
  if (bytes.size() < at + kPaletteBytes) return 0;
  std::vector<uint8_t> palette(bytes.begin() + ptrdiff_t(at), bytes.begin() + ptrdiff_t(at + kPaletteBytes));
  for (size_t i = 0; i < palette.size(); i += 4) {
    const bool transparent = palette[i + 1] == 0xFF && palette[i + 2] == 0 && palette[i + 3] == 0xFF;
    if (transparent) std::fill_n(palette.begin() + ptrdiff_t(i), 4, uint8_t(0));
  }
  return Hash(palette.data(), palette.size());
}

// Written down from the packages: the fighter's arcade pens and the hash of the palette of his large portrait.
struct Extra {
  uint8_t fighter, seat;
  const char* look;
  const char* pens_check;
  const char* file;
  uint32_t portrait;
  std::array<uint16_t, 16> pens;
};
constexpr Extra kExtras[] = {
    {kEvilRyu, kRyu, kEvil, kEvilPens, "evil_ryu_hd_palette.bin", 0x67DCCEAB,
     {0x111, 0xB96, 0x975, 0x853, 0x842, 0x522, 0x300, 0x900, 0x446, 0x335, 0x233, 0x223, 0x112, 0x012, 0xD00, 0}},
    {kViolentKen, kKen, kViolent, kViolentPens, "violent_ken_hd_palette.bin", 0x1E616A12,
     {0x111, 0xFEB, 0xEB9, 0xC97, 0xA58, 0x637, 0x425, 0xEED, 0xD32, 0xA21, 0x823, 0x714, 0x515, 0x313, 0xDC9, 0}},
};

void TestTheExtras(Arena& arena, const fs::path& packages) {
  std::printf("Evil Ryu and Violent Ken\n");
  constexpr size_t kSecondOne = 10;
  std::map<uint8_t, std::array<uint32_t, 2>> hd;
  for (const Extra& extra : kExtras) {
    hd[extra.fighter] = {PackagePalette(packages / extra.file, 0), PackagePalette(packages / extra.file, kSecondOne)};
    Expect(hd[extra.fighter][0] != 0 && hd[extra.fighter][1] != 0 && hd[extra.fighter][0] != hd[extra.fighter][1], kSetup, extra.file);
  }

  // One fight, both sides: an extra in his own palettes, anyone else in those of the colour he has.
  const auto check = [&](const Match& match, const char* what) {
    arena.Begin(match);
    const std::array<uint32_t, 2> portraits = arena.VersusPortraits();
    if (!arena.StartRound(1)) return;
    for (int side = 0; side < 2; ++side) {
      const uint8_t fighter = side == match.side ? match.cpu : match.human;
      const Extra* extra = fighter == kEvilRyu ? &kExtras[0] : fighter == kViolentKen ? &kExtras[1] : nullptr;
      const Look look = arena.Seen(side, extra != nullptr);
      const std::string where = arena.Where(std::string(what) + ", side " + std::to_string(side + 1) + ", " + Text(look));
      if (!extra) {
        Expect(arena.ShowsItsColour(fighter, look), kUntouched, where);
        if (side != match.side) Expect(look.colour == match.human_colour, kUntouched, where);
        const bool classic = side == match.side && Chosen() == character::kCpuPaletteClassic;
        if (classic) Expect(look.colour == kOriginals[fighter].colour, kUntouched, where);
        continue;
      }
      const bool second = side == 1 && match.cpu == match.human;
      const int picked = side == match.side ? match.cpu_pick : match.human_colour;
      Expect(look.colour == picked && look.drawn == picked && look.hd == std::set<uint32_t>{hd[fighter][second]}, extra->look, where);
      const uint32_t portrait = portraits[size_t(side)];
      const bool own = portrait >= g_shelf_start && portrait < g_shelf_end && Hash(arena.At(portrait), kPaletteBytes) == extra->portrait;
      Expect(own, extra->look, where + ", the VS portrait");
      Expect(arena.Pens(side) == extra->pens, extra->pens_check, where);
    }
  };

  character::ColourRandom().seed(7);
  for (const char* option : {character::kCpuPaletteRemix, character::kCpuPaletteClassic, character::kCpuPaletteRandom}) {
    arena.Choose(option);
    const bool classic = option == character::kCpuPaletteClassic;
    for (const uint8_t style : {kRemix, kClassic}) {
      for (const int side : {1, 0}) {
        for (const Extra& extra : kExtras) {
          const auto against = [&](uint8_t human) {
            return Match{.cpu = extra.fighter, .human = human, .style = style, .mode = kLocalMatch, .side = side};
          };
          check(against(kGuile), "played by the CPU");
          check(against(extra.seat), "played by the CPU, against the fighter he comes from");
          check(against(extra.fighter), "two of him");
          for (const uint8_t mode : {kArcade, kLocalMatch}) {
            check({.cpu = extra.seat, .human = extra.fighter, .style = style, .mode = mode, .side = side}, "played by the player");
          }

          g_extras = false;
          arena.Begin(against(kGuile));
          if (!arena.StartRound(1)) return;
          const Look plain = arena.Seen(side);
          g_extras = true;
          Expect(arena.ShowsItsColour(extra.seat, plain) && (!classic || plain.colour == kOriginals[extra.seat].colour), kWithoutExtras,
                 arena.Where(Text(plain)));
        }
        // Their defects switch both extras off at once.
        if (!Has(Defect::kEvilLost) && !Has(Defect::kViolentLost)) {
          check({.cpu = kEvilRyu, .human = kViolentKen, .style = style, .mode = kLocalMatch, .side = side}, "the two extras");
        }
      }
    }
  }
  arena.Choose(character::kCpuPaletteClassic);
  for (const Extra& extra : kExtras) {
    for (uint8_t colour = 0; colour < 10; ++colour) {
      check({.cpu = extra.fighter, .human = extra.fighter, .mode = kLocalMatch, .side = colour % 2, .human_colour = colour,
             .cpu_pick = uint8_t(9 - colour)}, "in every colour");
    }
  }
  Expect(arena.SharedPalettesIntact(), kUntouched, "the palettes the game has read");
}

void TestOnlinePlayEnabled(Arena& arena) {
  std::printf("offline with Online Play on\n");
  Expect(ssf2t::Settings().online_enabled.Set(rex::SettingLayer::kRuntime, true).has_value(), kSetup, "Online Play is on");
  arena.Choose(character::kCpuPaletteClassic);
  for (const uint8_t mode : {kArcade, kLocalMatch}) {
    arena.Begin({.cpu = kBlanka, .mode = mode});
    Expect(arena.Colour(1) == kOriginals[kBlanka].colour, kClassicColour, arena.Where("with Online Play on"));
  }
  Expect(ssf2t::Settings().online_enabled.Set(rex::SettingLayer::kRuntime, false).has_value(), kSetup, "Online Play is off");
}

const DefectCase<Defect> kDefects[] = {
    {Defect::kIgnored, "ignored", {kClassicColour, kLeftCpu, kLooks}, {kOriginalData, kShown, kVersus, kHumanKept, kRemixOwn}},
    {Defect::kAlternative, "alternative", {kClassicColour, kLeftCpu, kLooks}, {kShown, kVersus, kHumanKept, kRemixOwn}},
    {Defect::kHumanChanged, "human-changed", {kHumanKept}, {kClassicColour, kLeftCpu, kShown, kRemixOwn},
     {kVersus}, "the VS screen shows the player's changed colour as well"},
    {Defect::kLeftIgnored, "left-ignored", {kLeftCpu}, {kClassicColour, kShown, kVersus, kRemixOwn},
     {kLooks}, "the CPU on the left is painted in the colour he was left with"},
    {Defect::kTwoHumans, "two-humans", {kTwoHumans}, {kTrainingOwn, kOnlineOwn, kDemonstrationOwn, kNextFight, kRemixOwn}},
    {Defect::kOnline, "online", {kOnlineOwn}, {kTwoHumans, kTrainingOwn, kDemonstrationOwn, kRemixOwn}},
    {Defect::kTraining, "training", {kTrainingOwn}, {kTwoHumans, kOnlineOwn, kDemonstrationOwn, kRemixOwn}},
    {Defect::kDemonstration, "demonstration", {kDemonstrationOwn}, {kTwoHumans, kTrainingOwn, kOnlineOwn, kRemixOwn}},
    {Defect::kEveryFrame, "every-frame", {kRounds}, {kClassicColour, kTwoHumans, kRemixOwn}},
    {Defect::kBetweenRounds, "between-rounds", {kRounds}, {kClassicColour, kTwoHumans, kRemixOwn}},
    {Defect::kGameRandom, "game-random", {kGenerator}, {kClassicColour, kRemixOwn},
     {kIsolated}, "a fight goes on from another number"},
    {Defect::kMirrorSame, "mirror-same", {kMirror}, {kClassicColour, kLeftCpu, kRemixOwn}},
    {Defect::kInvalidIndex, "invalid-index", {kValid}, {kRemixOwn, kTwoHumans},
     {kVaries}, "the one wrong colour comes every time"},
    {Defect::kEvilLost, "evil-ryu-lost", {kEvil}, {kViolent, kViolentPens, kUntouched, kWithoutExtras, kClassicColour},
     {kEvilPens}, "nothing of him is left"},
    {Defect::kViolentLost, "violent-ken-lost", {kViolent}, {kEvil, kEvilPens, kUntouched, kWithoutExtras, kClassicColour},
     {kViolentPens}, "nothing of him is left"},
    {Defect::kVersusDiffers, "versus-differs", {kVersus}, {kClassicColour, kLeftCpu, kShown, kHumanKept}},
    {Defect::kPreviousKept, "previous-kept", {kNextFight, kVaries}, {kClassicColour, kValid, kRemixOwn}},
    {Defect::kRemixChanged, "remix-changed", {kRemixOwn}, {kClassicColour, kTwoHumans, kOnlineOwn}},
    {Defect::kIndexOnly, "index-only", {kShown, kPens}, {kClassicColour, kLeftCpu, kHumanKept, kRemixOwn},
     {kVersus, kLooks}, "the VS screen comes before the late colour, and the sprites are painted without it"},
    {Defect::kCombatChanged, "combat-changed", {kIsolated}, {kGenerator, kRemixOwn}},
    {Defect::kEvilPensLost, "evil-ryu-classic-lost", {kEvilPens}, {kEvil, kViolent, kViolentPens, kUntouched, kWithoutExtras}},
    {Defect::kViolentPensLost, "violent-ken-classic-lost", {kViolentPens}, {kViolent, kEvil, kEvilPens, kUntouched, kWithoutExtras}},
    {Defect::kPensDiffer, "classic-differs", {kPens}, {kClassicColour, kLeftCpu, kShown, kLooks, kVersus, kHumanKept, kRounds, kRemixOwn}},
    {Defect::kOverwritten, "overwritten", {kRounds}, {kClassicColour, kShown, kPens, kLooks, kRemixOwn}},
    {Defect::kBlankaMapping, "blanka-mapping", {kClassicColour, kLeftCpu, kLooks}, {kShown, kPens, kVersus, kHumanKept, kRemixOwn}},
    {Defect::kAkumaMapping, "akuma-mapping", {kClassicColour, kLeftCpu, kLooks, kShown, kPens}, {kHumanKept, kAkumaTables, kRemixOwn},
     {kVersus}, "the M. Bison shown for the hidden Akuma may take the number as well"},
    {Defect::kNoFrame, "frame-not-begun", {kFrame}, {kOriginalData, kClassicColour, kLeftCpu, kPens, kAkumaTables},
     {kShown, kLooks, kVersus, kHumanKept}, "nothing is drawn"},
};

const Build* g_build = nullptr;
fs::path g_source;
int g_baseline_failures = 0;  // of a defect run, before its defect

void RunTests(Arena& arena) {
  if (Needs({kOriginalData, kClassicColour, kLeftCpu, kLooks, kShown, kPens, kVersus, kHumanKept, kAkumaTables, kFrame})) TestOriginals(arena);
  if (Needs({kShown, kPens})) TestRandomIsShown(arena);
  if (Needs({kDraw})) TestTheDraw(arena);
  if (Needs({kOneDraw})) TestOneDraw(arena);
  if (Needs({kFresh})) TestNothingStays(arena);
  if (Needs({kValid, kVaries})) TestRandomColours(arena);
  if (Needs({kMirror})) TestMirrors(arena);
  if (Needs({kRounds})) TestRounds(arena);
  if (Needs({kNextFight, kVaries, kTwoHumans})) TestSessions(arena);
  if (Needs({kTwoHumans, kTrainingOwn, kOnlineOwn, kDemonstrationOwn})) TestTheOtherModes(arena);
  if (Needs({kOnlineOwn})) TestOnline(arena);
  if (Needs({kIsolated, kGenerator})) TestIsolation(arena);
  if (Needs({kRemixOwn})) TestRemix(arena);
  if (Needs({kEvil, kEvilPens, kViolent, kViolentPens, kUntouched, kWithoutExtras})) TestTheExtras(arena, g_source / "assets/characters");
  if (!g_case) TestOnlinePlayEnabled(arena);
  arena.Choose(character::kCpuPaletteRemix);
}

REX_FUNC(HarnessEntry) {
  Arena arena{*g_build, ctx, base};
  Archive archive(g_source / "game/extracted/flog_x360.fpg");
  const bool ready = arena.Boot() && arena.Prepare(archive);
  Expect(ready, kSetup, std::string(g_build->name) + ": the game's boot and its palettes");
  if (!ready) return;
  arena.Learn();
  if (g_case) {
    std::printf("the same checks without the defect\n");
    RunTests(arena);
    g_baseline_failures = g_failures;
    if (g_failures != 0) return;
    std::printf("with the defect\n");
    g_defect = g_case->defect;
    g_defective = true;
  }
  RunTests(arena);
  std::fflush(stdout);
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
  g_source = SSF2T_SOURCE_DIR;
  character::SetViolentKenDirectory(g_source / "assets/characters");
  character::SetEvilRyuPaletteDirectory(g_source / "assets/characters");
  character::SetEvilSpriteDirectory(g_source / "assets/characters");
  const fs::path game = g_source / "game/extracted";
  const bool update = g_build->guest == ssf2t::GuestVersion::kTitleUpdate023;
  if (!GameFilesAreHere(game, update) || !fs::exists(game / "flog_x360.fpg")) {
    std::printf("not run: the game files are not on this machine\n");
    return 77;
  }
  FailIfStuck(std::chrono::seconds(540));
  KeepCrashScene();

  HeadlessApp app("ssf2t_cpu_palette_tests");
  if (!app.Start() || !rex::ppc::AddRecompiledCode(REX_RECOMPILED_CODE())) return SetupFailed("runtime modules");
  if (!rex::GetSettingsRegistry().Register(ssf2t::Settings())) return SetupFailed("the port's settings");
  const fs::path install = rex::platform::GetExecutableFolder() / "cpu-palette-tmp" /
                           (mode + "-" + (option.empty() ? "none" : option.substr(option.find('=') + 1)));
  if (!MakeInstall(game, install, update)) return SetupFailed("a copy of the game's executable");
  if (!RunHarness(g_build->guest, HarnessEntry, install)) return SetupFailed("the title did not load");
  rex::GetSettingsRegistry().Unregister(ssf2t::Settings());
  const bool clean = app.Shutdown() == 0;

  std::printf("%s: %d checks, %d failures\n", mode.c_str(), g_checks, g_failures);
  if (!clean) return SetupFailed("the app did not shut down cleanly");
  return Verdict(g_case, g_baseline_failures);
}
