#pragma once

#include <algorithm>
#include <cstdint>

#include "netplay/fight_snapshot.h"
#include "netplay/guest_netplay.h"
#include "netplay/rollback_core.h"

namespace ssf2t {

struct Base013MatchEndFade {
  using Fight = netplay::Base013Netplay;
  static constexpr uint32_t kMusicVolume = 0x823D4798;
  static constexpr uint32_t kPlayMusic = 0x82376908;
  static constexpr uint32_t kPlayByName = 0x823D5B80;
  static constexpr uint32_t kStopMusic = 0x82376B18;
  static constexpr uint32_t kFadeOutCommand = 0x82376D30;
  static constexpr uint32_t kSoundQueue = 0x823773B8;
  static constexpr uint32_t kSetSlotVolume = 0x823D4ED0;
  static constexpr uint32_t kStopSlot = 0x823D4E00;
  static constexpr uint32_t kMusicSlots = 0x83C2A6E8;
  static constexpr uint32_t kCurrentMusic = 0x83A37DA8;
};

struct TitleUpdate023MatchEndFade {
  using Fight = netplay::TitleUpdate023Netplay;
  static constexpr uint32_t kMusicVolume = 0x823D4E68;
  static constexpr uint32_t kPlayMusic = 0x823769D8;
  static constexpr uint32_t kPlayByName = 0x823D6240;
  static constexpr uint32_t kStopMusic = 0x82376BE8;
  static constexpr uint32_t kFadeOutCommand = 0x82376E00;
  static constexpr uint32_t kSoundQueue = 0x82377488;
  static constexpr uint32_t kSetSlotVolume = 0x823D5598;
  static constexpr uint32_t kStopSlot = 0x823D54C8;
  static constexpr uint32_t kMusicSlots = 0x83C2AA60;
  static constexpr uint32_t kCurrentMusic = 0x83A37E20;
};

inline constexpr uint32_t kMusicSlotCount = 73;
inline constexpr uint32_t kMusicSlotBytes = 28;
inline constexpr uint32_t kMusicSlotVoice = 12;
inline constexpr uint32_t kMusicSlotPaused = 20;
inline constexpr uint32_t kMusicSlotPlaying = 21;

// Offsets inside the fight work object, the same in both images.
namespace fight_work {
inline constexpr uint32_t kScreen = 4;
inline constexpr uint32_t kPhase = 8;
inline constexpr uint32_t kStep = 12;
inline constexpr uint32_t kTimer = 14;
inline constexpr uint32_t kSubStep = 16;
inline constexpr uint32_t kSubTimer = 18;
inline constexpr uint32_t kAttract = 920;
inline constexpr uint32_t kBonusStage = 1174;
inline constexpr uint32_t kRound = 1346;
inline constexpr uint32_t kRoundWinner = 1412;
inline constexpr uint32_t kLastRound = 1756;
inline constexpr uint16_t kFightScreen = 4;
inline constexpr uint16_t kRoundResultPhase = 12;
inline constexpr uint16_t kWinnerShownStep = 6;
inline constexpr uint16_t kResultEndStep = 8;
inline constexpr int kWinnerShownFrames = 90;
inline constexpr int kResultEndFrames = 120;
}  // namespace fight_work

inline constexpr uint8_t kTrainingMode = 2;
inline constexpr uint8_t kLastGameMode = 3;

// A result older than this can no longer be taken back by a rollback.
inline constexpr int kFinalResultFrames = int(netplay::kMaxRollback) + 1;  // offline and at the default depth
inline int FinalResultFrames() { return int(std::max(netplay::kMaxRollback, netplay::g_rollback_depth)) + 1; }

template <typename G>
bool RoundResultShown(const netplay::GuestMemory& memory) {
  const uint32_t work = memory.U32(G::Fight::kFightWork);
  return netplay::PlausibleGuestPointer(work) &&
         memory.U16(work + fight_work::kScreen) == fight_work::kFightScreen &&
         memory.U16(work + fight_work::kPhase) == fight_work::kRoundResultPhase &&
         memory.U16(work + fight_work::kStep) >= fight_work::kWinnerShownStep;
}

// The rule the game itself applies after the result to choose between another round and the end of the match.
template <typename G>
bool MatchIsOver(const netplay::GuestMemory& memory) {
  if (!RoundResultShown<G>(memory)) return false;
  const uint8_t mode = memory.U8(G::Fight::kGameMode);
  const uint32_t work = memory.U32(G::Fight::kFightWork);
  if (mode == kTrainingMode || mode > kLastGameMode || memory.U8(work + fight_work::kAttract) != 0 ||
      memory.U8(work + fight_work::kBonusStage) != 0) {
    return false;
  }
  if (int8_t(memory.U8(work + fight_work::kRoundWinner)) < 0) {
    return int16_t(memory.U16(work + fight_work::kRound)) > int16_t(memory.U16(work + fight_work::kLastRound));
  }
  const uint32_t block = memory.U32(G::Fight::kFighterBlockPointer);
  if (!netplay::PlausibleGuestPointer(block)) return false;
  const int to_beat = int8_t(memory.U16(work + netplay::kWinsToBeatOffset) & 0xFF);
  for (const uint32_t fighter : netplay::kFighterOffsets) {
    if (int8_t(memory.U8(block + fighter + netplay::kRoundWinsOffset)) > to_beat) return true;
  }
  return false;
}

// Frames of the fight since the round result appeared, as far as the game's own timers tell.
template <typename G>
int FramesSinceResult(const netplay::GuestMemory& memory) {
  const uint32_t work = memory.U32(G::Fight::kFightWork);
  if (memory.U16(work + fight_work::kStep) == fight_work::kWinnerShownStep) {
    return fight_work::kWinnerShownFrames - int16_t(memory.U16(work + fight_work::kTimer));
  }
  switch (memory.U16(work + fight_work::kSubStep)) {
    case 0: return 0;
    case 2: return fight_work::kResultEndFrames - int16_t(memory.U16(work + fight_work::kSubTimer));
    default: return fight_work::kResultEndFrames;
  }
}

}  // namespace ssf2t
