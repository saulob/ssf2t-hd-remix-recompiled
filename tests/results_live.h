#pragma once

// Two players in the game's own menus, for menu_engine_tests.cpp: the lobby and the invite of the online service, the
// fight under the rollback up to the screens after it, the Results, the rematch and the next lobby. tests/fight_match.mjs
// starts one program for each. The other player's place in the game's own lobby follows the real match with them.

namespace {

constexpr char kFriendThere[] = "the lobby holds the friend while the match with them lasts";
constexpr char kServiceLeft[] = "the online service has no match or room of a player who left";

struct LivePlan {
  const char* name;
  Fighter fighters[2];
};
const LivePlan kLivePlans[] = {
    {"short", {kRyuPlays, kKenPlays}},           {"super", {kRyuPlays, kEvilPlays}},
    {"evil_violent", {kEvilPlays, kViolentPlays}}, {"violent_evil", {kViolentPlays, kEvilPlays}},
    {"akuma_evil", {kAkumaPlays, kEvilPlays}},   {"akuma_violent", {kAkumaPlays, kViolentPlays}},
    {"violent_ken", {kViolentPlays, kKenPlays}}, {"demon", {kEvilPlays, kKenPlays}},
    {"revenge", {kKenPlays, kRyuPlays}},
};

struct LiveDefect {
  const char* name;
  Defect defect;
};
constexpr LiveDefect kLiveDefects[] = {
    {"result_for_the_loser", Defect::kWrongWinner},
    {"lobby_blocked", Defect::kLobbyNotRestored},
    {"rematch_keeps_winner", Defect::kRematchKeepsState},
};

class LiveWalk : public ResultsWalk {
 public:
  explicit LiveWalk(Menus& menus) : ResultsWalk(menus) {
    for (const LiveDefect& known : kLiveDefects) {
      if (g_live->defect() == known.name) g_menu_defect = known.defect;
    }
    g_before_the_count = [](uint8_t* base) {
      const uint32_t winner = (g_build == &kTitleUpdate023 ? kResultsTitleUpdate023 : kResultsBase013).winner;
      if (Has(Defect::kWrongWinner)) StoreBE32(base, winner, 1 - LoadBE32(base, winner));
    };
  }
  ~LiveWalk() { g_before_the_count = nullptr; }

  bool Play() {
    g_live->ready();
    for (;;) {
      Idle();
      if (!FollowsTheMatch()) break;
      const auto order = g_live->take();
      if (!order) continue;
      if (order->verb == "quit") return true;
      if (!Obeys(*order)) break;
    }
    g_live->say("@failed " + (g_failed.empty() ? std::string("a walk") : *g_failed.begin()));
    for (;;) {
      const auto order = g_live->take();
      if (order && order->verb == "quit") return false;
      Idle();
    }
  }

 private:
  // As fast as the game's own frames: it gives up a lobby nobody joins after a time counted in them.
  void Idle() {
    menus_.Frame();
    for (int i = 0; i < 3; ++i) g_live->wait();
  }

  bool Obeys(const LiveOrder& order) {
    if (order.verb == "host") return Hosts();
    if (order.verb == "accept") return AcceptsTheInvite();
    if (order.verb == "fight") return FightsTheFriend(order);
    if (order.verb == "leave") return Leaves("the player leaves");
    return Check(false, kSetup, "the order " + order.verb);
  }

  bool Hosts() {
    const std::string where = "the player hosts";
    const Device device = Device::kKeyboard;
    if (!menus_.OpenMultiplayer(device, where)) return false;
    menus_.Press(kA, device, "accept_PlayerMatch");
    menus_.Press(kA, device, "accept_CreatePlayerMatch");
    menus_.Press(kA, device, "create_match");
    if (!Check(g_lobby_open, kSetup, where)) return false;
    host_ = waits_ = true;
    Seat(true, 1);
    menus_.Frames(60);
    return Check(AtLobby() && menus_.Call(game_.players) == 1, kWaitsForPlayers, where);
  }

  bool AcceptsTheInvite() {
    const std::string where = "an invite is accepted";
    const auto invites = g_service->Invites();
    if (!Check(!invites.empty(), kSetup, where) || !menus_.Accept(invites.back().id, ssf2t::InputSource::kKeyboard)) return false;
    menus_.GameTakesInvite();
    menus_.Frames(60);
    host_ = false, waits_ = true;
    return Check(menus_.In("player_match_fsm") && g_lobby_open && menus_.InviteFlag() == 0, kInviteJoined, where);
  }

  static bool Connected() {
    return g_service->Assignment() && g_service->netplay_info().first == online::NetplayLink::kConnected;
  }

  bool FollowsTheMatch() {
    if (waits_ && Connected()) {
      waits_ = false, seated_ = true;
      if (!Check(g_service->Assignment()->host == host_, kFriendThere, "who hosts")) return false;
      Seat(host_, 2);
      Baseline();
      menus_.Frames(60);
      return Check(AtLobby() && menus_.Call(game_.players) == 2, kLobbyOpens, "the friend is there");
    }
    if (!seated_ || g_service->Assignment()) return true;
    const std::string where = "the friend left";
    Seat(true, 1);
    if (!host_) return Leaves(where);
    const int starts = g_match_starts;
    menus_.Press(kA, Device::kKeyboard);
    return Check(g_match_starts == starts && AtLobby(), kWaitsForPlayers, where) && Leaves(where);
  }

  // An invite may have been accepted anywhere, so only the end of the way back is known.
  bool LeavesFromAnInvite(const std::string& where) {
    menus_.Press(kB, Device::kKeyboard);
    if (!Check(menus_.Top() == kConfirmation, kAsksToLeave, where + ", asked")) return false;
    menus_.Press(kA, Device::kKeyboard, "accept_Yes");
    menus_.Frames(60);
    if (!NothingOld(where)) return false;
    for (int i = 0; i < 5 && !menus_.In("gameflow_fsm"); ++i) menus_.Press(kB, Device::kKeyboard);
    menus_.Frames(20);
    return Check(menus_.In("gameflow_fsm") && menus_.Top() == kMainMenu, kMenusBack, where);
  }

  bool Leaves(const std::string& where) {
    seated_ = waits_ = false;
    if (!(host_ ? LeavesTheLobby(where) : LeavesFromAnInvite(where))) return false;
    const auto left = [] {
      return !g_service->Assignment() && g_service->snapshot().player_match.session.empty() &&
             g_service->netplay_info().first == online::NetplayLink::kNone;
    };
    for (int i = 0; i < 200 && !left(); ++i) Idle();
    if (!Check(left(), kServiceLeft, where)) return false;
    g_live->say("@home yes");
    return true;
  }

  bool FightsTheFriend(const LiveOrder& order) {
    const auto plan = std::ranges::find(kLivePlans, order.what, &LivePlan::name);
    if (!Check(plan != std::end(kLivePlans) && seated_, kSetup, "the plan " + order.what)) return false;
    const std::string where = "match " + std::to_string(matches_ + 1) + ", " + order.what + " " + order.style;
    for (int i = 0; i < 500 && !Connected(); ++i) Idle();
    if (!Check(Connected(), kFriendThere, where) || !Starts(host_, where)) return false;
    const LiveFight fight = g_live->fight(order);
    if (fight.reason == "quit") return true;
    if (!Check(fight.reason == "over" && fight.rounds[0] != fight.rounds[1], kFoughtToTheEnd, where + ", " + fight.reason)) return false;
    const Match match{{plan->fighters[0], plan->fighters[1]}, fight.rounds[0] > fight.rounds[1] ? 0 : 1};
    if (!ShowsTheResults(match, where) || !Confirms(where)) return false;
    Tell(match.winner);
    return true;
  }

  void Tell(int winner) const {
    std::string line = "@results " + std::to_string(winner);
    for (uint32_t side = 0; side < 2; ++side) {
      const Counts counts = Read(side, Record(side));
      line += " " + std::to_string(counts.won) + " " + std::to_string(counts.lost);
      for (int host = 0; host < 2; ++host) line += " " + std::to_string(counts.book_won[host]) + " " + std::to_string(counts.book_lost[host]);
    }
    g_live->say(line);
  }

  bool host_ = false;
  bool waits_ = false;   // in a lobby, for the friend
  bool seated_ = false;  // with the friend
};

}  // namespace

bool Menus::PlaysWithAFriend() { return LiveWalk(*this).Play(); }
