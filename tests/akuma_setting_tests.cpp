#include <array>
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <iterator>
#include <utility>
#include <vector>
#include <string_view>

#include "character/akuma.h"
#include "character/akuma_navigation.h"
#include "character/akuma_portrait.h"
#include "character/akuma_select.h"
#include "character/select_grid.h"
#include "netplay/fight_snapshot.h"

namespace {

int failures = 0;

void Check(bool condition, const char* what) {
  if (condition) return;
  std::printf("FAIL %s\n", what);
  ++failures;
}

struct TestMemory {
  std::array<uint8_t, 0x400> bytes{};
  uint8_t U8(uint32_t address) const { return bytes[address]; }
};

constexpr uint8_t kBlanka = 2;
constexpr uint8_t kGuile = 3;
constexpr uint8_t kAkumaLive = 32;
constexpr uint8_t kAkumaPortrait = 16;
enum Direction { kUp, kDown, kLeft, kRight };

// Rows of the Base013 and TU023 Character Select navigation table at 0x83A2D320.
constexpr uint8_t kNav[][4] = {
    {4, 4, 9, 1}, {5, 5, 0, 2}, {6, 6, 1, 3}, {32, 7, 2, 13},
};
constexpr uint8_t kAkumaNav[4] = {32, 3, 32, 32};

struct SelectState {
  uint8_t live = 0;
  uint8_t latch = 0;
  uint8_t Live() const { return live; }
  uint8_t Portrait() const { return live == kAkumaLive ? kAkumaPortrait : live; }
  void Move(Direction direction) {
    live = live == kAkumaLive ? kAkumaNav[direction] : kNav[live][direction];
    latch = live == kAkumaLive ? 1 : 0;
  }
};

}  // namespace

int main() {
  using namespace ssf2t::character;

  Check(std::string_view(kEnableAkumaSetting) == "ssf2t_enable_akuma", "Akuma setting key");
  Check(!kDefaultEnableAkuma, "Akuma defaults to Off");
  Check(std::string_view(kEnableAkumaLabel) == "Enable Akuma", "Akuma launcher label");

  Check(AkumaUnlockResult(true, 0) == 1, "On unlocks Akuma when the original check fails");
  Check(AkumaUnlockResult(true, 1) == 1, "On keeps an unlocked Akuma unlocked");
  Check(AkumaUnlockResult(false, 0) == 0, "Off leaves the secret lock untouched");
  Check(AkumaUnlockResult(false, 1) == 1, "Off keeps an earned unlock");

  for (const bool enabled : {true, false}) {
    SelectState p1;
    p1.live = kBlanka;
    Check(p1.Live() == kBlanka && p1.latch == 0, "starting on Blanka is a normal selection");
    Check(p1.Portrait() == kBlanka, "Blanka portrait stays Blanka");
    Check((AkumaUnlockResult(enabled, 0) != 0) == enabled, "cell visibility follows the setting only");

    p1.Move(kRight);
    Check(p1.live == kGuile, "Blanka -> Guile");
    p1.Move(kUp);
    Check(p1.live == kAkumaLive && p1.latch == 1, "Guile + Up reaches Akuma");
    Check(p1.Portrait() == kAkumaPortrait, "Akuma portrait only while on Akuma");
    p1.Move(kDown);
    Check(p1.live == kGuile && p1.latch == 0, "leaving Akuma clears the latch");
    Check(p1.Portrait() == kGuile, "portrait returns to the normal fighter");
    Check((AkumaUnlockResult(enabled, 0) != 0) == enabled, "cell visibility unchanged after leaving Akuma");
  }

  SelectState p1;
  SelectState p2;
  p1.live = kGuile;
  p2.live = kBlanka;
  p1.Move(kUp);
  Check(p1.latch == 1 && p2.latch == 0 && p2.Portrait() == kBlanka, "players select independently");

  TestMemory memory;
  Check(ssf2t::netplay::FighterCharacter(memory, 0) == 0, "normal Ryu is guest character 0");
  memory.bytes[ssf2t::netplay::kCharacterOffset] = 3;
  Check(ssf2t::netplay::FighterCharacter(memory, 0) == 3, "normal Guile stays guest character 3");
  memory.bytes[ssf2t::netplay::kHiddenCharacterOffset] = 1;
  memory.bytes[ssf2t::netplay::kCharacterOffset] = 0;
  Check(ssf2t::netplay::FighterCharacter(memory, 0) == 16, "hidden flag is Akuma 16");

  Check(!AkumaPortraitVisible(false, true, 0, 0), "Off draws no overlay");
  Check(!AkumaPortraitVisible(false, true, kAkumaLive, 0), "Off draws no overlay with Akuma selected");
  Check(!AkumaPortraitVisible(true, false, 0, 0), "On outside Character Select draws no overlay");
  for (const uint8_t live : {uint8_t(0), uint8_t(1), kBlanka, kGuile}) {
    Check(AkumaPortraitVisible(true, true, live, 0), "a normal P1 fighter keeps the overlay");
    Check(AkumaPortraitVisible(true, true, 0, live), "a normal P2 fighter keeps the overlay");
  }
  Check(!AkumaPortraitVisible(true, true, kAkumaLive, 0), "P1 on Akuma hides the overlay");
  Check(!AkumaPortraitVisible(true, true, 0, kAkumaLive), "P2 on Akuma hides the overlay");
  Check(!AkumaPortraitVisible(true, true, kAkumaLive, kAkumaLive), "both on Akuma hide the overlay");
  {
    SelectState state;
    state.live = kGuile;
    Check(AkumaPortraitVisible(true, true, state.live, 0), "Guile shows the overlay");
    const SelectState before = state;
    state.Move(kUp);
    Check(!AkumaPortraitVisible(true, true, state.live, 0), "Guile + Up hands over to the guest square");
    state.Move(kDown);
    Check(AkumaPortraitVisible(true, true, state.live, 0) && state.live == kGuile,
          "leaving Akuma shows the overlay again");
    Check(std::memcmp(&before, &state, sizeof(state)) == 0, "the round trip leaves the selection state as it was");
  }

  const ViewRect tall = GuestView(1920, 1200, 16.0f / 9.0f, true);
  Check(std::fabs(tall.height - 1080.0f) < 0.1f && std::fabs(tall.y - 60.0f) < 0.1f, "letterbox centres the picture");
  const ViewRect stretched = GuestView(1920, 1200, 16.0f / 9.0f, false);
  Check(stretched.width == 1920 && stretched.height == 1200, "stretch fills the window");


  std::array<uint8_t, 0x2D + 16384> texture{};
  std::memcpy(texture.data(), "SG28XT03", 8);
  const uint8_t block[16] = {0x05, 0x00, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF,
                             0xF8, 0x00, 0x00, 0x1F, 0x00, 0x00, 0x00, 0x00};
  for (int i = 0; i < 1024; ++i) std::memcpy(texture.data() + 0x2D + i * 16, block, 16);
  const PortraitImage image = DecodePortraitTexture(texture.data(), texture.size());
  Check(image.width == 128 && image.height == 128 && image.rgba.size() == 128u * 128u * 4u, "portrait decodes to 128x128");
  Check(image.rgba[0] == 0xFF && image.rgba[1] == 0 && image.rgba[2] == 0 && image.rgba[3] == 0xFF,
        "DXT5 block decodes with swapped words");
  for (size_t i = 3; i < image.rgba.size(); i += 4) {
    if (image.rgba[i] != 0xFF) {
      Check(false, "a flat opaque block decodes to flat opaque alpha");
      break;
    }
  }
  Check(DecodePortraitTexture(texture.data(), 16).rgba.empty(), "a truncated texture is rejected");
  texture[0] = 'X';
  Check(DecodePortraitTexture(texture.data(), texture.size()).rgba.empty(), "a foreign texture is rejected");

  const PortraitImage real = LoadAkumaPortrait("game/extracted/flog_x360.fpg");
  if (!real.error) {
    size_t opaque = 0;
    uint8_t seen[256] = {};
    for (size_t i = 3; i < real.rgba.size(); i += 4) {
      opaque += real.rgba[i] == 0xFF;
      seen[real.rgba[i]] = 1;
    }
    int distinct = 0;
    for (const uint8_t flag : seen) distinct += flag;
    Check(real.rgba.size() == 128u * 128u * 4u, "real portrait is 128x128 RGBA");
    Check(opaque * 10 > real.rgba.size() / 4 * 7, "real portrait is mostly opaque");
    Check(distinct > 16, "real portrait alpha is not four-bit quantised");
  }

  {
    using namespace ssf2t::character;
    constexpr SecretCells kAkumaOnly = {true, false, false};
    constexpr SecretCells kEveryone = {true, true, true};
    constexpr SecretCells kNoAkuma = {false, true, true};
    constexpr uint8_t kHonda = 1;
    constexpr uint8_t kChunLi = 5;

    for (const SecretCells& cells : {kAkumaOnly, kEveryone}) {
      Check(GridMove(kHonda, PadDirection::kRight, cells) == kAkumaLive, "Right from Honda enters Akuma");
      Check(GridMove(kBlanka, PadDirection::kLeft, cells) == kAkumaLive, "Left from Blanka enters Akuma");
      Check(GridMove(kAkumaLive, PadDirection::kLeft, cells) == kHonda, "Akuma + Left is Honda");
      Check(GridMove(kAkumaLive, PadDirection::kRight, cells) == kBlanka, "Akuma + Right is Blanka");
      for (const uint8_t top : {uint8_t(16), uint8_t(0), kHonda, kBlanka, kGuile, uint8_t(17)}) {
        Check(GridMove(top, PadDirection::kUp, cells) != kAkumaLive, "Up from the top row is no longer Akuma");
      }
    }
    Check(GridMove(kAkumaLive, PadDirection::kDown, kAkumaOnly) == kAkumaLive &&
              GridMove(kAkumaLive, PadDirection::kUp, kAkumaOnly) == kAkumaLive,
          "alone in his column, Akuma has no vertical move");
    Check(GridMove(kChunLi, PadDirection::kRight, kAkumaOnly) == 6, "the empty cell under Akuma is skipped");
    for (const uint8_t live : {kHonda, kAkumaLive}) {
      Check(!GridMove(live, PadDirection::kUp, kNoAkuma), "Off: the guest keeps its own route from Honda to Akuma");
    }
    for (int row = 0; row < kGridRows; ++row) {
      for (int column = 0; column < kGridColumns; ++column) {
        const uint8_t from = GridIdAt({row, column});
        if (!GridIdAvailable(from, kNoAkuma)) continue;
        for (const PadDirection direction :
             {PadDirection::kUp, PadDirection::kDown, PadDirection::kLeft, PadDirection::kRight}) {
          Check(GridMove(from, direction, kNoAkuma) != kAkumaLive, "Off: no move of the open grid reaches Akuma");
        }
      }
    }
    for (const uint8_t style : {uint8_t(0), uint8_t(1)}) {
      const uint8_t arcade = SecretRouteLive(kArcadeGameMode, style);
      Check(arcade == (style == 0 ? kNoRoute : kGuile), "Arcade's secret route is Up from Guile, and only in Remix");
      Check(GridMove(kGuile, PadDirection::kUp, kNoAkuma, arcade).has_value() == (style == 0),
            "Off: Arcade's route is left to the guest");
      Check(GridMove(kHonda, PadDirection::kUp, kNoAkuma, arcade).has_value(), "Honda has no route in Arcade");
      Check(SecretRouteLive(1, style) == kHonda, "the other modes have theirs on Honda");
    }
    Check(UsesExtendedGrid(kEveryone) && UsesExtendedGrid(kAkumaOnly) && !UsesExtendedGrid({}),
          "a secret character opens the grid, in every mode");
  }

  {
    using namespace ssf2t::character;
    // The guest's own tables decide the visual rows: positions give the grid, the navigation table gives the Akuma cell.
    constexpr int kRosterColumns = 8;
    constexpr int kGuileColumn = 3;
    constexpr std::array<uint8_t, kRosterColumns> kTopRow = {0, 1, 2, 3, 13, 14, 10, 9};
    constexpr std::array<uint8_t, kRosterColumns> kBottomRow = {4, 5, 6, 7, 12, 15, 11, 8};
    constexpr uint32_t kImageBase = 0x82000000;
    constexpr uint32_t kArcadeNav = 0x83A2D320;
    constexpr uint32_t kVersusNav = 0x83A2D298;
    constexpr uint32_t kArcadePositions = 0x83A330B8;
    constexpr uint32_t kVersusPositions = 0x83A33140;
    std::ifstream in("game/analysis/default-0.0.1.3.image.bin", std::ios::binary);
    std::vector<uint8_t> image((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    if (image.size() > kVersusPositions - kImageBase + 34 * 4) {
      const auto nav = [&](uint32_t table, int live, int direction) {
        return image[table - kImageBase + size_t(live) * 4 + size_t(direction)];
      };
      const auto position = [&](uint32_t table, int live) {
        const size_t at = table - kImageBase + size_t(live) * 4;
        return std::pair<int, int>{image[at] << 8 | image[at + 1], image[at + 2] << 8 | image[at + 3]};
      };
      const auto row_of = [&](uint32_t table, int y, int columns) {
        std::vector<std::pair<int, int>> cells;
        for (int live = 0; live < 18; ++live) {
          if (position(table, live).second == y) cells.push_back({position(table, live).first, live});
        }
        std::sort(cells.begin(), cells.end());
        std::vector<int> ids;
        for (const auto& cell : cells) ids.push_back(cell.second);
        return ids.size() == size_t(columns) ? ids : std::vector<int>{};
      };
      const auto matches = [](const std::vector<int>& ids, const auto& row) {
        return std::equal(ids.begin(), ids.end(), row.begin(), row.end());
      };
      Check(matches(row_of(kArcadePositions, 48, kRosterColumns), kTopRow), "the arcade top row is the y=48 row of the guest positions");
      Check(matches(row_of(kArcadePositions, 16, kRosterColumns), kBottomRow), "the arcade bottom row is the y=16 row of the guest positions");
      constexpr int kVersusColumns = kGridColumns - 1;
      const auto without_secret = [](int row) {
        std::vector<uint8_t> ids(kSelectGrid[size_t(row)].begin(), kSelectGrid[size_t(row)].end());
        ids.erase(ids.begin() + kSecretColumn);
        return ids;
      };
      const std::vector<uint8_t> versus_top = without_secret(0);
      Check(matches(row_of(kVersusPositions, 80, kVersusColumns), versus_top), "the versus top row is the y=80 row of the guest positions");
      Check(matches(row_of(kVersusPositions, 48, kVersusColumns), without_secret(1)), "the versus middle row is the y=48 row of the guest positions");
      Check(matches(row_of(kVersusPositions, 16, kVersusColumns), without_secret(2)), "the versus bottom row is the y=16 row of the guest positions");
      Check(position(kArcadePositions, kAkumaLive).second == 112 && position(kVersusPositions, kAkumaLive).second == 112,
            "the guest's own Akuma cell is one row above the top row in both grids");
      Check(nav(kArcadeNav, kTopRow[size_t(kGuileColumn)], 0) == kAkumaLive,
            "the arcade grid enters Akuma from the native column");
      Check(nav(kVersusNav, kHondaLive, 0) == kAkumaLive, "the versus grid enters Akuma from Honda");
      for (int column = 0; column < kRosterColumns; ++column) {
        Check(nav(kArcadeNav, kTopRow[size_t(column)], 1) == kBottomRow[size_t(column)],
              "arcade columns pair top and bottom through the guest's Down move");
      }
      for (int column = 0; column < kVersusColumns; ++column) {
        Check(nav(kVersusNav, versus_top[size_t(column)], 3) == versus_top[size_t((column + 1) % kVersusColumns)],
              "the versus top row is chained by the guest's Right move");
      }
    }
  }

  Check(ssf2t::online::kCharacterCount == 19 && ssf2t::online::kEvilRyuCharacter == 17 &&
            ssf2t::online::kViolentKenCharacter == 18,
        "roster is the original seventeen plus Evil Ryu and Violent Ken");
  Check(ssf2t::online::kAkumaCharacter == 16, "Akuma keeps the original roster id");

  if (failures == 0) std::printf("akuma setting tests passed\n");
  return failures == 0 ? 0 : 1;
}
