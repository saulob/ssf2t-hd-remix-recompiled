#pragma once

// A fight of the game itself on a recompiled image, step by step: no window, sound or pads, and the clock never waits.
// It hooks the game's file, drawing and memory calls, so one source file of a program includes it, once.
// SSF2T_ARENA_HEARS_MUSIC keeps the game's requests for music, which are left out otherwise.
// SSF2T_ARENA_GAME_HEAP keeps the game's own allocator, which its startup needs under Launch().

#include <algorithm>
#include <array>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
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

#include "guest_image.h"
#include "guest_memory.h"
#include "title_runtime_support.h"

namespace ssf2t::test {

inline constexpr uint8_t kArcade = 0, kLocalMatch = 1, kTraining = 2, kOnline = 3;
inline constexpr uint8_t kClassic = 0, kRemix = 1;
inline constexpr uint8_t kRyu = 0, kGuile = 3, kKen = 4, kChunLi = 5, kZangief = 6, kDhalsim = 7;
inline constexpr uint8_t kAkuma = 16;  // the game's hidden Ryu
inline constexpr uint8_t kEvilRyu = 17, kViolentKen = 18;  // the port's, on the seats of Ryu and Ken
inline constexpr uint8_t kTHawk = 13;

struct GuestHeap {
  uint32_t next = 0;
  uint32_t end = 0;
};
inline GuestHeap g_heap;
inline bool g_fight = false;  // past the game's boot
inline bool g_loading = false;  // in the game's loader, whose files are not read
inline uint32_t g_loader_runs = 0;  // the byte that keeps the loader's thread alive
inline bool g_first_akuma_table = false;  // the defect of a counterproof: the table no selected Akuma animates from

inline void Allocate(PPCContext& ctx) {
  const uint32_t bytes = (ctx.r3.u32 + 0xFF) & ~0xFFu;
  const bool fits = g_heap.end - g_heap.next >= bytes;
  ctx.r3.u64 = fits ? g_heap.next : 0;
  if (fits) g_heap.next += bytes;
}

}  // namespace ssf2t::test

#define LEFT_OUT(name) \
  REX_HOOK_RAW(name) {}
#define NOT_IN_A_FIGHT(name) \
  REX_EXTERN(__imp__##name); \
  REX_HOOK_RAW(name) { if (!ssf2t::test::g_fight) __imp__##name(ctx, base); }
#define ZERO_IN_A_FIGHT(name) \
  REX_EXTERN(__imp__##name); \
  REX_HOOK_RAW(name) { if (ssf2t::test::g_fight) ctx.r3.u64 = 0; else __imp__##name(ctx, base); }
// Its answer goes where r3 points; 0 leaves the sprite undrawn.
#define SPRITE_IN_A_FIGHT(name) \
  REX_EXTERN(__imp__##name); \
  REX_HOOK_RAW(name) { if (ssf2t::test::g_fight) ssf2t::GuestStoreBE32(base, ctx.r3.u32, 0); else __imp__##name(ctx, base); }

#ifndef SSF2T_ARENA_GAME_HEAP
REX_HOOK_RAW(base013_sub_8242DC08) { ssf2t::test::Allocate(ctx); }
#endif
REX_HOOK_RAW(base013_sub_823C9668) { ctx.r3.u64 = 1; }  // the full version
LEFT_OUT(base013_sub_82379580)
LEFT_OUT(base013_sub_82380C98)
NOT_IN_A_FIGHT(base013_sub_823CDBF8)
LEFT_OUT(base013_sub_823CEBB0)
#ifndef SSF2T_ARENA_HEARS_MUSIC
LEFT_OUT(base013_sub_82378C70)
LEFT_OUT(base013_sub_82378598)
#endif
LEFT_OUT(base013_sub_8217A088)
LEFT_OUT(base013_sub_823E0E28)
LEFT_OUT(base013_sub_823F7680)
LEFT_OUT(base013_sub_8241DEC8)  // the start of the LIVE session, which the port replaces with its own
REX_HOOK_RAW(base013_sub_824325A0) { ctx.r3.u64 = 0; }
ZERO_IN_A_FIGHT(base013_sub_823F3190)
ZERO_IN_A_FIGHT(base013_sub_8242FBA0)
SPRITE_IN_A_FIGHT(base013_sub_82175570)

#ifndef SSF2T_ARENA_GAME_HEAP
REX_HOOK_RAW(tu023_sub_8242E368) { ssf2t::test::Allocate(ctx); }
#endif
REX_HOOK_RAW(tu023_sub_823C9C60) { ctx.r3.u64 = 1; }
LEFT_OUT(tu023_sub_82379650)
LEFT_OUT(tu023_sub_82380D68)
NOT_IN_A_FIGHT(tu023_sub_823CE1D8)
LEFT_OUT(tu023_sub_823CF190)
#ifndef SSF2T_ARENA_HEARS_MUSIC
LEFT_OUT(tu023_sub_82378D40)
LEFT_OUT(tu023_sub_82378668)
#endif
LEFT_OUT(tu023_sub_8217A0A8)
LEFT_OUT(tu023_sub_823E1528)
LEFT_OUT(tu023_sub_823F7DF0)
LEFT_OUT(tu023_sub_8241E618)
REX_HOOK_RAW(tu023_sub_82432CD8) { ctx.r3.u64 = 0; }
ZERO_IN_A_FIGHT(tu023_sub_823F3900)
ZERO_IN_A_FIGHT(tu023_sub_824302E0)
SPRITE_IN_A_FIGHT(tu023_sub_82175590)

#define NOT_WHILE_LOADING(name, answer) \
  REX_EXTERN(__imp__##name); \
  REX_HOOK_RAW(name) { if (ssf2t::test::g_loading) ctx.r3.u64 = answer; else __imp__##name(ctx, base); }
#define LAST_CALL_OF_THE_LOADER(name) \
  REX_EXTERN(__imp__##name); \
  REX_HOOK_RAW(name) { \
    if (ssf2t::test::g_loading) ssf2t::GuestStore8(base, ssf2t::test::g_loader_runs, 0); else __imp__##name(ctx, base); \
  }

NOT_WHILE_LOADING(base013_sub_839C3908, 0)
NOT_WHILE_LOADING(base013_sub_823E15B0, 0)
NOT_WHILE_LOADING(base013_sub_823EE3E0, 0)
NOT_WHILE_LOADING(base013_sub_823FE630, 0)
NOT_WHILE_LOADING(base013_sub_821774E0, 0)
NOT_WHILE_LOADING(base013_sub_823E1DF8, 0)
NOT_WHILE_LOADING(base013_sub_82176FE0, 0)
NOT_WHILE_LOADING(base013_sub_823B5290, 0)
NOT_WHILE_LOADING(base013_sub_823D4AF0, 0)
NOT_WHILE_LOADING(base013_sub_8217D120, 1)  // the file is there
LAST_CALL_OF_THE_LOADER(base013_sub_823EE430)
NOT_WHILE_LOADING(tu023_sub_839C4068, 0)
NOT_WHILE_LOADING(tu023_sub_823E1C78, 0)
NOT_WHILE_LOADING(tu023_sub_823EEB40, 0)
NOT_WHILE_LOADING(tu023_sub_823FECE0, 0)
NOT_WHILE_LOADING(tu023_sub_82177500, 0)
NOT_WHILE_LOADING(tu023_sub_823E24D0, 0)
NOT_WHILE_LOADING(tu023_sub_82177000, 0)
NOT_WHILE_LOADING(tu023_sub_823B52C0, 0)
NOT_WHILE_LOADING(tu023_sub_823D51C0, 0)
NOT_WHILE_LOADING(tu023_sub_8217D140, 1)  // the file is there
LAST_CALL_OF_THE_LOADER(tu023_sub_823EEB90)

REX_EXTERN(base013_sub_823E2B00);
REX_EXTERN(base013_sub_823B5EA0);
REX_EXTERN(base013_sub_823B5FF8);
REX_EXTERN(base013_sub_823B6270);
REX_EXTERN(base013_sub_823E4FB8);
REX_EXTERN(base013_sub_82238EA0);
REX_EXTERN(base013_sub_8223DDB8);
REX_EXTERN(tu023_sub_823E31D8);
REX_EXTERN(tu023_sub_823B5ED0);
REX_EXTERN(tu023_sub_823B6028);
REX_EXTERN(tu023_sub_823B62A0);
REX_EXTERN(tu023_sub_823E5690);
REX_EXTERN(tu023_sub_82238FC8);
REX_EXTERN(tu023_sub_8223DEE0);
REX_EXTERN(__imp__MmAllocatePhysicalMemoryEx);

namespace ssf2t::test {

struct FightBuild {
  const char* name;
  GuestVersion guest;
  PPCFunc *boot, *load_fighter, *request_files, *loader, *seed, *enter_fight, *step;
  uint32_t data_end, boot_buffer, block, game_state, style, mode;
  uint32_t effect_managers[2], effect_library;
  uint32_t shift, late_shift;  // of the game's variables from the first image's, below and above kLateData
};

inline const FightBuild kFightBase013{
    "base013", GuestVersion::kBase013, base013_sub_823E2B00, base013_sub_823B5FF8, base013_sub_823B5EA0,
    base013_sub_823B6270, base013_sub_823E4FB8, base013_sub_82238EA0, base013_sub_8223DDB8,
    0x84BD2B98, 0x83E37CC8, 0x83E09CC0, 0x83CD52DC, 0x83A3876D, 0x83CA294F,
    {0x83E37FD8, 0x847FAFB8}, 0x847FAF6C, 0, 0};
inline const FightBuild kFightTitleUpdate023{
    "tu023", GuestVersion::kTitleUpdate023, tu023_sub_823E31D8, tu023_sub_823B6028, tu023_sub_823B5ED0,
    tu023_sub_823B62A0, tu023_sub_823E5690, tu023_sub_82238FC8, tu023_sub_8223DEE0,
    0x84BD30B8, 0x83E381E0, 0x83E0A1D8, 0x83CD57F4, 0x83A387E5, 0x83CA2E67,
    {0x83E384F0, 0x847FB4D8}, 0x847FB48C, 0x80, 0x518};

inline constexpr uint32_t kDataStart = 0x83A20000, kLateData = 0x83CA0000;
inline constexpr uint32_t kHeapBytes = 0x1800000;
inline constexpr uint32_t kEffectLibraryOffset = 0x148;  // in an effect manager
inline constexpr uint32_t kFighterBlock[2] = {0x700, 0xB00};
inline constexpr uint32_t kPadWord[2] = {0x88, 0x8C};
inline constexpr uint32_t kX = 8, kHealth = 44, kState = 3;
inline constexpr uint32_t kAnimation = 0x1C, kBoxes = 0x34, kMeter = 0x2B4;
inline constexpr uint32_t kSide = 897, kHumanFlag = 898, kOpponent = 926, kCharacter = 925, kJoined = 942, kHidden = 961;
inline constexpr uint32_t kDifficulty = 901, kSidesInPlay = 930;
inline constexpr uint32_t kSubPhase = 4, kFightPhase = 8, kFightStep = 12;
inline constexpr uint32_t kEntrance = 0x39E;  // of the game's block, while the Arcade's own Akuma makes his entrance
inline constexpr uint16_t kRoundIntro = 8, kWaitsForTheEntrance = 10;
inline constexpr uint16_t kFighting = 10;
inline constexpr int16_t kFullHealth = 144;

// What the asset loader copies once the files of a fight are read: variable, table and field.
struct AssetPointer {
  uint32_t variable, table, field;
};
inline constexpr AssetPointer kAssetPointers[] = {
    {0x83C19D04, 0x83A37144, 4},  {0x83C19CB4, 0x83A37148, 4},  {0x83C19CB0, 0x83A3714C, 4}, {0x83C19CAC, 0x83A3714C, 8},
    {0x83C19CA8, 0x83A3714C, 12}, {0x83C19CA4, 0x83A3714C, 16}, {0x83C19CB8, 0x83A37150, 4}, {0x83C19C44, 0x83A37158, 4},
    {0x83C19CC0, 0x83A37160, 4},  {0x83CA6C40, 0x83A3716C, 12}, {0x83C19C90, 0x83A37170, 4}, {0x83C19C8C, 0x83A37170, 8},
    {0x83C19C94, 0x83A37174, 4},  {0x83C19C9C, 0x83A37178, 4},  {0x83C19C98, 0x83A37178, 8},
};
inline constexpr uint32_t kActionTables = 0x83BEDDC0, kFirstArt = 0x83B3D744, kSecondArt = 0x83B3D740;
inline constexpr uint32_t kFirstAkuma = 0x40, kSelectedAkuma = 0x84;  // of the action tables, in bytes
inline constexpr uint32_t kRemixAkumaData = 0x83A37290, kClassicAkumaData = 0x83A37180;
inline constexpr uint32_t kSelection = 0x83CA6C88;  // a byte per side, set when a HD Remix fighter is chosen
inline constexpr uint32_t kActiveFighter = 0x83CD52D8, kLoaderRuns = 0x83E37F59;
inline constexpr uint32_t kLoaderFlags[] = {0x83C1A290, 0x83C1A2DF, 0x83C1A2E0, 0x83C1A2E1, 0x83C1A2E2, 0x83C1A2E4, 0x83C1A2E5};

inline constexpr uint16_t kRight = 1, kLeft = 2, kDown = 4, kUp = 8;

struct Input {
  uint16_t pad;
  int frames;
};

// The same pad for a fighter who looks the other way.
constexpr uint16_t MirroredPad(uint16_t pad) { return uint16_t((pad & ~3) | (pad & 1) << 1 | (pad & 2) >> 1); }

struct FightArena {
  const FightBuild& fight;
  PPCContext& ctx;
  uint8_t* base;
  uint32_t heap = 0;
  uint32_t scratch = 0;
  uint32_t block = 0;
  uint32_t booted_end = 0;
  uint32_t dirty_end = 0;
  std::vector<uint8_t> booted_data{}, booted_heap{};
  using AkumaTables = std::array<uint32_t, 7>;
  std::map<std::pair<uint8_t, bool>, AkumaTables> akuma_tables{};  // by style, and whether he is the Arcade's

  uint8_t* At(uint32_t address) const { return GuestHost(base, address); }
  uint8_t Byte(uint32_t address) const { return *At(address); }
  uint16_t Half(uint32_t address) const { return LoadBE16(At(address), 0); }
  uint32_t Word(uint32_t address) const { return LoadBE32(At(address), 0); }
  void Byte(uint32_t address, uint8_t value) const { *At(address) = value; }
  void Half(uint32_t address, uint16_t value) const { StoreBE16(At(address), 0, value); }
  void Word(uint32_t address, uint32_t value) const { StoreBE32(At(address), 0, value); }
  uint32_t Variable(uint32_t address) const {
    return address + (address < kLateData ? fight.shift : fight.late_shift);
  }

  uint32_t Fighter(int side) const { return block + kFighterBlock[side]; }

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
    Word(fight.boot_buffer, 1);  // already allocated
    Call(fight.boot);
    block = Word(fight.block);
    if (block == 0 || Word(Variable(kFirstArt)) == 0) return false;
    // What the game's graphics start leaves in its effect managers; the library is empty until its files are read.
    for (const uint32_t manager : fight.effect_managers) Word(manager + kEffectLibraryOffset, fight.effect_library);
    booted_end = dirty_end = g_heap.next;
    booted_data.assign(base + kDataStart, base + fight.data_end);
    booted_heap.assign(At(heap), At(heap) + (booted_end - heap));
    g_fight = true;
    return true;
  }

  bool OnlyTheCpuPlays(int side) const {
    return Byte(fight.mode) == kArcade && Byte(Fighter(side) + kHumanFlag) == 0;
  }
  bool ArcadeAkuma() const {
    return (Byte(Fighter(0) + kHidden) != 0 && OnlyTheCpuPlays(0)) || (Byte(Fighter(1) + kHidden) != 0 && OnlyTheCpuPlays(1));
  }

  AkumaTables AkumaSlots() const {
    const uint32_t tables = Variable(kActionTables), first = Word(Variable(kFirstArt)), second = Word(Variable(kSecondArt));
    return {tables + kFirstAkuma, tables + kSelectedAkuma, Variable(0x83C19D18), Variable(0x83C19DFC),
            first + 0x40,         second + 0x40,           first + 0x8C};
  }

  // The game's own request for the files of a fighter and its own loader, which decide the tables Akuma plays from. A side
  // the select serves is still a player's there, also when the CPU plays it later; the Arcade asks for its own when the
  // fight loads.
  AkumaTables LoadAkuma() {
    const std::vector<uint8_t> data(base + kDataStart, base + fight.data_end), memory(At(heap), At(g_heap.next));
    const uint32_t next = g_heap.next;
    for (const uint32_t flag : kLoaderFlags) Byte(Variable(flag), 0);
    g_loader_runs = Variable(kLoaderRuns);
    std::array<int, 2> order{0, 1};
    if (OnlyTheCpuPlays(0)) std::swap(order[0], order[1]);
    g_loading = true;
    for (const int side : order) {
      if (Byte(fight.mode) != kArcade) Byte(Fighter(side) + kHumanFlag, 1);
      Word(Variable(kActiveFighter), Fighter(side));
      Call(fight.request_files);
      Byte(g_loader_runs, 1);
      Call(fight.loader, {0});
    }
    g_loading = false;
    AkumaTables tables{};
    std::ranges::transform(AkumaSlots(), tables.begin(), [this](uint32_t slot) { return Word(slot); });
    std::ranges::copy(data, base + kDataStart);
    std::ranges::copy(memory, At(heap));
    std::memset(At(next), 0, g_heap.next - next);
    g_heap.next = next;
    return tables;
  }

  // The tables of all the fighters, which the game installs from the files of a fight. The sides are chosen before.
  void LoadFighters() {
    for (uint16_t id = 0; id <= kAkuma; ++id) {
      const uint16_t request[] = {0, id, id, id};
      for (uint32_t i = 0; i < std::size(request); ++i) Half(scratch + i * 2, request[i]);
      Call(fight.load_fighter, {scratch});
    }
    for (const AssetPointer& pointer : kAssetPointers) {
      Word(Variable(pointer.variable), Word(Word(pointer.table) + pointer.field));
    }
    const uint32_t first = Word(Variable(kFirstArt)), second = Word(Variable(kSecondArt));
    const uint32_t shared = Word(Word(0x83A371F4) + 8);
    Word(first + 0x84, shared), Word(first + 0x88, shared);
    if (Byte(Fighter(0) + kHidden) == 0 && Byte(Fighter(1) + kHidden) == 0) return;
    const std::pair key{Byte(fight.style), ArcadeAkuma()};
    if (!akuma_tables.contains(key)) akuma_tables[key] = LoadAkuma();
    const AkumaTables slots = AkumaSlots(), &tables = akuma_tables[key];
    for (size_t i = 0; i < slots.size(); ++i) Word(slots[i], tables[i]);
    if (g_first_akuma_table) Word(slots[1], Word(Word(Byte(fight.style) == kRemix ? kRemixAkumaData : kClassicAkumaData)));
  }

  // What the select leaves for an Akuma, once the fight is entered.
  void SeatAkuma(int side) const {
    Byte(Fighter(side) + kHidden, 1);
    Byte(Variable(kSelection) + uint32_t(side), Byte(fight.style) == kRemix && !OnlyTheCpuPlays(side) ? 0xFF : 0);
  }

  // In a round: HD Remix, but for the Akuma of its Arcade, plays the Remix data; the CPU and HD Remix animate from the
  // fourth table of the data, a Classic player from the first.
  void CheckAkumaTables(int side, const char* check, const std::string& where) const;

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
  }

  // The game's own start of a round, up to the first frame that takes the pads.
  bool StartRound(uint32_t seed) const {
    Call(fight.seed, {seed, 0, 0});
    Half(block + kFightPhase, 6);
    Half(block + kFightStep, 0);
    for (int side = 0; side < 2; ++side) Half(block + kPadWord[side], 0);
    for (int i = 0; i < 1000 && Half(block + kFightPhase) < kFighting; ++i) {
      // The entrance ends with pictures that are not drawn here.
      if (Half(block + kFightPhase) == kRoundIntro && Half(block + kFightStep) == kWaitsForTheEntrance) Byte(block + kEntrance, 0);
      Call(fight.step);
    }
    return Half(block + kFightPhase) == kFighting;
  }
};

inline int g_checks = 0;
inline int g_failures = 0;
inline bool g_defective = false;  // the defect of a counterproof is in place
inline std::set<std::string> g_failed;
inline std::string (*g_describe)() = nullptr;  // the state printed with a failure

inline void Expect(bool ok, const std::string& what, const std::string& where) {
  ++g_checks;
  if (ok) return;
  ++g_failures;
  if (g_failed.insert(what).second) {
    std::printf("  %s %s (first at: %s)\n", g_defective ? "caught" : "FAIL", what.c_str(), where.c_str());
    if (g_describe) std::printf("    %s\n", g_describe().c_str());
  }
}

template <typename Defect>
struct DefectCase {
  Defect defect;
  const char* name;
  std::vector<const char*> caught;
  std::vector<const char*> spared;
  std::vector<const char*> also = {};  // what the same cause breaks as well; any other failure is one too many
  const char* because = "";
};

inline void FightArena::CheckAkumaTables(int side, const char* check, const std::string& where) const {
  const bool classic = Byte(fight.style) == kClassic || ArcadeAkuma();
  const bool player = Byte(Fighter(side) + kHumanFlag) != 0;
  const uint32_t data = Word(classic ? kClassicAkumaData : kRemixAkumaData);
  const uint32_t first = Word(data), after_first = Word(data + 4), fourth = Word(data + 12);
  const uint32_t tables = Variable(kActionTables), record = Word(Fighter(side) + kAnimation);
  const bool from_first = player && Byte(fight.style) == kClassic;
  char text[160];
  std::snprintf(text, sizeof text, ": tables %08X and %08X, wanted %08X and %08X; frame %08X", Word(tables + kFirstAkuma),
                Word(tables + kSelectedAkuma), first, fourth, record);
  Expect(Word(tables + kFirstAkuma) == first && Word(tables + kSelectedAkuma) == fourth, check, where + text);
  Expect(from_first ? record >= first && record < after_first : record >= fourth && record < fourth + 0x10000, check, where + text);
}

inline bool Lists(const std::vector<const char*>& list, const char* what) {
  return std::ranges::find(list, std::string(what), [](const char* known) { return std::string(known); }) != list.end();
}

// A run with a defect only needs the checks its case names.
template <typename Defect>
bool Needs(const DefectCase<Defect>* known, std::initializer_list<const char*> checks) {
  return !known || std::ranges::any_of(checks, [known](const char* what) {
    return Lists(known->caught, what) || Lists(known->spared, what);
  });
}

inline int SetupFailed(const char* what) {
  std::printf("setup failed: %s\n", what);
  return 1;
}

template <typename Defect>
int Verdict(const DefectCase<Defect>* known, int baseline_failures) {
  if (!known) return g_checks > 0 && g_failures == 0 ? 0 : 1;
  if (baseline_failures != 0) return SetupFailed("the checks fail without the defect, so it proves nothing");
  const bool caught = std::ranges::all_of(known->caught, [](const char* what) { return g_failed.contains(what); });
  const bool spared = std::ranges::all_of(g_failed, [known](const std::string& what) {
    return Lists(known->caught, what.c_str()) || Lists(known->also, what.c_str());
  });
  if (!known->also.empty()) std::printf("the same cause may break %zu more: %s\n", known->also.size(), known->because);
  std::printf("%s\n", !caught ? "the defect went unnoticed" : !spared ? "the defect broke more than it should" : "the defect is detected");
  return caught && spared ? 0 : 1;
}

inline bool RunGuestThread(rex::kernel::TitleRuntime& runtime, uint32_t entry) {
  auto thread = runtime.GetThreadRegistry().Launch(
      std::make_unique<rex::kernel::KernelThread>(runtime, 1 << 20, 0, entry, 0, 0, true, false));
  if (!thread) return false;
  runtime.GetThreadRegistry().GetObjectWaiter().WaitGuestObject(*thread, 0, 0, 0, nullptr);
  return true;
}

inline bool GameFilesAreHere(const std::filesystem::path& game, bool update) {
  return std::filesystem::exists(game / "default.xex") && (!update || std::filesystem::exists(game / "default.xexp"));
}

inline bool MakeInstall(const std::filesystem::path& game, const std::filesystem::path& install, bool update) {
  namespace fs = std::filesystem;
  std::error_code ec;
  fs::remove_all(install, ec);
  fs::create_directories(install, ec);
  if (!fs::copy_file(game / "default.xex", install / "default.xex", ec)) return false;
  return !update || fs::copy_file(game / "default.xexp", install / "default.xexp", ec);
}

// Runs `harness` as a guest thread of the image, after the title loads and before any of its own code.
inline bool RunHarness(GuestVersion guest, PPCFunc* harness, const std::filesystem::path& install) {
  rex::ppc::PPCImage image = GuestImage(guest).GetImage();
  std::vector<PPCFuncMapping> mappings;
  for (const PPCFuncMapping* m = image.func_mappings; m->host; ++m) mappings.push_back(*m);
  const uint32_t entry = uint32_t(image.code_base + image.code_size - 4);
  if (mappings.empty() || mappings.back().address >= entry) return false;
  mappings.push_back({entry, harness});
  mappings.push_back({0, nullptr});
  image.func_mappings = mappings.data();
  rex::kernel::RecompiledModule code("ssf2t_hd_remix", image);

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
  const bool ran = RunGuestThread(*runtime, entry);
  runtime->Unload(rex::kernel::TitleUnloadReason::kAppStop);
  return ran;
}

// A run that hangs is a failure, not a wait.
inline void FailIfStuck(std::chrono::seconds limit) {
  std::thread([limit] {
    std::this_thread::sleep_for(limit);
    std::printf("FAIL the test did not finish\n");
    std::fflush(stdout);
    std::_Exit(3);
  }).detach();
}

inline void NoCrashDialogs() {
#if defined(_WIN32)
  SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX);
#endif
  std::setvbuf(stdout, nullptr, _IONBF, 0);
}

}  // namespace ssf2t::test
