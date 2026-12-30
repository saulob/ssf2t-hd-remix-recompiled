// What a missing or unavailable resource must not break before a fight: the way to a closed Akuma online, his portrait
// beside Evil Ryu's, and a game folder that holds files with names of any language.
// Run: ssf2t_select_safety_tests [--defect=<name in kDefects>]

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstdio>
#include <exception>
#include <filesystem>
#include <fstream>
#include <memory>
#include <set>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

#include "character/portrait_loan.h"
#include "character/select_grid.h"
#include "defect_switch.h"
#include "game_files.h"
#include "own_folder.h"

namespace fs = std::filesystem;
using namespace ssf2t::character;

namespace {

constexpr char kClosed[] = "online, no move of the open grid leads to an Akuma the players did not agree on";
constexpr char kGuestGrid[] = "online, the guest's own grid does not lead to him either";
constexpr char kOffline[] = "offline, the game's secret route to him stays the game's";
constexpr char kPortraits[] = "Akuma beside Evil Ryu keeps his own palette, and each side its portrait";
constexpr char kRestored[] = "every word lent for a portrait is back after the draw";
constexpr char kNames[] = "a game folder with a file name of any language is read";
constexpr char kOwnFolder[] = "copies of this suite that run at once keep to their own folders";

struct Case {
  const char* name;
  const char* caught;
  const char* also = nullptr;  // what the same change unavoidably breaks too
};
constexpr Case kDefects[] = {
    {"closed_akuma_reachable", kClosed, kGuestGrid},
    {"guest_grid_left_open", kGuestGrid},
    {"akuma_palette_lent", kPortraits},
    {"names_need_code_page", kNames},
    {"folder_shared", kOwnFolder},
};

int g_checks = 0;
std::set<std::string_view> g_failed;

void Expect(bool ok, const char* what, const std::string& where) {
  ++g_checks;
  if (!ok && g_failed.insert(what).second) std::printf("  failed: %s (first at: %s)\n", what, where.c_str());
}

constexpr uint8_t kHonda = 1, kFeiLong = 14;
constexpr PadDirection kDirections[] = {PadDirection::kUp, PadDirection::kDown, PadDirection::kLeft, PadDirection::kRight};

void TestRoutes() {
  for (int bits = 0; bits < 4; ++bits) {
    const SecretCells cells{false, (bits & 1) != 0, (bits & 2) != 0};
    const char* check = cells.any() ? kClosed : kGuestGrid;
    const std::string where = "offer " + std::to_string(bits);
    for (const uint8_t style : {uint8_t(0), uint8_t(1)}) {
      const uint8_t online = SecretRouteLive(kOnlineSelectMode, style);
      UltraNavigation ultra;
      Expect(HostMovesCursor(kOnlineSelectMode, cells, kHonda, PadDirection::kUp), check, where + ", Up from E. Honda");
      if (cells.any()) {
        Expect(MoveOnGrid(ultra, 0, kHonda, PadDirection::kUp, cells, online) == kFeiLong, check, where + ", its cell");
      }
      for (uint8_t id = 0; id < 18; ++id) {
        for (const PadDirection direction : kDirections) {
          if (!HostMovesCursor(kOnlineSelectMode, cells, id, direction)) continue;
          const auto next = GridMove(id, direction, cells, online);
          Expect(next && *next != kAkumaSelect && GridIdAvailable(*next, cells), check, where + ", from " + std::to_string(id));
        }
      }
    }
    for (const uint8_t mode : {kLocalVersusGameMode, kTrainingGameMode}) {
      Expect(SecretRouteLive(mode, 1) == kHonda && HostMovesCursor(mode, cells, kHonda, PadDirection::kUp) == cells.any() &&
                 !GridMove(kHonda, PadDirection::kUp, cells, SecretRouteLive(mode, 1)),
             kOffline, where);
    }
  }
}

// The guest's tables for the portraits, and what its draw reads of them: a side's portrait at its id, and that portrait's
// palette in the row of the id, at the fighter's color. Akuma's first color is 10, past the end of his row.
class Portraits {
 public:
  static constexpr uint32_t kRows = 0x100, kLarge = 0x1000, kLoser = 0x1100, kHover = 0x1200, kBytes = 0x2000;
  static constexpr uint32_t kEvilArt = 0xE0000001, kViolentArt = 0xE0000002;

  Portraits() : memory_(kBytes) {
    for (uint32_t at = 0; at < kBytes; at += 4) ssf2t::StoreBE32(memory_.data(), at, 0x10000000u | at);
  }

  struct Seen {
    uint32_t portrait, palette;
    bool operator==(const Seen&) const = default;
  };
  using Picture = std::array<Seen, 2>;

  Picture Draw(const std::array<FighterIdentity, 2>& who, const std::array<uint32_t, 2>& hover, const std::array<uint32_t, 2>& colour) {
    for (uint32_t side = 0; side < 2; ++side) ssf2t::StoreBE32(memory_.data(), kHover + side * 4, hover[side]);
    const auto on = [&](size_t side) { return who[side] != FighterIdentity::kGuest; };
    const SelectPresentation shown = ResolveSelectPresentation(who, {on(0), on(1)}, hover);
    const PortraitTables tables{kLarge + kEvilPortraitSlot * 4, kLoser + kEvilPortraitSlot * 4, kRows, {kHover, kHover + 4}};
    const LoanArt evil = shown.evil[0] || shown.evil[1] ? LoanArt{kEvilArt, kEvilArt} : LoanArt{};
    const LoanArt violent = shown.violent[0] || shown.violent[1] ? LoanArt{kViolentArt, kViolentArt} : LoanArt{};
    const std::vector<uint8_t> before = memory_;
    Picture picture{};
    DrawWithPortraitLoans(tables, shown, hover, evil, violent, memory_.data(), [&] {
      for (uint32_t side = 0; side < 2; ++side) {
        const uint32_t id = Word(kHover + side * 4);
        picture[side] = {Word(kLarge + id * 4), Word(kRows + id * kPortraitRowBytes + colour[side] * 4)};
      }
    });
    Expect(memory_ == before, kRestored, std::to_string(hover[0]) + " against " + std::to_string(hover[1]));
    return picture;
  }

 private:
  uint32_t Word(uint32_t at) const { return ssf2t::LoadBE32(memory_.data(), at); }
  std::vector<uint8_t> memory_;
};

void TestPortraits() {
  constexpr uint32_t kRyu = uint32_t(kRyuGuestCharacter), kKen = uint32_t(kKenGuestCharacter), kAkuma = uint32_t(kAkumaGuestCharacter);
  using F = FighterIdentity;
  for (const uint32_t colour : {10u, 11u}) {
    for (const F extra : {F::kEvilRyu, F::kViolentKen}) {
      const uint32_t seat = extra == F::kEvilRyu ? kRyu : kKen;
      const uint32_t art = extra == F::kEvilRyu ? Portraits::kEvilArt : Portraits::kViolentArt;
      for (size_t side = 0; side < 2; ++side) {
        std::array<F, 2> who{F::kGuest, F::kGuest};
        std::array<uint32_t, 2> hover{kAkuma, kAkuma}, colours{colour, colour};
        const auto alone = Portraits().Draw(who, hover, colours);
        who[side] = extra;
        hover[side] = seat;
        colours[side] = 3;
        const auto both = Portraits().Draw(who, hover, colours);
        const std::string where = "Akuma's color " + std::to_string(colour) + ", the extra on side " + std::to_string(side + 1);
        Expect(both[1 - side] == alone[1 - side], kPortraits, where + ": Akuma");
        Expect(both[side] == Portraits::Seen{art, art}, kPortraits, where + ": the extra");
      }
    }
  }
}

const fs::path kFolderName(u8"ssf2t_select_safety_tests \u65E5\u672C\u8A9E");

void TestFolderNames() {
  const ssf2t::test::OwnFolder own(kFolderName);
  const fs::path& folder = own.path();
  std::ofstream(folder / fs::path(u8"\u30B9\u30C8\u30EA\u30FC\u30C8 \u0416\u00E7.txt")) << "notes";
  std::ofstream(folder / "Default.xex", std::ios::binary) << "not the game";
  try {
    const ssf2t::GameCheck check = ssf2t::CheckGameFiles(folder);
    Expect(check.state == ssf2t::GameFiles::kUnsupported && fs::exists(folder / "default.xex"), kNames, "the state of the folder");
  } catch (const std::exception& error) {
    Expect(false, kNames, error.what());
  }
}

void TestFoldersAtOnce() {
  std::array<std::unique_ptr<ssf2t::test::OwnFolder>, 8> runs;
  std::vector<std::thread> threads;
  for (size_t run = 0; run < runs.size(); ++run) {
    threads.emplace_back([&runs, run] {
      runs[run] = std::make_unique<ssf2t::test::OwnFolder>(kFolderName);
      std::ofstream(runs[run]->path() / "run.txt") << run;
    });
  }
  for (std::thread& thread : threads) thread.join();
  runs[0].reset();
  for (size_t run = 1; run < runs.size(); ++run) {
    size_t kept = runs.size();
    std::ifstream(runs[run]->path() / "run.txt") >> kept;
    Expect(kept == run, kOwnFolder, "run " + std::to_string(run));
  }
}

void RunTests() {
  TestRoutes();
  TestPortraits();
  TestFolderNames();
  TestFoldersAtOnce();
}

}  // namespace

int main(int argc, char** argv) {
  const std::string_view option = argc > 1 ? argv[1] : "";
  const Case* known = nullptr;
#ifdef SSF2T_HAS_DEFECTS
  for (const Case& each : kDefects) {
    if (option == std::string("--defect=") + each.name) known = &each;
  }
#endif
  if (argc > 2 || (argc > 1 && !known)) {
    std::printf("usage: %s [--defect=<name>], where <name> is one of:\n", argv[0]);
    for (const Case& each : kDefects) std::printf("  %s\n", each.name);
    return 2;
  }
  RunTests();
  std::printf("%d checks, %zu kinds failed\n", g_checks, g_failed.size());
  if (!known) return g_failed.empty() ? 0 : 1;
  if (!g_failed.empty()) {
    std::printf("the checks fail without the defect, so it proves nothing\n");
    return 1;
  }
  std::printf("with the defect\n");
  ssf2t::test::g_defect = known->name;
  RunTests();
  const bool both = known->also && g_failed.contains(known->also);
  const bool exact = g_failed.contains(known->caught) && g_failed.size() == (both ? 2u : 1u);
  std::printf("%s\n", exact ? "the defect is detected" : "the defect was not detected exactly");
  return exact ? 0 : 1;
}
