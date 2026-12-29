// Evil Ryu and Violent Ken in fights of the game itself: whatever a player did before, on Windows and on Linux, the same
// inputs give the same state, addresses included. Each history runs in a process of its own. Headless; exits 77 without
// the game files.
// Run: ssf2t_secret_determinism_tests base013|tu023 [--work | --print | --defect=<name in kDefects> | --print=<the same>]

#include <algorithm>
#include <array>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <memory>
#include <sstream>
#include <cstring>
#include <random>
#include <set>
#include <string>
#include <thread>
#include <vector>

#include <rex/kernel/heap.h>
#include <rex/kernel/thread_state.h>
#include <rex/ppc/hook.h>

#include "character/evil_ryu_moves.h"
#include "character/fighter_identity.h"
#include "character/host_rollback.h"
#include "character/ultra_audio.h"
#include "character/ultra_fighters.h"
#include "character/ultra_move_memory.h"
#include "character/versus_cpu.h"
#include "character/violent_ken_data.h"
#include "child_process.h"
#include "defect_switch.h"
#include "fight_arena.h"
#include "guest_memory.h"
#include "netplay/guest_simulation.h"
#include "rollback_verdict.h"

namespace fs = std::filesystem;
namespace character = ssf2t::character;
using namespace ssf2t::test;
using character::UltraMoveMemory;

// What the extra fighters' own hooks ask of the rest of the port.
namespace ssf2t::character {
bool UltraFightersEnabled() { return true; }
bool MarkRagingDemonVoice(int) { return false; }
bool MarkViolentMoveVoice(int, ViolentMoveVoice) { return false; }
}  // namespace ssf2t::character

namespace ssf2t::test {

std::array<uint32_t, 2> g_heap_copies{};

// For addresses_from_heap: a side's copies wherever the heap has room.
uint32_t HeapCopies(int side) {
  uint32_t& copies = g_heap_copies[size_t(side)];
  if (copies == 0) copies = REX_RUNTIME()->GetGuestHeap().SystemHeapAlloc(UltraMoveMemory::kSideBytes);
  return copies;
}

// For memory_grows: each copy keeps a page of its own.
void KeepOnePage() { REX_RUNTIME()->GetGuestHeap().SystemHeapAlloc(0x1000); }

bool InHeapCopies(uint32_t address) {
  return std::ranges::any_of(g_heap_copies, [address](uint32_t copies) {
    return copies != 0 && address - copies < UltraMoveMemory::kSideBytes;
  });
}

}  // namespace ssf2t::test

REX_EXTERN(base013_sub_823E90C0);
REX_EXTERN(tu023_sub_823E97F8);
REX_EXTERN(__imp__base013_sub_823E5040);
REX_EXTERN(__imp__tu023_sub_823E5718);
REX_EXTERN(__imp__base013_sub_82354A10);
REX_EXTERN(__imp__tu023_sub_82354960);

namespace {

constexpr char kSetup[] = "the scenario is set up";
constexpr char kHistory[] = "nothing a player did before changes the state both players compare";
constexpr char kWhole[] = "nothing a player did before changes what a rollback saves";
constexpr char kOwnPlace[] = "each side's copies are at the side's own place";
constexpr char kReplay[] = "frames played again after a rollback end in the same state";
constexpr char kOwnMoves[] = "the extra fighters play their own moves";
constexpr char kEnds[] = "the rounds end with a KO";
constexpr char kNoGrowth[] = "the extra fighters take no system memory after their first fight";
constexpr char kTaken[] = "memory in use is left alone, and the fight goes on";
constexpr char kWithdrawn[] = "the extra fighters are not offered again without their memory";
constexpr char kSeed[] = "the seed of the select changes nothing in an online fight";
constexpr char kTrail[] = "the trail behind a fighter, which no rollback saves, changes nothing in the fight";
constexpr char kFenced[] = "nothing is written outside the copies";
constexpr char kRollbackProof[] = "the session that takes frames back runs whole and shows what it should";

struct Case {
  const char* name;
  std::vector<const char*> caught, also;
};
const Case kDefects[] = {
    {"addresses_from_heap", {kHistory, kOwnPlace}, {kWhole}},
    {"taken_memory_overwritten", {kTaken}, {kWithdrawn}},
    {"rollback_forgets_moves", {kMovesRestored}, {kPortRestored}},
    {"memory_grows", {kNoGrowth}, {}},
    {"draws_follow_seed", {kSeed}, {kOwnMoves, kEnds}},
    {"trail_in_the_fight", {kTrail}, {kOwnMoves, kEnds}},
    {"copy_too_long", {kFenced}, {}},
};

// What a player did since the port started. `direct` is the one the others are compared with.
constexpr const char* kHistories[] = {"direct", "arcade", "evil-first", "violent-training", "styles", "swapped", "fragmented",
                                     "other-seed", "old-trail", "guarded"};

constexpr uint16_t kLightPunch = 0x10, kHeavyPunch = 0x40;
constexpr uint32_t kY = 0xC, kFullMeter = 0x30, kWalkRow = 0x30;
constexpr uint32_t kTrailOn = 0x2B5, kTrails = 0x83C19D20, kTrailBytes = 96, kTrailEntryBytes = 8;  // x, y, picture
constexpr uint32_t kSelectSeed = 0x83BEA670;
constexpr uint32_t kSeeds[] = {1, 0x5EED1234};
constexpr int kFrames = 780, kFramesAfterTheEnd = 30, kWeakAt = 600, kEveryPeriod = 6, kWrongFrames = 4;

// The two ranges of a fight the game's own checksum covers.
constexpr uint32_t kCompared[][2] = {{0, 1638}, {0x700, 0xD00}};

struct Pair {
  uint8_t left, right;
};
constexpr Pair kPairs[] = {{kEvilRyu, kViolentKen}, {kViolentKen, kEvilRyu}, {kEvilRyu, kEvilRyu}, {kViolentKen, kViolentKen},
                           {kEvilRyu, kRyu},        {kChunLi, kViolentKen},  {kAkuma, kEvilRyu},   {kKen, kDhalsim}};

const FightBuild* g_build = nullptr;
fs::path g_source;
std::string g_history;
bool g_print = false;
std::ofstream g_trace;
int g_ends = 0;
int g_trails = 0;  // drawn
int g_loads = 0;
int g_moves_lost[2] = {};  // of Evil Ryu, of Violent Ken
std::string g_first_loss;
std::array<std::set<character::HostMoveKind>, 2> g_moves;  // by fighter: Evil Ryu, Violent Ken

uint64_t Hash(const uint8_t* bytes, size_t count, uint64_t hash = 0xCBF29CE484222325u) {
  for (size_t i = 0; i < count; ++i) hash = (hash ^ bytes[i]) * 0x100000001B3u;
  return hash;
}

using Pads = std::vector<uint16_t>;

void Hold(Pads& pads, uint16_t pad, int frames) { pads.insert(pads.end(), size_t(frames), pad); }

// Seen from the left side, where right is ahead.
Pads Teleport(uint16_t buttons) {
  Pads pads;
  Hold(pads, kRight, 3), Hold(pads, kDown, 3), Hold(pads, kDown | kRight, 2), Hold(pads, uint16_t(kDown | kRight | buttons), 3);
  return pads;
}

Pads MovesOf(uint8_t fighter) {
  Pads pads;
  const auto add = [&pads](const Pads& more) {
    pads.insert(pads.end(), more.begin(), more.end());
    Hold(pads, 0, 70);
  };
  if (fighter == kEvilRyu) {
    add(Teleport(character::kAllPunches));
    add({kLightPunch, 0, kLightPunch, 0, kRight, uint16_t(kRight | character::kLightKick), 0, kHeavyPunch});
    add({kRight, uint16_t(kRight | character::kMediumKick), kRight});
    add(Teleport(character::kAllKicks));
  } else if (fighter == kViolentKen) {
    add(Teleport(character::kHeavyKick));
    add({kRight, uint16_t(kRight | character::kMediumKick), kRight});
    add({kDown, kDown, kDown | kRight, kDown | kRight, kRight, kRight, kDown, kDown, kDown | kRight, kDown | kRight, kRight,
         uint16_t(kRight | character::kLightKick)});
    add(Teleport(character::kLightKick));
  }
  return pads;
}

// The moves above, then any direction and button; the second side starts later, so that both get theirs out.
Pads ScriptOf(uint8_t fighter, int side, uint32_t seed) {
  Pads pads;
  Hold(pads, 0, side * 35);
  const Pads moves = MovesOf(fighter);
  pads.insert(pads.end(), moves.begin(), moves.end());
  constexpr uint16_t kDirections[] = {0, kRight, kLeft, kDown, kUp, kDown | kRight, kDown | kLeft, kUp | kRight};
  constexpr uint16_t kButtons[] = {0x10, 0x20, 0x40, 0x100, 0x200, 0x400, 0x70, 0};
  std::minstd_rand random(seed);
  while (pads.size() < size_t(kFrames)) {
    const uint16_t direction = kDirections[random() >> 8 & 7], button = kButtons[random() >> 8 & 7];
    Hold(pads, direction, 3), Hold(pads, uint16_t(direction | button), 2);
  }
  if (side == 1) std::ranges::transform(pads, pads.begin(), MirroredPad);
  return pads;
}

class Fight : public FightArena {
 public:
  Fight(PPCContext& guest_ctx, uint8_t* guest_base) : FightArena{*g_build, guest_ctx, guest_base} {}

  bool Begin(const Pair& pair, uint8_t style, uint8_t mode, bool rematch = false) {
    if (rematch) {
      for (uint32_t word = 0; word < 12; ++word) Half(block + word * 2, 0);
      for (int side = 0; side < 2; ++side) Word(Fighter(side) + character::kFighterPadOffset, 0);
    } else {
      Restart();
    }
    pair_ = pair;
    where_ = std::string(style == kClassic ? "Classic " : "Remix ") + std::to_string(pair.left) + " against " +
             std::to_string(pair.right) + (rematch ? ", rematch" : "");
    character::ResetIdentities();
    character::ResetHostSelect(character::GlobalUltraNavigation(), character::GlobalHostMoves());
    const uint8_t fighters[] = {pair.left, pair.right};
    // Through the Character Select's own state, which a loaded frame restores the identities from.
    for (int side = 0; side < 2; ++side) {
      character::UltraNavigation& ultra = character::GlobalUltraNavigation();
      if (fighters[side] == kEvilRyu) ultra.Select(side, character::FighterIdentity::kEvilRyu);
      if (fighters[side] == kViolentKen) ultra.Select(side, character::FighterIdentity::kViolentKen);
    }
    Word(fight.game_state, block);
    Byte(fight.style, style);
    Byte(fight.mode, mode);
    const uint32_t seed = kSeeds[g_history == "other-seed"];
    Word(kSelectSeed + fight.shift, seed);
    Call(fight.seed, {seed, 0, 0});
    Byte(block + kSidesInPlay, 3);
    Byte(block + kDifficulty, 3);
    Byte(block + character::kGameAttractOffset, 0);
    for (int side = 0; side < 2; ++side) {
      Byte(Fighter(side) + kSide, uint8_t(side));
      Byte(Fighter(side) + kCharacter, Seat(fighters[side]));
      Byte(Fighter(side) + kHumanFlag, 1);
      Byte(Fighter(side) + kJoined, 1);
      Half(Fighter(side) + kOpponent, uint16_t(kFighterBlock[1 - side]));
      Byte(Fighter(side) + kHidden, fighters[side] == kAkuma);
    }
    LoadFighters();
    Call(fight.enter_fight);
    for (int side = 0; side < 2; ++side) {
      if (fighters[side] == kAkuma) SeatAkuma(side);
    }
    Half(block + kSubPhase, 4);
    Call(fight.step);
    const bool ready = StartRound(1);
    Expect(ready, kSetup, where_ + ": a round that starts");
    for (int side = 0; side < 2; ++side) {
      Byte(Fighter(side) + kMeter, kFullMeter);
      pads_[size_t(side)] = ScriptOf(fighters[side], side, uint32_t(style * 2 + side + 1));
    }
    MakeRollback();
    return ready;
  }

  // The frames of a round up to its end, a line of the trace for each. With `rollback`, wrong frames come first and are
  // taken back, as after a wrong guess about the other player.
  // Returns how many frames it played.
  int Play(bool rollback, bool traced) {
    int after_the_end = 0, frame = 0;
    uint64_t whole_fight = 0xCBF29CE484222325u;
    for (; frame < kFrames && after_the_end < kFramesAfterTheEnd; ++frame) {
      if (frame == kWeakAt) {
        for (int side = 0; side < 2; ++side) {
          Half(Fighter(side) + kHealth, 1);
          Half(Fighter(side) + kX, uint16_t(side == 0 ? 620 : 660));
        }
      }
      if (rollback && frame % kEveryPeriod == 0) GuessWrong(frame);
      if (g_history == "old-trail") MoveTrails();
      Step(pads_[0][size_t(frame)], pads_[1][size_t(frame)]);
      // This arena runs no round flow, so a knockout may leave the phase as it was.
      const bool knockout = int16_t(Half(Fighter(0) + kHealth)) < 0 || int16_t(Half(Fighter(1) + kHealth)) < 0;
      after_the_end += knockout || Half(block + kFightPhase) != kFighting;
      SeeMoves(frame);
      if (!traced && !g_print) continue;
      const std::string line = Line();
      whole_fight = Hash(reinterpret_cast<const uint8_t*>(line.data()), line.size(), whole_fight);
      if (traced) g_trace << where_ << " frame " << frame << '\t' << line << '\t' << (rollback ? 0 : WholeHash()) << '\n';
    }
    g_ends += after_the_end > 0;
    if (g_print) std::printf("%s: %016llx\n", where_.c_str(), static_cast<unsigned long long>(whole_fight));
    return frame;
  }

 private:
  template <typename Work>
  auto OnOwnStack(Work&& work) const {
    const PPCContext saved = ctx;
    ctx.r1.u32 -= 0x200;
    const auto result = work();
    ctx = saved;
    return result;
  }

  void Step(uint16_t left, uint16_t right) const {
    Half(block + kPadWord[0], left);
    Half(block + kPadWord[1], right);
    Call(fight.step);
  }

  // Leaves the pictures alone: a drawing reads through their addresses.
  void MoveTrails() const {
    for (uint32_t at = 0; at < 2 * kTrailBytes; at += kTrailEntryBytes) {
      const uint32_t entry = kTrails + fight.shift + at;
      Half(entry, uint16_t(Half(entry) ^ 0x155));
      Half(entry + 2, uint16_t(Half(entry + 2) ^ 0x2A));
    }
  }

  void GuessWrong(int frame) const {
    std::vector<uint8_t> moment;
    // Byte for byte, padding included, as a saved frame keeps them.
    uint8_t bytes[character::HostMoves::kBytes];
    character::GlobalHostMoves().Save(bytes);
    character::HostMoves moves;
    moves.Load(bytes);
    Expect(OnOwnStack([&] { return game_->Save(moment); }), kSetup, where_ + ": a saved frame");
    ssf2t::netplay::SetSuppressEffects(true);
    for (int i = 0; i < kWrongFrames; ++i) {
      const auto at = size_t((frame + 97 + i * 31) % kFrames);
      Step(pads_[1][at], pads_[0][at]);
    }
    ssf2t::netplay::SetSuppressEffects(false);
    Expect(OnOwnStack([&] { return game_->Load(moment); }), kSetup, where_ + ": a loaded frame");
    ++g_loads;
    CheckRestored(moves, frame);
  }

  // Before anything reads it: a fighter in one of the port's moves with no record of it sends the game to a bad address.
  // What a load left out is put back once it is reported, so the fight can be played to its end.
  void CheckRestored(const character::HostMoves& saved, int frame) const {
    character::HostMoves& loaded = character::GlobalHostMoves();
    uint8_t wanted[character::HostMoves::kBytes], got[character::HostMoves::kBytes];
    saved.Save(wanted);
    loaded.Save(got);
    if (std::memcmp(wanted, got, sizeof wanted) == 0) return;
    Expect(false, kPortRestored, where_ + " frame " + std::to_string(frame));
    for (int side = 0; side < 2; ++side) {
      const character::HostMove &was = saved.For(side), &is = loaded.For(side);
      if (was.kind == is.kind && was.phase == is.phase && was.variant == is.variant && was.tail == is.tail &&
          was.ticks == is.ticks) {
        continue;
      }
      const bool evil = (side == 0 ? pair_.left : pair_.right) == kEvilRyu;
      ++g_moves_lost[evil ? 0 : 1];
      char text[256];
      std::snprintf(text, sizeof text, "%s frame %d side %d %s: saved move %d.%d.%u, loaded %d.%d.%u", where_.c_str(), frame,
                    side + 1, evil ? "Evil Ryu" : "Violent Ken", int(was.kind), int(was.phase), was.ticks, int(is.kind),
                    int(is.phase), is.ticks);
      if (g_first_loss.empty()) g_first_loss = text;
      Expect(false, kMovesRestored, text);
    }
    loaded.Load(wanted);
  }

  void SeeMoves(int frame) const {
    const uint8_t fighters[] = {pair_.left, pair_.right};
    for (int side = 0; side < 2; ++side) {
      const bool evil = fighters[side] == kEvilRyu;
      if (!evil && fighters[side] != kViolentKen) continue;
      const character::HostMove& move = character::GlobalHostMoves().For(side);
      if (move.kind != character::HostMoveKind::kNone) g_moves[evil ? 0 : 1].insert(move.kind);
      if (frame != 5 || g_history.starts_with("occupied")) continue;
      const uint32_t own = 0x3FF00000u + uint32_t(side) * UltraMoveMemory::kSideBytes;
      const uint32_t boxes = own + (evil ? UltraMoveMemory::kEvilPack : UltraMoveMemory::kViolentPack);
      const uint32_t walk = own + (evil ? UltraMoveMemory::kEvilWalk : UltraMoveMemory::kViolentWalk);
      Expect(Word(Fighter(side) + kBoxes) == boxes && Word(Fighter(side) + kWalkRow) == walk, kOwnPlace,
             where_ + ", side " + std::to_string(side + 1));
    }
  }

  // The compared state, then what helps to read a difference: the game's checksum, places, health, round and moves.
  std::string Line() const {
    uint64_t compared = 0xCBF29CE484222325u;
    for (const auto& [from, to] : kCompared) compared = Hash(At(block + from), to - from, compared);
    const uint32_t rng = g_build == &kFightBase013 ? ssf2t::netplay::Base013Netplay::kRngState
                                                   : ssf2t::netplay::TitleUpdate023Netplay::kRngState;
    const uint32_t checksum = OnOwnStack([&] { return game_->Checksum(); });
    char text[256];
    std::snprintf(text, sizeof text, "%016llx sum %08X rng %016llx phase %X", static_cast<unsigned long long>(compared),
                  checksum, static_cast<unsigned long long>(Hash(At(rng), ssf2t::netplay::kRngStateBytes)),
                  Half(block + kFightPhase));
    std::string line = text;
    for (int side = 0; side < 2; ++side) {
      const uint32_t fighter = Fighter(side);
      const character::HostMove& move = character::GlobalHostMoves().For(side);
      std::snprintf(text, sizeof text, " | x %d y %d health %d meter %u picture %08X boxes %08X walk %08X move %d.%d.%u",
                    int16_t(Half(fighter + kX)), int16_t(Half(fighter + kY)), int16_t(Half(fighter + kHealth)),
                    Byte(fighter + kMeter), Word(fighter + kAnimation), Word(fighter + kBoxes), Word(fighter + kWalkRow), int(move.kind),
                    int(move.phase), move.ticks);
      line += text;
    }
    return line;
  }

  uint64_t WholeHash() const {
    std::vector<uint8_t> moment;
    Expect(OnOwnStack([&] { return game_->Save(moment); }), kSetup, where_ + ": a saved frame");
    return Hash(moment.data(), std::min(moment.size(), size_t(ssf2t::netplay::kSimBlobSize)));
  }

  void MakeRollback() {
    if (Word(fight.boot_buffer) == 1) {  // no buffer yet since the game's boot
      Word(fight.boot_buffer, g_heap.next);
      g_heap.next += ssf2t::netplay::kArenaSaveSize;
    }
    if (g_build == &kFightBase013) {
      game_ = std::make_unique<ssf2t::netplay::GuestSimulation<ssf2t::netplay::Base013Netplay>>(
          ctx, base, ssf2t::netplay::GuestCalls{base013_sub_823E90C0, fight.step});
    } else {
      game_ = std::make_unique<ssf2t::netplay::GuestSimulation<ssf2t::netplay::TitleUpdate023Netplay>>(
          ctx, base, ssf2t::netplay::GuestCalls{tu023_sub_823E97F8, fight.step});
    }
  }

  Pair pair_{};
  std::string where_;
  std::array<Pads, 2> pads_;
  std::unique_ptr<ssf2t::netplay::Simulation> game_;
};

void Before(Fight& fight, const Pair& pair, uint8_t style, uint8_t mode) {
  if (fight.Begin(pair, style, mode)) fight.Play(false, false);
}

void FragmentSystemHeap() {
  auto& heap = REX_RUNTIME()->GetGuestHeap();
  std::vector<uint32_t> blocks;
  for (uint32_t i = 0; i < 64; ++i) blocks.push_back(heap.SystemHeapAlloc(0x1000 * (1 + i * 7 % 13)));
  for (size_t i = 0; i < blocks.size(); i += 3) heap.SystemHeapFree(blocks[i]);
}

void PlayHistory(Fight& fight) {
  if (g_history == "arcade") {
    Before(fight, {kRyu, kGuile}, kRemix, kArcade);
    Before(fight, {kKen, kZangief}, kClassic, kArcade);
  } else if (g_history == "evil-first") {
    Before(fight, {kChunLi, kEvilRyu}, kRemix, kLocalMatch);
    Before(fight, {kEvilRyu, kKen}, kClassic, kArcade);
  } else if (g_history == "violent-training") {
    Before(fight, {kGuile, kViolentKen}, kRemix, kTraining);
    Before(fight, {kRyu, kTHawk}, kRemix, kLocalMatch);
  } else if (g_history == "styles") {
    for (const uint8_t style : {kClassic, kRemix, kClassic}) Before(fight, {kViolentKen, kEvilRyu}, style, kLocalMatch);
  } else if (g_history == "swapped") {
    Before(fight, {kViolentKen, kEvilRyu}, kRemix, kLocalMatch);
    Before(fight, {kEvilRyu, kViolentKen}, kClassic, kTraining);
  } else if (g_history == "fragmented") {
    FragmentSystemHeap();
  }
}

constexpr uint32_t kMarkedBytes = 0x1000;

// A page that belongs to somebody else, full of a mark.
bool TakePage(Fight& fight, uint32_t place) {
  using namespace rex::kernel;
  BaseHeap* heap = ThreadState::Get()->GetAddressSpace()->LookupHeap(place);
  const bool taken = heap && heap->AllocFixed(place, kMarkedBytes, kMarkedBytes, kMemoryAllocationReserve | kMemoryAllocationCommit,
                                              kMemoryProtectRead | kMemoryProtectWrite);
  Expect(taken, kSetup, "memory taken before the fight");
  if (taken) std::fill_n(fight.At(place), kMarkedBytes, uint8_t(0x5A));
  return taken;
}

bool Untouched(Fight& fight, uint32_t place) {
  return std::all_of(fight.At(place), fight.At(place) + kMarkedBytes, [](uint8_t byte) { return byte == 0x5A; });
}

// The port's own place for the copies, its first page or its last one, already belongs to somebody else.
void PlayWithTakenMemory(Fight& fight) {
  const uint32_t place = g_history == "occupied" ? UltraMoveMemory::kBase
                                                 : UltraMoveMemory::kBase + UltraMoveMemory::kBytes - kMarkedBytes;
  if (!TakePage(fight, place)) return;
  Before(fight, {kEvilRyu, kViolentKen}, kRemix, kOnline);
  Expect(Untouched(fight, place), kTaken, "Evil Ryu against Violent Ken");
  Expect(character::UltraMoveMemoryRefused(), kWithdrawn, "after the first fight");
}

constexpr uint32_t kFences[] = {UltraMoveMemory::kBase - kMarkedBytes, UltraMoveMemory::kBase + UltraMoveMemory::kBytes};

// Where the system heap puts one more page: further on once something kept memory.
uint32_t NextFreePage() {
  auto& heap = REX_RUNTIME()->GetGuestHeap();
  const uint32_t page = heap.SystemHeapAlloc(0x1000);
  heap.SystemHeapFree(page);
  return page;
}

// The cost of a simulated frame with and without the extra fighters, for reading only: no check depends on a time.
void MeasureWork(Fight& fight) {
  constexpr int kSamples = 5;
  constexpr Pair kMeasured[] = {{kRyu, kKen}, {kEvilRyu, kViolentKen}};
  for (const Pair& pair : kMeasured) Before(fight, pair, kRemix, kOnline);
  const uint32_t page = NextFreePage();
  std::array<std::vector<double>, 2> times;
  for (int sample = 0; sample < kSamples; ++sample) {
    for (size_t i = 0; i < std::size(kMeasured); ++i) {
      if (!fight.Begin(kMeasured[i], kRemix, kOnline)) return;
      const auto began = std::chrono::steady_clock::now();
      const int frames = fight.Play(false, false);
      const std::chrono::duration<double, std::micro> took = std::chrono::steady_clock::now() - began;
      times[i].push_back(took.count() / frames);
    }
  }
  for (std::vector<double>& each : times) std::ranges::sort(each);
  const double without = times[0][kSamples / 2], with = times[1][kSamples / 2];
  char text[200];
  std::snprintf(text, sizeof text, "median of %d fights: %.2f us a frame for Ryu against Ken, %.2f us for Evil Ryu against Violent Ken (%.2fx)",
                kSamples, without, with, with / without);
  g_trace << text << '\n';
  Expect(NextFreePage() == page, kNoGrowth, "after " + std::to_string(kSamples) + " more fights");
}

REX_FUNC(HarnessEntry) {
  Fight fight{ctx, base};
  const bool ready = fight.Boot();
  Expect(ready, kSetup, "the game's boot");
  if (!ready) return;
  if (g_history.starts_with("occupied")) return PlayWithTakenMemory(fight);
  if (g_history == "work") return MeasureWork(fight);
  PlayHistory(fight);
  const bool guarded = g_history == "guarded";
  for (const uint32_t fence : kFences) {
    if (guarded && !TakePage(fight, fence)) return;
  }
  g_moves = {};
  g_ends = 0;
  const bool rollback = g_history == "rollback";
  int fights = 0;
  for (const uint8_t style : {kRemix, kClassic}) {
    for (const Pair& pair : kPairs) {
      for (const bool rematch : {false, true}) {
        if (!fight.Begin(pair, style, kOnline, rematch)) return;
        fight.Play(rollback, !g_print);
        ++fights;
      }
    }
  }
  for (const uint32_t fence : kFences) Expect(!guarded || Untouched(fight, fence), kFenced, fence < UltraMoveMemory::kBase ? "before them" : "after them");
  std::printf("%d trails drawn\n", g_trails);
  using Kind = character::HostMoveKind;
  Expect(g_moves[0].contains(Kind::kTeleport), kOwnMoves, "Evil Ryu");
  Expect(g_moves[1].contains(Kind::kRasetsu), kOwnMoves, "Violent Ken");
  Expect(g_ends > fights / 4, kEnds, std::to_string(g_ends) + " of " + std::to_string(fights));
}

// The game's own random draw. With the defect it no longer knows that the match is online.
void Draw(PPCContext& ctx, uint8_t* base, PPCFunc* original) {
  uint8_t& mode = base[g_build->mode];
  const uint8_t online = mode;
  if (DEFECT(draws_follow_seed)) mode = 0;
  original(ctx, base);
  mode = online;
}

// The game's own drawing of the trails. With the defect a fighter's meter depends on his.
void DrawTrail(PPCContext& ctx, uint8_t* base, PPCFunc* original) {
  original(ctx, base);
  const uint32_t block = ssf2t::LoadBE32(base, g_build->block);
  for (uint32_t side = 0; side < 2; ++side) {
    uint8_t* fighter = ssf2t::GuestHost(base, block + kFighterBlock[side]);
    if (fighter[kTrailOn] == 0) continue;
    ++g_trails;
    if (!DEFECT(trail_in_the_fight)) continue;
    // Every entry, as the game writes the newest one again each frame.
    uint32_t sum = 0;
    for (uint32_t at = 1; at < kTrailBytes; at += kTrailEntryBytes) sum += base[kTrails + g_build->shift + side * kTrailBytes + at];
    fighter[kMeter] = sum & 0x1F;
  }
}

std::string g_run;  // the run that started the sessions

fs::path TemporaryFolder(const std::string& image) {
  return rex::platform::GetExecutableFolder() / "secret-determinism-tmp" / image / g_run;
}

bool ReadImage(const std::string& image) {
  if (image == "base013") g_build = &kFightBase013;
  if (image == "tu023") g_build = &kFightTitleUpdate023;
  return g_build != nullptr;
}

int PlayInThisProcess(const std::string& image, const std::string& name) {
  character::SetViolentKenDirectory(g_source / "assets/characters");
  character::InstallHostRollback();
  FailIfStuck(std::chrono::seconds(400));
  HeadlessApp app(("ssf2t_secret_determinism_tests-" + image + "-" + name).c_str());
  if (!app.Start() || !rex::ppc::AddRecompiledCode(REX_RECOMPILED_CODE())) return SetupFailed("runtime modules");
  const fs::path install = TemporaryFolder(image) / name;
  if (!MakeInstall(g_source / "game/extracted", install, g_build == &kFightTitleUpdate023)) {
    return SetupFailed("a copy of the game's executable");
  }
  if (!RunHarness(g_build->guest, HarnessEntry, install)) return SetupFailed("the title did not load");
  if (app.Shutdown() != 0) return SetupFailed("the app did not shut down cleanly");
  std::error_code ec;
  fs::remove_all(install, ec);
  return 0;
}

struct Session {
  std::string name;  // the history, and the defect in place
  ChildResult result;
  std::vector<std::string> lines, failed;
  bool ended = false;
  int loads = 0, moves_lost[2] = {};
  std::string first_loss;
};

fs::path TraceOf(const std::string& image, const std::string& name) { return TemporaryFolder(image) / (name + ".txt"); }

// A session writes its trace and the checks that failed in it; the lines of the failures start with "FAIL ".
int PlaySession(const std::string& image, const std::string& name) {
  const size_t plus = name.find('+');
  g_history = name.substr(0, plus);
  static std::string defect;
  if (plus != std::string::npos) defect = name.substr(plus + 1);
  g_defect = defect;
  g_trace.open(TraceOf(image, name), std::ios::binary | std::ios::trunc);
  const int code = PlayInThisProcess(image, name);
  g_trace << "ROLLBACK " << g_loads << ' ' << g_moves_lost[0] << ' ' << g_moves_lost[1] << '\n';
  if (!g_first_loss.empty()) g_trace << "FIRST " << g_first_loss << '\n';
  for (const std::string& what : g_failed) g_trace << "FAIL " << what << '\n';
  g_trace << "end\n";
  g_trace.close();
  return code;
}

// Every session of a round of checks, a few at a time.
std::vector<Session> PlaySessions(const std::string& self, const std::string& image, const std::string& defect,
                                  const std::vector<std::string>& histories) {
  std::vector<Session> sessions;
  for (const std::string& history : histories) sessions.push_back({history + (defect.empty() ? "" : "+" + defect), {}, {}, {}});
  constexpr size_t kAtOnce = 3;
  for (size_t first = 0; first < sessions.size(); first += kAtOnce) {
    std::vector<std::thread> threads;
    for (size_t i = first; i < std::min(first + kAtOnce, sessions.size()); ++i) {
      threads.emplace_back([&, i] {
        const std::string mode = "session:" + g_run + ":" + image + ":" + sessions[i].name;
        sessions[i].result = RunChildProcess(self.c_str(), mode.c_str(), std::chrono::seconds(420));
      });
    }
    for (std::thread& thread : threads) thread.join();
  }
  for (Session& session : sessions) {
    std::ifstream in(TraceOf(image, session.name), std::ios::binary);
    for (std::string line; std::getline(in, line);) {
      if (line.starts_with("FAIL ")) session.failed.push_back(line.substr(5));
      else if (line == "end") session.ended = true;
      else if (line.starts_with("ROLLBACK ")) std::istringstream(line.substr(9)) >> session.loads >> session.moves_lost[0] >> session.moves_lost[1];
      else if (line.starts_with("FIRST ")) session.first_loss = line.substr(6);
      else session.lines.push_back(line);
    }
    Expect(session.result.Exited(0) && session.ended, kSetup, session.name + ": " + session.result.Describe());
  }
  return sessions;
}

// The first frame where two traces part, on the columns from the first tab to the last, or on the last one.
// The generator behind the draws keeps the seed online too, though every draw is replaced: `drawn` leaves it out.
void Compare(const Session& wanted, const Session& got, bool whole, const char* check, bool drawn = false) {
  const auto part = [whole, drawn](const std::string& line) {
    const size_t first = line.find('\t'), last = line.rfind('\t');
    if (first == std::string::npos) return line;
    std::string text = whole ? line.substr(last + 1) : line.substr(0, last).substr(first + 1);
    // A session that stopped may leave half a line.
    const size_t rng = text.find(" rng "), phase = text.find(" phase ");
    if (drawn && rng != std::string::npos && phase != std::string::npos) text.erase(rng, phase - rng);
    return text;
  };
  std::string where = got.name;
  bool same = !wanted.lines.empty() && wanted.lines.size() == got.lines.size();
  if (!same) where += ": " + std::to_string(got.lines.size()) + " frames, wanted " + std::to_string(wanted.lines.size());
  for (size_t i = 0; i < std::min(wanted.lines.size(), got.lines.size()); ++i) {
    if (part(wanted.lines[i]) == part(got.lines[i])) continue;
    where += ": " + got.lines[i] + "\n    wanted " + wanted.lines[i];
    same = false;
    break;
  }
  Expect(same, check, where);
}

// The session that takes frames back is judged on its own evidence: a crash or a missing frame proves nothing.
void JudgeRollback(const std::string& image, const Session& direct, const Session& rollback, bool defect) {
  const RollbackEvidence evidence{rollback.result,      rollback.ended && direct.ended, int(direct.lines.size()),
                                  int(rollback.lines.size()), rollback.loads,           rollback.moves_lost[0],
                                  rollback.moves_lost[1], rollback.failed};
  const std::string rejected = RejectRollbackEvidence(evidence, defect);
  Expect(rejected.empty(), kRollbackProof, rejected);
#if defined(_WIN32)
  constexpr char kPlatform[] = "Windows";
#else
  constexpr char kPlatform[] = "Linux";
#endif
  std::printf("%s %s %s: %d of %d frames, %d taken back, moves lost: Evil Ryu %d, Violent Ken %d, end: %s\n", kPlatform,
              image.c_str(), defect ? "with the defect" : "healthy", evidence.frames, evidence.expected_frames, evidence.loads,
              evidence.evil_moves_lost, evidence.violent_moves_lost, rollback.result.Describe().c_str());
  if (!rollback.first_loss.empty()) std::printf("  first: %s\n", rollback.first_loss.c_str());
  std::printf("  evidence: %s\n", rejected.empty() ? "accepted" : ("rejected, " + rejected).c_str());
}

// All the checks, or the ones the defect `scope` breaks; `with_it` puts that defect in place.
void RunChecks(const std::string& self, const std::string& image, const std::string& scope, bool with_it, bool work) {
  std::vector<std::string> histories;
  if (work) histories.push_back("work");
  const auto needs = [&](const char* name) { return !work && (scope.empty() || scope == name); };
  if (scope == "addresses_from_heap") histories = {"direct", "evil-first", "swapped"};
  else if (scope == "draws_follow_seed") histories = {"direct", "other-seed"};
  else if (scope == "trail_in_the_fight") histories = {"direct", "old-trail"};
  else if (scope == "copy_too_long") histories = {"guarded"};
  else if (needs("addresses_from_heap")) histories.assign(std::begin(kHistories), std::end(kHistories));
  if (needs("rollback_forgets_moves")) {
    if (histories.empty()) histories.push_back("direct");
    histories.push_back("rollback");
  }
  if (needs("taken_memory_overwritten")) histories.insert(histories.end(), {"occupied", "occupied-end"});
  const std::vector<Session> sessions = PlaySessions(self, image, with_it ? scope : "", histories);
  for (const Session& session : sessions) {
    for (const std::string& what : session.failed) Expect(false, what, session.name);
    if (&session == &sessions.front() || session.name.starts_with("occupied")) continue;
    if (session.name.starts_with("other-seed")) {
      Compare(sessions.front(), session, false, kSeed, true);
      continue;
    }
    if (session.name.starts_with("old-trail")) {
      Compare(sessions.front(), session, false, kTrail);
      continue;
    }
    const bool rollback = session.name.starts_with("rollback");
    if (rollback) JudgeRollback(image, sessions.front(), session, with_it);
    Compare(sessions.front(), session, false, rollback ? kReplay : kHistory);
    if (!rollback) Compare(sessions.front(), session, true, kWhole);
  }
  if (work && !sessions.front().lines.empty()) return void(std::printf("%s\n", sessions.front().lines.front().c_str()));
  std::printf("%zu sessions, %zu frames each\n", sessions.size(), sessions.front().lines.size());
}

}  // namespace

REX_HOOK_RAW(base013_sub_823E5040) { Draw(ctx, base, __imp__base013_sub_823E5040); }
REX_HOOK_RAW(tu023_sub_823E5718) { Draw(ctx, base, __imp__tu023_sub_823E5718); }
REX_HOOK_RAW(base013_sub_82354A10) { DrawTrail(ctx, base, __imp__base013_sub_82354A10); }
REX_HOOK_RAW(tu023_sub_82354960) { DrawTrail(ctx, base, __imp__tu023_sub_82354960); }

int main(int argc, char** argv) {
  NoCrashDialogs();
  g_source = SSF2T_SOURCE_DIR;
  const std::string first = argc > 1 ? argv[1] : "", option = argc > 2 ? argv[2] : "";
  if (first.starts_with("session:")) {
    const size_t at = first.find(':', 8) + 1, colon = first.find(':', at);
    g_run = first.substr(8, at - 9);
    const std::string image = first.substr(at, colon - at);
    return ReadImage(image) ? PlaySession(image, first.substr(colon + 1)) : 2;
  }
  const Case* known = nullptr;
#ifdef SSF2T_HAS_DEFECTS
  for (const Case& each : kDefects) {
    if (option == std::string("--defect=") + each.name) known = &each;
    if (option == std::string("--print=") + each.name) g_defect = each.name;
  }
#endif
  g_defective = !g_defect.empty();
  g_print = option == "--print" || g_defective;
  const bool work = option == "--work" || (known && std::string(known->name) == "memory_grows");
  if (!ReadImage(first) || argc > 3 || (argc > 2 && !known && !g_print && !work)) {
    std::printf("usage: %s base013|tu023 [--work | --print | --defect=<name> | --print=<name>], where <name> is one of:\n", argv[0]);
    for (const Case& each : kDefects) std::printf("  %s\n", each.name);
    return 2;
  }
  if (!GameFilesAreHere(g_source / "game/extracted", first == "tu023")) {
    std::printf("not run: the game files are not on this machine\n");
    return 77;
  }
  g_run = RunTag();
  if (g_print) {
    g_history = "direct";
    const int code = PlayInThisProcess(first, "print");
    return code != 0 ? code : g_failures == 0 ? 0 : 1;
  }

  std::error_code ec;
  fs::create_directories(TemporaryFolder(first), ec);
  const std::string self = argv[0];
  RunChecks(self, first, known ? known->name : "", false, work);
  std::printf("%s: %d checks, %d failures\n", first.c_str(), g_checks, g_failures);
  if (!known) return g_failures == 0 ? 0 : 1;
  if (g_failures != 0) return SetupFailed("the checks fail without the defect, so it proves nothing");

  std::printf("with the defect\n");
  g_defective = true;
  RunChecks(self, first, known->name, true, work);
  const auto lists = [](const std::vector<const char*>& list, const std::string& what) {
    return std::ranges::any_of(list, [&what](const char* each) { return what == each; });
  };
  const bool caught = std::ranges::all_of(known->caught, [](const char* what) { return g_failed.contains(what); });
  const bool only = std::ranges::all_of(g_failed, [&](const std::string& what) {
    return lists(known->caught, what) || lists(known->also, what);
  });
  std::printf("%s\n", !caught ? "the defect went unnoticed" : !only ? "the defect broke more than it should" : "the defect is detected");
  return caught && only ? 0 : 1;
}
