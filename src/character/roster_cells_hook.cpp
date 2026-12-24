#include <algorithm>
#include <array>
#include <bit>
#include <cstdint>
#include <filesystem>
#include <utility>

#include <rex/logging/log_category.h>
#include <rex/ppc/hook.h>

#include "character/akuma_navigation.h"
#include "character/evil_ryu_sprites.h"
#include "character/guest_argb_texture.h"
#include "character/roster_cells.h"
#include "character/roster_cells_hook.h"
#include "character/secret_select.h"
#include "character/select_grid.h"
#include "character/ultra_navigation.h"
#include "fight_area.h"
#include "guest_memory.h"
#include "title_update_image.h"

REX_EXTERN(__imp__base013_sub_82177728);
REX_EXTERN(base013_sub_82175E48);
REX_EXTERN(base013_sub_823F8550);
REX_EXTERN(base013_sub_823FDF88);
REX_EXTERN(base013_sub_823F92E0);
REX_EXTERN(base013_sub_824325A0);
REX_EXTERN(__imp__base013_sub_82174870);
#if SSF2T_TITLE_UPDATE_IMAGE
REX_EXTERN(__imp__tu023_sub_82177748);
REX_EXTERN(tu023_sub_82175E68);
REX_EXTERN(tu023_sub_823F8CC0);
REX_EXTERN(tu023_sub_823FE638);
REX_EXTERN(tu023_sub_823F9A50);
REX_EXTERN(tu023_sub_82432CD8);
REX_EXTERN(__imp__tu023_sub_82174890);
#endif

namespace ssf2t::character {
namespace {

struct Base013Roster {
  static constexpr uint32_t kLive = 0x83CA6C9C;
  static constexpr uint32_t kMode = 0x83CA294F;
  static constexpr uint32_t kUi = 0x847FAF4C;
  static constexpr uint32_t kMysteryCell = 0x83BE599C;
  static constexpr uint32_t kWidescreen = Base013Fight::kWidescreenDisplayFlag;
  static constexpr PPCFunc* kSidePanels = __imp__base013_sub_82174870;
  static void DrawQuad(PPCContext& ctx, uint8_t* base) { base013_sub_82175E48(ctx, base); }
  static void BindTexture(PPCContext& ctx, uint8_t* base) { base013_sub_823F8550(ctx, base); }
  static void CreateTexture(PPCContext& ctx, uint8_t* base) { base013_sub_823FDF88(ctx, base); }
  static void ReadTexture(PPCContext& ctx, uint8_t* base) { base013_sub_823F92E0(ctx, base); }
  static void FindElement(PPCContext& ctx, uint8_t* base) { base013_sub_824325A0(ctx, base); }
};

#if SSF2T_TITLE_UPDATE_IMAGE
struct TitleUpdate023Roster {
  static constexpr uint32_t kLive = 0x83CA71B4;
  static constexpr uint32_t kMode = 0x83CA2E67;
  static constexpr uint32_t kUi = 0x847FB46C;
  static constexpr uint32_t kMysteryCell = 0x83BE5A1C;
  static constexpr uint32_t kWidescreen = TitleUpdate023Fight::kWidescreenDisplayFlag;
  static constexpr PPCFunc* kSidePanels = __imp__tu023_sub_82174890;
  static void DrawQuad(PPCContext& ctx, uint8_t* base) { tu023_sub_82175E68(ctx, base); }
  static void BindTexture(PPCContext& ctx, uint8_t* base) { tu023_sub_823F8CC0(ctx, base); }
  static void CreateTexture(PPCContext& ctx, uint8_t* base) { tu023_sub_823FE638(ctx, base); }
  static void ReadTexture(PPCContext& ctx, uint8_t* base) { tu023_sub_823F9A50(ctx, base); }
  static void FindElement(PPCContext& ctx, uint8_t* base) { tu023_sub_82432CD8(ctx, base); }
};
#endif

constexpr uint32_t kOpaqueWhite = 0xFFFFFFFFu;
constexpr uint8_t kCellFileFlags = 0;
constexpr std::array<uint8_t, 4> kEmptyCellColour = {8, 14, 44, 255};

std::filesystem::path g_packages;
std::filesystem::path g_game;

PortraitImage LoadUltraCell(UltraPortrait which) {
  PortraitImage image = LoadUltraPortrait(g_packages / kUltraPortraitFile, which);
  if (!image.error) ApplyRosterFrame(image, LoadAkumaPortrait(g_game / "flog_x360.fpg"));
  return image;
}

PortraitImage MakeEmptyCell() {
  const PortraitImage frame = LoadAkumaPortrait(g_game / "flog_x360.fpg");
  PortraitImage image = frame;
  for (size_t i = 0; i < image.rgba.size(); ++i) image.rgba[i] = kEmptyCellColour[i % kEmptyCellColour.size()];
  ApplyRosterFrame(image, frame);
  return image;
}

PortraitImage LoadCellArt(RosterArt art) {
  switch (art) {
    case RosterArt::kAkuma:
      return LoadAkumaPortrait(g_game / "flog_x360.fpg");
    case RosterArt::kEvilRyu:
      return LoadUltraCell(UltraPortrait::kEvilRyu);
    case RosterArt::kViolentKen:
      return LoadUltraCell(UltraPortrait::kViolentKen);
    case RosterArt::kEmpty:
      return MakeEmptyCell();
    case RosterArt::kEvilRyuName:
      return LoadEvilRyuAsset(g_packages / kEvilRyuAssetFile, EvilRyuAsset::kNameGraphic);
    case RosterArt::kViolentKenName:
      return LoadEvilRyuAsset(g_packages / kViolentKenAssetFile, EvilRyuAsset::kNameGraphic);
  }
  return {};
}

struct CellTexture {
  bool attempted = false;
  uint32_t wrapper = 0;
  GuestCellImage image;
};

template <typename H>
const CellTexture* TextureFor(RosterArt art, PPCContext& ctx, uint8_t* base) {
  static std::array<CellTexture, kRosterArtCount> textures;
  CellTexture& texture = textures[size_t(art)];
  if (!texture.attempted) {
    texture.attempted = true;
    const PortraitImage image = LoadCellArt(art);
    if (image.error) {
      REXLOG_ERROR("Roster cell {} failed at '{}'", int(art), image.error);
      return nullptr;
    }
    texture.image = ToGuestCellImage(image);
    texture.wrapper = BuildArgbTexture<H>(texture.image.argb.data(), uint32_t(texture.image.width),
                                          uint32_t(texture.image.height), kCellFileFlags, ctx, base);
    texture.image.argb = {};
    if (texture.wrapper == 0) REXLOG_ERROR("Roster cell {} failed at 'create texture'", int(art));
  }
  return texture.wrapper != 0 ? &texture : nullptr;
}

template <typename H>
void DrawCell(uint32_t wrapper, const ArcadeQuad& quad, PPCContext& ctx, uint8_t* base) {
  ctx.r3.u64 = wrapper + kArgbTextureObject;
  H::BindTexture(ctx, base);
  ctx.f1.f64 = quad.x;
  ctx.f2.f64 = quad.y;
  ctx.f3.f64 = quad.width;
  ctx.f4.f64 = quad.height;
  ctx.r7.u64 = kOpaqueWhite;
  ctx.r8.u64 = 0;
  H::DrawQuad(ctx, base);
}

template <typename H>
void DrawPictureCell(RosterArt art, const ViewRect& picture, PPCContext& ctx, uint8_t* base) {
  if (const CellTexture* texture = TextureFor<H>(art, ctx, base)) {
    DrawCell<H>(texture->wrapper, PictureToArcade(PaddedPicture(picture, texture->image)), ctx, base);
  }
}

template <typename H>
void DrawNamePlate(int side, RosterArt art, int arcade_shift, PPCContext& ctx, uint8_t* base) {
  if (const CellTexture* texture = TextureFor<H>(art, ctx, base)) {
    const ViewRect plate = NamePlatePicture(side, texture->image.art_width, texture->image.art_height,
                                            arcade_shift);
    DrawCell<H>(texture->wrapper, PictureToArcade(PaddedPicture(plate, texture->image)), ctx, base);
  }
}

template <typename H>
RosterCellInputs ReadInputs(const uint8_t* base) {
  const uint8_t game_mode = *GuestHost(base, H::kMode);
  const SecretCells cells = SecretCellsFor(game_mode);
  RosterCellInputs in;
  in.arcade = game_mode == kArcadeGameMode;
  in.akuma = cells.akuma;
  in.evil_ryu = cells.evil_ryu;
  in.violent_ken = cells.violent_ken;
  in.live1 = *GuestHost(base, H::kLive);
  in.live2 = *GuestHost(base, H::kLive + 1);
  for (int side = 0; side < 2; ++side) {
    in.on_evil_ryu[size_t(side)] = GlobalUltraNavigation().OnEvilRyu(side);
    in.on_violent_ken[size_t(side)] = GlobalUltraNavigation().OnViolentKen(side);
    in.guest_name_drawn[size_t(side)] = GuestNameDrawnRecently(side);
  }
  return in;
}

struct OpeningGrid {
  bool active = false;
  uint8_t game_mode = 0;
  bool full_width = true;
};
thread_local OpeningGrid t_opening;
thread_local bool t_side_panels_drawn = false;

constexpr std::array<uint32_t, 2> kHandicap = {ElementHash("p1_handicap"), ElementHash("p2_handicap")};
constexpr uint32_t kUiScreen = 136;
constexpr uint32_t kElementChanges = 112;
constexpr uint32_t kElementMoved = 0x18;
constexpr uint32_t kElementX = 128;
constexpr float kUiPerPicture = 1.5f;

// The handicap rulers are interface elements, laid out around x = 0, so the pass's quads do not carry them along.
template <typename H>
void PlaceHandicap(const std::array<int, 2>& arcade_shift, PPCContext& ctx, uint8_t* base) {
  const uint32_t ui = LoadBE32(GuestHost(base, H::kUi), 0);
  const uint32_t screen = ui != 0 ? LoadBE32(GuestHost(base, ui + kUiScreen), 0) : 0;
  if (screen == 0) return;
  for (size_t side = 0; side < 2; ++side) {
    const PPCContext saved = ctx;
    ctx.r3.u64 = screen;
    ctx.r4.u64 = kHandicap[side];
    H::FindElement(ctx, base);
    const uint32_t element = ctx.r3.u32;
    ctx = saved;
    if (element == 0) continue;
    const float x = float(arcade_shift[side]) * kArcadeToPictureX * kUiPerPicture;
    if (std::bit_cast<float>(LoadBE32(GuestHost(base, element + kElementX), 0)) == x) continue;
    GuestStoreBE32(base, element + kElementX, std::bit_cast<uint32_t>(x));
    GuestStoreBE32(base, element + kElementChanges,
                   LoadBE32(GuestHost(base, element + kElementChanges), 0) | kElementMoved);
  }
}

// The guest draws its side panels last, over the room the open grid's portraits and texts take, so there they come
// first.
template <typename H>
void DrawOpenGrid(uint8_t game_mode, bool full_width, PPCContext& ctx, uint8_t* base, PPCFunc* original) {
  const PPCContext saved = ctx;
  H::kSidePanels(ctx, base);
  ctx = saved;
  t_side_panels_drawn = true;
  t_opening = {true, game_mode, full_width};
  original(ctx, base);
  t_opening.active = false;
}

void DrawSidePanels(PPCContext& ctx, uint8_t* base, PPCFunc* original) {
  if (!std::exchange(t_side_panels_drawn, false)) original(ctx, base);
}

// Runs at the end of the pass that draws the original cells, so the cells share the pass's lifetime and every later
// layer: the cursors, the markers and the guest's full screen fade quad all land on top of them.
template <typename H>
void DrawRoster(PPCContext& ctx, uint8_t* base, PPCFunc* original) {
  const RosterCellPlan plan = PlanRosterCells(ReadInputs<H>(base));
  const uint8_t game_mode = *GuestHost(base, H::kMode);
  const bool widescreen = *GuestHost(base, H::kWidescreen) != 0;
  const bool full_width = GridAtFullWidth(game_mode, widescreen);
  std::array<int, 2> side_shift{};
  if (plan.extended) {
    side_shift = {GridSideShift(game_mode, 0, widescreen), GridSideShift(game_mode, 1, widescreen)};
  }
  PlaceHandicap<H>(side_shift, ctx, base);
  if (!plan.extended) return original(ctx, base);
  DrawOpenGrid<H>(game_mode, full_width, ctx, base, original);

  const PPCContext saved = ctx;
  const uint32_t mystery = LoadBE32(GuestHost(base, H::kMysteryCell), 0);
  if (plan.mysteries && mystery != 0) {
    for (const int column : {0, kGridColumns - 1}) {
      DrawCell<H>(mystery, GridCellQuad({0, column}, full_width), ctx, base);
    }
  }
  const auto draw = [&](bool shown, RosterArt art, int row) {
    if (shown) DrawPictureCell<H>(art, ArcadeToPicture(SecretCellQuad(row, full_width)), ctx, base);
  };
  draw(plan.akuma, RosterArt::kAkuma, 0);
  draw(plan.evil_ryu, RosterArt::kEvilRyu, 1);
  draw(plan.violent_ken, RosterArt::kViolentKen, 2);
  for (int row = 0; row < kGridRows; ++row) draw(plan.empty[size_t(row)], RosterArt::kEmpty, row);
  for (int side = 0; side < 2; ++side) {
    const size_t at = size_t(side);
    if (plan.names[at]) DrawNamePlate<H>(side, *plan.names[at], side_shift[at], ctx, base);
  }
  ctx = saved;
}

}  // namespace

void SetRosterCellDirectories(const std::filesystem::path& packages, const std::filesystem::path& game) {
  g_packages = packages;
  g_game = game;
}

void PlaceRosterQuad(const PPCContext& ctx, uint8_t* base) {
  if (!t_opening.active || ctx.r4.u32 != kQuadVertices) return;
  std::array<uint8_t*, kQuadVertices> vertices;
  std::array<float, kQuadVertices> xs, ys;
  for (uint32_t i = 0; i < kQuadVertices; ++i) {
    vertices[i] = GuestHost(base, ctx.r5.u32 + i * kQuadVertexStride);
    xs[i] = (std::bit_cast<float>(LoadBE32(vertices[i], 0)) - kCanvasOrigin) / kCanvasPerArcadeX;
    ys[i] = (std::bit_cast<float>(LoadBE32(vertices[i], 4)) - kCanvasOrigin) / kCanvasPerArcadeY;
  }
  const auto [left, right] = std::minmax_element(xs.begin(), xs.end());
  const auto [bottom, top] = std::minmax_element(ys.begin(), ys.end());
  const GridPoint shift = GridQuadShift(t_opening.game_mode, {*left, *bottom, *right - *left, *top - *bottom});
  for (uint32_t i = 0; i < kQuadVertices; ++i) {
    const float x = FitGridX(xs[i] + float(shift.x), t_opening.full_width) * kCanvasPerArcadeX + kCanvasOrigin;
    const float y = std::bit_cast<float>(LoadBE32(vertices[i], 4)) + float(shift.y) * kCanvasPerArcadeY;
    StoreBE32(vertices[i], 0, std::bit_cast<uint32_t>(x));
    StoreBE32(vertices[i], 4, std::bit_cast<uint32_t>(y));
  }
}

}  // namespace ssf2t::character

REX_HOOK_RAW(base013_sub_82177728) {
  ssf2t::character::DrawRoster<ssf2t::character::Base013Roster>(ctx, base, __imp__base013_sub_82177728);
}

REX_HOOK_RAW(base013_sub_82174870) {
  ssf2t::character::DrawSidePanels(ctx, base, __imp__base013_sub_82174870);
}

#if SSF2T_TITLE_UPDATE_IMAGE
REX_HOOK_RAW(tu023_sub_82177748) {
  ssf2t::character::DrawRoster<ssf2t::character::TitleUpdate023Roster>(ctx, base, __imp__tu023_sub_82177748);
}

REX_HOOK_RAW(tu023_sub_82174890) {
  ssf2t::character::DrawSidePanels(ctx, base, __imp__tu023_sub_82174890);
}
#endif
