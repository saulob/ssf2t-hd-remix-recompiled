#include <cmath>
#include <cstdint>
#include <optional>

#include <rex/ppc/hook.h>

#include "character/secret_select.h"
#include "character/select_grid.h"
#include "character/ultra_navigation.h"
#include "fight_area.h"
#include "guest_memory.h"
#include "netplay/guest_netplay.h"
#include "title_update_image.h"

namespace ssf2t::character {
namespace {

struct Base013Cursor {
  static constexpr uint32_t kLive = 0x83CA6C9C;
  static constexpr uint32_t kGridLayout = 0x83CA290E;
  static constexpr uint32_t kArcadePositions = 0x83A330B8;
  static constexpr uint32_t kGridPositions = 0x83A33140;
  static constexpr uint32_t kWidescreen = Base013Fight::kWidescreenDisplayFlag;
};

struct TitleUpdate023Cursor {
  static constexpr uint32_t kLive = 0x83CA71B4;
  static constexpr uint32_t kGridLayout = 0x83CA2E26;
  static constexpr uint32_t kArcadePositions = 0x83A330B8;
  static constexpr uint32_t kGridPositions = 0x83A33140;
  static constexpr uint32_t kWidescreen = TitleUpdate023Fight::kWidescreenDisplayFlag;
};

constexpr uint32_t kObjectSideOffset = 33;

struct CursorPlace {
  uint8_t id = 0;
  uint32_t table = 0;
  GridPoint point;
};

// Where the open grid has the cursor of a side, or nothing when the grid is the guest's.
template <typename G, typename C>
std::optional<CursorPlace> HostCursor(int side, const uint8_t* base) {
  const uint8_t game_mode = *GuestHost(base, G::kGameMode);
  const SecretCells cells = SecretCellsFor(game_mode);
  if (!UsesExtendedGrid(cells)) return std::nullopt;
  const uint8_t id = SelectedGridId(GlobalUltraNavigation(), side, *GuestHost(base, C::kLive + side), cells);
  const std::optional<GridCell> cell = FindGridCell(id);
  if (!cell) return std::nullopt;
  GridPoint point = GridCursorPoint(*cell);
  const bool full_width = GridAtFullWidth(game_mode, *GuestHost(base, C::kWidescreen) != 0);
  point.x = int(std::lround(FitGridX(float(point.x), full_width)));
  return CursorPlace{id, *GuestHost(base, C::kGridLayout) != 0 ? C::kGridPositions : C::kArcadePositions, point};
}

// The guest reads the cursor's place from a table, by live[side]. Its entry is the host's for the duration of the
// update; an Ultra fighter, whose live id is his carrier's, uses the entry of an id the guest leaves unused.
template <typename G, typename C>
void PlaceCursor(PPCContext& ctx, uint8_t* base, PPCFunc* original) {
  const uint32_t object = LoadBE32(GuestHost(base, G::kFightWork - 4), 0);
  if (object < 0x10000 || object >= 0xFFFF0000u) return original(ctx, base);
  const int side = *GuestHost(base, object + kObjectSideOffset);
  if (side > 1) return original(ctx, base);
  const std::optional<CursorPlace> place = HostCursor<G, C>(side, base);
  if (!place) return original(ctx, base);

  const uint32_t entry = place->table + uint32_t(place->id) * 4;
  const uint32_t guest_entry = LoadBE32(base, entry);
  StoreBE16(base, entry, uint16_t(place->point.x));
  StoreBE16(base, entry + 2, uint16_t(place->point.y));
  if (GridIdentity(place->id) == FighterIdentity::kGuest) {
    original(ctx, base);
  } else {
    uint8_t* live = GuestHost(base, C::kLive + side);
    const uint8_t carrier = *live;
    *live = place->id;
    original(ctx, base);
    *live = carrier;
  }
  StoreBE32(base, entry, guest_entry);
}

}  // namespace
}  // namespace ssf2t::character

REX_EXTERN(__imp__base013_sub_8232DF78);
REX_HOOK_RAW(base013_sub_8232DF78) {
  ssf2t::character::PlaceCursor<ssf2t::netplay::Base013Netplay, ssf2t::character::Base013Cursor>(
      ctx, base, __imp__base013_sub_8232DF78);
}

#if SSF2T_TITLE_UPDATE_IMAGE
REX_EXTERN(__imp__tu023_sub_8232DE58);
REX_HOOK_RAW(tu023_sub_8232DE58) {
  ssf2t::character::PlaceCursor<ssf2t::netplay::TitleUpdate023Netplay, ssf2t::character::TitleUpdate023Cursor>(
      ctx, base, __imp__tu023_sub_8232DE58);
}
#endif
