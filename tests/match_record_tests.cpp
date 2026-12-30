// The record of a match in the game itself, with and without Evil Ryu and Violent Ken: one count for each player, on his
// fighter's row, offline and in a session. Headless; exits 77 without the game files.
// Run: ssf2t_match_record_tests base013|tu023 [--defect=<name in kDefects>]

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <set>
#include <string>
#include <vector>

#include <rex/ppc/hook.h>

#include "character/evil_ryu_results.h"
#include "character/fighter_identity.h"
#include "character/ultra_fighters.h"
#include "defect_switch.h"
#include "defect_verdict.h"
#include "fight_arena.h"
#include "guest_memory.h"

namespace fs = std::filesystem;
namespace character = ssf2t::character;
using namespace ssf2t::test;

namespace ssf2t::character {
bool UltraFightersEnabled() { return true; }
}  // namespace ssf2t::character

REX_EXTERN(base013_sub_823C33C8);
REX_EXTERN(base013_sub_823C8540);
REX_EXTERN(tu023_sub_823C3970);
REX_EXTERN(tu023_sub_823C8B38);
REX_EXTERN(__imp__base013_sub_823C2200);
REX_EXTERN(__imp__base013_sub_82452360);
REX_EXTERN(__imp__base013_sub_8241E5B0);
REX_EXTERN(__imp__tu023_sub_823C27A8);
REX_EXTERN(__imp__tu023_sub_82452EA0);
REX_EXTERN(__imp__tu023_sub_8241ECF0);

namespace {

constexpr char kOnce[] = "a match counts once for each player";
constexpr char kWinner[] = "the win and the loss go to the right side";
constexpr char kRow[] = "an extra fighter leaves his carrier's row as it was, wherever the game counts";
constexpr char kUncounted[] = "a match the game does not count is not counted";
constexpr char kForgets[] = "a new session starts from nothing";

struct Case {
  const char* name;
  std::set<std::string> caught;  // exactly the checks that fail with it
};
const Case kDefects[] = {
    {"counted_without_the_game", {kUncounted}},
    // The match then stays on the carrier's row and never reaches the extra fighter's.
    {"session_row_left", {kRow, kOnce, kWinner}},
    {"winner_swapped", {kWinner, kOnce, kRow}},
    {"counted_twice", {kOnce}},
};

struct Records {
  const FightBuild* build;
  PPCFunc *record, *reset;
  uint32_t winner;
  uint32_t characters[2];
  uint32_t closed;  // a byte: the game counts no match while it is set
  uint32_t local, session, shown, bytes;
};
const Records kBase013{&kFightBase013, base013_sub_823C33C8, base013_sub_823C8540, 0x83C133F4, {0x83C133F0, 0x83C133EC},
                       0x83C22221, 0x83C235D0, 0x83C23A90, 0x83C22248, 608};
const Records kTitleUpdate023{&kFightTitleUpdate023, tu023_sub_823C3970, tu023_sub_823C8B38, 0x83C13474, {0x83C13470, 0x83C1346C},
                              0x83C222A1, 0x83C23690, 0x83C23DC8, 0x83C222C8, 616};

constexpr uint32_t kMatchesWon = 8, kMatchesLost = 12, kWins = 20, kLosses = 88, kRows = 17, kEarlier = 4;
constexpr uint32_t kSeats[2] = {5, 2};  // of the two players in the session
constexpr uint32_t kSessionPlayers = 8;
constexpr uint32_t kNeverWon = kRows - 1;  // a win with every fighter would unlock an achievement

const Records* g_records = nullptr;
bool g_session = false;
fs::path g_source;

struct Fighter {
  uint32_t guest;
  character::FighterIdentity identity;
  int book;  // of an extra fighter
};
const Fighter kRyuHimself{character::kRyuGuestCharacter, character::FighterIdentity::kGuest, -1};
const Fighter kKenHimself{character::kKenGuestCharacter, character::FighterIdentity::kGuest, -1};
const Fighter kEvil{character::kRyuGuestCharacter, character::FighterIdentity::kEvilRyu, 0};
const Fighter kViolent{character::kKenGuestCharacter, character::FighterIdentity::kViolentKen, 1};

class Book {
 public:
  Book(PPCContext& ctx, uint8_t* base) : ctx_(ctx), base_(base) {}

  void Prepare() {
    for (int host = 0; host < 2; ++host) {
      for (int side = 0; side < 2; ++side) character::GlobalHostResults(host).Reset(side);
    }
    for (const uint32_t record : All()) {
      for (uint32_t at = 0; at < kLosses + kRows * 4; at += 4) Word(record + at, at >= kMatchesWon ? kEarlier : 0);
      Word(record + kWins + kNeverWon * 4, 0);
    }
    base_[g_records->closed] = 0;
  }

  void Match(const Fighter (&fighters)[2], int winner, bool closed = false) {
    character::ResetIdentities();
    for (int side = 0; side < 2; ++side) {
      Word(g_records->characters[side], fighters[side].guest);
      if (fighters[side].book >= 0) character::SetRequestedIdentity(side, fighters[side].identity);
    }
    Word(g_records->winner, uint32_t(winner));
    base_[g_records->closed] = closed;
    Call(g_records->record, 0);
  }

  void Reset(int side) { Call(g_records->reset, uint32_t(side)); }

  // What the whole memory of the records must hold after `counted` such matches.
  void Check(const Fighter (&fighters)[2], int winner, int counted, const std::string& where) {
    const uint32_t players[2] = {Player(0), Player(1)};
    for (int side = 0; side < 2; ++side) {
      const bool won = side == winner;
      const Fighter& fighter = fighters[side];
      Expect(Word(players[side] + kMatchesWon) == kEarlier + (won ? counted : 0) &&
                 Word(players[side] + kMatchesLost) == kEarlier + (won ? 0 : counted),
             kWinner, where + ", all matches of side " + std::to_string(side + 1));
      for (int host = 0; host < 2; ++host) {
        const character::HostResultsBook& book = character::GlobalHostResults(host);
        const int wins = fighter.book == host && won ? counted : 0, losses = fighter.book == host && !won ? counted : 0;
        const std::string whose = where + ", extra fighter " + std::to_string(host + 1) + " of side " + std::to_string(side + 1) + ": " +
                                  std::to_string(book.wins(side)) + " wins, " + std::to_string(book.losses(side)) + " losses";
        Expect(book.wins(side) + book.losses(side) == wins + losses, counted ? kOnce : kUncounted, whose);
        if (counted) Expect((book.wins(side) > 0) == (wins > 0) && (book.losses(side) > 0) == (losses > 0), kWinner, whose);
      }
    }
    bool rows = true, once = true;
    for (const uint32_t record : All()) {
      for (uint32_t row = 0; row < kRows; ++row) {
        for (const uint32_t counter : {kWins, kLosses}) {
          uint32_t wanted = counter == kWins && row == kNeverWon ? 0 : kEarlier;
          bool extra = false;
          for (int side = 0; side < 2; ++side) {
            if ((record != players[side] && record != Shown(side)) || fighters[side].guest != row) continue;
            if ((counter == kWins) != (side == winner)) continue;
            extra = fighters[side].book >= 0;
            if (!extra) wanted += uint32_t(counted);
          }
          const bool same = Word(record + counter + row * 4) == wanted;
          (row == character::kRyuGuestCharacter || row == character::kKenGuestCharacter ? rows : once) &= same;
        }
      }
    }
    Expect(rows, counted ? kRow : kUncounted, where);
    Expect(once, kOnce, where + ": a fighter who did not play");
  }

 private:
  uint32_t Player(int side) const {
    return g_session ? g_records->session + kSeats[side] * g_records->bytes : g_records->local + uint32_t(side) * g_records->bytes;
  }
  uint32_t Shown(int side) const { return g_records->shown + (g_session ? kSeats[side] : uint32_t(side)) * g_records->bytes; }
  std::vector<uint32_t> All() const {
    std::vector<uint32_t> all;
    for (uint32_t i = 0; i < kSessionPlayers; ++i) all.push_back(g_records->shown + i * g_records->bytes);
    for (uint32_t i = 0; i < 2; ++i) all.push_back(g_records->local + i * g_records->bytes);
    for (uint32_t i = 0; i < kSessionPlayers; ++i) all.push_back(g_records->session + i * g_records->bytes);
    return all;
  }
  uint32_t Word(uint32_t address) const { return ssf2t::LoadBE32(base_, address); }
  void Word(uint32_t address, uint32_t value) const { ssf2t::StoreBE32(base_, address, value); }
  void Call(PPCFunc* function, uint32_t argument) const {
    const PPCContext saved = ctx_;
    ctx_.r1.u32 -= 0x200;
    ctx_.r3.u64 = argument;
    function(ctx_, base_);
    ctx_ = saved;
  }

  PPCContext& ctx_;
  uint8_t* base_;
};

REX_FUNC(HarnessEntry) {
  const Fighter kPairs[][2] = {{kEvil, kViolent}, {kViolent, kEvil}, {kEvil, kEvil},       {kViolent, kViolent},
                               {kEvil, kRyuHimself}, {kKenHimself, kViolent}, {kRyuHimself, kKenHimself}};
  Book book(ctx, base);
  for (const bool session : {false, true}) {
    g_session = session;
    for (size_t pair = 0; pair < std::size(kPairs); ++pair) {
      for (const int winner : {0, 1}) {
        const std::string where = std::string(session ? "in a session" : "offline") + ", pair " + std::to_string(pair + 1) +
                                  ", side " + std::to_string(winner + 1) + " wins";
        book.Prepare();
        book.Match(kPairs[pair], winner);
        book.Check(kPairs[pair], winner, 1, where);
        book.Match(kPairs[pair], winner);
        book.Check(kPairs[pair], winner, 2, where + " the rematch");
        book.Prepare();
        book.Match(kPairs[pair], winner, true);
        book.Check(kPairs[pair], winner, 0, where + " while the game counts nothing");
      }
    }
  }
  g_session = false;
  book.Prepare();
  book.Match(kPairs[0], 0);
  book.Reset(0), book.Reset(1);
  for (int host = 0; host < 2; ++host) {
    const character::HostResultsBook& left = character::GlobalHostResults(host);
    for (int side = 0; side < 2; ++side) Expect(left.wins(side) + left.losses(side) == 0 && !left.last_match(side), kForgets, "both sides");
  }
}

// A session of eight, where the two fighters sit at kSeats.
void InSession(PPCContext& ctx, uint8_t* base, PPCFunc* original) {
  if (g_session) ctx.r3.u64 = 1;
  else original(ctx, base);
}
void NameOf(PPCContext& ctx, uint8_t* base, PPCFunc* original) {
  if (g_session) ctx.r3.u64 = ctx.r4.u32;
  else original(ctx, base);
}
void SeatOf(PPCContext& ctx, uint8_t* base, PPCFunc* original) {
  if (g_session) ctx.r3.u64 = kSeats[ctx.r3.u32 & 1];
  else original(ctx, base);
}

int Play(const std::string& image, bool with_it) {
  g_defective = with_it;
  HeadlessApp app(("ssf2t_match_record_tests-" + image).c_str());
  if (!app.Start() || !rex::ppc::AddRecompiledCode(REX_RECOMPILED_CODE())) return SetupFailed("runtime modules");
  const fs::path install = rex::platform::GetExecutableFolder() / "match-record-tmp" / (image + "-" + RunTag());
  if (!MakeInstall(g_source / "game/extracted", install, g_records == &kTitleUpdate023)) return SetupFailed("a copy of the game's executable");
  if (!RunHarness(g_records->build->guest, HarnessEntry, install)) return SetupFailed("the title did not load");
  if (app.Shutdown() != 0) return SetupFailed("the app did not shut down cleanly");
  std::error_code ec;
  fs::remove_all(install, ec);
  return 0;
}

}  // namespace

REX_HOOK_RAW(base013_sub_823C2200) { InSession(ctx, base, __imp__base013_sub_823C2200); }
REX_HOOK_RAW(base013_sub_82452360) { NameOf(ctx, base, __imp__base013_sub_82452360); }
REX_HOOK_RAW(base013_sub_8241E5B0) { SeatOf(ctx, base, __imp__base013_sub_8241E5B0); }
REX_HOOK_RAW(tu023_sub_823C27A8) { InSession(ctx, base, __imp__tu023_sub_823C27A8); }
REX_HOOK_RAW(tu023_sub_82452EA0) { NameOf(ctx, base, __imp__tu023_sub_82452EA0); }
REX_HOOK_RAW(tu023_sub_8241ECF0) { SeatOf(ctx, base, __imp__tu023_sub_8241ECF0); }

// A process loads the game once, so a counterproof passes the same checks without its defect in the step of the suite.
int main(int argc, char** argv) {
  NoCrashDialogs();
  g_source = SSF2T_SOURCE_DIR;
  const std::string image = argc > 1 ? argv[1] : "", option = argc > 2 ? argv[2] : "";
  if (image == "base013") g_records = &kBase013;
  if (image == "tu023") g_records = &kTitleUpdate023;
  const Case* known = nullptr;
#ifdef SSF2T_HAS_DEFECTS
  for (const Case& each : kDefects) {
    if (option == std::string("--defect=") + each.name) known = &each;
  }
#endif
  if (!g_records || argc > 3 || (argc == 3 && !known)) {
    std::printf("usage: %s base013|tu023 [--defect=<name>], where <name> is one of:\n", argv[0]);
    for (const Case& each : kDefects) std::printf("  %s\n", each.name);
    return 2;
  }
  if (!GameFilesAreHere(g_source / "game/extracted", image == "tu023")) {
    std::printf("not run: the game files are not on this machine\n");
    return 77;
  }
  FailIfStuck(std::chrono::seconds(170));
  WalkEvidence healthy;
  if (known) {
    healthy = HealthyWalk(argv[0], image, rex::platform::GetExecutableFolder() / ("match-record-healthy-" + image + "-" + RunTag()),
                          std::chrono::seconds(80));
    if (!healthy.result.Exited(0)) return SetupFailed("the checks fail without the defect, so it proves nothing");
    g_defect = known->name;
  }
  const int code = Play(image, known != nullptr);
  std::printf("%s: %d checks, %d failures\n", image.c_str(), g_checks, g_failures);
  if (code != 0) return 1;
  if (!known) {
    LeaveEvidence(g_checks, g_failures, g_defect_reached);
    return g_checks > 0 && g_failures == 0 ? 0 : 1;
  }
  const WalkEvidence defective{{ChildResult::State::kExited, 0}, true, g_checks, g_failures, g_failed, g_defect_reached};
  return DefectExitCode(RejectDefect(healthy, defective, known->caught));
}
