#include "match_end_fade.h"

#include <chrono>
#include <cstdint>
#include <mutex>
#include <optional>
#include <utility>

#include <rex/ppc/hook.h>

#include "guest_memory.h"
#include "music_fade.h"
#include "port_settings.h"
#include "title_update_image.h"

namespace ssf2t::match_end_fade {
namespace {

double SteadySeconds() {
  return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
}

double (*g_seconds)() = SteadySeconds;

struct Music {
  uint32_t slot = 0;
  uint32_t voice = 0;
  bool operator==(const Music&) const = default;
};

template <typename G>
Music CurrentMusic(const uint8_t* base) {
  const uint32_t index = LoadBE32(base, G::kCurrentMusic);
  if (index >= kMusicSlotCount) return {};
  const uint32_t slot = G::kMusicSlots + index * kMusicSlotBytes;
  return {slot, LoadBE32(base, slot + kMusicSlotVoice)};
}

enum class Stage { kIdle, kFading, kSilent };
enum class Work { kNone, kSetVolume, kStopVoice };

struct State {
  std::mutex mutex;
  Stage stage = Stage::kIdle;
  Music music;
  MusicFade fade;
  double last_seconds = 0.0;
  bool result_used = false;  // one fade per match end
  bool cut_held = false;
  uint64_t cut_argument = 0;

  bool Owns(const Music& current) const { return stage != Stage::kIdle && current.voice != 0 && current == music; }
};

State g_state;
// The game computes the volume of a new music with the same function that refreshes the current one.
thread_local bool t_starting_music = false;

// Music that starts or stops after the result is not the one the match ends with, so the result has nothing left to fade.
template <typename G>
void Release(uint8_t* base) {
  const std::scoped_lock lock(g_state.mutex);
  g_state.stage = Stage::kIdle;
  g_state.cut_held = false;
  g_state.result_used = MatchIsOver<G>({base});
}

template <typename G>
void ScaleVolume(PPCContext& ctx, uint8_t* base) {
  if (t_starting_music) {
    Release<G>(base);
    return;
  }
  const std::scoped_lock lock(g_state.mutex);
  if (g_state.Owns(CurrentMusic<G>(base))) ctx.f1.f64 *= g_state.fade.gain();
}

// The abrupt cut the game makes at the end of a match, replaced by the fade. Kept for later in case the result is
// taken back.
template <typename G>
bool HoldCut(uint8_t* base, uint64_t argument) {
  const std::scoped_lock lock(g_state.mutex);
  const bool over = MatchIsOver<G>({base});
  if (g_state.Owns(CurrentMusic<G>(base))) {
    if (!over) g_state.stage = Stage::kIdle;
    return over;
  }
  if (!over || g_state.result_used || !Settings().match_end_music_fade.Get()) {
    g_state.cut_held = false;  // this cut happens now
    return false;
  }
  g_state.cut_held = true;
  g_state.cut_argument = argument;
  return true;
}

// The argument of a held cut that has to happen after all: the match goes on, or it ends without a fade.
template <typename G>
std::optional<uint64_t> FollowMatch(uint8_t* base) {
  const netplay::GuestMemory memory{base};
  const std::scoped_lock lock(g_state.mutex);
  if (!MatchIsOver<G>(memory)) {
    g_state.result_used = false;
    const bool cut_held = std::exchange(g_state.cut_held, false);
    return cut_held && RoundResultShown<G>(memory) ? std::optional(g_state.cut_argument) : std::nullopt;
  }
  if (g_state.result_used || FramesSinceResult<G>(memory) < FinalResultFrames()) return std::nullopt;
  g_state.result_used = true;
  const bool cut_held = std::exchange(g_state.cut_held, false);
  const Music current = CurrentMusic<G>(base);
  if (!Settings().match_end_music_fade.Get() || current.voice == 0 || base[current.slot + kMusicSlotPlaying] == 0) {
    return cut_held ? std::optional(g_state.cut_argument) : std::nullopt;
  }
  g_state.stage = Stage::kFading;
  g_state.music = current;
  g_state.fade.Start();
  g_state.last_seconds = g_seconds();
  return std::nullopt;
}

template <typename G>
Work Advance(uint8_t* base) {
  const std::scoped_lock lock(g_state.mutex);
  if (g_state.stage == Stage::kIdle) return Work::kNone;
  if (!g_state.Owns(CurrentMusic<G>(base))) {
    g_state.stage = Stage::kIdle;
    return Work::kNone;
  }
  const double now = g_seconds();
  const double passed = now - std::exchange(g_state.last_seconds, now);
  if (g_state.stage == Stage::kSilent || base[g_state.music.slot + kMusicSlotPaused] != 0) return Work::kNone;
  if (g_state.fade.finished()) {
    g_state.stage = Stage::kSilent;
    return Work::kStopVoice;
  }
  g_state.fade.Advance(passed);
  return Work::kSetVolume;
}

struct Guest {
  PPCFunc* fade_out;
  PPCFunc* music_volume;
  PPCFunc* set_slot_volume;
  PPCFunc* stop_slot;
};

template <typename G>
void ConsumeSounds(PPCContext& ctx, uint8_t* base, PPCFunc* original, const Guest& guest) {
  const uint64_t caller = ctx.lr;
  if (const std::optional<uint64_t> cut = FollowMatch<G>(base)) {
    ctx.r3.u64 = *cut;
    guest.fade_out(ctx, base);
    ctx.lr = caller;
  }
  original(ctx, base);
  const Work work = Advance<G>(base);
  if (work == Work::kNone) return;
  const uint32_t slot = CurrentMusic<G>(base).slot;
  if (work == Work::kSetVolume) {
    guest.music_volume(ctx, base);
    ctx.f2 = ctx.f1;
  }
  ctx.r3.u64 = slot;
  (work == Work::kSetVolume ? guest.set_slot_volume : guest.stop_slot)(ctx, base);
  ctx.lr = caller;
}

void StartMusic(PPCContext& ctx, uint8_t* base, PPCFunc* original) {
  const bool outer = std::exchange(t_starting_music, true);
  original(ctx, base);
  t_starting_music = outer;
}

}  // namespace
}  // namespace ssf2t::match_end_fade

namespace fade = ssf2t::match_end_fade;

REX_EXTERN(__imp__base013_sub_823D4798);
REX_EXTERN(__imp__base013_sub_82376908);
REX_EXTERN(__imp__base013_sub_823D5B80);
REX_EXTERN(__imp__base013_sub_82376B18);
REX_EXTERN(__imp__base013_sub_82376D30);
REX_EXTERN(__imp__base013_sub_823773B8);
REX_EXTERN(base013_sub_823D4ED0);
REX_EXTERN(base013_sub_823D4E00);
REX_HOOK_RAW(base013_sub_823D4798) {
  __imp__base013_sub_823D4798(ctx, base);
  fade::ScaleVolume<ssf2t::Base013MatchEndFade>(ctx, base);
}
REX_HOOK_RAW(base013_sub_82376908) { fade::StartMusic(ctx, base, __imp__base013_sub_82376908); }
REX_HOOK_RAW(base013_sub_823D5B80) { fade::StartMusic(ctx, base, __imp__base013_sub_823D5B80); }
REX_HOOK_RAW(base013_sub_82376B18) {
  fade::Release<ssf2t::Base013MatchEndFade>(base);
  __imp__base013_sub_82376B18(ctx, base);
}
REX_HOOK_RAW(base013_sub_82376D30) {
  if (!fade::HoldCut<ssf2t::Base013MatchEndFade>(base, ctx.r3.u64)) __imp__base013_sub_82376D30(ctx, base);
}
REX_HOOK_RAW(base013_sub_823773B8) {
  fade::ConsumeSounds<ssf2t::Base013MatchEndFade>(ctx, base, __imp__base013_sub_823773B8,
                                                  {__imp__base013_sub_82376D30, base013_sub_823D4798,
                                                   base013_sub_823D4ED0, base013_sub_823D4E00});
}

#if SSF2T_TITLE_UPDATE_IMAGE
REX_EXTERN(__imp__tu023_sub_823D4E68);
REX_EXTERN(__imp__tu023_sub_823769D8);
REX_EXTERN(__imp__tu023_sub_823D6240);
REX_EXTERN(__imp__tu023_sub_82376BE8);
REX_EXTERN(__imp__tu023_sub_82376E00);
REX_EXTERN(__imp__tu023_sub_82377488);
REX_EXTERN(tu023_sub_823D5598);
REX_EXTERN(tu023_sub_823D54C8);
REX_HOOK_RAW(tu023_sub_823D4E68) {
  __imp__tu023_sub_823D4E68(ctx, base);
  fade::ScaleVolume<ssf2t::TitleUpdate023MatchEndFade>(ctx, base);
}
REX_HOOK_RAW(tu023_sub_823769D8) { fade::StartMusic(ctx, base, __imp__tu023_sub_823769D8); }
REX_HOOK_RAW(tu023_sub_823D6240) { fade::StartMusic(ctx, base, __imp__tu023_sub_823D6240); }
REX_HOOK_RAW(tu023_sub_82376BE8) {
  fade::Release<ssf2t::TitleUpdate023MatchEndFade>(base);
  __imp__tu023_sub_82376BE8(ctx, base);
}
REX_HOOK_RAW(tu023_sub_82376E00) {
  if (!fade::HoldCut<ssf2t::TitleUpdate023MatchEndFade>(base, ctx.r3.u64)) __imp__tu023_sub_82376E00(ctx, base);
}
REX_HOOK_RAW(tu023_sub_82377488) {
  fade::ConsumeSounds<ssf2t::TitleUpdate023MatchEndFade>(ctx, base, __imp__tu023_sub_82377488,
                                                         {__imp__tu023_sub_82376E00, tu023_sub_823D4E68,
                                                          tu023_sub_823D5598, tu023_sub_823D54C8});
}
#endif
