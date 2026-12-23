#include <cstdint>

#include <rex/ppc/hook.h>

#include "guest_memory.h"
#include "sound_voices.h"
#include "title_update_image.h"

namespace {

// During a fight the game sets the volume of a sound without a voice, which does nothing, and then creates the voice at
// full volume to play it. The voice has to exist before its volume is set.
template <typename G>
void SetSlotVolume(PPCContext& ctx, uint8_t* base, PPCFunc* original, PPCFunc* create_voice) {
  const uint32_t slot = ctx.r3.u32;
  if (ssf2t::IsEffectSlot<G>(slot) && base[G::kFightActive] != 0 &&
      ssf2t::LoadBE32(base, slot + ssf2t::kEffectSlotVoice) == 0 &&
      ssf2t::LoadBE32(base, slot + ssf2t::kEffectSlotData) != 0) {
    const auto left = ctx.f1;
    const auto right = ctx.f2;
    const uint64_t caller = ctx.lr;
    ctx.r4.u64 = 0;
    create_voice(ctx, base);
    ctx.r3.u64 = slot;
    ctx.f1 = left;
    ctx.f2 = right;
    ctx.lr = caller;
  }
  original(ctx, base);
}

// 0.0.1.3 frees the previous stage's sounds by the low bits of the group, which are also a fighter's number, so a
// fighter with that number loses its voices. Loading a group again only creates the voices it lacks.
template <typename G>
void LoadStageSounds(PPCContext& ctx, uint8_t* base, PPCFunc* original, PPCFunc* load_group) {
  const uint64_t caller = ctx.lr;
  original(ctx, base);
  for (uint32_t fighter = 0; fighter < ssf2t::kSoundFighters; ++fighter) {
    if (base[G::kLoadedFighters + fighter] != 0) {
      ctx.r3.u64 = fighter;
      load_group(ctx, base);
    }
  }
  ctx.lr = caller;
}

}  // namespace

REX_EXTERN(__imp__base013_sub_823D4ED0);
REX_EXTERN(__imp__base013_sub_823B5290);
REX_EXTERN(base013_sub_823D48B0);
REX_EXTERN(base013_sub_823D4AF0);
REX_HOOK_RAW(base013_sub_823D4ED0) {
  SetSlotVolume<ssf2t::Base013SoundVoices>(ctx, base, __imp__base013_sub_823D4ED0, base013_sub_823D48B0);
}
REX_HOOK_RAW(base013_sub_823B5290) {
  LoadStageSounds<ssf2t::Base013SoundVoices>(ctx, base, __imp__base013_sub_823B5290, base013_sub_823D4AF0);
}

#if SSF2T_TITLE_UPDATE_IMAGE
REX_EXTERN(__imp__tu023_sub_823D5598);
REX_EXTERN(__imp__tu023_sub_823B52C0);
REX_EXTERN(tu023_sub_823D4F80);
REX_EXTERN(tu023_sub_823D51C0);
REX_HOOK_RAW(tu023_sub_823D5598) {
  SetSlotVolume<ssf2t::TitleUpdate023SoundVoices>(ctx, base, __imp__tu023_sub_823D5598, tu023_sub_823D4F80);
}
REX_HOOK_RAW(tu023_sub_823B52C0) {
  LoadStageSounds<ssf2t::TitleUpdate023SoundVoices>(ctx, base, __imp__tu023_sub_823B52C0, tu023_sub_823D51C0);
}
#endif
