// Issue #23: the 7x3 Character Select grid against the approved picture, the guest's own tables and every pad move.
// The limits are read off the picture and the original screen, never from the code under test. A mutant build names the
// check that must catch it, and may name one that must still pass.

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstdio>
#include <fstream>
#include <initializer_list>
#include <iterator>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "character/fighter_identity.h"
#include "character/select_grid.h"
#include "character/ultra_navigation.h"

namespace {

#if defined(SSF2T_EXPECTED_CHECK)
constexpr bool kMutant = true;
constexpr char kExpectedCheck[] = SSF2T_EXPECTED_CHECK;
#else
constexpr bool kMutant = false;
constexpr char kExpectedCheck[] = "";
#endif
#if defined(SSF2T_SPARED_CHECK)
constexpr char kSparedCheck[] = SSF2T_SPARED_CHECK;
#else
constexpr char kSparedCheck[] = "";
#endif

using namespace ssf2t::character;

struct Report {
  int checks = 0;
  int failures = 0;
  std::array<const char*, 64> failed{};

  constexpr void Check(bool ok, const char* what) {
    ++checks;
    if (ok) return;
    for (int i = 0; i < std::min(failures, int(failed.size())); ++i) {
      if (std::string_view(failed[size_t(i)]) == what) return;
    }
    if (failures < int(failed.size())) failed[size_t(failures)] = what;
    ++failures;
  }
};

constexpr double Abs(double value) { return value < 0 ? -value : value; }
constexpr bool Near(double a, double b, double tolerance) { return Abs(a - b) <= tolerance; }

enum Fighter : uint8_t {
  kRyu = 0, kHonda = 1, kBlanka = 2, kGuile = 3, kKen = 4, kChunLi = 5, kZangief = 6, kDhalsim = 7, kMBison = 8,
  kSagat = 9, kBalrog = 10, kVega = 11, kCammy = 12, kTHawk = 13, kFeiLong = 14, kDeeJay = 15,
  kLeftMystery = 16, kRightMystery = 17, kEvilRyu = 18, kViolentKen = 19, kAkuma = 32,
};

constexpr int kRows = 3;
constexpr int kColumns = 7;
constexpr uint8_t kApproved[kRows][kColumns] = {
    {kLeftMystery, kRyu, kHonda, kAkuma, kBlanka, kGuile, kRightMystery},
    {kBalrog, kKen, kChunLi, kEvilRyu, kZangief, kDhalsim, kSagat},
    {kVega, kTHawk, kFeiLong, kViolentKen, kDeeJay, kCammy, kMBison},
};

constexpr char kLayout[] = "the 21 cells are the approved ones";
constexpr char kNoDuplicates[] = "no fighter has two cells";
constexpr char kColumnFour[] = "Akuma, Evil Ryu and Violent Ken fill the fourth column";
constexpr char kCentred[] = "the grid is centred on the screen";
constexpr char kGridEdges[] = "the grid spans the approved width";
constexpr char kCellSize[] = "every cell has the original size";
constexpr char kSpacing[] = "the cells touch and never overlap";
constexpr char kRowsKept[] = "the three rows keep the original heights";
constexpr char kClearOfP1[] = "no cell overlaps player 1's large portrait";
constexpr char kClearOfP2[] = "no cell overlaps player 2's large portrait";
constexpr char kPortraitP1[] = "player 1's large portrait is where the picture has it";
constexpr char kPortraitP2[] = "player 2's large portrait is where the picture has it";
constexpr char kPortraitSize[] = "a large portrait keeps its size";
constexpr char kSymmetry[] = "the two sides mirror each other";
constexpr char kMapFree[] = "nothing is drawn over the world map";
constexpr char kOldPlacesGone[] = "the old places of the three fighters are empty";
constexpr char kOnScreen[] = "nothing leaves the picture";
constexpr char kCursorInCell[] = "each cursor is centred on its cell";
constexpr char kLabelsFollow[] = "the names and labels follow their portrait on both sides";
constexpr char kRequiredMoves[] = "the approved moves lead to the approved cells";
constexpr char kTorus[] = "every move wraps along its row or column, past closed cells only";
constexpr char kNeverClosed[] = "no move lands on a closed cell";
constexpr char kReachable[] = "every open cell is reachable from every other";
constexpr char kReversible[] = "the opposite move goes back";
constexpr char kGuestMoves[] = "with no secret fighter the moves are the guest's";
constexpr char kAkumaRoute[] = "with the Akuma option off, the game's own route to him is left to the guest";
constexpr char kConfirmed[] = "the confirmed fighter is the one in the cell";
constexpr char kCarriers[] = "the Ultra fighters keep their carriers and the others their ids";
constexpr char kModes[] = "every mode opens the grid for a secret fighter, and only then";
constexpr char kArcadeCells[] = "Arcade's cells are the ones of the other modes";
constexpr char kArcadePortraits[] = "Arcade's large portraits stay above the grid";
constexpr char kArcadeTitle[] = "Arcade's title is above the map, clear of the third row and the timer";
constexpr char kArcadeSprites[] = "Arcade's texts and flags are in the approved places";
constexpr char kArcadeApart[] = "nothing on Arcade's screen shares the room of anything else";
constexpr char kSidesApart[] = "a side's choice never moves the other side";

struct Rect {
  double left = 0;
  double top = 0;
  double right = 0;
  double bottom = 0;
  constexpr double width() const { return right - left; }
  constexpr double height() const { return bottom - top; }
  constexpr double centre_x() const { return (left + right) / 2; }
  constexpr bool Overlaps(const Rect& other, double slack) const {
    return left < other.right - slack && other.left < right - slack && top < other.bottom - slack &&
           other.top < bottom - slack;
  }
};

constexpr double kWidth = 1280;
constexpr double kHeight = 720;

// The guest's roster quad and its projection outside a fight, on a 1280x720 picture. The projection shows
// 640 / 0.7778 canvas units on every format but 5:4, which shows 640.
constexpr double PictureX(double x, bool widescreen) {
  const double visible = widescreen ? 640.0 / 0.7778 : 640.0;
  return (x * 1.583 + 16.0 + (visible - 640.0) / 2) * kWidth / visible;
}
constexpr double PictureY(double y) { return kHeight - (y * 2.0 + 16.0) * 1.5; }
constexpr Rect Picture(double left, double right, double y, double size, bool widescreen) {
  return {PictureX(left, widescreen), PictureY(y + size), PictureX(right, widescreen), PictureY(y)};
}

// The guest's own squares, by its tables. TestGuestTables reads the cells back from both images.
struct Square {
  uint8_t id = 0;
  double x = 0;
  double y = 0;
};
constexpr Square kGuestCells[] = {
    {kLeftMystery, 96, 64}, {kRyu, 128, 64},  {kHonda, 160, 64},   {kBlanka, 192, 64},  {kGuile, 224, 64},
    {kRightMystery, 256, 64},
    {kBalrog, 96, 32},      {kKen, 128, 32},  {kChunLi, 160, 32},  {kZangief, 192, 32}, {kDhalsim, 224, 32},
    {kSagat, 256, 32},
    {kVega, 96, 0},         {kTHawk, 128, 0}, {kFeiLong, 160, 0},  {kDeeJay, 192, 0},   {kCammy, 224, 0},
    {kMBison, 256, 0},
};
constexpr Square kGuestAkuma = {kAkuma, 176, 96};
constexpr Square kGuestArcadeCells[] = {
    {kRyu, 64, 32},   {kHonda, 96, 32}, {kBlanka, 128, 32},  {kGuile, 160, 32},  {kTHawk, 192, 32}, {kFeiLong, 224, 32},
    {kBalrog, 256, 32}, {kSagat, 288, 32},
    {kKen, 64, 0},    {kChunLi, 96, 0}, {kZangief, 128, 0},  {kDhalsim, 160, 0}, {kCammy, 192, 0},  {kDeeJay, 224, 0},
    {kVega, 256, 0},  {kMBison, 288, 0},
};
constexpr uint8_t kArcadeMode = 0, kVersusMode = 1;
constexpr uint8_t kClassicStyle = 0, kRemixStyle = 1;
constexpr double kCell = 32;
constexpr double kPortrait = 96;
constexpr double kGuestPortraitX[2] = {0, 288.2};

// What the quad hook does to one of the guest's squares.
constexpr Rect Moved(const Square& square, double size, bool widescreen, uint8_t mode = kVersusMode) {
  const GridPoint shift = GridQuadShift(mode, {float(square.x), float(square.y), float(size), float(size)});
  return Picture(double(FitGridX(float(square.x + shift.x), widescreen)),
                 double(FitGridX(float(square.x + size + shift.x), widescreen)), square.y + shift.y, size, widescreen);
}

constexpr Rect DrawnCell(uint8_t id, bool widescreen = true) {
  for (const Square& square : kGuestCells) {
    if (square.id == id) return Moved(square, kCell, widescreen);
  }
  const std::optional<GridCell> cell = FindGridCell(id);
  if (!cell) return {};
  const GridPoint origin = GridCellOrigin(*cell);
  return Picture(double(FitGridX(float(origin.x), widescreen)), double(FitGridX(float(origin.x + kCell), widescreen)),
                 origin.y, kCell, widescreen);
}

constexpr Rect DrawnPortrait(int side, bool widescreen = true) {
  return Moved({0, kGuestPortraitX[side], 0}, kPortrait, widescreen);
}

constexpr void TestLayout(Report& report) {
  int fighters = 0, mysteries = 0;
  for (int row = 0; row < kRows; ++row) {
    for (int column = 0; column < kColumns; ++column) {
      const uint8_t id = kApproved[row][column];
      report.Check(kGridRows == kRows && kGridColumns == kColumns && GridIdAt({row, column}) == id, kLayout);
      const std::optional<GridCell> found = FindGridCell(GridIdAt({row, column}));
      report.Check(found && found->row == row && found->column == column, kNoDuplicates);
      (id == kLeftMystery || id == kRightMystery ? mysteries : fighters) += 1;
    }
  }
  report.Check(fighters == 19 && mysteries == 2, kLayout);
  report.Check(!FindGridCell(20) && !FindGridCell(31) && !FindGridCell(33), kLayout);
}

constexpr Rect kOldAkuma = Picture(176, 208, 96, 32, true);
constexpr Rect kOldEvilRyu = Picture(288, 320, 32, 32, true);
constexpr Rect kOldViolentKen = Picture(288, 320, 0, 32, true);
constexpr double kMapBottom = 408;

// Every limit is a pixel read off the approved 1280x720 picture; 3 is the reading error.
constexpr void TestApprovedPicture(Report& report) {
  constexpr double kRead = 3, kTouch = 1;
  const Rect p1 = DrawnPortrait(0), p2 = DrawnPortrait(1);
  report.Check(Near(p1.left, 129, kRead) && Near(p1.right, 364, kRead) && Near(p1.top, 408, 1), kPortraitP1);
  report.Check(Near(p2.right, 1151, kRead) && Near(p2.left, 916, kRead) && Near(p2.top, 408, 1), kPortraitP2);
  for (int side = 0; side < 2; ++side) {
    const Rect portrait = DrawnPortrait(side);
    report.Check(Near(portrait.width(), 236.4, 0.5) && Near(portrait.height(), 288, 0.5), kPortraitSize);
    report.Check(portrait.left >= 0 && portrait.right <= kWidth && portrait.bottom <= kHeight, kOnScreen);
  }
  report.Check(Near(p1.left + p2.right, kWidth, kTouch) && Near(p1.right + p2.left, kWidth, kTouch), kSymmetry);

  Rect grid = DrawnCell(kApproved[0][0]);
  for (int row = 0; row < kRows; ++row) {
    for (int column = 0; column < kColumns; ++column) {
      const uint8_t id = kApproved[row][column];
      const Rect cell = DrawnCell(id);
      grid = {std::min(grid.left, cell.left), std::min(grid.top, cell.top), std::max(grid.right, cell.right),
              std::max(grid.bottom, cell.bottom)};
      report.Check(Near(cell.width(), 78.8, 0.3) && Near(cell.height(), 96, 0.1), kCellSize);
      report.Check(Near(cell.top, 408 + 96 * row, 0.5), kRowsKept);
      report.Check(Near(cell.centre_x(), 640 + (column - 3) * 78.8, 1), column == 3 ? kColumnFour : kSpacing);
      report.Check(!cell.Overlaps(p1, kTouch), kClearOfP1);
      report.Check(!cell.Overlaps(p2, kTouch), kClearOfP2);
      report.Check(cell.top >= kMapBottom - 0.5, kMapFree);
      report.Check(!cell.Overlaps(kOldAkuma, kTouch), kOldPlacesGone);
      if (column > 0) report.Check(Near(DrawnCell(kApproved[row][column - 1]).right, cell.left, 0.5), kSpacing);
      const Rect mirror = DrawnCell(kApproved[row][kColumns - 1 - column]);
      report.Check(Near(cell.left + mirror.right, kWidth, 0.5), kSymmetry);

      const std::optional<GridCell> at = FindGridCell(id);
      const GridPoint cursor = at ? GridCursorPoint(*at) : GridPoint{};
      report.Check(Near(PictureX(cursor.x, true), cell.centre_x(), 0.5) &&
                       Near(PictureY(cursor.y), (cell.top + cell.bottom) / 2, 0.5),
                   kCursorInCell);
    }
  }
  report.Check(Near(grid.left, 365, kRead) && Near(grid.right, 915, kRead), kGridEdges);
  report.Check(Near(grid.centre_x(), 640, 0.5), kCentred);
  for (const uint8_t id : {uint8_t(kEvilRyu), uint8_t(kViolentKen)}) {
    report.Check(!DrawnCell(id).Overlaps(kOldEvilRyu, kTouch) && !DrawnCell(id).Overlaps(kOldViolentKen, kTouch),
                 kOldPlacesGone);
  }
  report.Check(Near(Moved(kGuestAkuma, kCell, true).left, DrawnCell(kAkuma).left, 0.01) &&
                   Near(Moved(kGuestAkuma, kCell, true).top, DrawnCell(kAkuma).top, 0.01),
               kColumnFour);

  for (int side = 0; side < 2; ++side) {
    const double moved = GridSideShift(kVersusMode, side, true);
    const double portrait = (DrawnPortrait(side).left - PictureX(kGuestPortraitX[side], true)) / (PictureX(1, true) - PictureX(0, true));
    report.Check(Near(moved, portrait, 0.01) && GridSideShift(kVersusMode, side, false) == 0, kLabelsFollow);
  }
}

// Arcade's sprites as the original screen has them: the object that carries each one, its place in the guest's units, y
// down, its art, and where the approved screen has it on a 1280x720 picture.
struct Sprite {
  uint32_t index;
  double x, y, art_x, art_y, width, height;
  Rect approved;
  const char* check;
};
constexpr double kLineHeight = 16;
constexpr Sprite kArcadeSpritePlaces[] = {
    {546, 128, 140, -15, 0, 170, 20, {445.4, 24, 864, 84}, kArcadeTitle},
    {558, 20, 129, -4, -1, 96, kLineHeight, {206.5, 360, 442.9, 408}, kArcadeSprites},
    {578, 308, 129, -4, -1, 96, kLineHeight, {915.7, 360, 1152.1, 408}, kArcadeSprites},
    {554, 16, 144, 0, 0, 32, kLineHeight, {206.5, 408, 285.3, 456}, kArcadeSprites},
    {556, 336, 144, 0, 2, 32, kLineHeight, {994.5, 414, 1073.3, 462}, kArcadeSprites},
    {493, 16, 160, 0, 0, 32, kLineHeight, {206.5, 456, 285.3, 504}, kArcadeSprites},
    {490, 336, 160, 0, 0, 32, kLineHeight, {994.5, 456, 1073.3, 504}, kArcadeSprites},
    {492, 8, 176, 0, 0, 48, 8, {186.8, 504, 305, 528}, kArcadeSprites},
    {489, 328, 176, 0, 0, 48, 8, {974.8, 504, 1093, 528}, kArcadeSprites},
    {502, 8, 0, 0, 0, 112, kLineHeight, {127.7, 24, 403.5, 72}, kArcadeSprites},
    {509, 256, 0, 0, 0, 112, kLineHeight, {876.3, 24, 1152.1, 72}, kArcadeSprites},
};
constexpr Rect kArcadeMap = {472, 189, 841, 360};
constexpr Rect kArcadeTimer = {600, 88, 690, 135};

constexpr Rect DrawnSprite(const Sprite& sprite) {
  const SpriteShift shift = ArcadeSpriteShift(sprite.index, int(sprite.x), int(sprite.y));
  const double left = PictureX(sprite.x + sprite.art_x + shift.x, true);
  const double top = 24 + 3 * (sprite.y + sprite.art_y + shift.y);
  return {left, top, PictureX(sprite.x + sprite.art_x + shift.x + sprite.width, true), top + 3 * sprite.height};
}

constexpr void TestArcadePicture(Report& report) {
  constexpr double kTouch = 1;
  const auto same = [](const Rect& a, const Rect& b, double tolerance) {
    return Near(a.left, b.left, tolerance) && Near(a.top, b.top, tolerance) && Near(a.right, b.right, tolerance) &&
           Near(a.bottom, b.bottom, tolerance);
  };
  for (const Square& square : kGuestArcadeCells) {
    report.Check(same(Moved(square, kCell, true, kArcadeMode), DrawnCell(square.id), 0.01), kArcadeCells);
  }
  report.Check(same(Moved(kGuestAkuma, kCell, true, kArcadeMode), DrawnCell(kAkuma), 0.01), kArcadeCells);

  const Rect portraits[2] = {Moved({0, 0, 112}, kPortrait, true, kArcadeMode),
                             Moved({0, kGuestPortraitX[1], 112}, kPortrait, true, kArcadeMode)};
  report.Check(same(portraits[0], {167.1, 72, 403.5, 360}, 0.5) && same(portraits[1], {876.8, 72, 1113.2, 360}, 0.5),
               kArcadePortraits);

  Rect grid = DrawnCell(kLeftMystery);
  grid.right = DrawnCell(kMBison).right, grid.bottom = DrawnCell(kMBison).bottom;
  const auto apart = [&](const Rect& rect) {
    return !rect.Overlaps(grid, kTouch) && !rect.Overlaps(kArcadeMap, kTouch) && !rect.Overlaps(kArcadeTimer, kTouch);
  };
  for (const Rect& portrait : portraits) report.Check(apart(portrait), kArcadeApart);
  for (const Sprite& sprite : kArcadeSpritePlaces) {
    const Rect drawn = DrawnSprite(sprite);
    report.Check(same(drawn, sprite.approved, 1), sprite.check);
    report.Check(apart(drawn), sprite.check == kArcadeTitle ? kArcadeTitle : kArcadeApart);
    for (const Rect& portrait : portraits) report.Check(!drawn.Overlaps(portrait, kTouch), kArcadeApart);
  }
  // The world map and the cursors are objects too, and stay.
  report.Check(ArcadeSpriteShift(300, 128, 96) == SpriteShift{} && ArcadeSpriteShift(300, 272, 160) == SpriteShift{} &&
                   ArcadeSpriteShift(480, 40, 100) == SpriteShift{},
               kArcadeSprites);
  for (const int side : {0, 1}) report.Check(GridSideShift(kArcadeMode, side, true) == 0, kArcadeSprites);
  report.Check(GridAtFullWidth(kArcadeMode, false) && !GridAtFullWidth(kVersusMode, false), kArcadeCells);
}

// The guest's canvas fills its picture on every format, so an output only scales it and centres it between bars.
struct Output {
  double width;
  double height;
  double ratio;  // of the guest's picture
};
constexpr double k16x9 = 16.0 / 9, k16x10 = 1.6, k21x9 = 21.0 / 9, k32x9 = 32.0 / 9, k4x3 = 4.0 / 3, k5x4 = 1.25;
constexpr Output kOutputs[] = {
    {1280, 720, k16x9},  {1920, 1080, k16x9}, {2560, 1440, k16x9}, {3840, 2160, k16x9}, {853, 480, k16x9},
    {1600, 900, k16x9},  {1280, 800, k16x10}, {1920, 1200, k16x10}, {2560, 1600, k16x10}, {1920, 1200, k16x9},
    {1680, 720, k21x9},  {2560, 1080, k21x9}, {3440, 1440, k21x9}, {3440, 1440, k16x9}, {1920, 540, k32x9},
    {5120, 1440, k32x9}, {1024, 768, k4x3},   {1600, 1200, k4x3},  {1600, 1200, k16x9}, {1280, 1024, k5x4},
    {2560, 2048, k5x4},
};

constexpr void TestOutputs(Report& report) {
  for (const Output& output : kOutputs) {
    const bool widescreen = output.ratio != k5x4;
    for (const bool letterbox : {false, true}) {
      for (const int scale : {1, 2, 3, 4}) {
        const double full_width = output.width * scale, full_height = output.height * scale;
        const double width = letterbox ? std::min(full_width, full_height * output.ratio) : full_width;
        const double height = letterbox ? width / output.ratio : full_height;
        const auto place = [&](const Rect& rect) {
          const double left = (full_width - width) / 2, top = (full_height - height) / 2;
          return Rect{left + rect.left * width / kWidth, top + rect.top * height / kHeight,
                      left + rect.right * width / kWidth, top + rect.bottom * height / kHeight};
        };
        const double pixel = width / kWidth;
        const Rect p1 = place(DrawnPortrait(0, widescreen)), p2 = place(DrawnPortrait(1, widescreen));
        const Rect first = place(DrawnCell(kLeftMystery, widescreen));
        const Rect last = place(DrawnCell(kMBison, widescreen));
        report.Check(p1.left >= 0 && p1.top >= 0 && p2.right <= full_width + 0.5 * scale && p2.bottom <= full_height,
                     kOnScreen);
        report.Check(Near((first.left + last.right) / 2, full_width / 2, pixel), kCentred);
        report.Check(Near(p1.left, full_width - p2.right, 1.5 * pixel), kSymmetry);
        report.Check(Near(p1.right, first.left, 1.5 * pixel), kClearOfP1);
        report.Check(Near(p2.left, last.right, 1.5 * pixel), kClearOfP2);
        for (int column = 1; column < kColumns; ++column) {
          report.Check(Near(place(DrawnCell(kApproved[1][column - 1], widescreen)).right,
                            place(DrawnCell(kApproved[1][column], widescreen)).left, 0.5 * pixel),
                       kSpacing);
        }
      }
    }
  }
  // 5:4 has no room at the sides: its portraits stay on the original outer edges.
  report.Check(Near(DrawnPortrait(0, false).left, PictureX(0, false), 0.5) &&
                   Near(DrawnPortrait(1, false).right, PictureX(384, false), 1.5),
               kOnScreen);
}

constexpr PadDirection kDirections[] = {PadDirection::kUp, PadDirection::kDown, PadDirection::kLeft,
                                        PadDirection::kRight};
constexpr PadDirection Opposite(PadDirection direction) {
  switch (direction) {
    case PadDirection::kUp: return PadDirection::kDown;
    case PadDirection::kDown: return PadDirection::kUp;
    case PadDirection::kLeft: return PadDirection::kRight;
    case PadDirection::kRight: return PadDirection::kLeft;
  }
  return direction;
}

constexpr bool Open(uint8_t id, const SecretCells& cells) {
  return id == kAkuma ? cells.akuma : id == kEvilRyu ? cells.evil_ryu : id == kViolentKen ? cells.violent_ken : true;
}

// The approved picture's own neighbours, wrapping like the original screen.
constexpr uint8_t ExpectedMove(uint8_t from, PadDirection direction, const SecretCells& cells) {
  int row = 0, column = 0;
  for (int r = 0; r < kRows; ++r) {
    for (int c = 0; c < kColumns; ++c) {
      if (kApproved[r][c] == from) row = r, column = c;
    }
  }
  for (;;) {
    if (direction == PadDirection::kUp) row = row == 0 ? kRows - 1 : row - 1;
    if (direction == PadDirection::kDown) row = row == kRows - 1 ? 0 : row + 1;
    if (direction == PadDirection::kLeft) column = column == 0 ? kColumns - 1 : column - 1;
    if (direction == PadDirection::kRight) column = column == kColumns - 1 ? 0 : column + 1;
    if (Open(kApproved[row][column], cells)) return kApproved[row][column];
  }
}

// Up from E. Honda, in Arcade from Guile, and in Classic Arcade and online from nobody.
struct Screen {
  uint8_t mode;
  uint8_t style;
  int route;
};
constexpr Screen kScreens[] = {{kVersusMode, kRemixStyle, kHonda},  {kVersusMode, kClassicStyle, kHonda},
                               {kArcadeMode, kRemixStyle, kGuile},  {kArcadeMode, kClassicStyle, -1},
                               {2, kRemixStyle, kHonda},            {3, kRemixStyle, -1}};

constexpr bool GuestRoute(uint8_t from, PadDirection direction, const SecretCells& cells, int route = kHonda) {
  return !cells.akuma && from == route && direction == PadDirection::kUp;
}

struct RequiredMove {
  uint8_t from;
  PadDirection direction;
  uint8_t to;
};
constexpr RequiredMove kRequired[] = {
    {kHonda, PadDirection::kRight, kAkuma},         {kAkuma, PadDirection::kRight, kBlanka},
    {kAkuma, PadDirection::kLeft, kHonda},          {kAkuma, PadDirection::kDown, kEvilRyu},
    {kChunLi, PadDirection::kRight, kEvilRyu},      {kEvilRyu, PadDirection::kLeft, kChunLi},
    {kEvilRyu, PadDirection::kRight, kZangief},     {kEvilRyu, PadDirection::kUp, kAkuma},
    {kEvilRyu, PadDirection::kDown, kViolentKen},   {kFeiLong, PadDirection::kRight, kViolentKen},
    {kViolentKen, PadDirection::kLeft, kFeiLong},   {kViolentKen, PadDirection::kRight, kDeeJay},
    {kViolentKen, PadDirection::kUp, kEvilRyu},     {kBlanka, PadDirection::kLeft, kAkuma},
    {kZangief, PadDirection::kLeft, kEvilRyu},      {kDeeJay, PadDirection::kLeft, kViolentKen},
    {kViolentKen, PadDirection::kDown, kAkuma},     {kAkuma, PadDirection::kUp, kViolentKen},
    {kLeftMystery, PadDirection::kLeft, kRightMystery}, {kRightMystery, PadDirection::kRight, kLeftMystery},
    {kSagat, PadDirection::kRight, kBalrog},        {kMBison, PadDirection::kRight, kVega},
    {kRyu, PadDirection::kUp, kTHawk},              {kCammy, PadDirection::kDown, kGuile},
};

constexpr SecretCells Offer(int bits) { return {(bits & 1) != 0, (bits & 2) != 0, (bits & 4) != 0}; }

constexpr void TestMoves(Report& report) {
  for (const Screen& screen : kScreens) {
    const uint8_t route = SecretRouteLive(screen.mode, screen.style);
    for (const RequiredMove& move : kRequired) {
      report.Check(GridMove(move.from, move.direction, Offer(7), route) == move.to, kRequiredMoves);
    }
    for (int bits = 1; bits < 8; ++bits) {
      const SecretCells cells = Offer(bits);
      for (const auto& row : kApproved) {
        for (const uint8_t from : row) {
          if (!Open(from, cells)) continue;
          for (const PadDirection direction : kDirections) {
            const std::optional<uint8_t> next = GridMove(from, direction, cells, route);
            if (GuestRoute(from, direction, cells, screen.route)) {
              report.Check(!next, kAkumaRoute);
            } else {
              report.Check(next == ExpectedMove(from, direction, cells), kTorus);
            }
          }
        }
      }
    }
  }
  for (int bits = 1; bits < 8; ++bits) {
    const SecretCells cells = Offer(bits);
    for (const auto& row : kApproved) {
      for (const uint8_t from : row) {
        if (!Open(from, cells)) continue;
        std::array<bool, 64> seen{};
        seen[from] = true;
        for (int pass = 0; pass < kRows + kColumns; ++pass) {
          for (uint8_t at = 0; at < seen.size(); ++at) {
            if (!seen[at]) continue;
            for (const PadDirection direction : kDirections) {
              if (const std::optional<uint8_t> next = GridMove(at, direction, cells); next && *next < seen.size()) {
                seen[*next] = true;
              }
            }
          }
        }
        for (const auto& other_row : kApproved) {
          for (const uint8_t other : other_row) report.Check(seen[other] == Open(other, cells), kReachable);
        }

        for (const PadDirection direction : kDirections) {
          const std::optional<uint8_t> next = GridMove(from, direction, cells);
          if (GuestRoute(from, direction, cells)) {
            report.Check(!next, kAkumaRoute);
            continue;
          }
          report.Check(next == ExpectedMove(from, direction, cells), kTorus);
          report.Check(next && Open(*next, cells), kNeverClosed);
          if (next && !GuestRoute(*next, Opposite(direction), cells)) {
            report.Check(GridMove(*next, Opposite(direction), cells) == from, kReversible);
          }
        }
      }
    }
    if (!cells.akuma) {
      for (const PadDirection direction : kDirections) report.Check(!GridMove(kAkuma, direction, cells), kAkumaRoute);
    }
  }
}

constexpr void TestIdentities(Report& report) {
  for (const auto& row : kApproved) {
    for (const uint8_t id : row) {
      const FighterIdentity expected = id == kEvilRyu      ? FighterIdentity::kEvilRyu
                                       : id == kViolentKen ? FighterIdentity::kViolentKen
                                                           : FighterIdentity::kGuest;
      report.Check(GridIdentity(id) == expected, kConfirmed);
      report.Check(GridCarrier(id) == (id == kEvilRyu ? kRyu : id == kViolentKen ? kKen : id), kCarriers);
    }
  }
  for (int bits = 0; bits < 8; ++bits) report.Check(UsesExtendedGrid(Offer(bits)) == (bits != 0), kModes);
}

// The host state one pad move changes, as the navigation hook keeps it: the guest's live id and the Ultra mask.
struct Select {
  UltraNavigation ultra;
  std::array<uint8_t, 2> live{};

  void Put(int side, uint8_t id) {
    ultra.Select(side, GridIdentity(id));
    live[size_t(side)] = GridCarrier(id);
  }
  uint8_t On(int side, const SecretCells& cells) const {
    return SelectedGridId(ultra, side, live[size_t(side)], cells);
  }
  uint8_t Fights(int side) const {
    const uint8_t id = live[size_t(side)];
    const FighterIdentity identity = ResolveFighterIdentity(id, id == kAkuma, true, RequestedIdentity(side)).identity;
    if (identity == FighterIdentity::kEvilRyu) return kEvilRyu;
    return identity == FighterIdentity::kViolentKen ? uint8_t(kViolentKen) : id;
  }
};

int TestBothSides(Report& report) {
  int moves = 0;
  for (int bits = 1; bits < 8; ++bits) {
    const SecretCells cells = Offer(bits);
    for (int side = 0; side < 2; ++side) {
      for (const auto& row : kApproved) {
        for (const uint8_t from : row) {
          if (!Open(from, cells)) continue;
          for (const PadDirection direction : kDirections) {
            if (GuestRoute(from, direction, cells)) continue;
            ++moves;
            for (const uint8_t other : {from, uint8_t(kRyu), uint8_t(kKen), uint8_t(kEvilRyu), uint8_t(kViolentKen)}) {
              if (!Open(other, cells)) continue;
              Select select;
              select.Put(side, from);
              select.Put(1 - side, other);
              const std::optional<uint8_t> next =
                  MoveOnGrid(select.ultra, side, select.live[size_t(side)], direction, cells);
              if (next) select.live[size_t(side)] = *next;
              const uint8_t expected = ExpectedMove(from, direction, cells);
              report.Check(select.On(side, cells) == expected && select.Fights(side) == expected, kConfirmed);
              report.Check(select.On(1 - side, cells) == other && select.Fights(1 - side) == other, kSidesApart);
            }
          }
        }
      }
    }
  }
  ResetIdentities();
  return moves;
}

struct Image {
  static constexpr uint32_t kBase = 0x82000000;
  std::vector<uint8_t> bytes;

  explicit Image(const std::string& path) {
    std::ifstream in(path, std::ios::binary);
    bytes.assign(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
  }
  int Byte(uint32_t address) const { return bytes[address - kBase]; }
  int Half(uint32_t address) const { return Byte(address) << 8 | Byte(address + 1); }
  int Word(uint32_t address) const { return Half(address) << 16 | Half(address + 2); }
};

// Both images hold the same tables: the cell quads by mode, the cursor points and the moves by live id.
void TestGuestTables(Report& report, const char* file) {
  constexpr uint32_t kQuadX = 0x83A21380, kQuadY = 0x83A21490, kPoints = 0x83A33140, kMoves = 0x83A2D298;
  constexpr uint32_t kArcadeMoves = 0x83A2D320, kClassicArcadeMoves = 0x83A2D188;
  constexpr char kQuads[] = "the guest's cells are where the tests have them";
  const Image image(std::string(SSF2T_SOURCE_DIR) + "/game/analysis/" + file);
  if (image.bytes.size() < kPoints - Image::kBase + 34 * 4) {
    std::printf("note: %s not found, its tables were not compared\n", file);
    return;
  }
  for (const Square& square : kGuestCells) {
    const uint32_t id = square.id;
    for (uint32_t mode = 1; mode <= 3 && id < 16; ++mode) {
      report.Check(image.Word(kQuadX + mode * 68 + id * 4) == int(square.x) &&
                       image.Word(kQuadY + mode * 68 + id * 4) == int(square.y),
                   kQuads);
    }
    report.Check(image.Half(kPoints + id * 4) == int(square.x) + 16 && image.Half(kPoints + id * 4 + 2) == int(square.y) + 16,
                 kQuads);
    for (uint32_t direction = 0; direction < 4; ++direction) {
      if (GuestRoute(square.id, kDirections[direction], {})) continue;
      report.Check(ExpectedMove(square.id, kDirections[direction], {}) == image.Byte(kMoves + id * 4 + direction), kGuestMoves);
      report.Check(GridMove(square.id, kDirections[direction], {}) == image.Byte(kMoves + id * 4 + direction), kGuestMoves);
    }
  }
  report.Check(image.Byte(kMoves + kHonda * 4) == kAkuma, kAkumaRoute);
  for (const Square& square : kGuestArcadeCells) {
    report.Check(image.Word(kQuadX + square.id * 4) == int(square.x) && image.Word(kQuadY + square.id * 4) == int(square.y),
                 kQuads);
    report.Check((image.Byte(kArcadeMoves + square.id * 4) == kAkuma) == (square.id == kGuile) &&
                     image.Byte(kClassicArcadeMoves + square.id * 4) != kAkuma,
                 kAkumaRoute);
  }
}

constexpr Report RunPure() {
  Report report;
  TestLayout(report);
  TestApprovedPicture(report);
  TestArcadePicture(report);
  TestMoves(report);
  TestIdentities(report);
  return report;
}

int Finish(const Report& report) {
  const auto failed = [&report](std::string_view what) {
    const auto end = report.failed.begin() + std::min(report.failures, int(report.failed.size()));
    return std::find(report.failed.begin(), end, what) != end;
  };
  for (int i = 0; i < std::min(report.failures, int(report.failed.size())); ++i) {
    std::printf("%s %s\n", kMutant ? "caught" : "FAIL", report.failed[size_t(i)]);
  }
  std::printf("%d checks, %d different failures\n", report.checks, report.failures);
  if (!kMutant) return report.failures == 0 ? 0 : 1;
  if (!failed(kExpectedCheck)) return std::printf("the defect went unnoticed by: %s\n", kExpectedCheck), 1;
  if (failed(kSparedCheck)) return std::printf("the defect also broke: %s\n", kSparedCheck), 1;
  std::puts("the defect is detected");
  return 0;
}

}  // namespace

int main() {
  Report report = RunPure();
  TestOutputs(report);
  const int moves = TestBothSides(report);
  for (const char* image : {"default-0.0.1.3.image.bin", "default.image.bin"}) TestGuestTables(report, image);
  std::printf("%d moves over 7 offers and 2 players\n", moves);
  return Finish(report);
}
