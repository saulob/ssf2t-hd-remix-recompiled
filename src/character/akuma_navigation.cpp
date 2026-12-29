#include <cstdint>
#include <optional>

#include <rex/ppc/hook.h>

#include "character/akuma_navigation.h"
#include "character/secret_select.h"
#include "character/select_grid.h"
#include "character/ultra_navigation.h"
#include "guest_memory.h"
#include "netplay/fight_snapshot.h"
#include "netplay/guest_netplay.h"
#include "player_match_guest.h"
#include "title_update_image.h"

namespace ssf2t::character {
namespace {

struct Base013Move {
  static constexpr uint32_t kPad = 0x83CD52B7;
  static constexpr uint32_t kLive = 0x83CA6C9C;
  static constexpr uint32_t kSpecial = 0x83C133A8;
  static constexpr uint32_t kHdStyle = 0x83A3876D;
  static constexpr uint32_t kSelected = 0x83CD52CE;
};

struct TitleUpdate023Move {
  static constexpr uint32_t kPad = 0x83CD57CF;
  static constexpr uint32_t kLive = 0x83CA71B4;
  static constexpr uint32_t kSpecial = 0x83C13428;
  static constexpr uint32_t kHdStyle = 0x83A387E5;
  static constexpr uint32_t kSelected = 0x83CD57E6;
};

constexpr uint32_t kSideOffset = 0x381;
constexpr uint8_t kUpBit = 0x8;
constexpr uint8_t kDownBit = 0x4;
constexpr uint8_t kLeftBit = 0x2;
constexpr uint8_t kRightBit = 0x1;
constexpr uint8_t kDirectionBits = kUpBit | kDownBit | kLeftBit | kRightBit;
constexpr int kNoSide = -1;

// The side whose cursor the guest is moving, or kNoSide.
template <typename G>
int MovingSide(const uint8_t* base) {
  const uint32_t work = LoadBE32(GuestHost(base, G::kFightWork + 4), 0);
  if (work < 0x10000 || work >= 0xFFFF0000u) return kNoSide;
  const int side = *GuestHost(base, work + kSideOffset);
  return side > 1 ? kNoSide : side;
}

// The Classic move table sends every direction from id 32 to Ryu, so the host keeps the side on the cell.
template <typename G, typename S>
int ClassicAkumaSide(const PPCContext& ctx, const uint8_t* base) {
  if (!ClassicStyle(*GuestHost(base, S::kHdStyle)) || !SecretCellsFor(*GuestHost(base, G::kGameMode)).akuma) {
    return kNoSide;
  }
  const int side = MovingSide<G>(base);
  if (ctx.r3.u32 != 0 || side == kNoSide || *GuestHost(base, S::kLive + side) != kAkumaSelect) return kNoSide;
  return side;
}

bool ReadDirection(uint8_t pad, PadDirection& direction) {
  if ((pad & kUpBit) != 0) direction = PadDirection::kUp;
  else if ((pad & kDownBit) != 0) direction = PadDirection::kDown;
  else if ((pad & kLeftBit) != 0) direction = PadDirection::kLeft;
  else if ((pad & kRightBit) != 0) direction = PadDirection::kRight;
  else return false;
  return true;
}

// Returns true when the host decided the move.
template <typename G, typename S>
bool NavigateGrid(PPCContext& ctx, uint8_t* base, PPCFunc* original) {
  const uint8_t game_mode = *GuestHost(base, G::kGameMode);
  const SecretCells cells = SecretCellsFor(game_mode);
  uint8_t* pad = GuestHost(base, S::kPad);
  PadDirection direction;
  if (ctx.r3.u32 != 0 || !ReadDirection(*pad, direction)) return false;
  const int side = MovingSide<G>(base);
  if (side == kNoSide) return false;

  uint8_t* live = GuestHost(base, S::kLive + side);
  if (!HostMovesCursor(game_mode, cells, *live, direction)) return false;
  const uint8_t route = SecretRouteLive(game_mode, *GuestHost(base, S::kHdStyle));
  const std::optional<uint8_t> next = MoveOnGrid(GlobalUltraNavigation(), side, *live, direction, cells, route);
  if (!next) {
    original(ctx, base);
    return true;
  }
  *live = *next;
  *GuestHost(base, S::kSpecial + side) = *next == kAkumaSelect ? 1 : 0;

  // Without a direction the guest only settles the cell its cursor is on.
  const uint8_t held = *pad;
  *pad = uint8_t(held & ~kDirectionBits);
  original(ctx, base);
  *pad = held;
  return true;
}

template <typename G, typename S>
void NavigateSelect(PPCContext& ctx, uint8_t* base, PPCFunc* original) {
  if (NavigateGrid<G, S>(ctx, base, original)) return;
  const int held_side = ClassicAkumaSide<G, S>(ctx, base);
  original(ctx, base);
  if (held_side == kNoSide) return;
  // The cursor step sends live back unless the hover says Akuma, and the hover follows this byte within the tick.
  *(base + S::kLive + held_side) = kAkumaSelect;
  StoreBE16(base, S::kSelected, kAkumaSelect);
}

}  // namespace
}  // namespace ssf2t::character

REX_EXTERN(__imp__base013_sub_82243D78);
REX_HOOK_RAW(base013_sub_82243D78) {
  ssf2t::character::NavigateSelect<ssf2t::netplay::Base013Netplay, ssf2t::character::Base013Move>(
      ctx, base, __imp__base013_sub_82243D78);
}

#if SSF2T_TITLE_UPDATE_IMAGE
REX_EXTERN(__imp__tu023_sub_82243DE0);
REX_HOOK_RAW(tu023_sub_82243DE0) {
  ssf2t::character::NavigateSelect<ssf2t::netplay::TitleUpdate023Netplay, ssf2t::character::TitleUpdate023Move>(
      ctx, base, __imp__tu023_sub_82243DE0);
}
#endif
