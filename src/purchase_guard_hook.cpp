#include <atomic>

#include <rex/logging/log_category.h>
#include <rex/ppc/hook.h>

#include "game_license.h"
#include "purchase_menus.h"
#include "setting_access.h"
#include "title_update_image.h"

namespace {

// Nothing leads here once the purchase states are gone, so the log line means that a route was left. The answer is the
// original's: whether the game is full, which no purchase changes here.
template <typename G>
void RefusePurchase(PPCContext& ctx, uint8_t* base, PPCFunc* is_full_version) {
  static std::atomic<bool> reported{false};
  if (!reported.exchange(true)) {
    REXLOG_ERROR("Purchase screens: a menu tried to sell the game and was refused, license={} guest={}",
                 ssf2t::SettingText(ssf2t::kLicenseSetting), G::kName);
  }
  is_full_version(ctx, base);
}

}  // namespace

REX_EXTERN(__imp__base013_sub_823C96C8);
REX_EXTERN(base013_sub_823C9668);
REX_HOOK_RAW(base013_sub_823C96C8) {
  RefusePurchase<ssf2t::Base013PurchaseMenus>(ctx, base, base013_sub_823C9668);
}

#if SSF2T_TITLE_UPDATE_IMAGE
REX_EXTERN(__imp__tu023_sub_823C9CC0);
REX_EXTERN(tu023_sub_823C9C60);
REX_HOOK_RAW(tu023_sub_823C9CC0) {
  RefusePurchase<ssf2t::TitleUpdate023PurchaseMenus>(ctx, base, tu023_sub_823C9C60);
}
#endif
