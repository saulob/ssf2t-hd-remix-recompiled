#include "swap_present_order.h"

#include <string>

#include <rex/logging/log_category.h>
#include <rex/ppc/hook.h>

#include "audio_progress.h"
#include "fight_area_state.h"
#include "guest_memory.h"

namespace {

// Synchronize and the flip that follows it run on the thread that swaps.
thread_local uint32_t t_waiting_device = 0;

bool WaitsAtTheFlip(uint8_t* base, uint32_t device) {
  return (ssf2t::LoadBE32(ssf2t::GuestHost(base, device + ssf2t::kDeviceSwapFlags), 0) & ssf2t::kSwapWaitsAtTheFlip) != 0;
}

void WatchAudio() {
  static ssf2t::AudioWatch watch;
  if (const std::string line = watch.Frame(ssf2t::g_audio_progress, ssf2t::AudioClockMs()); !line.empty()) {
    REXLOG_WARN("{}", line);
  }
}

void WatchFightArea() {
  static ssf2t::FightAreaWatch watch;
  for (const std::string& line : watch.Frame(ssf2t::g_fight_area_state)) {
    REXLOG_INFO("{}", line);
  }
}

void Synchronize(PPCContext& ctx, uint8_t* base, uint32_t frame_return, PPCFunc* original, PPCFunc* reset_bin_mask) {
  t_waiting_device = 0;
  if (uint32_t(ctx.lr) == frame_return) {
    WatchAudio();
    WatchFightArea();
  }
  if (uint32_t(ctx.lr) != frame_return || WaitsAtTheFlip(base, ctx.r3.u32)) {
    original(ctx, base);
    return;
  }
  t_waiting_device = ctx.r3.u32;
  // The wait also resets the bin mask, which the packets of Swap expect.
  ctx.r4.u64 = 0;
  reset_bin_mask(ctx, base);
}

void Flip(PPCContext& ctx, uint8_t* base, PPCFunc* original, PPCFunc* wait) {
  if (t_waiting_device != 0 && t_waiting_device == ctx.r3.u32) {
    t_waiting_device = 0;
    const PPCContext arguments = ctx;
    ctx.r4.u64 = 0;
    wait(ctx, base);
    ctx = arguments;
  }
  original(ctx, base);
}

}  // namespace

REX_EXTERN(__imp__base013_sub_839AA130);
REX_EXTERN(__imp__base013_sub_839A9ED0);
REX_EXTERN(__imp__base013_sub_839A9F50);
REX_EXTERN(base013_sub_839A9C48);
REX_EXTERN(base013_sub_839AA748);
REX_HOOK_RAW(base013_sub_839AA130) {
  Synchronize(ctx, base, ssf2t::Base013SwapOrder::kFrameReturn, __imp__base013_sub_839AA130, base013_sub_839AA748);
}
REX_HOOK_RAW(base013_sub_839A9ED0) { Flip(ctx, base, __imp__base013_sub_839A9ED0, base013_sub_839A9C48); }
REX_HOOK_RAW(base013_sub_839A9F50) { Flip(ctx, base, __imp__base013_sub_839A9F50, base013_sub_839A9C48); }

#if SSF2T_TITLE_UPDATE_IMAGE
REX_EXTERN(__imp__tu023_sub_839AA890);
REX_EXTERN(__imp__tu023_sub_839AA630);
REX_EXTERN(__imp__tu023_sub_839AA6B0);
REX_EXTERN(tu023_sub_839AA3A8);
REX_EXTERN(tu023_sub_839AAEA8);
REX_HOOK_RAW(tu023_sub_839AA890) {
  Synchronize(ctx, base, ssf2t::TitleUpdate023SwapOrder::kFrameReturn, __imp__tu023_sub_839AA890, tu023_sub_839AAEA8);
}
REX_HOOK_RAW(tu023_sub_839AA630) { Flip(ctx, base, __imp__tu023_sub_839AA630, tu023_sub_839AA3A8); }
REX_HOOK_RAW(tu023_sub_839AA6B0) { Flip(ctx, base, __imp__tu023_sub_839AA6B0, tu023_sub_839AA3A8); }
#endif
