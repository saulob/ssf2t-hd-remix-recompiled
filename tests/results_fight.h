#pragma once

// A match the game itself fights inside the menus of menu_engine_tests.cpp. Only a program with results_fight.cpp has it.

#include <cstdint>

#include <rex/ppc/recompiled_code.h>

namespace ssf2t::test {

enum class FightEnd { kKnockout, kOnTime, kDoubleKnockout };

struct RealFight {
  uint8_t seats[2];  // of the game's roster
  int winner;        // of a knockout, or on time
  FightEnd end;
};

// What goes wrong in the frames after the match, for a counterproof.
enum class EndDefect { kNone, kWinnerStays, kFadeKept };

struct FightEngine {
  bool (*boot)(PPCContext& ctx, uint8_t* base, bool update);
  bool (*fight)(const RealFight& fight);  // false when the match is never over
  bool (*step)(EndDefect defect);         // one more frame; false when a rollback does not come back to it
  void (*leave)();
};
inline const FightEngine* g_fight_engine = nullptr;

// While a fight ends, what draws and sounds in its last screens stays out.
inline bool g_fight_ends = false;
// The game itself fights: its tasks run, and nothing of a frame is drawn.
inline bool g_fight_runs = false;

}  // namespace ssf2t::test
