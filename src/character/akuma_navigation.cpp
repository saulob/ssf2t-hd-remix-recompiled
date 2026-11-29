#include <cstdint>

#include <rex/hook.h>

#include "character/akuma_navigation.h"
#include "character/host_rollback.h"
#include "character/secret_select.h"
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
  static constexpr uint32_t kMode = 0x83CA294F;
  static constexpr uint32_t kHdStyle = 0x83A3876D;
  static constexpr uint32_t kSelected = 0x83CD52CE;
};

struct TitleUpdate023Move {
  static constexpr uint32_t kPad = 0x83CD57CF;
  static constexpr uint32_t kLive = 0x83CA71B4;
  static constexpr uint32_t kSpecial = 0x83C13428;
  static constexpr uint32_t kMode = 0x83CA2E67;
  static constexpr uint32_t kHdStyle = 0x83A387E5;
  static constexpr uint32_t kSelected = 0x83CD57E6;
};

constexpr uint32_t kSideOffset = 0x381;
constexpr uint8_t kUpBit = 0x8;
constexpr uint8_t kDownBit = 0x4;
constexpr uint8_t kLeftBit = 0x2;
constexpr uint8_t kRightBit = 0x1;

AkumaNavigation g_navigation;

struct PendingMove {
  bool valid = false;
  int side = 0;
  uint8_t live = 0;
  NavDirection direction = NavDirection::kUp;
  SelectLayout layout = SelectLayout::kArcade;
};

template <typename G, typename S>
PendingMove ReadMove(const uint8_t* base, bool akuma) {
  PendingMove move;
  const uint8_t pad = *GuestHost(base, S::kPad);
  if ((pad & (kUpBit | kDownBit)) == 0) return move;
  const uint8_t mode = *GuestHost(base, S::kMode);
  if (!akuma && !OnlineSelectMode(mode)) return move;
  const uint32_t work = LoadBE32(GuestHost(base, G::kFightWork + 4), 0);
  if (!netplay::PlausibleGuestPointer(work)) return move;
  move.side = *GuestHost(base, work + kSideOffset);
  if (move.side < 0 || move.side > 1) return move;
  move.live = *GuestHost(base, S::kLive + move.side);
  move.direction = (pad & kUpBit) ? NavDirection::kUp : NavDirection::kDown;
  move.layout = SelectLayoutForMode(mode);
  move.valid = true;
  return move;
}

// The Classic move table sends every direction from id 32 to Ryu, so the host keeps the side on the cell.
template <typename G, typename S>
int ClassicAkumaSide(const uint8_t* base) {
  if (!ClassicStyle(*GuestHost(base, S::kHdStyle))) return kNoColumn;
  const uint32_t work = LoadBE32(GuestHost(base, G::kFightWork + 4), 0);
  if (!netplay::PlausibleGuestPointer(work)) return kNoColumn;
  const int side = *GuestHost(base, work + kSideOffset);
  if (side < 0 || side > 1 || *GuestHost(base, S::kLive + side) != kAkumaSelect) return kNoColumn;
  return side;
}

template <typename G, typename S>
void NavigateAkuma(PPCContext& ctx, uint8_t* base, PPCFunc* original, bool akuma) {
  const PendingMove move = ReadMove<G, S>(base, akuma);
  const int held_side = akuma ? ClassicAkumaSide<G, S>(base) : kNoColumn;
  original(ctx, base);
  if (move.valid) {
    // The guest's Remix table still moves from Honda to Akuma when the peers haven't enabled him.
    const bool blocked = !akuma && *GuestHost(base, S::kLive + move.side) == kAkumaSelect;
    uint8_t next = kVersusBottomRow[kHondaColumn];
    if (blocked || g_navigation.Resolve(akuma, move.layout, move.side, move.live, move.direction, next)) {
      *(base + S::kLive + move.side) = next;
      *(base + S::kSpecial + move.side) = next == kAkumaSelect ? 1 : 0;
      if (blocked || ClassicStyle(*GuestHost(base, S::kHdStyle))) StoreBE16(base, S::kSelected, next);
      return;
    }
  }
  if (held_side == kNoColumn) return;
  *(base + S::kLive + held_side) = kAkumaSelect;
  StoreBE16(base, S::kSelected, kAkumaSelect);
}

bool ReadUltraDirection(uint8_t pad, PadDirection& direction) {
  if ((pad & kUpBit) != 0) direction = PadDirection::kUp;
  else if ((pad & kDownBit) != 0) direction = PadDirection::kDown;
  else if ((pad & kLeftBit) != 0) direction = PadDirection::kLeft;
  else if ((pad & kRightBit) != 0) direction = PadDirection::kRight;
  else return false;
  return true;
}

// Returns true when an Ultra cell consumed the move and the guest handler must not run.
template <typename G, typename S>
bool NavigateUltra(PPCContext& ctx, uint8_t* base, PPCFunc* original, const SecretCells& cells) {
  if (!cells.evil_ryu && !cells.violent_ken) return false;
  PadDirection direction;
  if (!ReadUltraDirection(*GuestHost(base, S::kPad), direction)) return false;
  const uint32_t work = LoadBE32(GuestHost(base, G::kFightWork + 4), 0);
  if (!netplay::PlausibleGuestPointer(work)) return false;
  const int side = *GuestHost(base, work + kSideOffset);
  if (side < 0 || side > 1) return false;

  const UltraMove move = GlobalUltraNavigation().Resolve(cells.evil_ryu, cells.violent_ken, side,
                                                         *GuestHost(base, S::kLive + side), direction);
  if (move.action == UltraMoveAction::kNone) return false;
  if (move.action == UltraMoveAction::kEnter) original(ctx, base);
  *(base + S::kLive + side) = move.live;
  *(base + S::kSpecial + side) = 0;
  return true;
}

template <typename G, typename S>
void NavigateSelect(PPCContext& ctx, uint8_t* base, PPCFunc* original) {
  if (ctx.r3.u32 != 0) return original(ctx, base);
  const SecretCells cells = SecretCellsFor(*GuestHost(base, S::kMode));
  if (NavigateUltra<G, S>(ctx, base, original, cells)) return;
  NavigateAkuma<G, S>(ctx, base, original, cells.akuma);
}

}  // namespace

AkumaNavigation& GlobalAkumaNavigation() { return g_navigation; }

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
