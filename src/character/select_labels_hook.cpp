#include <cstdint>

#include <rex/ppc/hook.h>

#include "character/secret_select.h"
#include "character/select_grid.h"
#include "fight_area.h"
#include "guest_memory.h"
#include "netplay/guest_netplay.h"
#include "title_update_image.h"

namespace ssf2t::character {
namespace {

struct Base013Labels {
  static constexpr uint32_t kGameMode = netplay::Base013Netplay::kGameMode;
  static constexpr uint32_t kObject = netplay::Base013Netplay::kFightWork - 4;
  static constexpr uint32_t kWidescreen = Base013Fight::kWidescreenDisplayFlag;
  static constexpr uint32_t kGridLayout = 0x83CA290E;
  static constexpr uint32_t kText = 0x83E09CC4;
  static constexpr uint32_t kTextCopy = 0x83E09D6C;
  static constexpr uint32_t kStrings = 0x83B3DA24;
  static constexpr uint32_t kStringIndex = 0x83CD52CE;
  static constexpr uint32_t kTextCursor = 0x83CD52F0;
  static constexpr uint32_t kSprites = 0x83BE84F8;
};

struct TitleUpdate023Labels {
  static constexpr uint32_t kGameMode = netplay::TitleUpdate023Netplay::kGameMode;
  static constexpr uint32_t kObject = netplay::TitleUpdate023Netplay::kFightWork - 4;
  static constexpr uint32_t kWidescreen = TitleUpdate023Fight::kWidescreenDisplayFlag;
  static constexpr uint32_t kGridLayout = 0x83CA2E26;
  static constexpr uint32_t kText = 0x83E0A1DC;
  static constexpr uint32_t kTextCopy = 0x83E0A284;
  static constexpr uint32_t kStrings = 0x83B3DAA4;
  static constexpr uint32_t kStringIndex = 0x83CD57E6;
  static constexpr uint32_t kTextCursor = 0x83CD5808;
  static constexpr uint32_t kSprites = 0x83BE8578;
};

constexpr uint32_t kTextSprites = 4016;
constexpr uint32_t kTextSpriteBytes = 8;
constexpr uint32_t kMaxTextBytes = 32 * kTextSpriteBytes;
constexpr uint32_t kNameText[2] = {4464, 4624};
constexpr uint16_t kPlayerLabel[2] = {23, 24};
constexpr uint16_t kGridLabels = 18;

constexpr uint32_t kObjectX = 8;
constexpr uint32_t kObjectSide = 70;
constexpr uint32_t kObjectOption = 128;

template <typename H>
int LabelShift(int side, const uint8_t* base) {
  const uint8_t game_mode = *GuestHost(base, H::kGameMode);
  if (side < 0 || side > 1 || LoadBE32(base, kHdBackground) != kCharacterSelectBackground ||
      *GuestHost(base, H::kGridLayout) == 0 || !UsesExtendedGrid(SecretCellsFor(game_mode))) {
    return 0;
  }
  return GridSideShift(game_mode, side, *GuestHost(base, H::kWidescreen) != 0);
}

void AddX(uint32_t address, int shift, uint8_t* base) {
  GuestStoreBE16(base, address, uint16_t(LoadBE16(GuestHost(base, address), 0) + shift));
}

// A text sprite starts with its x, below the bits of its layer; the guest keeps every one twice.
template <typename H>
void ShiftText(uint32_t first, int side, uint8_t* base) {
  const uint32_t last = LoadBE32(GuestHost(base, H::kTextCursor), 0);
  const int shift = LabelShift<H>(side, base);
  if (shift == 0 || last <= first || last - first > kMaxTextBytes) return;
  const uint32_t sprites = LoadBE32(GuestHost(base, H::kText), 0) + kTextSprites;
  const uint32_t copy = LoadBE32(GuestHost(base, H::kTextCopy), 0);
  for (uint32_t at = first; at < last; at += kTextSpriteBytes) {
    AddX(at, shift, base);
    AddX(copy + (at - sprites), shift, base);
  }
}

template <typename H>
void WriteName(PPCContext& ctx, uint8_t* base, PPCFunc* original) {
  const uint32_t first = LoadBE32(GuestHost(base, H::kTextCursor), 0);
  const uint32_t place = first - LoadBE32(GuestHost(base, H::kText), 0);
  original(ctx, base);
  ShiftText<H>(first, place == kNameText[0] ? 0 : place == kNameText[1] ? 1 : -1, base);
}

template <typename H>
void WritePlayerLabel(PPCContext& ctx, uint8_t* base, PPCFunc* original) {
  const uint16_t index = LoadBE16(GuestHost(base, H::kStringIndex), 0);
  original(ctx, base);
  if (index != kPlayerLabel[0] && index != kPlayerLabel[1]) return;
  const uint32_t strings = LoadBE32(GuestHost(base, H::kStrings), 0);
  const uint8_t* table = GuestHost(base, strings + uint32_t(index + kGridLabels) * 2);
  const uint32_t text = strings + uint32_t(int32_t(int16_t(LoadBE16(table, 0))));
  const uint32_t place = LoadBE16(GuestHost(base, text), 0);
  ShiftText<H>(LoadBE32(GuestHost(base, H::kText), 0) + kTextSprites + place, index == kPlayerLabel[0] ? 0 : 1, base);
}

template <typename H>
void PlacePrompt(PPCContext& ctx, uint8_t* base, PPCFunc* original) {
  const uint32_t object = LoadBE32(GuestHost(base, H::kObject), 0);
  original(ctx, base);
  AddX(object + kObjectX, LabelShift<H>(*GuestHost(base, object + kObjectSide), base), base);
}

// The guest places the highlight only when the option under it changes.
template <typename H>
void PlaceHighlight(PPCContext& ctx, uint8_t* base, PPCFunc* original) {
  const uint32_t object = LoadBE32(GuestHost(base, H::kObject), 0);
  const uint16_t before = LoadBE16(GuestHost(base, object + kObjectOption), 0);
  original(ctx, base);
  const uint16_t option = LoadBE16(GuestHost(base, object + kObjectOption), 0);
  if (option == before || option == 0xFFFF) return;
  AddX(object + kObjectX, LabelShift<H>(*GuestHost(base, object + kObjectSide), base), base);
}

constexpr uint32_t kSpriteCount = 1024;
constexpr uint32_t kSpriteBytes = 8;
constexpr uint16_t kSpritePlaceBits = 0x3FF;
constexpr int kSpriteOriginX = 64;
constexpr int kSpriteOriginY = 16;

// A coordinate has ten bits and wraps; the bits above are the sprite's layer.
int SpritePlace(uint16_t value, int origin) {
  const int place = (value - origin) & kSpritePlaceBits;
  return place > kSpritePlaceBits / 2 ? place - (kSpritePlaceBits + 1) : place;
}

uint16_t MoveSpritePlace(uint16_t value, int by) {
  return uint16_t((value & ~kSpritePlaceBits) | ((value + by) & kSpritePlaceBits));
}

// Arcade's layout lives in this call alone, so what the guest keeps, and a rollback saves, is always its own.
template <typename H>
void PlaceSprite(PPCContext& ctx, uint8_t* base, PPCFunc* original) {
  const uint32_t index = ctx.r3.u32;
  if (index >= kSpriteCount || *GuestHost(base, H::kGameMode) != kArcadeGameMode ||
      LoadBE32(base, kHdBackground) != kCharacterSelectBackground) {
    return original(ctx, base);
  }
  const uint32_t sprite = LoadBE32(GuestHost(base, H::kSprites), 0) + index * kSpriteBytes;
  const uint16_t x = LoadBE16(GuestHost(base, sprite), 0);
  const uint16_t y = LoadBE16(GuestHost(base, sprite), 2);
  const SpriteShift shift = ArcadeSpriteShift(index, SpritePlace(x, kSpriteOriginX), SpritePlace(y, kSpriteOriginY));
  if (shift == SpriteShift{} || !UsesExtendedGrid(SecretCellsFor(kArcadeGameMode))) return original(ctx, base);
  GuestStoreBE16(base, sprite, MoveSpritePlace(x, shift.x));
  GuestStoreBE16(base, sprite + 2, MoveSpritePlace(y, shift.y));
  original(ctx, base);
  GuestStoreBE16(base, sprite, x);
  GuestStoreBE16(base, sprite + 2, y);
}

}  // namespace
}  // namespace ssf2t::character

REX_EXTERN(__imp__base013_sub_82173158);
REX_EXTERN(__imp__base013_sub_821DE5D8);
REX_EXTERN(__imp__base013_sub_821E28F0);
REX_EXTERN(__imp__base013_sub_8235AD30);
REX_EXTERN(__imp__base013_sub_8235AA68);

REX_HOOK_RAW(base013_sub_82173158) {
  ssf2t::character::PlaceSprite<ssf2t::character::Base013Labels>(ctx, base, __imp__base013_sub_82173158);
}

REX_HOOK_RAW(base013_sub_821DE5D8) {
  ssf2t::character::WriteName<ssf2t::character::Base013Labels>(ctx, base, __imp__base013_sub_821DE5D8);
}

REX_HOOK_RAW(base013_sub_821E28F0) {
  ssf2t::character::WritePlayerLabel<ssf2t::character::Base013Labels>(ctx, base, __imp__base013_sub_821E28F0);
}

REX_HOOK_RAW(base013_sub_8235AD30) {
  ssf2t::character::PlacePrompt<ssf2t::character::Base013Labels>(ctx, base, __imp__base013_sub_8235AD30);
}

REX_HOOK_RAW(base013_sub_8235AA68) {
  ssf2t::character::PlaceHighlight<ssf2t::character::Base013Labels>(ctx, base, __imp__base013_sub_8235AA68);
}

#if SSF2T_TITLE_UPDATE_IMAGE
REX_EXTERN(__imp__tu023_sub_82173158);
REX_EXTERN(__imp__tu023_sub_821DEC48);
REX_EXTERN(__imp__tu023_sub_821E2F60);
REX_EXTERN(__imp__tu023_sub_8235AE28);
REX_EXTERN(__imp__tu023_sub_8235AB60);

REX_HOOK_RAW(tu023_sub_82173158) {
  ssf2t::character::PlaceSprite<ssf2t::character::TitleUpdate023Labels>(ctx, base, __imp__tu023_sub_82173158);
}

REX_HOOK_RAW(tu023_sub_821DEC48) {
  ssf2t::character::WriteName<ssf2t::character::TitleUpdate023Labels>(ctx, base, __imp__tu023_sub_821DEC48);
}

REX_HOOK_RAW(tu023_sub_821E2F60) {
  ssf2t::character::WritePlayerLabel<ssf2t::character::TitleUpdate023Labels>(ctx, base, __imp__tu023_sub_821E2F60);
}

REX_HOOK_RAW(tu023_sub_8235AE28) {
  ssf2t::character::PlacePrompt<ssf2t::character::TitleUpdate023Labels>(ctx, base, __imp__tu023_sub_8235AE28);
}

REX_HOOK_RAW(tu023_sub_8235AB60) {
  ssf2t::character::PlaceHighlight<ssf2t::character::TitleUpdate023Labels>(ctx, base, __imp__tu023_sub_8235AB60);
}
#endif
