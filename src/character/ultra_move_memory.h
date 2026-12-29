#pragma once

#include <atomic>
#include <cstdint>

#include "character/evil_ryu_actions.h"
#include "character/violent_ken_actions.h"

namespace ssf2t::character {

// Fighters keep guest addresses of these copies at +0x1C, +0x30 and +0x34, inside the state both online players
// compare. Each address follows from the side alone, never from what a player did earlier. The SDK hands out system
// memory from 0x30000000 up, so the top of that range stays free.
struct UltraMoveMemory {
  static constexpr uint32_t kBase = 0x3FF00000;
  static constexpr uint32_t kPageBytes = 0x1000;

  static constexpr uint32_t kEvilActions = 0;
  static constexpr uint32_t kEvilPack = kEvilActions + kEvilActionBytes;
  static constexpr uint32_t kEvilWalk = kEvilPack + kEvilPackBytes;
  static constexpr uint32_t kViolentActions = kEvilWalk + kEvilWalkBytes;
  static constexpr uint32_t kViolentPack = kViolentActions + kViolentActionBytes;
  static constexpr uint32_t kViolentWalk = kViolentPack + kViolentPackBytes;
  static constexpr uint32_t kSideBytes = (kViolentWalk + kEvilWalkBytes + kPageBytes - 1) & ~(kPageBytes - 1);
  static constexpr uint32_t kBytes = 2 * kSideBytes;

  static constexpr uint32_t At(int side, uint32_t offset) { return kBase + uint32_t(side) * kSideBytes + offset; }
};
static_assert(UltraMoveMemory::kBase % UltraMoveMemory::kPageBytes == 0);
static_assert(UltraMoveMemory::kBase + UltraMoveMemory::kBytes < 0x40000000u);

// Reserves the range once, on a guest thread. False when any of its pages is taken: nothing is ever overwritten.
bool ReserveUltraMoveMemory();

// Without the copies an extra fighter would play his carrier's moves, and online only on this side, so he is not offered.
inline std::atomic<bool> g_ultra_move_memory_refused{false};
inline bool UltraMoveMemoryRefused() { return g_ultra_move_memory_refused.load(std::memory_order_relaxed); }

}  // namespace ssf2t::character
