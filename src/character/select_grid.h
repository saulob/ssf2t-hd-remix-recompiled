#pragma once

#include <array>
#include <cstdint>
#include <optional>

#include "character/akuma_navigation.h"
#include "character/secret_select.h"
#include "character/ultra_navigation.h"
#include "character/ultra_select_presentation.h"

namespace ssf2t::character {

// The Character Select grid of every mode, opened by one column in the middle for the secret characters.
// A cell holds the id the cursor uses: a guest id, or the host id of an Ultra fighter, who plays on his carrier's.
inline constexpr int kGridRows = 3;
inline constexpr int kGridColumns = 7;
inline constexpr int kSecretColumn = 3;

inline constexpr std::array<std::array<uint8_t, kGridColumns>, kGridRows> kSelectGrid = {{
    {16, 0, 1, kAkumaSelect, 2, 3, 17},
    {10, 4, 5, kEvilRyuCursorLive, 6, 7, 9},
    {11, 13, 14, kViolentKenCursorLive, 15, 12, 8},
}};

struct GridCell {
  int row = 0;
  int column = 0;
  bool operator==(const GridCell&) const = default;
};

constexpr uint8_t GridIdAt(GridCell cell) { return kSelectGrid[size_t(cell.row)][size_t(cell.column)]; }

constexpr std::optional<GridCell> FindGridCell(uint8_t id) {
  for (int row = 0; row < kGridRows; ++row) {
    for (int column = 0; column < kGridColumns; ++column) {
      if (GridIdAt({row, column}) == id) return GridCell{row, column};
    }
  }
  return std::nullopt;
}

constexpr bool GridIdAvailable(uint8_t id, const SecretCells& cells) {
  if (id == kAkumaSelect) return cells.akuma;
  if (id == kEvilRyuCursorLive) return cells.evil_ryu;
  if (id == kViolentKenCursorLive) return cells.violent_ken;
  return true;
}

// Without a secret character the guest keeps its own grid, 2x8 in Arcade and 3x6 in the other modes.
constexpr bool UsesExtendedGrid(const SecretCells& cells) { return cells.any(); }

// Positions are in arcade units, y up, as the guest's own tables.
inline constexpr int kGridCellSize = 32;
inline constexpr int kGridTopRowY = 64;
inline constexpr int kGridHalfShift = kGridCellSize / 2;

struct GridPoint {
  int x = 0;
  int y = 0;
  bool operator==(const GridPoint&) const = default;
};

constexpr GridPoint GridCellOrigin(GridCell cell) {
  return {kScreenCentreX - kGridHalfShift + (cell.column - kSecretColumn) * kGridCellSize,
          kGridTopRowY - cell.row * kGridCellSize};
}

constexpr GridPoint GridCursorPoint(GridCell cell) {
  const GridPoint origin = GridCellOrigin(cell);
  return {origin.x + kGridCellSize / 2, origin.y + kGridCellSize / 2};
}

// A quad of the guest's roster pass, by its lower left corner.
struct GridQuad {
  float x = 0;
  float y = 0;
  float width = 0;
  float height = 0;
};

// The guest's own Arcade cells, by id.
inline constexpr std::array<GridPoint, 16> kArcadeCells = {{
    {64, 32}, {96, 32}, {128, 32}, {160, 32}, {64, 0}, {96, 0}, {128, 0}, {160, 0},
    {288, 0}, {288, 32}, {256, 32}, {256, 0}, {192, 0}, {192, 32}, {224, 32}, {224, 0},
}};
inline constexpr GridPoint kGuestAkumaCell = {176, 96};

constexpr bool GridNear(float a, int b) { return a - float(b) > -1.0f && a - float(b) < 1.0f; }

// Arcade's large portraits hang above the grid, so only its cells move.
constexpr GridPoint ArcadeQuadShift(const GridQuad& quad) {
  if (!GridNear(quad.width, kGridCellSize) || !GridNear(quad.height, kGridCellSize)) return {};
  const auto to = [&](uint8_t id, GridPoint from) {
    const GridPoint origin = GridCellOrigin(*FindGridCell(id));
    return GridPoint{origin.x - from.x, origin.y - from.y};
  };
  const auto at = [&](GridPoint cell) { return GridNear(quad.x, cell.x) && GridNear(quad.y, cell.y); };
  for (size_t id = 0; id < kArcadeCells.size(); ++id) {
    if (at(kArcadeCells[id])) return to(uint8_t(id), kArcadeCells[id]);
  }
  return at(kGuestAkumaCell) ? to(kAkumaSelect, kGuestAkumaCell) : GridPoint{};
}

// How far the guest's own quad moves. Its Akuma cell, drawn while he is hovered, is the only one on the centre line.
constexpr GridPoint GridQuadShift(uint8_t game_mode, const GridQuad& quad) {
  if (game_mode == kArcadeGameMode) return ArcadeQuadShift(quad);
  const float offset = quad.x + quad.width * 0.5f - float(kScreenCentreX);
  if (offset > -1.0f && offset < 1.0f) return {0, -kGridCellSize};
  return {offset < 0 ? -kGridHalfShift : kGridHalfShift, 0};
}

// Outside Arcade the grid and the two portraits beside it are one column wider than the guest's. A widescreen picture
// has the room at its sides; a 5:4 one ends where the guest's portraits did, so there the whole width is scaled back.
constexpr bool GridAtFullWidth(uint8_t game_mode, bool widescreen) {
  return widescreen || game_mode == kArcadeGameMode;
}
inline constexpr int kLargePortraitSize = 96;
inline constexpr int kOpenGridWidth = kGridColumns * kGridCellSize + 2 * kLargePortraitSize;
inline constexpr int kNativeGridWidth = kOpenGridWidth - kGridCellSize;

constexpr float FitGridX(float x, bool full_width) {
  if (full_width) return x;
  return float(kScreenCentreX) + (x - float(kScreenCentreX)) * float(kNativeGridWidth) / float(kOpenGridWidth);
}

// The names and labels of a side follow its large portrait, which Arcade and the narrow grid leave where it was.
constexpr int GridSideShift(uint8_t game_mode, int side, bool widescreen) {
  if (!widescreen || game_mode == kArcadeGameMode) return 0;
  return side == 0 ? -kGridHalfShift : kGridHalfShift;
}

// Arcade's sprites, by object index and in the guest's own units, y down. The third row takes the room of the title,
// which goes to its place in the other modes; Press Start leaves it that room, and each player's name, label and
// country close up to the portrait above them, clear of the grid.
struct SpriteShift {
  int x = 0;
  int y = 0;
  bool operator==(const SpriteShift&) const = default;
};

struct SpriteLine {
  uint32_t first = 0;
  uint32_t last = 0;
  SpriteShift shift;
};

inline constexpr uint32_t kFirstTextSprite = 502;
inline constexpr SpriteShift kArcadePlayerShift = {0, -16};
inline constexpr std::array<SpriteLine, 4> kArcadeLines = {{
    {502, 508, {-24, 0}},            // player 1's Press Start
    {509, 515, {32, 0}},             // player 2's
    {546, 553, {0, -140}},           // the title
    {554, 597, kArcadePlayerShift},  // player labels and names
}};
inline constexpr int kArcadePlayerTop = 128;
inline constexpr int kArcadePlayerColumns[2] = {64, 304};

constexpr SpriteShift ArcadeSpriteShift(uint32_t index, int x, int y) {
  for (const SpriteLine& line : kArcadeLines) {
    if (index >= line.first && index <= line.last) return line.shift;
  }
  const bool beside_grid = x < kArcadePlayerColumns[0] || x >= kArcadePlayerColumns[1];
  return index < kFirstTextSprite && beside_grid && y >= kArcadePlayerTop ? kArcadePlayerShift : SpriteShift{};
}

// The cell under the guest's own Akuma, whose Up is the game's secret route to him. Classic Arcade has no such
// route; online only an agreed Akuma is open, and he has his own cell.
inline constexpr uint8_t kHondaLive = 1;
inline constexpr uint8_t kGuileLive = 3;
inline constexpr uint8_t kNoRoute = 0xFF;

constexpr uint8_t SecretRouteLive(uint8_t game_mode, uint8_t hd_style) {
  if (OnlineSelectMode(game_mode)) return kNoRoute;
  if (game_mode != kArcadeGameMode) return kHondaLive;
  return ClassicStyle(hd_style) ? kNoRoute : kGuileLive;
}

// Whether the host makes the move: on the open grid, and online on the guest's own, whose table leads to a closed Akuma.
constexpr bool HostMovesCursor(uint8_t game_mode, const SecretCells& cells, uint8_t live, PadDirection direction) {
  return UsesExtendedGrid(cells) ||
         (OnlineSelectMode(game_mode) && live == kHondaLive && direction == PadDirection::kUp);
}

// Rows and columns wrap as in the guest's 3x6 move table, past the cells that cannot be selected. Returns nothing when
// the move is the guest's own: with the Akuma option off, the game's secret route to him still works.
constexpr std::optional<uint8_t> GridMove(uint8_t id, PadDirection direction, const SecretCells& cells,
                                          uint8_t secret_route = kHondaLive) {
  if (!cells.akuma && (id == kAkumaSelect || (id == secret_route && direction == PadDirection::kUp))) return std::nullopt;
  const std::optional<GridCell> from = FindGridCell(id);
  if (!from) return std::nullopt;
  const int down = direction == PadDirection::kDown ? 1 : direction == PadDirection::kUp ? kGridRows - 1 : 0;
  const int right = direction == PadDirection::kRight ? 1 : direction == PadDirection::kLeft ? kGridColumns - 1 : 0;
  GridCell to = *from;
  do {
    to = {(to.row + down) % kGridRows, (to.column + right) % kGridColumns};
  } while (to != *from && !GridIdAvailable(GridIdAt(to), cells));
  return GridIdAt(to);
}

constexpr FighterIdentity GridIdentity(uint8_t id) {
  if (id == kEvilRyuCursorLive) return FighterIdentity::kEvilRyu;
  return id == kViolentKenCursorLive ? FighterIdentity::kViolentKen : FighterIdentity::kGuest;
}

constexpr uint8_t GridCarrier(uint8_t id) {
  if (id == kEvilRyuCursorLive) return kEvilRyuCarrierLive;
  return id == kViolentKenCursorLive ? kViolentKenCarrierLive : id;
}

inline uint8_t SelectedGridId(const UltraNavigation& ultra, int side, uint8_t live, const SecretCells& cells) {
  if (cells.evil_ryu && ultra.OnEvilRyu(side)) return kEvilRyuCursorLive;
  return cells.violent_ken && ultra.OnViolentKen(side) ? kViolentKenCursorLive : live;
}

// Moves a side's cursor and the identity it asks for, and returns its new live id; nothing when the guest moves it.
inline std::optional<uint8_t> MoveOnGrid(UltraNavigation& ultra, int side, uint8_t live, PadDirection direction,
                                         const SecretCells& cells, uint8_t secret_route = kHondaLive) {
  const std::optional<uint8_t> next =
      GridMove(SelectedGridId(ultra, side, live, cells), direction, cells, secret_route);
  if (!next) return std::nullopt;
  const FighterIdentity identity = GridIdentity(*next);
  if (identity != FighterIdentity::kGuest || ultra.OnUltraCell(side)) ultra.Select(side, identity);
  return GridCarrier(*next);
}

}  // namespace ssf2t::character
