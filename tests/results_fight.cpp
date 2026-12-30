// The last round of an online match, fought by the game: both players have won one, and the pads or the clock decide it.
// No other player is there; what the rollback does with a result is in fight_match.mjs.

#include "results_fight.h"

#include <array>
#include <cstring>
#include <memory>
#include <span>
#include <utility>
#include <vector>

#define SSF2T_ARENA_GAME_HEAP
#define SSF2T_ARENA_WITH_MENUS
#include "fight_arena.h"
#include "fight_tasks.h"
#include "match_end_fade.h"
#include "netplay/fight_snapshot.h"
#include "netplay/guest_netplay.h"
#include "netplay/guest_simulation.h"

LEFT_OUT(base013_sub_8225D608)  // the drawing at the end of a frame
LEFT_OUT(base013_sub_821DB230)
LEFT_OUT(base013_sub_823773B8)  // the queue of sounds
LEFT_OUT(tu023_sub_8225D700)
LEFT_OUT(tu023_sub_821DB8A0)
LEFT_OUT(tu023_sub_82377488)

REX_EXTERN(base013_sub_821D1BF8);
REX_EXTERN(base013_sub_823E90C0);
REX_EXTERN(tu023_sub_821D1D18);
REX_EXTERN(tu023_sub_823E97F8);

namespace {
bool g_fade_kept = false;  // a rollback leaves the fade where it is, as before the port saved it
}  // namespace

// The port's answer, as in netplay_hook.cpp.
#define EFFECTS_GATE(Image, gate, fade)                                                             \
  REX_EXTERN(__imp__##gate);                                                                        \
  REX_HOOK_RAW(gate) {                                                                              \
    if (g_fade_kept && ssf2t::netplay::SuppressEffects()) ctx.r3.u64 = 0;                           \
    else if (!ssf2t::netplay::AnswerReplayedEffects<ssf2t::netplay::Image>(ctx, base, fade)) __imp__##gate(ctx, base); \
  }
EFFECTS_GATE(Base013Netplay, base013_sub_8241CC48, base013_sub_821D1BF8)
EFFECTS_GATE(TitleUpdate023Netplay, tu023_sub_8241D320, tu023_sub_821D1D18)

namespace ssf2t::test {
namespace {

namespace work = ssf2t::fight_work;

constexpr uint32_t kClock = 1408, kClockTicks = 1409;
constexpr uint32_t kSettled = 0x1A0;  // of a fighter: he has finished falling, or his pose
constexpr uint16_t kWinnerScreen = 8, kMatchOverPhase = 18;
constexpr uint32_t kFadeDone = 1664, kFadeHolds = 1639;
constexpr int kDepth = int(netplay::kMaxRollback);
constexpr uint16_t kHeavyPunch = 0x40;
constexpr int kTryFrames = 120, kFallFrames = 90, kMostFrames = 2400;
constexpr Input kFireball[] = {{0, 10}, {kDown, 3}, {kDown | kRight, 3}, {kRight, 2}, {kRight | kHeavyPunch, 3}};

std::unique_ptr<FightArena> g_arena;
std::vector<uint8_t> g_fresh_block;

// The fight as the rollback of an online match runs it.
struct Rollback {
  std::unique_ptr<netplay::Simulation> game;
  void (*frame)(netplay::Simulation& game, bool replay) = nullptr;
  uint32_t fade = 0, tasks = 0, state_function = 0;
};
Rollback g_rollback;
std::vector<std::vector<uint8_t>> g_moments;  // the frames of the end that a rollback can still take back

template <typename G>
Rollback RollbackOf(const FightArena& arena, PPCFunc* callback) {
  return {std::make_unique<netplay::GuestSimulation<G>>(arena.ctx, arena.base, netplay::GuestCalls{callback, arena.fight.step},
                                                        netplay::FrameKind::kRollbackFrame),
          [](netplay::Simulation& game, bool replay) { static_cast<netplay::GuestSimulation<G>&>(game).Step(replay); }, G::kFadeState,
          G::kTaskState, G::kStateFunction};
}

// Below the stack of the menus that called.
template <typename Work>
auto OnOwnStack(Work&& work) {
  PPCContext& ctx = g_arena->ctx;
  const PPCContext saved = ctx;
  ctx.r1.u32 -= 0x200;
  const auto result = work();
  ctx = saved;
  return result;
}

uint16_t PadAt(std::span<const Input> pads, int frame) {
  for (const Input& input : pads) {
    if (frame < input.frames) return input.pad;
    frame -= input.frames;
  }
  return 0;
}

void Frame(bool replay) {
  OnOwnStack([replay] { return g_rollback.frame(*g_rollback.game, replay), true; });
}

bool Boot(PPCContext& ctx, uint8_t* base, bool update) {
  g_arena.reset(new FightArena{update ? kFightTitleUpdate023 : kFightBase013, ctx, base});
  FightArena& arena = *g_arena;
  g_arena_runs = true;
  const bool booted = arena.Boot();
  if (booted) {
    const uint32_t before = arena.Word(arena.fight.game_state);
    arena.Word(arena.fight.game_state, arena.block);
    arena.LoadFighters();
    arena.Word(arena.fight.game_state, before);
    if (arena.Word(arena.fight.boot_buffer) == 1) {  // no buffer yet since the game's boot
      arena.Word(arena.fight.boot_buffer, g_heap.next);
      g_heap.next += netplay::kArenaSaveSize;
    }
    StartTasks(arena);
    g_rollback = update ? RollbackOf<netplay::TitleUpdate023Netplay>(arena, tu023_sub_823E97F8)
                        : RollbackOf<netplay::Base013Netplay>(arena, base013_sub_823E90C0);
    g_whole_frame = [] { Frame(false); };
    g_fresh_block.assign(arena.At(arena.block), arena.At(arena.block) + netplay::kArenaSaveSize);
  }
  g_arena_runs = g_fight = false;
  return booted;
}

void Leave() {
  g_arena_runs = g_fight = g_fight_runs = g_fade_kept = false;
  g_moments.clear();
}

// How far the end of the match is: what the frames after a match wait for.
std::array<uint16_t, 6> EndNow() {
  const FightArena& arena = *g_arena;
  return {arena.Half(arena.block + kSubPhase), arena.Half(arena.block + kFightPhase), arena.Half(arena.block + kFightStep),
          arena.Half(arena.block + work::kTimer), arena.Half(arena.block + kFadeDone), arena.Byte(arena.block + kFadeHolds)};
}

void EndFrame(EndDefect defect, bool replay) {
  if (defect == EndDefect::kWinnerStays) g_arena->Half(g_arena->block + kFadeDone, 0);
  Frame(replay);
}

bool GoBack(bool fade_kept) {
  const FightArena& arena = *g_arena;
  const std::vector<uint8_t> fade(arena.base + g_rollback.fade, arena.base + g_rollback.fade + netplay::kFadeStateBytes);
  const std::vector<uint8_t> tasks(arena.base + g_rollback.tasks, arena.base + g_rollback.tasks + netplay::kTaskStateBytes);
  if (!OnOwnStack([] { return g_rollback.game->Load(g_moments.front()); })) return false;
  if (fade_kept) {
    std::ranges::copy(fade, arena.base + g_rollback.fade);
    std::ranges::copy(tasks, arena.base + g_rollback.tasks);
  }
  return true;
}

// Every frame of the end is also played again: after the eighth, the deepest rollback takes all eight back.
bool Step(EndDefect defect) {
  const FightArena& arena = *g_arena;
  g_moments.emplace_back();
  if (!OnOwnStack([] { return g_rollback.game->Save(g_moments.back()); })) return false;
  EndFrame(defect, false);
  const bool left = arena.Word(g_rollback.state_function) == 0;  // and nothing takes that back
  if (left || g_moments.size() < size_t(kDepth)) return true;
  const auto before = EndNow();
  g_fade_kept = defect == EndDefect::kFadeKept;
  if (!GoBack(g_fade_kept)) return false;
  for (int i = 0; i < kDepth; ++i) EndFrame(defect, true);
  g_fade_kept = false;
  g_moments.clear();
  return EndNow() == before;
}

void Seat(const RealFight& fight) {
  const FightArena& arena = *g_arena;
  std::memcpy(arena.At(arena.block), g_fresh_block.data(), g_fresh_block.size());
  arena.Word(arena.fight.game_state, arena.block);
  EmptyTaskRequests(arena);
  arena.Call(arena.fight.seed, {1, 0, 0});
  arena.Byte(arena.fight.style, kRemix);
  arena.Byte(arena.fight.mode, kOnline);
  arena.Byte(arena.block + kSidesInPlay, 3);
  arena.Byte(arena.block + kDifficulty, 3);
  for (int side = 0; side < 2; ++side) {
    const uint32_t fighter = arena.Fighter(side);
    arena.Byte(fighter + kSide, uint8_t(side));
    arena.Byte(fighter + kCharacter, fight.seats[side]);
    arena.Byte(fighter + kHumanFlag, 1);
    arena.Byte(fighter + kJoined, 1);
    arena.Half(fighter + kOpponent, uint16_t(kFighterBlock[1 - side]));
    arena.Byte(fighter + kHidden, 0);
  }
  arena.Call(arena.fight.enter_fight);
  arena.Half(arena.block + kSubPhase, work::kFightScreen);
  Frame(false);
}

// Before each try: how far apart they stand, and how much of them is left.
void Place(const RealFight& fight) {
  const FightArena& arena = *g_arena;
  if (fight.end == FightEnd::kDoubleKnockout) {
    for (int side = 0; side < 2; ++side) arena.Half(arena.Fighter(side) + kHealth, uint16_t(-1));
    return;
  }
  const bool on_time = fight.end == FightEnd::kOnTime;
  for (int side = 0; side < 2; ++side) {
    arena.Half(arena.Fighter(side) + kX, uint16_t(side == 0 ? 580 : 700));
    arena.Half(arena.Fighter(side) + kHealth, uint16_t(side == fight.winner ? kFullHealth : on_time ? kFullHealth - 10 : 0));
  }
  if (on_time) arena.Byte(arena.block + kClock, 0), arena.Byte(arena.block + kClockTicks, 1);
}

bool Fight(const RealFight& fight) {
  const FightArena& arena = *g_arena;
  g_arena_runs = g_fight = g_fight_runs = true;
  g_moments.clear();
  Seat(fight);
  if (!TasksReady(arena) || !arena.StartRound(1)) return false;
  // One win each; a draw ends the match only in its last round.
  arena.Half(arena.block + netplay::kWinsToBeatOffset, 1);
  arena.Half(arena.block + work::kLastRound, 3);
  arena.Half(arena.block + work::kRound, uint16_t(fight.end == FightEnd::kDoubleKnockout ? 3 : 2));
  for (int side = 0; side < 2; ++side) {
    arena.Byte(arena.Fighter(side) + netplay::kRoundWinsOffset, 1);
    arena.Byte(arena.Fighter(side) + kSettled, 0);
  }
  int decided = 0;
  for (int frame = 0; frame < kMostFrames; ++frame) {
    const bool fighting = arena.Byte(arena.block + work::kRoundWinner) == 0;
    if (fighting && frame % kTryFrames == 0) Place(fight);
    for (int side = 0; side < 2; ++side) {
      const bool attacks = fighting && fight.end == FightEnd::kKnockout && side == fight.winner;
      const uint16_t pad = attacks ? PadAt(kFireball, frame % kTryFrames) : 0;
      arena.Half(arena.block + kPadWord[side], side == 0 ? pad : MirroredPad(pad));
    }
    if (!fighting && ++decided >= kFallFrames && arena.Half(arena.block + kFightPhase) == kFighting) {
      for (int side = 0; side < 2; ++side) arena.Byte(arena.Fighter(side) + kSettled, 1);
    }
    Frame(false);
    // Only a match nobody won goes to a screen of its own; a winner is shown in the fight's.
    if (arena.Half(arena.block + kSubPhase) == kWinnerScreen || arena.Half(arena.block + kFightPhase) == kMatchOverPhase) return true;
  }
  return false;
}

constexpr FightEngine kEngine{Boot, Fight, Step, Leave};
[[maybe_unused]] const bool g_linked = (g_fight_engine = &kEngine, true);

}  // namespace
}  // namespace ssf2t::test
