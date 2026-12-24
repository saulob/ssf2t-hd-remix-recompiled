// Issue #17 on a recompiled image: whole fights of the game's own AI, with the port's hook, against scripted players.
// Every number printed is counted in those fights. Exits 77 without the game files.
// Run: ssf2t_versus_cpu_ai_tests base013|tu023 [--defect=<name in kDefects> | --matrix=remix|classic]

#include <algorithm>
#include <array>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <filesystem>
#include <functional>
#include <initializer_list>
#include <iterator>
#include <map>
#include <memory>
#include <set>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#if defined(_WIN32)
#include <windows.h>
#endif

#include <rex/kernel/object/kernel_thread.h>
#include <rex/kernel/thread_registry.h>
#include <rex/kernel/title_paths.h>
#include <rex/platform/file.h>
#include <rex/ppc/hook.h>
#include <rex/ppc/image.h>
#include <rex/ppc/recompiled_code.h>

#include "character/evil_ryu_actions.h"
#include "character/evil_ryu_moves.h"
#include "character/fighter_identity.h"
#include "character/ultra_audio.h"
#include "character/ultra_fighters.h"
#include "character/violent_ken_actions.h"
#include "guest_image.h"
#include "title_runtime_support.h"

// The port's hooks, as functions a defect can leave out.
#pragma push_macro("REX_HOOK_RAW")
#undef REX_HOOK_RAW
#define REX_HOOK_RAW(name) [[maybe_unused]] static void Port_##name(PPCContext& __restrict ctx, uint8_t* base)
#include "../src/character/versus_cpu_hook.cpp"
#pragma pop_macro("REX_HOOK_RAW")

namespace fs = std::filesystem;
namespace character = ssf2t::character;

namespace {

enum class Defect {
  kNone, kIgnored, kOverwritten, kSameLevels, kFirstIsLast, kInverted, kInactive, kNonstop, kHumanGetsLevel,
  kArcadeLeak, kOnlineLeak, kLostOnRematch, kLongWaits, kWaitsTwice, kDamageFollows, kUpperRemix, kUpperClassic,
  kAkumaIgnores, kLostIdentity, kCarrierBoxes, kBlowDamage, kBlowDefence, kStaleLevel, kPreviousFirstLevel,
  kEveryWaitLater, kEveryLevelLater, kDelayLeak, kLeftDifficulty, kDemonstrationLeak,
  kNoEffectLibrary,
};
Defect g_defect = Defect::kNone;

constexpr uint8_t kArcade = 0, kLocalMatch = 1, kTraining = 2, kOnline = 3;
constexpr uint8_t kClassic = 0, kRemix = 1;
constexpr uint8_t kRyu = 0, kGuile = 3, kKen = 4, kChunLi = 5, kZangief = 6, kDhalsim = 7;
constexpr uint8_t kAkuma = 16;  // the game's hidden Ryu
constexpr uint8_t kEvilRyu = 17, kViolentKen = 18;  // the port's, on the seats of Ryu and Ken
constexpr uint8_t kTHawk = 13;
constexpr int kLast = character::kCpuDifficultyLevels;
constexpr uint32_t kReactionTimes = 472, kReactionTimeCount = 8;
constexpr uint32_t kThreatReaction = 1;  // of the reaction times
constexpr int kBeginnerDelay[2] = {45, 30};  // Classic, Remix

struct GuestHeap {
  uint32_t next = 0;
  uint32_t end = 0;
} g_heap;
bool g_fight = false;  // past the game's boot
bool g_without_port = false;
bool g_easiest = false;  // the CPU plays the game's own lowest AI level
int g_first_level = 0;   // of the matches since the last selection
uint8_t g_cpu_fighter = 0;
std::array<uint8_t, kReactionTimeCount> g_own_waits{};
int g_rounds = 0;  // since the last match was loaded
int g_effects = 0, g_lost_effects = 0;  // of the game's effect library, asked for by name

void Allocate(PPCContext& ctx) {
  const uint32_t bytes = (ctx.r3.u32 + 0xFF) & ~0xFFu;
  const bool fits = g_heap.end - g_heap.next >= bytes;
  ctx.r3.u64 = fits ? g_heap.next : 0;
  if (fits) g_heap.next += bytes;
}

template <typename G>
void StoreAiLevel(uint8_t* base, int value) {
  ssf2t::GuestStoreBE16(base, ssf2t::LoadBE32(base, G::kGameState) + character::kGameAiLevelOffset, uint16_t(value));
}

template <typename G>
bool InDemonstration(const uint8_t* base) {
  return *ssf2t::GuestHost(base, ssf2t::LoadBE32(base, G::kGameState) + character::kGameAttractOffset) != 0;
}

template <typename G>
void ResolveHook(PPCContext& ctx, uint8_t* base, PPCFunc* port, PPCFunc* original) {
  if (g_without_port || g_defect == Defect::kIgnored) return original(ctx, base);
  port(ctx, base);
  const int level = character::GlobalVersusCpu().level();
  if (level == 0) return;
  const bool classic = base[G::kHdStyle] == kClassic;
  const auto play = [&](int other) { StoreAiLevel<G>(base, character::CpuAiLevel(classic, other)); };
  const uint8_t mode = base[G::kGameMode];
  if (mode == kArcade && g_defect == Defect::kArcadeLeak) return play(level);
  if (mode == kOnline && g_defect == Defect::kOnlineLeak) return play(level);
  if (mode != kLocalMatch) return;
  if (InDemonstration<G>(base)) return g_defect == Defect::kDemonstrationLeak ? play(level) : void();
  if (g_easiest) return StoreAiLevel<G>(base, 0);
  switch (g_defect) {
    case Defect::kPreviousFirstLevel: return level == 1 ? StoreAiLevel<G>(base, 1) : void();
    case Defect::kOverwritten: return original(ctx, base);
    case Defect::kLostOnRematch: return g_rounds > 1 ? original(ctx, base) : void();
    case Defect::kSameLevels: return play(4);
    case Defect::kFirstIsLast: return level == 1 ? play(kLast) : void();
    case Defect::kInverted: return play(kLast + 1 - level);
    case Defect::kStaleLevel: return play(g_first_level);
    case Defect::kAkumaIgnores: return g_cpu_fighter == kAkuma ? play(kLast) : void();
    case Defect::kUpperRemix: return level > 4 && !classic ? StoreAiLevel<G>(base, level * 2 + 3) : void();
    case Defect::kUpperClassic: return level > 4 && classic ? play(level - 1) : void();
    default: return;
  }
}

template <typename G, PPCFunc* original>
void RecordWaits(PPCContext& __restrict ctx, uint8_t* base) {
  original(ctx, base);
  const int side = character::GlobalVersusCpu().SideIn(base[G::kGameMode]);
  const uint32_t fighter = ssf2t::LoadBE32(base, G::kActiveFighter);
  if (side < 0 || fighter != ssf2t::LoadBE32(base, G::kFighterBlock) + ssf2t::netplay::kFighterOffsets[side]) return;
  std::copy_n(ssf2t::GuestHost(base, fighter + kReactionTimes), g_own_waits.size(), g_own_waits.begin());
}

template <typename G>
void TimersHook(PPCContext& ctx, uint8_t* base, PPCFunc* port, PPCFunc* game) {
  const bool previous = g_defect == Defect::kPreviousFirstLevel || g_defect == Defect::kIgnored;
  if (g_without_port || g_easiest || previous) return game(ctx, base);
  port(ctx, base);
  const uint32_t fighter = ssf2t::LoadBE32(base, G::kActiveFighter);
  uint8_t* waits = ssf2t::GuestHost(base, fighter + kReactionTimes);
  const auto later = [&](uint32_t index, int frames) { waits[index] = uint8_t(std::min(waits[index] + frames, 127)); };
  const uint8_t mode = base[G::kGameMode];
  if (g_defect == Defect::kDelayLeak && mode != kLocalMatch) return later(kThreatReaction, 45);
  const int level = character::GlobalVersusCpu().level();
  if (character::GlobalVersusCpu().SideIn(mode) < 0 || InDemonstration<G>(base)) return;
  if (g_defect == Defect::kEveryLevelLater && level > 1) later(kThreatReaction, 45);
  if (level > 4) return;
  const int stretch = g_defect == Defect::kWaitsTwice  ? 5
                      : g_defect == Defect::kLongWaits ? std::array{8, 4, 2, 0}[size_t(level - 1)]
                                                       : 0;
  for (uint32_t i = 0; i < kReactionTimeCount; ++i) {
    if (stretch != 0) later(i, waits[i] * stretch / 4);
    if (g_defect == Defect::kEveryWaitLater && level == 1 && i != kThreatReaction) later(i, 45);
  }
}

template <typename G>
void DamageHook(PPCContext& ctx, uint8_t* base, PPCFunc* port, PPCFunc* original) {
  if (g_without_port || g_defect == Defect::kIgnored || g_defect == Defect::kDamageFollows) return original(ctx, base);
  port(ctx, base);
}

constexpr uint32_t kEffectLibraryOffset = 0x148;  // in an effect manager

void FindEffect(PPCContext& ctx, uint8_t* base, PPCFunc* original) {
  ++g_effects;
  if (g_defect == Defect::kNoEffectLibrary && ssf2t::LoadBE32(base, ctx.r3.u32 + kEffectLibraryOffset) == 0) {
    ++g_lost_effects;
    ctx.r3.u64 = 0;
    return;
  }
  original(ctx, base);
}

std::set<int> g_damage_levels;  // the CPU's own level inside the game's damage code

template <typename G, PPCFunc* original>
void RecordDamage(PPCContext& __restrict ctx, uint8_t* base) {
  const int side = character::GlobalVersusCpu().SideIn(base[G::kGameMode]);
  if (side >= 0) {
    const uint32_t fighter = ssf2t::LoadBE32(base, G::kFighterBlock) + ssf2t::netplay::kFighterOffsets[side];
    g_damage_levels.insert(ssf2t::LoadBE16(ssf2t::GuestHost(base, fighter + character::kFighterAiLevelOffset), 0));
  }
  original(ctx, base);
}

}  // namespace

// What the extra fighters' own hooks ask of the rest of the port.
namespace ssf2t::character {
bool UltraFightersEnabled() { return g_defect != Defect::kLostIdentity; }
bool MarkRagingDemonVoice(int) { return false; }
bool MarkViolentMoveVoice(int, ViolentMoveVoice) { return false; }
}  // namespace ssf2t::character

#define LEFT_OUT(name) \
  REX_HOOK_RAW(name) {}
#define NOT_IN_A_FIGHT(name) \
  REX_EXTERN(__imp__##name); \
  REX_HOOK_RAW(name) { if (!g_fight) __imp__##name(ctx, base); }
#define ZERO_IN_A_FIGHT(name) \
  REX_EXTERN(__imp__##name); \
  REX_HOOK_RAW(name) { if (g_fight) ctx.r3.u64 = 0; else __imp__##name(ctx, base); }
// Its answer goes where r3 points; 0 leaves the sprite undrawn.
#define SPRITE_IN_A_FIGHT(name) \
  REX_EXTERN(__imp__##name); \
  REX_HOOK_RAW(name) { if (g_fight) ssf2t::GuestStoreBE32(base, ctx.r3.u32, 0); else __imp__##name(ctx, base); }

REX_HOOK_RAW(base013_sub_8238F8C0) {
  ResolveHook<character::Base013VersusCpu>(ctx, base, Port_base013_sub_8238F8C0, __imp__base013_sub_8238F8C0);
}
REX_HOOK_RAW(base013_sub_823822C0) {
  using G = character::Base013VersusCpu;
  constexpr PPCFunc* kGame = RecordWaits<G, __imp__base013_sub_823822C0>;
  TimersHook<G>(ctx, base, [](PPCContext& __restrict c, uint8_t* b) { character::Base::ArmAiTimers(c, b, kGame); }, kGame);
}
REX_HOOK_RAW(base013_sub_821C3668) {
  using G = character::Base013VersusCpu;
  constexpr PPCFunc* kGame = RecordDamage<G, __imp__base013_sub_821C3668>;
  DamageHook<G>(ctx, base, [](PPCContext& __restrict c, uint8_t* b) { character::Base::ComputeDamage(c, b, kGame); }, kGame);
}
REX_HOOK_RAW(base013_sub_82387B60) {
  using G = character::Base013VersusCpu;
  constexpr PPCFunc* kGame = RecordDamage<G, __imp__base013_sub_82387B60>;
  DamageHook<G>(ctx, base, [](PPCContext& __restrict c, uint8_t* b) { character::Base::ComputeDamage(c, b, kGame); }, kGame);
}
REX_HOOK_RAW(base013_sub_82387B38) {
  using G = character::Base013VersusCpu;
  constexpr PPCFunc* kGame = RecordDamage<G, __imp__base013_sub_82387B38>;
  DamageHook<G>(ctx, base, [](PPCContext& __restrict c, uint8_t* b) { character::Base::ComputeDamage(c, b, kGame); }, kGame);
}
REX_HOOK_RAW(base013_sub_8242DC08) { Allocate(ctx); }
REX_HOOK_RAW(base013_sub_823C9668) { ctx.r3.u64 = 1; }  // the full version
LEFT_OUT(base013_sub_82379580)
LEFT_OUT(base013_sub_82380C98)
NOT_IN_A_FIGHT(base013_sub_823CDBF8)
LEFT_OUT(base013_sub_823CEBB0)
LEFT_OUT(base013_sub_82378C70)
LEFT_OUT(base013_sub_82378598)
LEFT_OUT(base013_sub_8217A088)
LEFT_OUT(base013_sub_823E0E28)
LEFT_OUT(base013_sub_823F7680)
LEFT_OUT(base013_sub_8241DEC8)  // the start of the LIVE session, which the port replaces with its own
REX_HOOK_RAW(base013_sub_824325A0) { ctx.r3.u64 = 0; }
ZERO_IN_A_FIGHT(base013_sub_823F3190)
ZERO_IN_A_FIGHT(base013_sub_8242FBA0)
SPRITE_IN_A_FIGHT(base013_sub_82175570)
REX_EXTERN(__imp__base013_sub_8242FA58);
REX_HOOK_RAW(base013_sub_8242FA58) { FindEffect(ctx, base, __imp__base013_sub_8242FA58); }

REX_HOOK_RAW(tu023_sub_8238F8B0) {
  ResolveHook<character::TitleUpdate023VersusCpu>(ctx, base, Port_tu023_sub_8238F8B0, __imp__tu023_sub_8238F8B0);
}
REX_HOOK_RAW(tu023_sub_82382390) {
  using G = character::TitleUpdate023VersusCpu;
  constexpr PPCFunc* kGame = RecordWaits<G, __imp__tu023_sub_82382390>;
  TimersHook<G>(ctx, base, [](PPCContext& __restrict c, uint8_t* b) { character::Update::ArmAiTimers(c, b, kGame); }, kGame);
}
REX_HOOK_RAW(tu023_sub_821C3788) {
  using G = character::TitleUpdate023VersusCpu;
  constexpr PPCFunc* kGame = RecordDamage<G, __imp__tu023_sub_821C3788>;
  DamageHook<G>(ctx, base, [](PPCContext& __restrict c, uint8_t* b) { character::Update::ComputeDamage(c, b, kGame); }, kGame);
}
REX_HOOK_RAW(tu023_sub_82387C30) {
  using G = character::TitleUpdate023VersusCpu;
  constexpr PPCFunc* kGame = RecordDamage<G, __imp__tu023_sub_82387C30>;
  DamageHook<G>(ctx, base, [](PPCContext& __restrict c, uint8_t* b) { character::Update::ComputeDamage(c, b, kGame); }, kGame);
}
REX_HOOK_RAW(tu023_sub_82387C08) {
  using G = character::TitleUpdate023VersusCpu;
  constexpr PPCFunc* kGame = RecordDamage<G, __imp__tu023_sub_82387C08>;
  DamageHook<G>(ctx, base, [](PPCContext& __restrict c, uint8_t* b) { character::Update::ComputeDamage(c, b, kGame); }, kGame);
}
REX_HOOK_RAW(tu023_sub_8242E368) { Allocate(ctx); }
REX_HOOK_RAW(tu023_sub_823C9C60) { ctx.r3.u64 = 1; }
LEFT_OUT(tu023_sub_82379650)
LEFT_OUT(tu023_sub_82380D68)
NOT_IN_A_FIGHT(tu023_sub_823CE1D8)
LEFT_OUT(tu023_sub_823CF190)
LEFT_OUT(tu023_sub_82378D40)
LEFT_OUT(tu023_sub_82378668)
LEFT_OUT(tu023_sub_8217A0A8)
LEFT_OUT(tu023_sub_823E1528)
LEFT_OUT(tu023_sub_823F7DF0)
LEFT_OUT(tu023_sub_8241E618)
REX_HOOK_RAW(tu023_sub_82432CD8) { ctx.r3.u64 = 0; }
ZERO_IN_A_FIGHT(tu023_sub_823F3900)
ZERO_IN_A_FIGHT(tu023_sub_824302E0)
SPRITE_IN_A_FIGHT(tu023_sub_82175590)
REX_EXTERN(__imp__tu023_sub_82430198);
REX_HOOK_RAW(tu023_sub_82430198) { FindEffect(ctx, base, __imp__tu023_sub_82430198); }

REX_EXTERN(base013_sub_823E2B00);
REX_EXTERN(base013_sub_823B5FF8);
REX_EXTERN(base013_sub_823E4FB8);
REX_EXTERN(base013_sub_82238EA0);
REX_EXTERN(base013_sub_8223DDB8);
REX_EXTERN(base013_sub_823B9990);
REX_EXTERN(base013_sub_82253938);
REX_EXTERN(tu023_sub_823E31D8);
REX_EXTERN(tu023_sub_823B6028);
REX_EXTERN(tu023_sub_823E5690);
REX_EXTERN(tu023_sub_82238FC8);
REX_EXTERN(tu023_sub_8223DEE0);
REX_EXTERN(tu023_sub_823B98D0);
REX_EXTERN(tu023_sub_82253980);
REX_EXTERN(__imp__MmAllocatePhysicalMemoryEx);

namespace {

int g_checks = 0;
int g_failures = 0;
std::set<std::string> g_failed;

void Expect(bool ok, const std::string& what, const std::string& where) {
  ++g_checks;
  if (ok) return;
  ++g_failures;
  if (g_failed.insert(what).second) {
    std::printf("  %s %s (first at: %s)\n", g_defect == Defect::kNone ? "FAIL" : "caught", what.c_str(), where.c_str());
  }
}

constexpr char kLevels[] = "each level reaches the AI as its own value, for every fighter, style and Arcade option";
constexpr char kRising[] = "level 1 threatens less than level 4, and level 4 less than level 8";
constexpr char kDistinct[] = "no two levels play the same fight";
constexpr char kFights[] = "the CPU fights at every level";
constexpr char kOpenings[] = "level 1 leaves openings";
constexpr char kActive[] = "level 1 stands and waits no more than the game's own easiest AI";
constexpr char kWaits[] = "the AI waits as the game drew for its level, and only level 1 sees a threat later";
constexpr char kBeginners[] = "beginners and the CPU both win rounds at level 1";
constexpr char kRematch[] = "the extras stay themselves in a rematch and leave with another pick";
constexpr char kDummy[] = "a Training dummy has the boxes and walk speeds of its own fighter";
constexpr char kOwnRemix[] = "levels 5 to 8 of Remix are the game's own fight, input for input";
constexpr char kOwnClassic[] = "levels 5 to 8 of Classic are the game's own fight, input for input";
constexpr char kMaximum[] = "level 8 of Classic is the game's own maximum, input for input";
constexpr char kAkumaFollows[] = "CPU Akuma follows the chosen level";
constexpr char kIdentity[] = "Evil Ryu and Violent Ken fight the CPU's fight as themselves";
constexpr char kOwnBoxes[] = "the CPU's Evil Ryu and Violent Ken have the boxes and walk speeds a human's have";
constexpr char kExtras[] = "Evil Ryu and Violent Ken threaten less at level 1 than at level 8";
constexpr char kKept[] = "the level holds in the next round, in a rematch and after a match at another level";
constexpr char kSides[] = "the CPU plays the same levels from either side";
constexpr char kHuman[] = "the human side never gets the level of the CPU";
constexpr char kArcadeOwn[] = "Arcade plays the game's own fight after a CPU match";
constexpr char kOthersOwn[] = "Training, online and two humans keep the game's own value";
constexpr char kDemonstration[] = "the demonstration keeps the game's own value";
constexpr char kDamage[] = "the damage tables keep the column Local Match always had, whatever the AI's level";
constexpr char kBlows[] = "the CPU's blows take what they always took";
constexpr char kDefence[] = "the CPU loses to each blow what it always lost";
constexpr char kSituations[] = "in every controlled situation level 1 threatens less than level 8";
constexpr char kTransitions[] = "after a CPU match, every mode and the next CPU match play as if there had been none";
constexpr char kSuperFinish[] = "a round won by a super plays the game's own effect";
constexpr char kSetup[] = "the scenario is set up";

struct DefectCase {
  Defect defect;
  const char* name;
  std::vector<const char*> caught;
  std::vector<const char*> spared;
  std::vector<const char*> also = {};  // what the same cause breaks as well; any other failure is one too many
  const char* because = "";
};
const DefectCase* g_case = nullptr;

bool Lists(const std::vector<const char*>& list, const char* what) {
  return std::ranges::find(list, std::string(what), [](const char* known) { return std::string(known); }) != list.end();
}

// A run with a defect only needs the checks its case names.
bool Needs(std::initializer_list<const char*> checks) {
  return !g_case || std::ranges::any_of(checks, [](const char* what) {
    return Lists(g_case->caught, what) || Lists(g_case->spared, what);
  });
}

void NoOriginal(PPCContext& __restrict, uint8_t*) {}

// The port's part of a hook alone: the game's own part draws the lobby or reads the files of the fight.
template <auto hook>
void PortPart(PPCContext& __restrict ctx, uint8_t* base) {
  hook(ctx, base, NoOriginal);
}

struct Build {
  const char* name;
  ssf2t::GuestVersion guest;
  PPCFunc *boot, *load_fighter, *seed, *enter_fight, *step, *resolve, *load_match, *arm, *hand_over;
  PPCFunc *read_options, *init_lobby, *update_lobby, *lobby_command, *leave_lobby;
  uint32_t data_end, boot_buffer, block, game_state, style, mode;
  uint32_t lobby_slots;
  uint32_t effect_managers[2], effect_library;
  uint32_t shift, late_shift;  // of the game's variables from the first image's, below and above kLateData
};

const Build kBase013{
    "base013", ssf2t::GuestVersion::kBase013, base013_sub_823E2B00, base013_sub_823B5FF8, base013_sub_823E4FB8,
    base013_sub_82238EA0, base013_sub_8223DDB8, base013_sub_8238F8C0,
    PortPart<character::Base::LoadMatch>, base013_sub_823822C0, base013_sub_823B9990,
    base013_sub_82253938, PortPart<character::Base::InitLobby>, PortPart<character::Base::UpdateLobby>,
    PortPart<character::Base::SetDifficulty>, PortPart<character::Base::EnterSelect>,
    0x84BD2B98, 0x83E37CC8, 0x83E09CC0, 0x83CD52DC, 0x83A3876D, 0x83CA294F, character::Base013VersusCpu::kLobbySlots,
    {0x83E37FD8, 0x847FAFB8}, 0x847FAF6C, 0, 0};
const Build kTitleUpdate023{
    "tu023", ssf2t::GuestVersion::kTitleUpdate023, tu023_sub_823E31D8, tu023_sub_823B6028, tu023_sub_823E5690,
    tu023_sub_82238FC8, tu023_sub_8223DEE0, tu023_sub_8238F8B0,
    PortPart<character::Update::LoadMatch>, tu023_sub_82382390, tu023_sub_823B98D0,
    tu023_sub_82253980, PortPart<character::Update::InitLobby>, PortPart<character::Update::UpdateLobby>,
    PortPart<character::Update::SetDifficulty>, PortPart<character::Update::EnterSelect>,
    0x84BD30B8, 0x83E381E0, 0x83E0A1D8, 0x83CD57F4, 0x83A387E5, 0x83CA2E67, character::TitleUpdate023VersusCpu::kLobbySlots,
    {0x83E384F0, 0x847FB4D8}, 0x847FB48C, 0x80, 0x518};

constexpr uint32_t kDataStart = 0x83A20000, kLateData = 0x83CA0000;
constexpr uint32_t kHeapBytes = 0x1800000;
constexpr uint32_t kFighterBlock[2] = {0x700, 0xB00};
constexpr uint32_t kPadWord[2] = {0x88, 0x8C};
constexpr uint32_t kX = 8, kHealth = 44, kAiLevel = 88, kState = 3;
constexpr uint32_t kAnimation = 0x1C, kWalkRow = 0x30, kBoxes = 0x34, kWait = 0x220, kMeter = 0x2B4;
constexpr uint32_t kSide = 897, kHumanFlag = 898, kOpponent = 926, kCharacter = 925, kJoined = 942, kHidden = 961;
constexpr uint32_t kDifficulty = 901, kSidesInPlay = 930, kRank = 1214;
constexpr uint32_t kFrameCounter = 0x1C;  // the AI reads it, and it runs on from match to match
constexpr uint32_t kSubPhase = 4, kFightPhase = 8, kFightStep = 12;
constexpr uint16_t kFighting = 10;
constexpr int16_t kFullHealth = 144;
constexpr uint8_t kJumping = 4, kGuarding = 8, kAttacking = 10, kSpecial = 12;
constexpr int kFactoryOption = 3;
// What the damage tables were read with at each level before the AI had a level of its own.
constexpr int kColumns[2][8] = {{15, 15, 15, 15, 17, 21, 27, 31}, {7, 7, 7, 7, 9, 11, 13, 15}};

// What the asset loader copies once the files of a fight are read: variable, table and field.
struct AssetPointer {
  uint32_t variable, table, field;
};
constexpr AssetPointer kAssetPointers[] = {
    {0x83C19D04, 0x83A37144, 4},  {0x83C19CB4, 0x83A37148, 4},  {0x83C19CB0, 0x83A3714C, 4}, {0x83C19CAC, 0x83A3714C, 8},
    {0x83C19CA8, 0x83A3714C, 12}, {0x83C19CA4, 0x83A3714C, 16}, {0x83C19CB8, 0x83A37150, 4}, {0x83C19C44, 0x83A37158, 4},
    {0x83C19CC0, 0x83A37160, 4},  {0x83CA6C40, 0x83A3716C, 12}, {0x83C19C90, 0x83A37170, 4}, {0x83C19C8C, 0x83A37170, 8},
    {0x83C19C94, 0x83A37174, 4},  {0x83C19C9C, 0x83A37178, 4},  {0x83C19C98, 0x83A37178, 8},
};
constexpr uint32_t kActiveFighter = 0x83CD52D8, kTrainingMode = 0x83CD512C, kTrainingSide = 0x83CA294E;
constexpr uint32_t kDifficultyOption = 0x83CD5168;
constexpr uint32_t kActionTables = 0x83BEDDC0, kFirstArt = 0x83B3D744, kSecondArt = 0x83B3D740;

enum class Play { kNovice, kPassive, kAggressive, kJumper, kIdle, kApproach, kRetreat, kJump, kPoke, kGuard, kWhiff, kFireball,
                  kBasic, kAlternate, kBlocker, kWhiffer, kHopper, kSpecials };

constexpr uint16_t kRight = 1, kLeft = 2, kDown = 4, kUp = 8;
constexpr uint16_t kPunch = 0x20, kStrongPunch = 0x40, kKick = 0x200, kStrongKick = 0x400;

// A player who follows a script and never reads the CPU, so a level is the only thing that changes between two fights.
class ScriptedPlayer {
 public:
  ScriptedPlayer(Play play, uint32_t seed) : play_(play), random_(seed) {}

  uint16_t Next(int own, int other) {
    if (pads_.empty()) Plan(own < other ? kRight : kLeft, own < other ? kLeft : kRight, std::abs(own - other));
    const uint16_t pad = pads_.front();
    pads_.pop_front();
    return pad;
  }

 private:
  int Roll(int sides) {
    random_ = random_ * 1664525u + 1013904223u;
    return int((random_ >> 16) % uint32_t(sides));
  }
  void Hold(int pad, int frames) { pads_.insert(pads_.end(), size_t(frames), uint16_t(pad)); }

  void Plan(int to, int away, int distance) {
    switch (play_) {
      case Play::kIdle: return Hold(0, 1);
      case Play::kApproach: return Hold(to, 10);
      case Play::kRetreat: return Hold(away, 10);
      case Play::kGuard: return Hold(away | kDown, 10);
      case Play::kJump: Hold(distance > 60 ? kUp | to : kUp, 3); return Hold(0, 50);
      case Play::kWhiff: Hold(kStrongKick, 3); return Hold(0, 40);
      case Play::kPoke:
        if (distance > 70) Hold(to, 8);
        Hold(kDown | kKick, 3);
        return Hold(0, 22);
      case Play::kFireball:
        Hold(kDown, 3), Hold(kDown | to, 3), Hold(to, 2), Hold(to | kStrongPunch, 3);
        return Hold(0, 50);
      case Play::kPassive: return PlanPassive(away);
      case Play::kAggressive: return PlanAggressive(to, distance);
      case Play::kJumper: return PlanJumper(to, distance);
      case Play::kNovice: return PlanNovice(to, away, distance);
      case Play::kBasic: return PlanBasic(to, distance);
      case Play::kAlternate: return PlanAlternate(to, distance);
      case Play::kBlocker: return PlanBlocker(to, away, distance);
      case Play::kWhiffer: return PlanWhiffer(to, away);
      case Play::kHopper: return PlanHopper(to, distance);
      case Play::kSpecials: return PlanSpecials(to, distance);
    }
  }

  void Pause() { Hold(0, 10 + Roll(20)); }
  void Approach(int to) { Hold(to, 8 + Roll(16)); }
  void Attack(int shortest, int spread) {
    Hold(kAttacks[Roll(4)], 3);
    Hold(0, shortest + Roll(spread));
  }

  void PlanBasic(int to, int distance) {
    if (Roll(100) < 20) return Pause();
    if (distance > 80) return Approach(to);
    Attack(14, 20);
  }

  void PlanAlternate(int to, int distance) {
    if (Roll(100) < 15) return Pause();
    if (distance > 80) return Approach(to);
    const bool punch = turn_++ % 2 == 0;
    const int button = punch ? kAttacks[Roll(2)] : kAttacks[2 + Roll(2)];
    Hold(button | (Roll(100) < 30 ? kDown : 0), 3);
    Hold(0, 12 + Roll(16));
  }

  void PlanBlocker(int to, int away, int distance) {
    const int choice = Roll(100);
    if (choice < 30) return Hold(away | kDown, 20 + Roll(30));
    if (distance > 80) return Approach(to);
    if (choice < 85) return Attack(14, 20);
    Pause();
  }

  void PlanWhiffer(int to, int away) {
    const int choice = Roll(100);
    if (choice < 45) return Attack(10, 20);
    if (choice < 70) return Approach(to);
    if (choice < 80) return Hold(away, 8 + Roll(12));
    Pause();
  }

  void PlanHopper(int to, int distance) {
    const int choice = Roll(100);
    if (choice < 45 && distance < 200) {
      Hold(kUp | to, 3), Hold(to, 14 + Roll(8));
      Hold(kAttacks[1 + Roll(3)], 3);
      return Hold(0, 22);
    }
    if (distance > 80) return Approach(to);
    if (choice < 80) return Attack(18, 20);
    Pause();
  }

  void PlanSpecials(int to, int distance) {
    const int choice = Roll(100);
    if (choice < 10) {
      Hold(kDown, 3), Hold(kDown | to, 3), Hold(to, 2), Hold(to | kStrongPunch, 3);
      return Hold(0, 45);
    }
    if (choice < 16 && distance <= 90) {
      Hold(to, 3), Hold(kDown, 3), Hold(kDown | to, 2), Hold(kDown | to | kStrongPunch, 3);
      return Hold(0, 45);
    }
    if (choice < 30) return Pause();
    if (distance > 80) return Approach(to);
    Attack(14, 20);
  }

  void PlanPassive(int away) {
    const int choice = Roll(100);
    if (choice < 55) return Hold(away | kDown, 20 + Roll(40));
    if (choice < 75) return Hold(away, 10 + Roll(20));
    if (choice < 90) return Hold(0, 10 + Roll(20));
    Hold(kDown | kKick, 3), Hold(0, 20);
  }

  void PlanAggressive(int to, int distance) {
    const int choice = Roll(100);
    if (distance > 70) return Hold(to, 6 + Roll(10));
    if (choice < 70) {
      const int button = kAttacks[Roll(4)];
      Hold(button | (Roll(2) != 0 ? kDown : 0), 3);
      return Hold(0, 10 + Roll(8));
    }
    if (choice < 85) {
      Hold(to | kStrongPunch, 3);
      return Hold(0, 12);
    }
    Hold(kUp | to, 3), Hold(to, 20), Hold(kStrongKick, 3), Hold(0, 12);
  }

  void PlanJumper(int to, int distance) {
    const int choice = Roll(100);
    if (choice < 60) {
      Hold(distance > 60 ? kUp | to : kUp, 3), Hold(0, 20 + Roll(10)), Hold(kAttacks[Roll(4)], 3);
      return Hold(0, 20);
    }
    if (choice < 80) return Hold(to, 10 + Roll(20));
    Hold(0, 10 + Roll(20));
  }

  // Walks in, throws single attacks and jumps, seldom guards, and stops often.
  void PlanNovice(int to, int away, int distance) {
    const int choice = Roll(100);
    if (choice < 22) return Hold(0, 10 + Roll(26));
    if (choice < 50 && distance > 90) return Hold(to, 12 + Roll(29));
    if (choice < 72) {
      Hold(kAttacks[Roll(4)], 3);
      return Hold(0, 18 + Roll(23));
    }
    if (choice < 82) {
      Hold(kUp | to, 3), Hold(to, 20), Hold(kStrongKick, 3);
      return Hold(0, 25);
    }
    if (choice < 92) return Hold(away | kDown, 15 + Roll(31));
    Hold(away, 10 + Roll(16));
  }

  static constexpr uint16_t kAttacks[] = {kPunch, kStrongPunch, kKick, kStrongKick};

  Play play_;
  uint32_t random_;
  int turn_ = 0;
  std::deque<uint16_t> pads_;
};

struct Match {
  uint8_t fighter = 0;  // of the CPU; the player is Ryu
  uint8_t style = kRemix;
  uint8_t mode = kLocalMatch;
  int option = kFactoryOption;  // the Arcade difficulty in the game's options
  int cpu = 1;
  bool attract = false;  // the demonstration, where the AI plays both sides
};

int Percentile(std::vector<int> values, int percent) {
  if (values.empty()) return 0;
  std::ranges::sort(values);
  return values[std::min(values.size() - 1, values.size() * size_t(percent) / 100)];
}

struct Fight {
  int frames = 0, attacks = 0, guards = 0, jumps = 0, anti_airs = 0, counters = 0;
  int dealt = 0, taken = 0, standing = 0, walking = 0, first_move = 0, longest_pause = 0;
  int cpu_wins = 0, player_wins = 0, rounds = 0, own_frames = 0;
  int cpu_ahead = 0, player_ahead = 0;  // by a knockout or, when the frames ran out, by health
  uint32_t trace = 2166136261u;
  std::set<int> levels, human_levels;
  std::vector<int> first_attacks, stands, waits;  // the longest stand of each round, and every wait of the AI

  void Add(const Fight& other) {
    frames += other.frames, attacks += other.attacks, guards += other.guards, jumps += other.jumps;
    anti_airs += other.anti_airs, counters += other.counters, dealt += other.dealt, taken += other.taken;
    standing += other.standing, walking += other.walking, longest_pause += other.longest_pause;
    first_move = std::max(first_move, other.first_move);
    cpu_ahead += other.cpu_ahead, player_ahead += other.player_ahead;
    cpu_wins += other.cpu_wins, player_wins += other.player_wins, rounds += other.rounds, own_frames += other.own_frames;
    levels.insert(other.levels.begin(), other.levels.end());
    for (const auto list : {&Fight::first_attacks, &Fight::stands, &Fight::waits}) {
      (this->*list).insert((this->*list).end(), (other.*list).begin(), (other.*list).end());
    }
  }
  double Per10s(int count) const { return frames == 0 ? 0 : count * 600.0 / frames; }
  double PerRound(int count) const { return rounds == 0 ? 0 : double(count) / rounds; }
  double Share(int count) const { return frames == 0 ? 0 : 100.0 * count / frames; }
  void Print(const std::string& label) const {
    std::printf("  %-26s rounds %3d, CPU won %3d, player won %3d | per 10 s: attacks %5.2f guards %4.2f jumps %4.2f "
                "anti-airs %4.2f counters %4.2f damage dealt %5.1f taken %5.1f | frames: first move %3d, first attack p50 %4d "
                "p90 %4d, longest stand p50 %3d p90 %3d max %3d, wait p50 %3d p90 %3d, between decisions %4.0f | "
                "standing %2.0f%% walking %2.0f%%\n",
                label.c_str(), rounds, cpu_wins, player_wins, Per10s(attacks), Per10s(guards), Per10s(jumps), Per10s(anti_airs),
                Per10s(counters), Per10s(dealt), Per10s(taken), first_move, Percentile(first_attacks, 50),
                Percentile(first_attacks, 90), Percentile(stands, 50), Percentile(stands, 90), Percentile(stands, 100),
                Percentile(waits, 50), Percentile(waits, 90), waits.empty() ? 0 : double(frames) / double(waits.size()),
                Share(standing), Share(walking));
  }
};

struct Input {
  uint16_t pad;
  int frames;
};

struct Blow {
  const char* name;
  int distance;
  bool super;
  std::vector<Input> inputs;
};

struct Arena {
  const Build& build;
  PPCContext& ctx;
  uint8_t* base;
  uint32_t heap = 0;
  uint32_t scratch = 0;
  uint32_t block = 0;
  uint32_t booted_end = 0;
  uint32_t dirty_end = 0;
  Match match{};
  uint32_t carrier_boxes = 0;
  std::vector<uint8_t> booted_data{}, booted_heap{};

  uint8_t* At(uint32_t address) const { return ssf2t::GuestHost(base, address); }
  uint8_t Byte(uint32_t address) const { return *At(address); }
  uint16_t Half(uint32_t address) const { return ssf2t::LoadBE16(At(address), 0); }
  uint32_t Word(uint32_t address) const { return ssf2t::LoadBE32(At(address), 0); }
  void Byte(uint32_t address, uint8_t value) const { *At(address) = value; }
  void Half(uint32_t address, uint16_t value) const { ssf2t::StoreBE16(At(address), 0, value); }
  void Word(uint32_t address, uint32_t value) const { ssf2t::StoreBE32(At(address), 0, value); }
  uint32_t Variable(uint32_t address) const { return address + (address < kLateData ? build.shift : build.late_shift); }

  uint32_t Fighter(int side) const { return block + kFighterBlock[side]; }
  uint32_t Cpu() const { return Fighter(match.cpu); }
  uint32_t Player() const { return Fighter(1 - match.cpu); }

  uint32_t Call(PPCFunc* function, std::initializer_list<uint32_t> args = {}) const {
    const PPCContext saved = ctx;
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

  bool Boot() {
    heap = Call(__imp__MmAllocatePhysicalMemoryEx, {0, kHeapBytes, 4, 0, 0xFFFFFFFF, 0});
    if (heap == 0) return false;
    std::memset(At(heap), 0, kHeapBytes);
    g_heap = {heap, heap + kHeapBytes};
    scratch = g_heap.next;
    g_heap.next += 0x100;
    Word(build.boot_buffer, 1);  // already allocated
    Call(build.boot);
    block = Word(build.block);
    if (block == 0 || Word(Variable(kFirstArt)) == 0) return false;
    // What the game's graphics start leaves in its effect managers; the library is empty until its files are read.
    for (const uint32_t manager : build.effect_managers) Word(manager + kEffectLibraryOffset, build.effect_library);
    booted_end = dirty_end = g_heap.next;
    booted_data.assign(base + kDataStart, base + build.data_end);
    booted_heap.assign(At(heap), At(heap) + (booted_end - heap));
    g_fight = true;
    return true;
  }

  // The tables of all the fighters, which the game installs from the files of a fight.
  void LoadFighters(uint8_t style) const {
    for (uint16_t id = 0; id <= kAkuma; ++id) {
      const uint16_t request[] = {0, id, id, id};
      for (uint32_t i = 0; i < std::size(request); ++i) Half(scratch + i * 2, request[i]);
      Call(build.load_fighter, {scratch});
    }
    for (const AssetPointer& pointer : kAssetPointers) {
      Word(Variable(pointer.variable), Word(Word(pointer.table) + pointer.field));
    }
    const uint32_t first = Word(Variable(kFirstArt)), second = Word(Variable(kSecondArt));
    const uint32_t shared = Word(Word(0x83A371F4) + 8);
    Word(first + 0x84, shared), Word(first + 0x88, shared);
    const uint32_t akuma = Word(style == kRemix ? 0x83A37290 : 0x83A37180);
    Word(Variable(0x83C19D18), Word(akuma + 4)), Word(Variable(0x83C19DFC), Word(akuma + 8));
    const uint32_t art = Word(style == kRemix ? 0x83A372D8 : 0x83A37208);
    Word(first + 0x40, Word(art)), Word(second + 0x40, Word(art + 4)), Word(first + 0x8C, Word(art + 8));
    const uint32_t actions = Variable(kActionTables);
    Word(actions + 0x84, Word(actions + 0x40));
  }

  // The fighter of the game's roster that carries it.
  static uint8_t Seat(uint8_t fighter) {
    return fighter == kViolentKen ? kKen : fighter == kAkuma || fighter == kEvilRyu ? kRyu : fighter;
  }

  void Restart() {
    std::memcpy(base + kDataStart, booted_data.data(), booted_data.size());
    std::memcpy(At(heap), booted_heap.data(), booted_heap.size());
    dirty_end = std::max(dirty_end, g_heap.next);
    std::memset(At(booted_end), 0, dirty_end - booted_end);
    g_heap.next = booted_end;
    g_first_level = 0;
    character::GlobalVersusCpu().Reset();
    if (g_defect == Defect::kNoEffectLibrary) {
      for (const uint32_t manager : build.effect_managers) Word(manager + kEffectLibraryOffset, 0);
    }
  }

  // A match up to the point where the game loads it: both sides chose, and nothing is left of an earlier one.
  void Select(const Match& chosen, bool keep_identities = false) {
    Restart();
    Enter(chosen, keep_identities);
  }

  void Enter(const Match& chosen, bool keep_identities = false) {
    match = chosen;
    g_rounds = 0;
    g_cpu_fighter = match.fighter;
    if (!keep_identities) character::ResetIdentities();
    character::GlobalHostMoves().Reset();
    if (match.fighter == kEvilRyu) character::SetRequestedIdentity(match.cpu, character::FighterIdentity::kEvilRyu);
    if (match.fighter == kViolentKen) character::SetRequestedIdentity(match.cpu, character::FighterIdentity::kViolentKen);
    Word(build.game_state, block);
    Call(build.seed, {1, 0, 0});
    Byte(build.style, match.style);
    Byte(build.mode, match.mode);
    Byte(block + kSidesInPlay, match.mode == kArcade ? uint8_t(1 << (1 - match.cpu)) : 3);
    Byte(block + kDifficulty, uint8_t(match.option));
    Byte(block + character::kGameAttractOffset, match.attract);
    for (int side = 0; side < 2; ++side) {
      const bool owned = !match.attract && (match.mode != kArcade || side != match.cpu);
      const bool akuma = side == match.cpu && match.fighter == kAkuma;
      Byte(Fighter(side) + kSide, uint8_t(side));
      Byte(Fighter(side) + kCharacter, side == match.cpu ? Seat(match.fighter) : kRyu);
      Byte(Fighter(side) + kHumanFlag, owned);
      Byte(Fighter(side) + kJoined, owned);
      Half(Fighter(side) + kOpponent, uint16_t(kFighterBlock[1 - side]));
      Byte(Fighter(side) + kHidden, akuma);
    }
    LoadFighters(match.style);
    Call(build.enter_fight);
    if (match.fighter == kAkuma) Byte(Cpu() + kHidden, 1);
    Half(block + kSubPhase, 4);
    Call(build.step);
  }

  // The next match of the same session: only what the game itself clears on its way to the select is cleared.
  void Continue(const Match& chosen) {
    Byte(build.mode, chosen.mode);
    Byte(Variable(kDifficultyOption), uint8_t(chosen.option));
    Word(build.game_state, block);
    Call(build.read_options);
    const uint8_t option = Byte(block + kDifficulty);
    for (uint32_t word = 0; word < 12; ++word) Half(block + word * 2, 0);
    // The menus see the pads released, and the demonstration never reads them again.
    for (int side = 0; side < 2; ++side) Word(Fighter(side) + character::kFighterPadOffset, 0);
    Call(build.leave_lobby);
    Enter(chosen);
    Expect(option == chosen.option && Half(block + character::kGameLadderOffset) == 0, kTransitions,
           Where("the game's own difficulty when it enters the select"));
    if (g_defect == Defect::kLeftDifficulty && g_first_level != 0) {
      Byte(block + kDifficulty, character::CpuGuestDifficulty(g_first_level));
      Half(block + character::kGameLadderOffset, character::CpuLadderStep(g_first_level));
    }
  }

  void Seats(int32_t first, int32_t second) const {
    Word(build.lobby_slots, uint32_t(first));
    Word(build.lobby_slots + 4, uint32_t(second));
    Call(build.update_lobby);
  }

  // One player on the side the CPU leaves free, and the lobby's own button once per level.
  void OpenLobby(int cpu, int level) const {
    Byte(build.mode, kLocalMatch);
    Call(build.init_lobby);
    Seats(cpu == 1 ? 0 : character::kEmptyLobbySlot, cpu == 1 ? character::kEmptyLobbySlot : 0);
    for (int i = 0; i < level; ++i) Call(build.lobby_command, {character::kCycleCpuOpponentArgument});
  }

  void LoadMatch(int level) const {
    character::VersusCpuOpponent& opponent = character::GlobalVersusCpu();
    opponent.Reset();
    for (int i = 0; i < level; ++i) opponent.Cycle(match.cpu);
    opponent.LeaveLobby();
    if (g_first_level == 0) g_first_level = level;
    g_rounds = 0;
    const bool stays_human = g_defect == Defect::kInactive || g_defect == Defect::kNonstop;
    if (match.mode == kLocalMatch && !stays_human) Call(build.load_match);
  }

  // The match the lobby set up, and in the other modes whatever the port still holds from it.
  void LoadFromLobby() const {
    if (g_first_level == 0) g_first_level = character::GlobalVersusCpu().level();
    g_rounds = 0;
    Call(build.load_match);
  }

  // The game's own Training hands the side nobody joined to the CPU.
  void HandDummyToTheCpu() const {
    Byte(Variable(kTrainingMode), 4);
    Byte(Variable(kTrainingSide), uint8_t(1 - match.cpu));
    Byte(Cpu() + kJoined, 0);
    Call(build.hand_over);
  }

  // Hands a side to the game's AI without the port.
  void GiveToTheGame() const {
    character::GlobalVersusCpu().Reset();
    Byte(Cpu() + kHumanFlag, 0);
  }

  void Pads(uint16_t player, uint16_t cpu) const {
    Half(block + kPadWord[1 - match.cpu], player);
    Half(block + kPadWord[match.cpu], cpu);
  }

  // The game's own start of a round, up to the first frame that takes the pads.
  bool StartRound(uint32_t seed) const {
    ++g_rounds;
    Call(build.seed, {seed, 0, 0});
    Half(block + kFightPhase, 6);
    Half(block + kFightStep, 0);
    Pads(0, 0);
    for (int i = 0; i < 400 && Half(block + kFightPhase) < kFighting; ++i) Call(build.step);
    return Half(block + kFightPhase) == kFighting;
  }

  void Step(int player_health, int cpu_health) const {
    Call(build.step);
    if (g_without_port) return;
    if (g_defect == Defect::kCarrierBoxes && match.fighter > kAkuma) Word(Cpu() + kBoxes, carrier_boxes);
    const int player_left = int16_t(Half(Player() + kHealth)), cpu_left = int16_t(Half(Cpu() + kHealth));
    if (g_defect == Defect::kBlowDamage && player_left > 1 && player_left < player_health) {
      Half(Player() + kHealth, uint16_t(player_left - 1));
    }
    if (g_defect == Defect::kBlowDefence && cpu_left >= 0 && cpu_left < cpu_health) Half(Cpu() + kHealth, uint16_t(cpu_left + 1));
  }

  // Whether the CPU shows a frame only the port's own fighters have.
  bool IsOwnFrame() const {
    const uint32_t record = Word(Cpu() + kAnimation);
    if (match.fighter == kEvilRyu) return character::EvilSourceFrame(record) != 0;
    return match.fighter == kViolentKen && character::ViolentSourceFrame(record) != 0;
  }

  // What each hit of one move takes, with both sides on the pads. `column` is the game's own level without the port.
  std::vector<int> Hits(const Blow& blow, bool cpu_attacks, int column, int16_t victim_health = kFullHealth) const {
    Byte(Cpu() + kHumanFlag, 1);
    g_without_port = column >= 0;
    const bool ready = StartRound(1);
    Expect(ready, kSetup, Where("a round that starts"));
    const int ai_level = column >= 0 ? column : Half(block + character::kGameAiLevelOffset);
    const uint32_t attacker = cpu_attacks ? Cpu() : Player();
    Half((cpu_attacks ? Player() : Cpu()) + kHealth, uint16_t(victim_health));
    Half(Player() + kX, 630);
    Half(Cpu() + kX, uint16_t(630 + blow.distance));
    if (blow.super) Byte(attacker + kMeter, 0x30);
    std::vector<int> hits;
    int player_health = int16_t(Half(Player() + kHealth)), cpu_health = int16_t(Half(Cpu() + kHealth));
    for (const Input& input : blow.inputs) {
      for (int i = 0; ready && i < input.frames; ++i) {
        const uint16_t mirrored = uint16_t((input.pad & ~3) | (input.pad & 1) << 1 | (input.pad & 2) >> 1);
        Pads(cpu_attacks ? 0 : input.pad, cpu_attacks ? mirrored : 0);
        Half(Cpu() + kAiLevel, uint16_t(ai_level));
        Step(player_health, cpu_health);
        const int player_left = int16_t(Half(Player() + kHealth)), cpu_left = int16_t(Half(Cpu() + kHealth));
        const int lost = cpu_attacks ? player_health - player_left : cpu_health - cpu_left;
        if (lost > 0) hits.push_back(lost);
        player_health = player_left, cpu_health = cpu_left;
      }
    }
    g_without_port = false;
    return hits;
  }

  Fight Round(Play play, uint32_t seed, int limit = 3600, int distance = 0) const {
    Fight fight;
    fight.rounds = 1;
    const bool ready = StartRound(seed);
    Expect(ready, kSetup, Where("a round that starts"));
    if (!ready) return fight;
    if (distance != 0) {
      const int player = match.cpu == 1 ? -1 : 1;
      Half(Player() + kX, uint16_t(650 + player * (distance / 2)));
      Half(Cpu() + kX, uint16_t(650 - player * (distance / 2)));
    }
    ScriptedPlayer script(play, seed);
    int player_health = kFullHealth, cpu_health = kFullHealth, pause = 0, state = -1;
    int stand = 0, longest_stand = 0, first_move = -1, first_attack = -1, wait = 0, place = Half(Cpu() + kX);
    for (int frame = 0; frame < limit && Half(block + kFightPhase) == kFighting; ++frame) {
      const uint16_t mash = g_defect == Defect::kNonstop && match.mode == kLocalMatch && frame % 6 < 3 ? kKick : 0;
      Pads(script.Next(Half(Player() + kX), Half(Cpu() + kX)), mash);
      Step(player_health, cpu_health);
      if (g_defect == Defect::kHumanGetsLevel) Half(Player() + kAiLevel, Half(Cpu() + kAiLevel));
      ++fight.frames;
      const int now = Byte(Cpu() + kState), player_state = Byte(Player() + kState);
      const int player_left = int16_t(Half(Player() + kHealth)), cpu_left = int16_t(Half(Cpu() + kHealth));
      const bool attacks = now == kAttacking || now == kSpecial;
      if (now != state) {
        if (attacks) {
          ++fight.attacks;
          fight.anti_airs += player_state == kJumping;
          fight.counters += player_state == kAttacking || player_state == kSpecial;
          if (first_attack < 0) first_attack = frame;
        }
        fight.guards += now == kGuarding;
        fight.jumps += now == kJumping;
      }
      pause = attacks || now == kGuarding || now == kJumping ? 0 : pause + 1;
      fight.longest_pause = std::max(fight.longest_pause, pause);
      const int x = Half(Cpu() + kX);
      const bool walks = now <= 2 && x != place, stands = now <= 2 && x == place;
      fight.walking += walks, fight.standing += stands;
      stand = stands ? stand + 1 : 0;
      longest_stand = std::max(longest_stand, stand);
      if (first_move < 0 && !stands) first_move = frame;
      const int left = Byte(Cpu() + kWait);
      if (left > wait) fight.waits.push_back(left);
      fight.own_frames += IsOwnFrame();
      if (player_left < player_health) fight.dealt += player_health - std::max(player_left, 0);
      if (cpu_left < cpu_health) fight.taken += cpu_health - std::max(cpu_left, 0);
      player_health = player_left, cpu_health = cpu_left, state = now, place = x, wait = left;
      fight.levels.insert(Half(Cpu() + kAiLevel));
      fight.human_levels.insert(Half(Player() + kAiLevel));
      for (const uint32_t value : {uint32_t(Half(Player() + kX)), uint32_t(Half(Cpu() + kX)), uint32_t(player_left),
                                   uint32_t(cpu_left), uint32_t(now)}) {
        fight.trace = (fight.trace ^ (value & 0xFFFF)) * 16777619u;
      }
    }
    fight.first_move = first_move < 0 ? fight.frames : first_move;
    fight.first_attacks = {first_attack < 0 ? fight.frames : first_attack};
    fight.stands = {longest_stand};
    fight.cpu_wins = player_health < 0;
    fight.player_wins = cpu_health < 0;
    fight.cpu_ahead = fight.cpu_wins || (cpu_health >= 0 && cpu_health > player_health);
    fight.player_ahead = fight.player_wins || (player_health >= 0 && player_health > cpu_health);
    return fight;
  }

  Fight PlayMatch(const Match& chosen, int level, Play play, uint32_t seed, int limit = 3600, int distance = 0) {
    Select(chosen);
    LoadMatch(level);
    return Round(play, seed, limit, distance);
  }

  std::string Where(const std::string& what) const {
    return std::string(build.name) + (match.style == kRemix ? " Remix, " : " Classic, ") + "fighter " +
           std::to_string(match.fighter) + ", mode " + std::to_string(match.mode) + ", Arcade option " +
           std::to_string(match.option) + (match.attract ? ", demonstration" : "") + ", level " + std::to_string(character::GlobalVersusCpu().level()) + ": " + what;
  }
};

std::vector<uint8_t> Sample() {
  if (g_case) return {kGuile, kKen, kZangief, kDhalsim};
  return {kRyu, kGuile, kKen, kChunLi, kZangief, kDhalsim, kAkuma};
}

int AiLevel(const Match& match, int level) { return character::CpuAiLevel(match.style == kClassic, level); }

// From level 5 the game may raise its own result by a step in the middle of a fight.
bool Is(const Arena& arena, const Fight& fight, int level) {
  const int value = AiLevel(arena.match, level);
  if (fight.levels.empty() || *fight.levels.begin() != value) return false;
  const bool games_own = level > character::kFlattenedCpuLevels && arena.match.fighter != kAkuma;
  return *fight.levels.rbegin() <= value + (games_own ? 1 : 0);
}

const char* StyleName(uint8_t style) { return style == kRemix ? "Remix" : "Classic"; }

std::string Label(uint8_t style, int level) {
  return std::string(StyleName(style)) + " level " + std::to_string(level) + " (AI " +
         std::to_string(character::CpuAiLevel(style == kClassic, level)) + ")";
}

void TestLevelsReachTheAi(Arena& arena) {
  std::printf("the value the AI fights with\n");
  std::vector<uint8_t> fighters = Sample();
  if (!g_case) {
    fighters.clear();
    for (uint8_t id = 0; id <= kViolentKen; ++id) fighters.push_back(id);
  }
  for (const uint8_t style : {kRemix, kClassic}) {
    for (const int option : {0, kFactoryOption}) {
      for (const uint8_t fighter : fighters) {
        for (int level = 1; level <= kLast; ++level) {
          const Fight fight = arena.PlayMatch({fighter, style, kLocalMatch, option}, level, Play::kIdle, 1, 2);
          Expect(fight.frames == 2 && fight.levels == std::set<int>{AiLevel(arena.match, level)}, kLevels,
                 arena.Where("the first frames"));
        }
      }
    }
  }
}

// The same fighters, player and seeds at every level.
void TestLevelsRise(Arena& arena) {
  std::printf("a beginner against each level, as counted in the fights\n");
  std::vector<int> levels = {1, 4, kLast};
  if (!g_case) levels = {1, 2, 3, 4, 5, 6, 7, 8};
  for (const uint8_t style : {kRemix, kClassic}) {
    std::map<int, Fight> totals;
    for (const uint8_t fighter : Sample()) {
      for (const uint32_t seed : {1u, 2u}) {
        std::set<uint32_t> traces;
        for (const int level : levels) {
          if (seed == 2 && level != 1 && level != 4 && level != kLast) continue;
          const Fight fight = arena.PlayMatch({fighter, style}, level, Play::kNovice, seed);
          Expect(Is(arena, fight, level), kLevels, arena.Where("a whole round"));
          Expect(fight.attacks > 0, kFights, arena.Where("seed " + std::to_string(seed)));
          Expect(traces.insert(fight.trace).second, kDistinct, arena.Where("seed " + std::to_string(seed)));
          totals[level].Add(fight);
        }
      }
    }
    for (const auto& [level, fight] : totals) fight.Print(Label(style, level));
    const Fight &first = totals[1], &middle = totals[4], &last = totals[kLast];
    const auto rises = [&](double lower, double upper, double share, const char* what) {
      Expect(lower < upper * share, kRising, std::string(StyleName(style)) + ": " + what);
    };
    rises(first.Per10s(first.dealt), middle.Per10s(middle.dealt), 0.75, "damage dealt, 1 and 4");
    rises(middle.Per10s(middle.dealt), last.Per10s(last.dealt), 1, "damage dealt, 4 and 8");
    rises(middle.Per10s(middle.taken), first.Per10s(first.taken), 0.7, "damage taken, 4 and 1");
    rises(first.Per10s(first.attacks), middle.Per10s(middle.attacks), 0.8, "attacks, 1 and 4");
    Expect(first.cpu_wins <= last.cpu_wins, kRising, "rounds won, 1 and 8");
    Expect(first.guards > 0 && first.jumps > 0 && first.dealt > 0, kFights, "level 1 attacks, guards and jumps");
    Expect(first.Per10s(first.attacks) < 4 && first.PerRound(first.longest_pause) > 200, kOpenings, StyleName(style));
  }
}

struct Profile {
  const char* name;
  Play play;
};
constexpr Profile kProfiles[] = {{"beginner", Play::kNovice},     {"passive", Play::kPassive}, {"aggressive", Play::kAggressive},
                                 {"low kicks", Play::kPoke},      {"projectiles", Play::kFireball}, {"jumps", Play::kJumper}};

// The game's lowest AI level, over the very same fights, is what "too passive" is measured against.
void TestLevelOneStaysActive(Arena& arena) {
  std::printf("level 1 against six kinds of player\n");
  const auto play = [&](uint8_t style, bool easiest) {
    Fight total;
    for (const Profile& profile : kProfiles) {
      Fight kind;
      for (const uint8_t fighter : Sample()) {
        arena.Select({fighter, style});
        arena.LoadMatch(1);
        g_easiest = easiest;
        kind.Add(arena.Round(profile.play, 1));
        g_easiest = false;
      }
      Expect(kind.attacks > 0 && kind.walking > 0, kActive, std::string(StyleName(style)) + ", " + profile.name);
      kind.Print(std::string(StyleName(style)) + (easiest ? " lowest, " : " level 1, ") + profile.name);
      total.Add(kind);
    }
    total.Print(std::string(StyleName(style)) + (easiest ? " lowest, all" : " level 1, all"));
    return total;
  };
  const Defect defect = std::exchange(g_defect, Defect::kNone);
  const Fight lowest = play(kRemix, true);
  g_defect = defect;
  for (const uint8_t style : {kRemix, kClassic}) {
    const Fight first = play(style, false);
    const auto no_more = [&](double value, double reference, double share, const char* what) {
      Expect(value <= reference * share, kActive, std::string(StyleName(style)) + ": " + what);
    };
    no_more(Percentile(first.waits, 50), Percentile(lowest.waits, 50), 1.5, "the median wait");
    no_more(Percentile(first.stands, 90), Percentile(lowest.stands, 90), 1.5, "the longest stands");
    no_more(first.Share(first.standing), lowest.Share(lowest.standing), 1.2, "the time spent standing");
    no_more(lowest.Per10s(lowest.attacks) * 0.65, first.Per10s(first.attacks), 1, "attacks");
    no_more(first.first_move, 150, 1, "the first movement");
  }
}

constexpr Profile kNewcomers[] = {{"basic attacks", Play::kBasic},   {"punches and kicks", Play::kAlternate},
                                  {"some guarding", Play::kBlocker}, {"missed attacks", Play::kWhiffer},
                                  {"jump attacks", Play::kHopper},   {"a few specials", Play::kSpecials}};

void TestBeginners(Arena& arena) {
  std::printf("level 1 against six kinds of beginner\n");
  for (const uint8_t style : {kRemix, kClassic}) {
    Fight total;
    for (const Profile& profile : kNewcomers) {
      Fight kind;
      for (const uint8_t fighter : Sample()) kind.Add(arena.PlayMatch({fighter, style}, 1, profile.play, 1, 5400));
      std::printf("  %s: player ahead in %d of %d, CPU in %d\n", profile.name, kind.player_ahead, kind.rounds, kind.cpu_ahead);
      total.Add(kind);
    }
    total.Print(std::string(StyleName(style)) + " level 1, beginners");
    std::printf("  player ahead in %d of %d, CPU in %d\n", total.player_ahead, total.rounds, total.cpu_ahead);
    Expect(total.player_ahead * 4 >= total.rounds, kBeginners, std::string(StyleName(style)) + ": the beginners' rounds");
    Expect(total.cpu_ahead * 4 >= total.rounds, kBeginners, std::string(StyleName(style)) + ": the CPU's rounds");
  }
}

void TestTheWaits(Arena& arena) {
  std::printf("the waits of the AI before it acts\n");
  for (const uint8_t style : {kRemix, kClassic}) {
    for (const uint8_t fighter : {kKen, kZangief, kAkuma, kEvilRyu, kViolentKen}) {
      for (int level = 1; level <= kLast; ++level) {
        arena.Select({fighter, style});
        arena.LoadMatch(level);
        g_own_waits.fill(0);
        Expect(arena.StartRound(1), kSetup, arena.Where("a round that starts"));
        for (uint32_t i = 0; i < kReactionTimeCount; ++i) {
          const int wait = arena.Byte(arena.Cpu() + kReactionTimes + i);
          const int later = level == 1 && i == kThreatReaction ? kBeginnerDelay[style] : 0;
          Expect(wait > 0 && wait == std::min(g_own_waits[i] + later, 127), kWaits,
                 arena.Where("wait " + std::to_string(i + 1)));
        }
      }
    }
  }
}

// Both fights load the same row; only one of them has the port in the AI's level and in the damage.
void TestUpperLevels(Arena& arena) {
  std::printf("levels 5 to 8 with and without the port\n");
  for (const uint8_t style : {kRemix, kClassic}) {
    for (const uint8_t fighter : {kRyu, kKen, kZangief, kEvilRyu, kViolentKen}) {
      for (int level = character::kFlattenedCpuLevels + 1; level <= kLast; ++level) {
        const Fight port = arena.PlayMatch({fighter, style}, level, Play::kAggressive, 1, 1800);
        arena.Select({fighter, style});
        arena.LoadMatch(level);
        g_without_port = true;
        const Fight game = arena.Round(Play::kAggressive, 1, 1800);
        g_without_port = false;
        Expect(game.attacks > 0 && Is(arena, game, level) && port.trace == game.trace && port.levels == game.levels,
               style == kRemix ? kOwnRemix : kOwnClassic, arena.Where("the same fight"));
      }
    }
  }
}

// The Arcade rows reach this one alone, without anything the port loads.
void TestTheMaximum(Arena& arena) {
  std::printf("level 8 of Classic against the game's own maximum\n");
  for (const uint8_t fighter : {kKen, kZangief, kAkuma}) {
    const Match match{fighter, kClassic, kLocalMatch, 7};
    const Fight port = arena.PlayMatch(match, kLast, Play::kNovice, 1);
    arena.Select(match);
    arena.GiveToTheGame();
    const Fight game = arena.Round(Play::kNovice, 1);
    Expect(game.attacks > 0 && port.trace == game.trace && port.frames == game.frames, kMaximum, arena.Where("the same fight"));
  }
}

void TestAkuma(Arena& arena) {
  std::printf("CPU Akuma\n");
  for (const uint8_t style : {kRemix, kClassic}) {
    std::set<uint32_t> traces;
    for (const int level : {1, 4, 5, kLast}) {
      const Fight fight = arena.PlayMatch({kAkuma, style}, level, Play::kAggressive, 1);
      Expect(fight.attacks > 0 && Is(arena, fight, level), kAkumaFollows, arena.Where("a whole round"));
      Expect(traces.insert(fight.trace).second, kAkumaFollows, arena.Where("a fight of its own"));
    }
  }
}

void TestTheExtras(Arena& arena) {
  std::printf("Evil Ryu and Violent Ken, with their own hooks\n");
  struct Extra {
    uint8_t fighter;
    const char* name;
    int forward, back;
  };
  constexpr Extra kList[] = {{kEvilRyu, "Evil Ryu", character::kEvilWalkForward, character::kEvilWalkBack},
                             {kViolentKen, "Violent Ken", character::kViolentWalkForward, character::kViolentWalkBack}};
  for (const Extra& extra : kList) {
    std::map<int, Fight> totals;
    for (const uint8_t style : {kRemix, kClassic}) {
      // The carrier's boxes, and then the ones the same fighter has in a human's hands.
      const Match carrier{Arena::Seat(extra.fighter), style};
      std::map<Play, uint32_t> carrier_traces;
      for (const Play play : {Play::kNovice, Play::kAggressive}) {
        carrier_traces[play] = arena.PlayMatch(carrier, 1, play, 1).trace;
      }
      arena.carrier_boxes = arena.Word(arena.Cpu() + kBoxes);
      const Defect defect = std::exchange(g_defect, g_defect == Defect::kCarrierBoxes ? Defect::kNone : g_defect);
      arena.Select({extra.fighter, style});
      arena.LoadMatch(0);
      arena.Byte(arena.Cpu() + kHumanFlag, 1);
      arena.Round(Play::kNovice, 1, 60);
      const uint32_t boxes = arena.Word(arena.Cpu() + kBoxes), walk = arena.Word(arena.Cpu() + kWalkRow);
      g_defect = defect;
      Expect(boxes != arena.carrier_boxes, kIdentity, arena.Where("boxes in a human's hands"));
      for (const int level : {1, 4, kLast}) {
        for (const Play play : {Play::kNovice, Play::kAggressive}) {
          const Fight fight = arena.PlayMatch({extra.fighter, style}, level, play, 1);
          Expect(Is(arena, fight, level), kLevels, arena.Where(extra.name));
          Expect(fight.own_frames > 0, kIdentity, arena.Where("frames of his own"));
          if (level == 1) Expect(fight.trace != carrier_traces[play], kIdentity, arena.Where("a fight of his own"));
          const uint32_t row = arena.Word(arena.Cpu() + kWalkRow);
          const std::set<int> speeds = {std::abs(int16_t(arena.Half(row))), std::abs(int16_t(arena.Half(row + 4)))};
          Expect(arena.Word(arena.Cpu() + kBoxes) == boxes && row == walk &&
                     speeds == std::set<int>{extra.forward, extra.back},
                 kOwnBoxes, arena.Where(extra.name));
          totals[level].Add(fight);
        }
      }
      const auto own_body = [&] {
        const uint32_t row = arena.Word(arena.Cpu() + kWalkRow);
        const std::set<int> speeds = {std::abs(int16_t(arena.Half(row))), std::abs(int16_t(arena.Half(row + 4)))};
        return arena.Word(arena.Cpu() + kBoxes) == boxes && row == walk && speeds == std::set<int>{extra.forward, extra.back};
      };
      arena.PlayMatch({extra.fighter, style}, 1, Play::kNovice, 1, 600);
      arena.LoadMatch(1);
      const Fight rematch = arena.Round(Play::kNovice, 2, 1800);
      Expect(rematch.own_frames > 0 && own_body(), kRematch, arena.Where("the rematch"));
      arena.Select(carrier, true);
      // What the select tells the port when the cursor leaves the fighter's cell.
      character::SetRequestedIdentity(carrier.cpu, character::FighterIdentity::kGuest);
      arena.LoadMatch(1);
      arena.match.fighter = extra.fighter;
      const Fight next = arena.Round(Play::kNovice, 1, 600);
      Expect(next.own_frames == 0 && arena.Word(arena.Cpu() + kBoxes) != boxes, kRematch, arena.Where("the next pick"));
      arena.Select({extra.fighter, style, kTraining});
      arena.LoadMatch(0);
      arena.HandDummyToTheCpu();
      Expect(arena.Byte(arena.Cpu() + kHumanFlag) == 0, kSetup, arena.Where("a dummy of the CPU"));
      arena.Round(Play::kNovice, 1, 600);
      Expect(own_body(), kDummy, arena.Where(extra.name));
    }
    for (const auto& [level, fight] : totals) fight.Print(std::string(extra.name) + ", level " + std::to_string(level));
    const Fight &first = totals[1], &last = totals[kLast];
    Expect(first.attacks > 0 && first.guards + first.jumps > 0 && first.dealt > 0, kExtras, extra.name);
    Expect(first.Per10s(first.dealt) < last.Per10s(last.dealt) && first.Per10s(first.attacks) < last.Per10s(last.attacks) &&
               first.Per10s(first.taken) > last.Per10s(last.taken),
           kExtras, extra.name);
  }
}

void TestSituations(Arena& arena) {
  std::printf("controlled situations of 15 s\n");
  struct Situation {
    const char* name;
    Play play;
    int distance;
  };
  // Walking forward ends with the CPU in the corner, walking back with the player in it.
  constexpr Situation kList[] = {
      {"idle player", Play::kIdle, 0},          {"idle, close", Play::kIdle, 60},
      {"idle, middle range", Play::kIdle, 140}, {"idle, far", Play::kIdle, 260},
      {"approach, corners CPU", Play::kApproach, 0}, {"retreat into corner", Play::kRetreat, 0},
      {"jumps", Play::kJump, 0},                {"low kicks", Play::kPoke, 0},
      {"guard", Play::kGuard, 0},               {"recovery of a kick", Play::kWhiff, 0},
      {"projectiles", Play::kFireball, 0},
  };
  for (const Situation& situation : kList) {
    std::map<int, Fight> totals;
    for (const int level : {1, 4, kLast}) {
      for (const uint8_t fighter : {kGuile, kKen, kZangief, kDhalsim}) {
        totals[level].Add(arena.PlayMatch({fighter}, level, situation.play, 1, 900, situation.distance));
      }
      totals[level].Print(std::string(situation.name) + ", " + std::to_string(level));
    }
    const Fight &first = totals[1], &last = totals[kLast];
    Expect(first.attacks > 0 && first.Per10s(first.attacks) < last.Per10s(last.attacks), kSituations, situation.name);
    Expect(first.Per10s(first.dealt) < 0.85 * last.Per10s(last.dealt), kSituations, situation.name);
    if (situation.play == Play::kJump) {
      Expect(first.anti_airs > 0 && first.Per10s(first.anti_airs) < last.Per10s(last.anti_airs), kSituations, "anti-airs");
    }
    if (situation.play == Play::kFireball) {
      Expect(first.Per10s(first.taken) > 1.25 * last.Per10s(last.taken), kSituations, "projectiles that land");
    }
  }
}

void TestTheLevelIsKept(Arena& arena) {
  std::printf("rounds, rematches and another match\n");
  for (const uint8_t style : {kRemix, kClassic}) {
    arena.Select({kKen, style});
    arena.LoadMatch(4);
    Expect(Is(arena, arena.Round(Play::kNovice, 1), 4), kKept, arena.Where("the first round"));
    // The game changes its own rank during a fight; none of it may reach the next round.
    for (const uint16_t rank : {uint16_t(0), uint16_t(255)}) {
      arena.Half(arena.block + kRank, rank);
      const Fight again = arena.Round(Play::kNovice, 2, 600);
      Expect(Is(arena, again, 4) && again.attacks > 0, kKept, arena.Where("the next round"));
    }
    arena.LoadMatch(1);
    for (int round = 0; round < 2; ++round) {
      const Fight easier = arena.Round(Play::kNovice, 3, 600);
      Expect(Is(arena, easier, 1), kKept, arena.Where("level 1 after level 4, round " + std::to_string(round + 1)));
    }
    // From level 5 the game's rank counts, and entering a new match is what clears it.
    arena.Select({kKen, style});
    const uint16_t fresh = arena.Half(arena.block + kRank);
    arena.LoadMatch(kLast);
    arena.Round(Play::kNovice, 1, 600);
    arena.Half(arena.block + kRank, 255);
    character::GlobalVersusCpu().Reset();
    arena.Byte(arena.block + kDifficulty, kFactoryOption);
    arena.Half(arena.block + character::kGameLadderOffset, 0);
    arena.Call(arena.build.enter_fight);
    Expect(arena.Half(arena.block + kRank) == fresh, kKept, arena.Where("the rank of a new match"));
  }
}

void TestDamage(Arena& arena) {
  std::printf("the damage tables' column at each level\n");
  for (const uint8_t style : {kRemix, kClassic}) {
    for (int level = 1; level <= kLast; ++level) {
      g_damage_levels.clear();
      const Fight fight = arena.PlayMatch({kKen, style}, level, Play::kNovice, 1, 1200);
      // The game may raise its own result by a step in the middle of a fight.
      const int column = kColumns[style][level - 1];
      Expect(fight.dealt + fight.taken > 0 && !g_damage_levels.empty() && *g_damage_levels.begin() == column &&
                 *g_damage_levels.rbegin() <= column + 1,
             kDamage, arena.Where("the column of the CPU"));
    }
  }
}

const Blow kSuper = {"super", 60, true, {{kDown, 3}, {kDown | kRight, 3}, {kRight, 3}, {kDown, 3}, {kDown | kRight, 3},
                                         {kRight, 2}, {kRight | kStrongPunch, 4}, {0, 170}}};

void TestBlows(Arena& arena) {
  std::printf("the same blows, both ways, with and without the port\n");
  const std::vector<Blow> blows = {
      {"low kick", 60, false, {{kDown | kKick, 3}, {0, 40}}},
      {"heavy punch", 60, false, {{kStrongPunch, 3}, {0, 50}}},
      {"fireball", 60, false, {{kDown, 3}, {kDown | kRight, 3}, {kRight, 2}, {kRight | kStrongPunch, 3}, {0, 90}}},
      {"uppercut", 60, false, {{kRight, 3}, {kDown, 3}, {kDown | kRight, 2}, {kDown | kRight | kStrongPunch, 3}, {0, 100}}},
      {"throw", 46, false, {{kRight, 14}, {kRight | kStrongPunch, 3}, {0, 120}}},
      kSuper,
  };
  std::vector<uint8_t> fighters = {kKen, kEvilRyu, kViolentKen};
  if (g_case) fighters = {kKen};
  for (const uint8_t style : {kRemix, kClassic}) {
    for (const uint8_t fighter : fighters) {
      for (const int level : {1, 4, kLast}) {
        size_t landed = 0;
        for (const Blow& blow : blows) {
          for (const bool cpu_attacks : {true, false}) {
            const auto hits = [&](int column) {
              arena.Select({fighter, style});
              arena.LoadMatch(level);
              return arena.Hits(blow, cpu_attacks, column);
            };
            const std::vector<int> port = hits(-1), game = hits(kColumns[style][level - 1]);
            landed += game.size();
            Expect(port == game, cpu_attacks ? kBlows : kDefence, arena.Where(blow.name));
          }
        }
        Expect(landed >= blows.size(), kSetup, arena.Where("blows that land"));
      }
    }
  }
}

void TestEitherSide(Arena& arena) {
  std::printf("the CPU on the left\n");
  for (const int level : {1, kLast}) {
    for (const uint8_t fighter : {kKen, kDhalsim}) {
      const Fight fight = arena.PlayMatch({fighter, kRemix, kLocalMatch, kFactoryOption, 0}, level, Play::kNovice, 1);
      Expect(Is(arena, fight, level) && fight.attacks > 0, kSides, arena.Where("the left side"));
    }
  }
}

void TestTheHumanSide(Arena& arena) {
  std::printf("the human side\n");
  arena.Select({kKen});
  character::GlobalVersusCpu().Reset();
  const std::set<int> own = arena.Round(Play::kNovice, 1, 60).human_levels;
  for (const int level : {4, kLast}) {
    Expect(arena.PlayMatch({kKen}, level, Play::kNovice, 1, 60).human_levels == own, kHuman, arena.Where("its own value"));
  }
}

void TestArcade(Arena& arena) {
  std::printf("Arcade after a match against the CPU\n");
  for (const int option : {0, kFactoryOption}) {
    const int level = option == 0 ? 1 : kLast;
    const auto play = [&](bool without_port) {
      arena.Select({kKen, kRemix, kArcade, option});
      arena.LoadMatch(level);
      g_without_port = without_port;
      const Fight fight = arena.Round(Play::kNovice, 1);
      g_without_port = false;
      return fight;
    };
    const Fight port = play(false), game = play(true);
    Expect(game.attacks > 0 && port.trace == game.trace && port.levels == game.levels, kArcadeOwn, arena.Where("the same fight"));
  }
}

void TestTheOtherModes(Arena& arena) {
  std::printf("Training, online, two humans and the demonstration\n");
  const auto resolved = [&](const Match& match, int level, uint16_t rank, bool without_port) {
    arena.Select(match);
    arena.LoadMatch(level);
    arena.Half(arena.block + kRank, rank);
    g_without_port = without_port;
    arena.Call(arena.build.resolve);
    arena.Word(arena.Variable(kActiveFighter), arena.Cpu());
    arena.Call(arena.build.arm);
    g_without_port = false;
    const uint8_t* game = arena.At(arena.block);
    std::vector<uint8_t> seen(game, game + kFighterBlock[0]);
    const uint8_t* timers = arena.At(arena.Cpu() + kReactionTimes);
    seen.insert(seen.end(), timers, timers + kReactionTimeCount);
    return seen;
  };
  const auto same = [&](const Match& match, int level, const char* check, const char* what) {
    for (const uint16_t rank : {uint16_t(0), uint16_t(100), uint16_t(255)}) {
      const std::vector<uint8_t> port = resolved(match, level, rank, false), game = resolved(match, level, rank, true);
      Expect(port == game, check, arena.Where(what));
    }
  };
  for (const uint8_t style : {kRemix, kClassic}) {
    same({kKen, style, kTraining}, 1, kOthersOwn, "Training");
    same({kKen, style, kOnline}, 1, kOthersOwn, "online");
    same({kKen, style}, 0, kOthersOwn, "two humans, or a CPU that was removed");
    for (const uint8_t mode : {kArcade, kLocalMatch}) {
      same({kKen, style, mode, kFactoryOption, 1, true}, 1, kDemonstration, "a match against the CPU before it");
    }
  }
}

// One session, never restarted: each match starts with all that the earlier ones left in the port and in the game.
void TestTransitions(Arena& arena) {
  std::printf("one session of CPU matches and every other mode\n");
  struct Stage {
    const char* what;
    Match match;
    int level = 0;                 // of the CPU in this match; 0 for none
    std::function<void()> lobby{};  // empty where the mode has no local lobby
  };
  struct Result {
    Fight fight;
    std::array<int, 5> left;
  };
  const auto play = [&](const Match& match, bool without_port) {
    g_without_port = without_port;
    if (!without_port) arena.LoadFromLobby();
    if (match.mode == kTraining) arena.HandDummyToTheCpu();
    arena.Byte(arena.block + kFrameCounter, 0);
    const Fight fight = arena.Round(Play::kAggressive, 1, 1200);
    g_without_port = false;
    return Result{fight, {arena.Byte(arena.block + kDifficulty), arena.Half(arena.block + character::kGameLadderOffset),
                          arena.Half(arena.block + character::kGameAiLevelOffset), arena.Byte(arena.Cpu() + kHumanFlag),
                          arena.Byte(arena.Player() + kHumanFlag)}};
  };
  const auto cpu = [&](int level, int side = 1) { return [&arena, level, side] { arena.OpenLobby(side, level); }; };
  for (const uint8_t style : {kRemix, kClassic}) {
    const Match ken{kKen, style};
    const auto demonstration = [&](uint8_t mode) { return Match{kKen, style, mode, kFactoryOption, 1, true}; };
    const Stage stages[] = {
        {"CPU at level 1", ken, 1, cpu(1)},
        {"Arcade after level 1", {kKen, style, kArcade}},
        {"CPU at level 8", ken, kLast, cpu(kLast)},
        {"Training after level 8", {kKen, style, kTraining}},
        {"CPU at level 1 again", ken, 1, cpu(1)},
        {"online after level 1", {kKen, style, kOnline}},
        {"a harder CPU", ken, kLast, cpu(kLast)},
        {"Arcade on its easiest option after level 8", {kKen, style, kArcade, 0}},
        {"the demonstration", demonstration(kArcade)},
        {"the demonstration in the mode of the last match", demonstration(kLocalMatch)},
        {"another fighter", {kZangief, style}, 4, cpu(4)},
        {"two humans", ken, 0, cpu(0)},
        {"Evil Ryu", {kEvilRyu, style}, 1, cpu(1)},
        {"the CPU on the other side", {kKen, style, kLocalMatch, kFactoryOption, 0}, 4,
         [&] {
           arena.OpenLobby(1, 4);
           arena.Seats(character::kEmptyLobbySlot, 0);
         }},
        {"a CPU removed before the match", ken, 0,
         [&] {
           arena.OpenLobby(1, 4);
           arena.Call(arena.build.lobby_command, {character::kRemoveCpuOpponentArgument});
         }},
        {"an easier CPU", ken, 1, cpu(1)},
        {"a CPU removed after its match", ken, 0,
         [&] { arena.Call(arena.build.lobby_command, {character::kRemoveCpuOpponentArgument}); }},
        {"CPU at level 8 once more", ken, kLast, cpu(kLast)},
        {"a second player who joins late", ken, 0,
         [&] {
           arena.OpenLobby(1, kLast);
           arena.Seats(0, 1);
         }},
        {"Training after two humans", {kKen, style, kTraining}},
    };
    const auto enter = [&](const Stage& stage) {
      if (stage.lobby) stage.lobby();
      arena.Continue(stage.match);
    };
    std::vector<Result> alone;
    for (const Stage& stage : stages) {
      arena.Restart();
      enter(stage);
      alone.push_back(play(stage.match, stage.level == 0));
    }
    arena.Restart();
    for (size_t i = 0; i < std::size(stages); ++i) {
      const Stage& stage = stages[i];
      enter(stage);
      const auto check = [&](const Result& result, const char* when) {
        const bool level = stage.level == 0 || Is(arena, result.fight, stage.level);
        Expect(level && result.fight.frames > 0 && result.fight.trace == alone[i].fight.trace &&
                   result.fight.levels == alone[i].fight.levels && result.fight.human_levels == alone[i].fight.human_levels &&
                   result.left == alone[i].left,
               kTransitions, arena.Where(std::string(stage.what) + when));
      };
      check(play(stage.match, false), "");
      if (stage.level == 0) continue;
      arena.Continue(stage.match);
      check(play(stage.match, false), ", rematch");
    }
  }
}

// The effect is the one thing in a fight that asks the game's effect library for something.
void TestSuperFinish(Arena& arena) {
  std::printf("rounds won by a super\n");
  const auto played = [&](const char* what) {
    Expect(g_effects > 0 && g_lost_effects == 0, kSuperFinish, arena.Where(what));
  };
  for (const uint8_t style : {kRemix, kClassic}) {
    for (const bool cpu_attacks : {true, false}) {
      arena.Select({kKen, style});
      arena.LoadMatch(1);
      g_effects = g_lost_effects = 0;
      Expect(arena.Hits(kSuper, cpu_attacks, -1, 1).size() == 1, kSetup, arena.Where("a super that wins"));
      played(cpu_attacks ? "the CPU's super" : "the player's super");
    }
  }
  // The two of the matrix, where the CPU itself throws the super.
  for (const auto& [style, level] : {std::pair{kRemix, 5}, std::pair{kClassic, 6}}) {
    g_effects = g_lost_effects = 0;
    const Fight fight = arena.PlayMatch({kTHawk, style}, level, Play::kPassive, 1);
    Expect(fight.cpu_wins == 1, kSetup, arena.Where("a round the CPU wins"));
    played("a super of the AI");
  }
}

// Runs of their own: every fighter, player and level of a style. Too long for the gate.
void PlayMatrix(Arena& arena, uint8_t style) {
  int supers = 0;
  for (int level = 1; level <= kLast; ++level) {
    Fight total;
    for (uint8_t fighter = 0; fighter <= kViolentKen; ++fighter) {
      Fight own;
      for (const Profile& profile : kProfiles) {
        g_effects = 0;
        const Fight fight = arena.PlayMatch({fighter, style}, level, profile.play, 1);
        Expect(Is(arena, fight, level), kLevels, arena.Where(profile.name));
        if (g_effects > 0) {
          ++supers;
          std::printf("  super finish: level %d, fighter %d, %s, frame %d\n", level, fighter, profile.name, fight.frames);
        }
        own.Add(fight);
      }
      Expect(own.attacks > 0 && own.walking > 0 && own.dealt > 0, kFights, arena.Where("six players"));
      own.Print("level " + std::to_string(level) + ", fighter " + std::to_string(fighter));
      total.Add(own);
    }
    total.Print(Label(style, level) + ", all");
  }
  std::printf("  rounds won by a super: %d\n", supers);
  Expect(supers > 0, kSuperFinish, "the matrix");
}

const DefectCase kDefects[] = {
    {Defect::kIgnored, "ignored", {kLevels, kRising, kBeginners}, {kFights, kArcadeOwn, kOthersOwn, kDamage, kOwnRemix, kOwnClassic},
     {kDistinct}, "levels 1 to 4 all keep the one value the game resolves"},
    {Defect::kOverwritten, "overwritten", {kLevels, kKept}, {kFights, kArcadeOwn, kOthersOwn, kDamage},
     {kRising, kDistinct}, "levels 1 to 4 all return to the one value the game resolves"},
    {Defect::kSameLevels, "same-levels", {kLevels, kRising, kOwnRemix, kOwnClassic}, {kFights, kArcadeOwn, kOthersOwn},
     {kDistinct}, "equal levels play equal fights"},
    {Defect::kFirstIsLast, "first-is-last", {kLevels, kRising}, {kFights, kArcadeOwn, kOthersOwn, kOwnRemix, kOwnClassic},
     {kOpenings}, "level 1 presses as level 8 does"},
    {Defect::kInverted, "inverted", {kLevels, kRising}, {kDistinct, kFights, kArcadeOwn},
     {kOpenings}, "level 1 presses as level 8 does"},
    {Defect::kInactive, "inactive", {kFights}, {kArcadeOwn, kOthersOwn},
     {kLevels, kRising, kDistinct}, "the side stays on the pads, so no level reaches it and every fight is the same"},
    {Defect::kNonstop, "nonstop", {kOpenings}, {kArcadeOwn, kOthersOwn},
     {kLevels, kRising, kDistinct, kFights}, "the side stays on the pads, so no level reaches it and every fight is the same"},
    {Defect::kHumanGetsLevel, "human-gets-level", {kHuman}, {kLevels, kArcadeOwn, kOthersOwn}},
    {Defect::kArcadeLeak, "arcade-leak", {kArcadeOwn, kTransitions}, {kLevels, kKept, kOthersOwn},
     {kDemonstration}, "the demonstration runs in the mode of the Arcade"},
    {Defect::kOnlineLeak, "online-leak", {kOthersOwn, kTransitions}, {kLevels, kKept, kArcadeOwn}},
    {Defect::kLostOnRematch, "lost-on-rematch", {kKept}, {kLevels, kRising, kArcadeOwn, kOthersOwn}},
    {Defect::kStaleLevel, "stale-level", {kKept}, {kLevels, kRising, kArcadeOwn, kOthersOwn}},
    {Defect::kLongWaits, "long-waits", {kWaits, kActive}, {kLevels, kArcadeOwn, kOthersOwn, kDamage}},
    {Defect::kWaitsTwice, "waits-twice", {kWaits, kActive}, {kLevels, kArcadeOwn, kOthersOwn, kDamage}},
    {Defect::kUpperRemix, "upper-remix", {kOwnRemix}, {kOwnClassic, kArcadeOwn, kOthersOwn}},
    {Defect::kUpperClassic, "upper-classic", {kOwnClassic}, {kOwnRemix, kArcadeOwn, kOthersOwn}},
    {Defect::kAkumaIgnores, "akuma-ignores", {kAkumaFollows}, {kOwnRemix, kOwnClassic, kArcadeOwn, kOthersOwn}},
    {Defect::kLostIdentity, "lost-identity", {kIdentity, kOwnBoxes, kRematch, kDummy}, {kLevels, kDamage}},
    {Defect::kCarrierBoxes, "carrier-boxes", {kOwnBoxes, kRematch, kDummy}, {kLevels}},
    {Defect::kPreviousFirstLevel, "previous-first-level", {kLevels, kWaits},
     {kArcadeOwn, kOthersOwn, kDamage, kOwnRemix, kOwnClassic}},
    {Defect::kEveryWaitLater, "every-wait-later", {kWaits, kActive}, {kLevels, kArcadeOwn, kOthersOwn, kDamage}},
    {Defect::kEveryLevelLater, "every-level-later", {kWaits, kOwnRemix, kOwnClassic}, {kLevels, kArcadeOwn, kOthersOwn}},
    {Defect::kDelayLeak, "delay-leak", {kArcadeOwn, kOthersOwn, kDemonstration, kTransitions}, {kLevels, kWaits, kDamage}},
    {Defect::kDamageFollows, "damage-follows-level", {kDamage, kBlows}, {kLevels, kWaits, kArcadeOwn, kOthersOwn},
     {kDefence}, "the same tables hold what the CPU takes"},
    {Defect::kBlowDamage, "blow-damage", {kBlows}, {kDefence, kDamage, kLevels}},
    {Defect::kBlowDefence, "blow-defence", {kDefence}, {kBlows, kDamage, kLevels}},
    {Defect::kLeftDifficulty, "left-difficulty", {kTransitions}, {kLevels, kArcadeOwn, kOthersOwn}},
    {Defect::kDemonstrationLeak, "demonstration-leak", {kDemonstration, kTransitions}, {kLevels, kArcadeOwn, kOthersOwn}},
    {Defect::kNoEffectLibrary, "no-effect-library", {kSuperFinish}, {kLevels, kDamage}},
};

const Build* g_build = nullptr;
int g_matrix = -1;  // the style
fs::path g_source;

int g_baseline_failures = 0;  // of a defect run, before its defect

void RunTests(Arena& arena) {
  if (Needs({kLevels})) TestLevelsReachTheAi(arena);
  if (Needs({kRising, kDistinct, kFights, kOpenings})) TestLevelsRise(arena);
  if (Needs({kActive})) TestLevelOneStaysActive(arena);
  if (Needs({kBeginners})) TestBeginners(arena);
  if (Needs({kWaits})) TestTheWaits(arena);
  if (Needs({kOwnRemix, kOwnClassic})) TestUpperLevels(arena);
  if (Needs({kAkumaFollows})) TestAkuma(arena);
  if (Needs({kIdentity, kOwnBoxes, kExtras, kRematch, kDummy})) TestTheExtras(arena);
  if (Needs({kKept})) TestTheLevelIsKept(arena);
  if (Needs({kDamage})) TestDamage(arena);
  if (Needs({kBlows, kDefence})) TestBlows(arena);
  if (Needs({kHuman})) TestTheHumanSide(arena);
  if (Needs({kArcadeOwn})) TestArcade(arena);
  if (Needs({kOthersOwn, kDemonstration})) TestTheOtherModes(arena);
  if (Needs({kTransitions})) TestTransitions(arena);
  if (Needs({kSuperFinish})) TestSuperFinish(arena);
  if (!g_case) {
    TestTheMaximum(arena);
    TestEitherSide(arena);
    TestSituations(arena);
  }
}

REX_FUNC(HarnessEntry) {
  Arena arena{*g_build, ctx, base};
  const bool ready = arena.Boot();
  Expect(ready, kSetup, std::string(g_build->name) + ": the game's boot");
  if (!ready) return;
  if (g_matrix >= 0) return PlayMatrix(arena, uint8_t(g_matrix));
  if (g_case) {
    std::printf("the same checks without the defect\n");
    RunTests(arena);
    g_baseline_failures = g_failures;
    if (g_failures != 0) return;
    std::printf("with the defect\n");
    g_defect = g_case->defect;
  }
  RunTests(arena);
  std::fflush(stdout);
}

bool RunGuestThread(rex::kernel::TitleRuntime& runtime, uint32_t entry) {
  auto thread = runtime.GetThreadRegistry().Launch(
      std::make_unique<rex::kernel::KernelThread>(runtime, 1 << 20, 0, entry, 0, 0, true, false));
  if (!thread) return false;
  runtime.GetThreadRegistry().GetObjectWaiter().WaitGuestObject(*thread, 0, 0, 0, nullptr);
  return true;
}

bool MakeInstall(const fs::path& game, const fs::path& install, bool update) {
  std::error_code ec;
  fs::remove_all(install, ec);
  fs::create_directories(install, ec);
  if (!fs::copy_file(game / "default.xex", install / "default.xex", ec)) return false;
  return !update || fs::copy_file(game / "default.xexp", install / "default.xexp", ec);
}

int SetupFailed(const char* what) {
  std::printf("setup failed: %s\n", what);
  return 1;
}

bool Run(const fs::path& install) {
  rex::ppc::PPCImage image = ssf2t::GuestImage(g_build->guest).GetImage();
  std::vector<PPCFuncMapping> mappings;
  for (const PPCFuncMapping* m = image.func_mappings; m->host; ++m) mappings.push_back(*m);
  const uint32_t entry = uint32_t(image.code_base + image.code_size - 4);
  if (mappings.empty() || mappings.back().address >= entry) return false;
  mappings.push_back({entry, HarnessEntry});
  mappings.push_back({0, nullptr});
  image.func_mappings = mappings.data();
  rex::kernel::RecompiledModule code("ssf2t_hd_remix", image);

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
  const bool ran = RunGuestThread(*runtime, entry);
  runtime->Unload(rex::kernel::TitleUnloadReason::kAppStop);
  return ran;
}

// A run that hangs is a failure, not a wait.
void FailIfStuck(std::chrono::seconds limit) {
  std::thread([limit] {
    std::this_thread::sleep_for(limit);
    std::printf("FAIL the test did not finish\n");
    std::fflush(stdout);
    std::_Exit(3);
  }).detach();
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
  const std::string option = argc > 2 ? argv[2] : "";
  for (const DefectCase& known : kDefects) {
    if (option == std::string("--defect=") + known.name) g_case = &known;
  }
  if (option == "--matrix=remix") g_matrix = kRemix;
  if (option == "--matrix=classic") g_matrix = kClassic;
  if (!g_build || argc > 3 || (argc > 2 && !g_case && g_matrix < 0)) {
    std::printf("usage: %s base013|tu023 [--matrix=remix|classic | --defect=<name>], where <name> is one of:\n", argv[0]);
    for (const DefectCase& known : kDefects) std::printf("  %s\n", known.name);
    return 2;
  }
  g_source = SSF2T_SOURCE_DIR;
  character::SetViolentKenDirectory(g_source / "assets/characters");
  const fs::path game = g_source / "game/extracted";
  const bool update = g_build->guest == ssf2t::GuestVersion::kTitleUpdate023;
  if (!fs::exists(game / "default.xex") || (update && !fs::exists(game / "default.xexp"))) {
    std::printf("not run: the game files are not on this machine\n");
    return 77;
  }
  FailIfStuck(std::chrono::seconds(g_matrix < 0 ? 540 : 3300));

  ssf2t::test::HeadlessApp app("ssf2t_versus_cpu_ai_tests");
  if (!app.Start() || !rex::ppc::AddRecompiledCode(REX_RECOMPILED_CODE())) return SetupFailed("runtime modules");
  const fs::path install =
      rex::platform::GetExecutableFolder() / "versus-cpu-ai-tmp" / (mode + "-" + (option.empty() ? "none" : option.substr(option.find('=') + 1)));
  if (!MakeInstall(game, install, update)) return SetupFailed("a copy of the game's executable");
  if (!Run(install)) return SetupFailed("the title did not load");
  const bool clean = app.Shutdown() == 0;

  std::printf("%s: %d checks, %d failures\n", mode.c_str(), g_checks, g_failures);
  if (!clean) return SetupFailed("the app did not shut down cleanly");
  if (!g_case) return g_checks > 0 && g_failures == 0 ? 0 : 1;
  if (g_baseline_failures != 0) return SetupFailed("the checks fail without the defect, so it proves nothing");
  const bool caught = std::ranges::all_of(g_case->caught, [](const char* what) { return g_failed.contains(what); });
  const bool spared = std::ranges::all_of(g_failed, [](const std::string& what) {
    return Lists(g_case->caught, what.c_str()) || Lists(g_case->also, what.c_str());
  });
  if (!g_case->also.empty()) std::printf("the same cause may break %zu more: %s\n", g_case->also.size(), g_case->because);
  std::printf("%s\n", !caught ? "the defect went unnoticed" : !spared ? "the defect broke more than it should" : "the defect is detected");
  return caught && spared ? 0 : 1;
}
