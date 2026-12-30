#pragma once

// The game's own tasks (fades, texts, the words of a winner) in a program that fights inside the menus. Its boot stops before
// the game starts them, and their requests are in the work block, which every fight writes over.

#include <cstdint>

#include "fight_arena.h"

REX_EXTERN(base013_sub_82252750);
REX_EXTERN(base013_sub_82379488);
REX_EXTERN(tu023_sub_82252798);
REX_EXTERN(tu023_sub_82379558);

namespace ssf2t::test {

inline constexpr uint32_t kTaskSlots = 0x83C13D44, kTaskSlotCount = 12;
inline constexpr uint32_t kLastTaskRequest = 256 + 63 * 4, kNoRequest = 0xFFFFFFFF;  // of the game's block

inline void StartTasks(const FightArena& arena) {
  arena.Call(arena.fight.guest == GuestVersion::kBase013 ? base013_sub_82252750 : tu023_sub_82252798);
}

inline void EmptyTaskRequests(const FightArena& arena) {
  arena.Call(arena.fight.guest == GuestVersion::kBase013 ? base013_sub_82379488 : tu023_sub_82379558);
}

inline bool TasksReady(const FightArena& arena) {
  for (uint32_t slot = 0; slot < kTaskSlotCount; ++slot) {
    if (arena.Word(arena.Variable(kTaskSlots) + slot * 4) == 0) return false;
  }
  return arena.Word(arena.block + kLastTaskRequest) == kNoRequest;
}

}  // namespace ssf2t::test
