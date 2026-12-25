#pragma once

// What the fade tests print with a failure or a crash. Included after src/match_end_fade_hook.cpp.

#include <cstdint>
#include <cstdio>
#include <string>

#include "guest_memory.h"
#include "match_end_fade.h"

namespace ssf2t::test {

template <typename G>
std::string DescribeFade(uint8_t* base, const char* defect, bool in_place) {
#if defined(_WIN32)
  constexpr const char* kPlatform = "Windows";
#else
  constexpr const char* kPlatform = "Linux";
#endif
  constexpr const char* kStages[] = {"idle", "fading", "silent"};
  const netplay::GuestMemory memory{base};
  const uint32_t fight = memory.U32(G::Fight::kFightWork);
  const bool shown = RoundResultShown<G>(memory);
  int phase = -1, step = -1;
  if (netplay::PlausibleGuestPointer(fight)) phase = memory.U16(fight + fight_work::kPhase), step = memory.U16(fight + fight_work::kStep);
  const match_end_fade::Music music = match_end_fade::CurrentMusic<G>(base);
  const auto& state = match_end_fade::g_state;
  char text[400];
  std::snprintf(text, sizeof text,
                "%s %s, %s%s; mode %d, phase %d step %d, music %d slot %08X voice %08X playing %d paused %d, fade %s gain %.3f, "
                "result used %d, cut held %d, %d frames into the result, final after %d",
                kPlatform, G::kMusicSlots == Base013MatchEndFade::kMusicSlots ? "base013" : "tu023",
                defect ? (in_place ? "mutation " : "baseline of ") : "no defect", defect ? defect : "",
                memory.U8(G::Fight::kGameMode), phase, step, int(LoadBE32(base, G::kCurrentMusic)), music.slot, music.voice,
                music.slot ? base[music.slot + kMusicSlotPlaying] : 0, music.slot ? base[music.slot + kMusicSlotPaused] : 0,
                kStages[size_t(state.stage)], state.stage == match_end_fade::Stage::kIdle ? 1.0 : state.fade.gain(),
                state.result_used, state.cut_held, shown ? FramesSinceResult<G>(memory) : -1, FinalResultFrames());
  return text;
}

}  // namespace ssf2t::test
