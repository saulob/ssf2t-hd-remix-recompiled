#include <array>
#include <cstdio>
#include <optional>
#include <string_view>
#include <tuple>

#include "character/akuma_navigation.h"
#include "character/fighter_identity.h"
#include "character/roster_cells.h"
#include "character/secret_select.h"
#include "character/select_grid.h"
#include "character/select_mode.h"
#include "character/ultra_navigation.h"
#include "select_moves.h"

namespace {

int failures = 0;

void Check(bool condition, const char* what) {
  if (condition) return;
  std::printf("FAIL %s\n", what);
  ++failures;
}

using namespace ssf2t::character;

constexpr std::array<uint8_t, 4> kGameModes = {kArcadeGameMode, kLocalVersusGameMode, kTrainingGameMode,
                                               kOnlineSelectMode};
constexpr uint8_t kClassicStyle = 0;
constexpr uint8_t kRemixStyle = 1;
constexpr uint8_t kGuile = 3;

// The gate this generalisation replaced, kept as the negative control.
constexpr bool PreviousGateOpen(uint8_t game_mode, uint8_t hd_style) {
  return hd_style != 0 || game_mode == kArcadeGameMode;
}

struct Fighter {
  uint8_t live = 0;
  uint8_t character = 0;
  uint8_t window = 1;
  uint8_t timer = 0;
  uint8_t hidden = 0;
  uint8_t old_version = 0;
  uint8_t colour = 0;
  uint8_t akuma_table = 0xAA;
  uint16_t pad = 0;
};

// The guest commit's Classic branch, proved on both images by the fingerprint tests.
void NativeCommit(Fighter& fighter, uint8_t game_mode, uint8_t hd_style, uint32_t online_gate) {
  if (OnlineSelectMode(game_mode) && ClassicStyle(hd_style) && online_gate == 0) return;
  if (!ClassicStyle(hd_style) || (fighter.character != 0 && fighter.character != 4) || fighter.window != 2) return;
  if (++fighter.timer >= 30) {
    fighter.window = 3;
    return;
  }
  if ((fighter.pad & kAkumaCommitButtons) != kAkumaCommitButtons) return;
  fighter.akuma_table = 0;
  fighter.colour = (fighter.pad & 0x700) != 0 ? 11 : 10;
  fighter.hidden = 1;
  fighter.character = 0;
  fighter.old_version = 0;
  fighter.window = 3;
}

void ConfirmCell(Fighter& fighter, uint8_t hd_style, bool available) {
  if (!ClassicAkumaLocks(ClassicStyle(hd_style), available, fighter.live)) return;
  fighter.character = kAkumaClassicCarrier;
  fighter.window = kAkumaWindowOpen;
  fighter.timer = 0;
}

// One guest window call as the hook wraps it: the punches and the session word live only for the call.
void WindowTick(Fighter& fighter, uint8_t game_mode, uint8_t hd_style, uint32_t& online_gate) {
  const bool due = ClassicAkumaCommitDue(ClassicStyle(hd_style), fighter.live, fighter.window, fighter.hidden);
  const uint16_t pad = fighter.pad;
  const uint32_t gate = online_gate;
  if (due) {
    fighter.pad = uint16_t(pad | kAkumaCommitButtons);
    online_gate = 1;
  }
  NativeCommit(fighter, game_mode, hd_style, online_gate);
  fighter.pad = pad;
  online_gate = gate;
}

struct Availability {
  const char* name;
  SecretCellInputs in;
  bool akuma;
  bool evil_ryu;
  bool violent_ken;
};

SecretCellInputs AllLocal() {
  SecretCellInputs in;
  in.akuma_option = true;
  in.ultra_option = true;
  in.evil_ryu_packages = true;
  in.violent_ken_packages = true;
  in.violent_ken_gameplay = true;
  in.negotiated = {true, true, true};
  return in;
}

struct Reached {
  uint8_t live = 0;
  bool ultra = false;
};

// One pad move as the navigation hook makes it.
Reached Move(uint8_t mode, uint8_t style, const SecretCells& cells, UltraNavigation& ultra, int side, uint8_t live,
             PadDirection direction) {
  if (!HostMovesCursor(mode, cells, live, direction)) return {live, false};
  const std::optional<uint8_t> next = MoveOnGrid(ultra, side, live, direction, cells, SecretRouteLive(mode, style));
  return {next.value_or(live), ultra.OnUltraCell(side)};
}

// The cell and the direction that lead to a secret fighter on the mode's grid.
struct Route {
  uint8_t live = 0;
  PadDirection direction = PadDirection::kUp;
};

constexpr uint8_t kHonda = 1;
constexpr uint8_t kChunLi = 5;
constexpr uint8_t kFeiLong = 14;

constexpr Route kAkumaRoute = {kHonda, PadDirection::kRight};
constexpr Route kEvilRyuRoute = {kChunLi, PadDirection::kRight};
constexpr Route kViolentKenRoute = {kFeiLong, PadDirection::kRight};

// Visible, reachable and confirmable from one policy answer, on the real roster plan and the real navigation.
void CheckCellsAgree(const char* name, uint8_t mode, uint8_t style, int side, const SecretCellInputs& in, bool want_akuma,
                     bool want_evil, bool want_violent) {
  const SecretCells cells = ResolveSecretCells(in);
  Check(cells.akuma == want_akuma && cells.evil_ryu == want_evil && cells.violent_ken == want_violent, name);
  RosterCellInputs roster;
  roster.arcade = mode == kArcadeGameMode;
  roster.akuma = cells.akuma;
  roster.evil_ryu = cells.evil_ryu;
  roster.violent_ken = cells.violent_ken;
  const RosterCellPlan plan = PlanRosterCells(roster);
  Check(plan.extended == UsesExtendedGrid(cells) && plan.mysteries == (plan.extended && roster.arcade),
        "Arcade opens the same grid, with the two cells the guest does not draw there");
  Check(plan.empty == (plan.extended ? std::array<bool, kGridRows>{!cells.akuma, !cells.evil_ryu, !cells.violent_ken}
                                       : std::array<bool, kGridRows>{}),
        "the open grid closes the cell of every fighter it does not offer");

  ResetIdentities();
  UltraNavigation none;
  const Route to_akuma = kAkumaRoute;
  const Reached first = Move(mode, style, cells, none, side, to_akuma.live, to_akuma.direction);
  const bool akuma_reached = first.live == kAkumaSelect;
  Fighter fighter;
  fighter.live = akuma_reached ? first.live : kGuile;
  fighter.character = fighter.live;
  uint32_t gate = 0;
  if (ClassicStyle(style)) {
    ConfirmCell(fighter, style, cells.akuma);
    WindowTick(fighter, mode, style, gate);
  } else {
    fighter.hidden = akuma_reached ? 1 : 0;
  }
  Check(plan.akuma == cells.akuma && akuma_reached == cells.akuma && (fighter.hidden != 0) == cells.akuma,
        "Akuma: visible, reachable and confirmable agree");

  ResetIdentities();
  UltraNavigation evil;
  const Route to_evil = kEvilRyuRoute;
  Move(mode, style, cells, evil, side, to_evil.live, to_evil.direction);
  const bool evil_reached = evil.OnEvilRyu(side);
  const bool evil_fights = ResolveFighterIdentity(kRyuGuestCharacter, false, true, RequestedIdentity(side)).identity ==
                           FighterIdentity::kEvilRyu;
  Check(plan.evil_ryu == cells.evil_ryu && evil_reached == cells.evil_ryu && evil_fights == cells.evil_ryu,
        "Evil Ryu: visible, reachable and confirmable agree");

  ResetIdentities();
  UltraNavigation violent;
  const Route to_violent = kViolentKenRoute;
  Move(mode, style, cells, violent, side, to_violent.live, to_violent.direction);
  const bool violent_reached = violent.OnViolentKen(side);
  const bool violent_fights = ResolveFighterIdentity(kKenGuestCharacter, false, true, RequestedIdentity(side)).identity ==
                              FighterIdentity::kViolentKen;
  Check(plan.violent_ken == cells.violent_ken && violent_reached == cells.violent_ken &&
            violent_fights == cells.violent_ken,
        "Violent Ken: visible, reachable and confirmable agree");
  ResetIdentities();
}

void TestSecretCellMatrix() {
  for (const uint8_t mode : kGameModes) {
    for (const uint8_t style : {kClassicStyle, kRemixStyle}) {
      for (const int side : {0, 1}) {
        const bool online = OnlineSelectMode(mode);
        SecretCellInputs in = AllLocal();
        in.online_select = online;
        CheckCellsAgree("every enabled cell works in every mode and style", mode, style, side, in, true, true, true);

        SecretCellInputs off = in;
        off.akuma_option = off.ultra_option = false;
        CheckCellsAgree("a disabled option removes the local cells", mode, style, side, off, online, online, online);

        SecretCellInputs broken = in;
        broken.evil_ryu_packages = broken.violent_ken_packages = false;
        CheckCellsAgree("missing packages remove the local Ultra cells", mode, style, side, broken, true, online, online);

        SecretCellInputs no_gameplay = in;
        no_gameplay.violent_ken_gameplay = false;
        CheckCellsAgree("Violent Ken needs his gameplay data", mode, style, side, no_gameplay, true, true, false);

        SecretCellInputs peer = in;
        peer.negotiated = {};
        CheckCellsAgree("an unsupported peer removes every online cell", mode, style, side, peer, !online, !online,
                        !online);

        for (const auto [akuma, evil, violent] :
             {std::tuple{true, false, false}, std::tuple{false, true, false}, std::tuple{false, false, true}}) {
          SecretCellInputs one = in;
          one.negotiated = {akuma, evil, violent};
          CheckCellsAgree("online each fighter is negotiated alone", mode, style, side, one, !online || akuma,
                          !online || evil, !online || violent);
        }

        SecretCellInputs developer = in;
        developer.developer_netplay = true;
        CheckCellsAgree("the developer test has no Ultra identity to agree on, so no cell", mode, style, side, developer,
                        true, false, false);
      }
    }
  }
}

void TestPreviousGateNegativeControls() {
  const auto lands = [](const SecretCells& cells, uint8_t mode, const Route& route) {
    ResetIdentities();
    UltraNavigation ultra;
      const Reached reached = Move(mode, kClassicStyle, cells, ultra, 0, route.live, route.direction);
    const uint8_t id = SelectedGridId(ultra, 0, reached.live, {true, true, true});
    ResetIdentities();
    return id;
  };
  for (const uint8_t mode : {kTrainingGameMode, kLocalVersusGameMode, kOnlineSelectMode}) {
    SecretCellInputs in = AllLocal();
    in.online_select = OnlineSelectMode(mode);
    const SecretCells cells = ResolveSecretCells(in);
    const bool gate = PreviousGateOpen(mode, kClassicStyle);
    const SecretCells gated = {gate && cells.akuma, gate && cells.evil_ryu, gate && cells.violent_ken};
    Check(lands(gated, mode, kAkumaRoute) != kAkumaSelect,
          "negative control: the previous Arcade gate left this Classic mode's cell unreachable");
    Check(lands(cells, mode, kAkumaRoute) == kAkumaSelect, "the policy reaches the same cell");
    Check(lands(gated, mode, kEvilRyuRoute) != kEvilRyuCursorLive,
          "negative control: the previous gate kept Evil Ryu out of this Classic mode");
    Check(lands(cells, mode, kEvilRyuRoute) == kEvilRyuCursorLive, "the policy reaches Evil Ryu too");
  }
  for (const uint8_t style : {kClassicStyle, kRemixStyle}) {
    Check(PreviousGateOpen(kArcadeGameMode, style), "Arcade worked before");
  }
  for (const uint8_t mode : kGameModes) Check(PreviousGateOpen(mode, kRemixStyle), "Remix worked before");
}

void TestClassicAkumaEveryMode() {
  for (const uint8_t mode : kGameModes) {
    for (const uint32_t session_gate : {0u, 1u}) {
      Fighter akuma;
      akuma.live = kAkumaSelect;
      akuma.character = kAkumaSelect;
      akuma.colour = 2;
      akuma.old_version = 1;
      akuma.pad = 0x10;
      ConfirmCell(akuma, kClassicStyle, true);
      Check(akuma.character == 0 && akuma.window == kAkumaWindowOpen && akuma.timer == 0,
            "confirm hands the guest the Ryu slot and the open window");
      Check(akuma.hidden == 0, "the commit stays the guest's");
      uint32_t gate = session_gate;
      WindowTick(akuma, mode, kClassicStyle, gate);
      Check(akuma.hidden == 1, "the guest's window call commits Akuma in every mode");
      Check(gate == session_gate, "the session word is put back");
      Check(akuma.akuma_table == 0, "the fight is Classic Akuma, not Remix Akuma");
      Check(akuma.character == 0 && akuma.old_version == 0 && akuma.colour == 10 && akuma.window == 3,
            "the state equals the original secret's");
      Check(akuma.pad == 0x10, "no other code sees the commit's buttons");
      Check(!ClassicAkumaCommitDue(true, akuma.live, akuma.window, akuma.hidden), "the commit runs once");
    }
  }

  Fighter refused;
  refused.window = kAkumaWindowOpen;
  refused.pad = kAkumaCommitButtons;
  NativeCommit(refused, kOnlineSelectMode, kClassicStyle, 0);
  Check(refused.hidden == 0, "negative control: online Classic refuses the commit while the session word is clear");

  Fighter dead;
  dead.live = kAkumaSelect;
  dead.character = kAkumaSelect;
  dead.window = kAkumaWindowOpen;
  dead.pad = kAkumaCommitButtons;
  NativeCommit(dead, kArcadeGameMode, kClassicStyle, 0);
  Check(dead.hidden == 0 && dead.window == kAkumaWindowOpen,
        "negative control: on id 32 the guest commit refuses even the full secret, so the cell alone stays dead");

  Fighter kick;
  kick.live = kAkumaSelect;
  kick.pad = 0x100;
  ConfirmCell(kick, kClassicStyle, true);
  uint32_t gate = 0;
  WindowTick(kick, kTrainingGameMode, kClassicStyle, gate);
  Check(kick.colour == 11, "a kick confirm takes the guest's alternate Akuma colour");

  Fighter secret;
  secret.window = kAkumaWindowOpen;
  secret.pad = 0x10;
  WindowTick(secret, kArcadeGameMode, kClassicStyle, gate);
  Check(secret.hidden == 0 && secret.timer == 1, "the original window is not committed for the player");
  secret.pad = kAkumaCommitButtons;
  WindowTick(secret, kArcadeGameMode, kClassicStyle, gate);
  Check(secret.hidden == 1 && secret.akuma_table == 0, "the original three punches still commit Classic Akuma");

  Fighter unavailable;
  unavailable.live = kAkumaSelect;
  unavailable.character = kAkumaSelect;
  ConfirmCell(unavailable, kClassicStyle, false);
  Check(unavailable.character == kAkumaSelect && unavailable.window == 1, "an unavailable Akuma opens no window");
  Check(!ClassicAkumaCommitDue(ClassicStyle(kRemixStyle), kAkumaSelect, kAkumaWindowOpen, 0), "Remix keeps its own commit");
}

void TestNormalFightersAreUntouched() {
  for (const uint8_t mode : {kArcadeGameMode, kTrainingGameMode, kLocalVersusGameMode}) {
    for (const uint8_t carrier : {uint8_t(kRyuGuestCharacter), uint8_t(kKenGuestCharacter)}) {
      Fighter normal;
      normal.live = carrier;
      normal.character = carrier;
      normal.old_version = 1;
      normal.pad = 0x10;
      ConfirmCell(normal, kClassicStyle, true);
      uint32_t gate = 0;
      WindowTick(normal, mode, kClassicStyle, gate);
      Check(normal.hidden == 0 && normal.window == 1 && normal.character == carrier,
            "normal Classic Ryu and Ken keep their guest id and window");
      Check(!UltraDropsOldVersion(false, normal.old_version) && normal.old_version == 1,
            "normal Classic Ryu and Ken keep their old-version flag");
    }
    ResetIdentities();
    UltraNavigation nav;
    Check(test::Move(nav, 0, 2, PadDirection::kRight) == kGuile && !nav.OnUltraCell(0), "an ordinary move asks for nobody");
    Check(ResolveFighterIdentity(kRyuGuestCharacter, false, true, RequestedIdentity(0)).identity == FighterIdentity::kRyu,
          "normal Ryu stays Ryu");
    Check(ResolveFighterIdentity(kKenGuestCharacter, false, true, RequestedIdentity(0)).identity == FighterIdentity::kKen,
          "normal Ken stays Ken");
  }
}

// Local Versus and Training: each side picks alone, and neither pick disturbs the other.
void TestTwoSidesAreIndependent() {
  enum class Pick { kAkuma, kEvilRyu, kViolentKen };
  for (const uint8_t style : {kClassicStyle, kRemixStyle}) {
    for (const auto [p1, p2] :
         {std::tuple{Pick::kEvilRyu, Pick::kViolentKen}, std::tuple{Pick::kAkuma, Pick::kEvilRyu},
          std::tuple{Pick::kAkuma, Pick::kViolentKen}, std::tuple{Pick::kEvilRyu, Pick::kEvilRyu},
          std::tuple{Pick::kViolentKen, Pick::kViolentKen}, std::tuple{Pick::kAkuma, Pick::kAkuma}}) {
      ResetIdentities();
      UltraNavigation nav;
      std::array<Fighter, 2> fighters{};
      const std::array<Pick, 2> picks = {p1, p2};
      for (int side = 0; side < 2; ++side) {
        Fighter& fighter = fighters[size_t(side)];
        if (picks[size_t(side)] == Pick::kAkuma) {
          fighter.live = kAkumaSelect;
          if (ClassicStyle(style)) {
            ConfirmCell(fighter, style, true);
            uint32_t gate = 0;
            WindowTick(fighter, kLocalVersusGameMode, style, gate);
          } else {
            fighter.hidden = 1;
          }
          continue;
        }
        const bool evil = picks[size_t(side)] == Pick::kEvilRyu;
        fighter.live = evil ? test::EnterEvilRyu(nav, side) : test::EnterViolentKen(nav, side);
        fighter.character = fighter.live;
      }
      for (int side = 0; side < 2; ++side) {
        const Fighter& fighter = fighters[size_t(side)];
        const FighterIdentity identity =
            ResolveFighterIdentity(fighter.character, fighter.hidden != 0, true, RequestedIdentity(side)).identity;
        switch (picks[size_t(side)]) {
          case Pick::kAkuma:
            Check(fighter.hidden == 1 && !nav.OnUltraCell(side), "Akuma beside any secret fighter");
            break;
          case Pick::kEvilRyu:
            Check(identity == FighterIdentity::kEvilRyu && fighter.hidden == 0, "Evil Ryu beside any secret fighter");
            break;
          case Pick::kViolentKen:
            Check(identity == FighterIdentity::kViolentKen && fighter.hidden == 0, "Violent Ken beside any secret fighter");
            break;
        }
      }
    }
  }
  ResetIdentities();
}

void TestTrainingKeepsTheChoice() {
  ResetIdentities();
  UltraNavigation nav;
  SelectSession session;
  Check(session.Touch(1000), "Training's Character Select starts a session");
  test::EnterEvilRyu(nav, 0);
  Check(!session.Touch(2000), "the dummy's turn follows inside the same session, so player 1 keeps the cell");
  test::EnterViolentKen(nav, 1);
  Check(nav.OnEvilRyu(0) && nav.OnViolentKen(1), "both Training sides hold their cells");
  for (int reset = 0; reset < 3; ++reset) {
    ResetFightIdentities();
    SetIdentityForSide(0, ResolveFighterIdentity(kRyuGuestCharacter, false, true, RequestedIdentity(0)));
    SetIdentityForSide(1, ResolveFighterIdentity(kKenGuestCharacter, false, true, RequestedIdentity(1)));
    Check(IdentityForSide(0).identity == FighterIdentity::kEvilRyu, "a Training reset keeps Evil Ryu");
    Check(IdentityForSide(1).identity == FighterIdentity::kViolentKen, "a Training reset keeps Violent Ken");
  }
  SelectEntry entry;
  entry.evil_ryu_available = entry.violent_ken_available = true;
  entry.sides[0] = {false, true, kRyuGuestCharacter, false};
  entry.sides[1] = {true, true, kKenGuestCharacter, false};
  Check(session.Touch(90000), "returning to Character Select after a fight is a new session");
  Check(UltraMaskKeptByDefender(nav.Mask(), entry) == 0, "Training keeps no stale cell into the next Character Select");
  nav.Reset();
  ResetIdentities();
}

}  // namespace

int main() {

  constexpr uint8_t kRyu = 0;

  {
    ResetIdentities();
    UltraNavigation off;
    test::Move(off, 0, kChunLi, PadDirection::kRight, {});
    Check(!off.OnEvilRyu(0), "Off: Evil Ryu is not selected");
    Check(RequestedIdentity(0) == FighterIdentity::kGuest, "Off: no Evil Ryu identity is requested");
    Check(ResolveFighterIdentity(kRyu, false, false, RequestedIdentity(0)).identity == FighterIdentity::kRyu,
          "Off: Ryu stays Ryu");
  }

  {
    ResetIdentities();
    UltraNavigation nav;
    Check(test::EnterEvilRyu(nav, 0) == kRyu, "Evil Ryu rests the guest cursor on the Ryu carrier");
    Check(nav.OnEvilRyu(0) && !nav.OnEvilRyu(1), "Evil Ryu is selected for player 1 alone");
    Check(RequestedIdentity(0) == FighterIdentity::kEvilRyu && RequestedIdentity(1) == FighterIdentity::kGuest,
          "only player 1 requests Evil Ryu");
    Check(test::Move(nav, 1, kRyu, PadDirection::kRight) == kHonda && nav.OnEvilRyu(0),
          "player 2 on guest Ryu is not held by player 1's Evil Ryu");
    Check(test::EnterEvilRyu(nav, 1) == kRyu && nav.OnEvilRyu(0) && nav.OnEvilRyu(1),
          "both players can stand on Evil Ryu");
    const FighterIdentityInfo fight = ResolveFighterIdentity(kRyu, false, true, RequestedIdentity(0));
    Check(fight.identity == FighterIdentity::kEvilRyu && fight.guest_character == kRyu,
          "confirming Evil Ryu yields his fight identity on Ryu");
    Check(ResolveFighterIdentity(kRyu, false, false, RequestedIdentity(0)).identity == FighterIdentity::kRyu,
          "turning the option off before the fight removes the Evil Ryu identity");
    Check(ResolveFighterIdentity(kAkumaGuestCharacter, false, true, RequestedIdentity(0)).identity ==
              FighterIdentity::kGuest,
          "a non-Ryu guest fighter never becomes Evil Ryu");

    Check(test::Move(nav, 0, kRyu, PadDirection::kLeft) == kChunLi, "Left on Evil Ryu returns to Chun-Li");
    Check(!nav.OnEvilRyu(0) && nav.OnEvilRyu(1), "player 1 leaving keeps player 2 on Evil Ryu");
    Check(RequestedIdentity(0) == FighterIdentity::kGuest && RequestedIdentity(1) == FighterIdentity::kEvilRyu,
          "leaving clears only that player's request");
    Check(ResolveFighterIdentity(kRyu, false, true, RequestedIdentity(0)).identity == FighterIdentity::kRyu,
          "player 1 as Ryu stays Ryu while player 2 is Evil Ryu");

    nav.Reset();
    Check(!nav.OnEvilRyu(1) && RequestedIdentity(1) == FighterIdentity::kGuest, "Reset clears the selection");
  }

  {
    ResetIdentities();
    UltraNavigation nav;
    test::EnterEvilRyu(nav, 0);
    test::Move(nav, 0, kRyu, PadDirection::kLeft, {true, false, false});
    Check(!nav.OnEvilRyu(0), "a move after the option goes off clears the selection");
    test::EnterEvilRyu(nav, 2);
    Check(nav.Mask() == 0, "invalid sides are ignored");
  }

  {
    // Every mode: the same independence on the open grid.
    for (const uint8_t mode : kGameModes) {
    ResetIdentities();
    UltraNavigation nav;
    const auto move = [&](int side, uint8_t live, PadDirection direction) {
      return Move(mode, kRemixStyle, test::kEveryone, nav, side, live, direction);
    };
    Check(move(0, kChunLi, PadDirection::kRight).live == kRyu && nav.OnEvilRyu(0) && !nav.OnEvilRyu(1),
          "P1 enters Evil Ryu from Chun-Li, alone");
    Check(move(1, kFeiLong, PadDirection::kRight).live == kViolentKenCarrierLive && nav.OnViolentKen(1),
          "P2 enters Violent Ken from Fei Long");
    Check(RequestedIdentity(0) == FighterIdentity::kEvilRyu && RequestedIdentity(1) == FighterIdentity::kViolentKen,
          "each side asks for its own fighter");
    Check(move(1, kViolentKenCarrierLive, PadDirection::kUp).live == kRyu && nav.OnEvilRyu(0) && nav.OnEvilRyu(1),
          "both players can stand on Evil Ryu");
    Check(move(0, kRyu, PadDirection::kUp).live == kAkumaSelect && !nav.OnUltraCell(0) && nav.OnEvilRyu(1),
          "Up from Evil Ryu is Akuma, and only for the side that moved");
    Check(move(1, kRyu, PadDirection::kRight).live == 6 && !nav.OnUltraCell(1) &&
              RequestedIdentity(1) == FighterIdentity::kGuest,
          "Right from Evil Ryu is Zangief and clears the request");
    Check(move(1, kRyu, PadDirection::kRight).live == kHonda, "guest Ryu is not taken for Evil Ryu");
    ResetIdentities();
    }
  }

  {
    Check(!UltraDropsOldVersion(true, 0), "an Ultra cell with no old-version flag is left alone");
    Check(UltraDropsOldVersion(true, 1), "an Ultra cell cannot go old-version");
    Check(!UltraDropsOldVersion(false, 1), "plain Ken and Ryu keep their old version");
    Check(!UltraDropsOldVersion(false, 0), "normal fighters are never touched");
    Check(HdStyleName(0) == std::string_view("classic") && HdStyleName(1) == std::string_view("remix"),
          "the style byte names the diagnostic mode");
    Check(GameModeName(kArcadeGameMode) == std::string_view("arcade") &&
              GameModeName(kLocalVersusGameMode) == std::string_view("versus") &&
              GameModeName(kTrainingGameMode) == std::string_view("training") &&
              GameModeName(kOnlineSelectMode) == std::string_view("online") &&
              GameModeName(4) == std::string_view("unknown"),
          "the mode byte names the diagnostic mode");
    for (const SecretCells& cells : {SecretCells{true, false, false}, test::kEvilRyuOnly, test::kViolentKenOnly,
                                     test::kEveryone}) {
      Check(UsesExtendedGrid(cells), "any secret fighter opens the grid");
    }
    Check(!UsesExtendedGrid({}), "without a secret fighter the grid is the guest's");

    ResetIdentities();
    UltraNavigation evil;
    test::EnterEvilRyu(evil, 0);
    test::EnterViolentKen(evil, 1);
    evil.Leave(0);
    Check(!evil.OnUltraCell(0) && RequestedIdentity(0) == FighterIdentity::kGuest, "Leave ends that side's Ultra choice");
    Check(evil.OnViolentKen(1) && RequestedIdentity(1) == FighterIdentity::kViolentKen, "Leave spares the other side");
    evil.Leave(2);
    evil.Leave(-1);
    Check(evil.OnViolentKen(1), "a side out of range changes nothing");
    const uint8_t saved = evil.Mask();
    UltraNavigation peer;
    peer.Restore(saved);
    Check(peer.Mask() == saved && peer.OnViolentKen(1), "the guard's cell state is what the rollback blob carries");
    evil.Reset();
  }

  {
    ResetIdentities();
    UltraNavigation nav;
    test::Move(nav, 0, kFeiLong, PadDirection::kRight, {});
    test::Move(nav, 0, kFeiLong, PadDirection::kRight, test::kEvilRyuOnly);
    Check(!nav.OnUltraCell(0), "an unavailable Violent Ken cell cannot be entered");
    Check(RequestedIdentity(0) == FighterIdentity::kGuest, "no Violent Ken is requested while unavailable");

    Check(test::Move(nav, 0, kFeiLong, PadDirection::kRight, test::kViolentKenOnly) == kViolentKenCarrierLive,
          "Right from Fei Long enters Violent Ken with the Ken carrier");
    Check(nav.OnViolentKen(0) && !nav.OnEvilRyu(0), "Violent Ken is selected for player 1");
    Check(RequestedIdentity(0) == FighterIdentity::kViolentKen, "Player 1 requests Violent Ken");
    const FighterIdentityInfo fight = ResolveFighterIdentity(kKenGuestCharacter, false, true, RequestedIdentity(0));
    Check(fight.identity == FighterIdentity::kViolentKen && fight.guest_character == kKenGuestCharacter,
          "Confirming Violent Ken yields the Violent Ken fight identity on Ken");
    test::Move(nav, 0, kViolentKenCarrierLive, PadDirection::kDown, test::kViolentKenOnly);
    Check(nav.OnViolentKen(0), "alone in his column, Violent Ken has no vertical move");
    Check(test::Move(nav, 0, kViolentKenCarrierLive, PadDirection::kLeft, test::kViolentKenOnly) == kFeiLong,
          "Left from Violent Ken returns to Fei Long");
    Check(!nav.OnViolentKen(0) && RequestedIdentity(0) == FighterIdentity::kGuest, "Leaving clears the Violent Ken request");
  }

  TestSecretCellMatrix();
  TestPreviousGateNegativeControls();
  TestClassicAkumaEveryMode();
  TestNormalFightersAreUntouched();
  TestTwoSidesAreIndependent();
  TestTrainingKeepsTheChoice();

  {
    using ssf2t::character::SelectSession;
    SelectSession session;
    Check(session.Touch(1000), "the first touch starts a session");
    Check(!session.Touch(1016), "the next frame continues it");
    Check(!session.Touch(3900), "a pause under the gap continues it");
    Check(session.Touch(9000), "a later Character Select is a new session");
    Check(session.id() == 2, "sessions are counted");
  }

  if (failures == 0) std::printf("ultra navigation tests passed\n");
  return failures == 0 ? 0 : 1;
}
