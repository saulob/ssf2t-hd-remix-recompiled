// Bug report SSF2-9VLGXF: two friends from the friend request to several fights behind the routers players have. Exits 77
// without the local lobby (SSF2T_LOBBY_TEST_URL).
//
// Run: ssf2t_friend_match_tests
//      ssf2t_friend_match_defect_tests --defect=<name>

#include "friend_world.h"

using namespace ssf2t::test;
using namespace ssf2t::test::friends;

namespace {

constexpr char kReported[] = "the PC of the report is ready for online play";
constexpr char kFails[] = "a match without any connection ends for both players";
constexpr char kFoundAgain[] = "an Online Match whose first match never connected is found again";
constexpr char kReturns[] = "a player whose service went away is back by itself";
constexpr char kDeclined[] = "a declined invite is gone";
constexpr char kUsedOnce[] = "an accepted invite is used once";
constexpr char kClosedInvite[] = "an invite to a closed Online Match says so and holds nobody";
constexpr char kNewInvite[] = "an accepted invite outlives a match that starts meanwhile";
constexpr char kNoGhostJoin[] = "a lobby the player left never opens a match";
constexpr char kNoGhostHost[] = "a cancelled Online Match never opens a match";
constexpr char kVersions[] = "different versions of the game are never paired";

struct Topology {
  const char* what;
  Home one, two;
  Way way;
  Neighbours distance = Neighbours::kApart;
};

void PlayBothWays(const Topology& topology, const char* guest) {
  Pair pair(topology.one, topology.two, guest, topology.distance);
  const std::string where = std::string(topology.what) + ", " + guest;
  PlayOnce(pair.world, pair.one, pair.two, topology.way, where);
  PlayOnce(pair.world, pair.two, pair.one, topology.way, where + ", the other hosts");
}

void EveryNetwork() {
  const Home no_stun = With(kHouse, [](Home& home) { home.stun = false; });
  const Home no_udp = With(kHouse, [](Home& home) { home.router = Router::kUdpBlocked, home.stun = false; });
  const Home same_address = With(kOtherHouse, [](Home& home) { home.address = "198.51.100.20"; });
  const Home same_carrier = With(kOtherCarrier, [](Home& home) { home.address = "198.51.100.40", home.port = 11610; });
  const Topology all[] = {
      {"two open ports", kOpen, With(kOtherHouse, [](Home& home) { home.router = Router::kOpen; }), Way::kDirect},
      {"one player behind a router", kOpen, kOtherHouse, Way::kDirect},
      {"both behind routers", kHouse, kOtherHouse, Way::kDirect},
      {"both behind routers, public ports that are not the game's", kHouse, With(kOtherHouse, [](Home& home) { home.port = 11609; }), Way::kDirect},
      {"one public address, two ports", kHouse, same_address, Way::kDirect, Neighbours::kSameAddress},
      {"one home", kHouse, same_address, Way::kDirect, Neighbours::kSameHome},
      {"one player behind a carrier's NAT, the other reachable", kReportedPc, kOpen, Way::kDirect},
      {"one player behind a carrier's NAT, the other behind a router", kReportedPc, kOtherHouse, Way::kRelay},
      {"both behind one carrier's NAT", kReportedPc, same_carrier, Way::kRelay, Neighbours::kSameAddress},
      {"no answer from STUN", no_stun, kOtherHouse, Way::kRelay},
      {"no UDP at all", no_udp, no_udp, Way::kRelay},
  };
  int turn = 0;
  for (const Topology& topology : all) PlayBothWays(topology, ++turn % 2 ? online::kGuestTu023 : online::kGuestBase013);
}

// The PC of the report: its test passes, and the match still needs the relay. Then the game starts, a process of its own.
void ReportedPlayer() {
  Pair pair(kReportedPc, kOtherCarrier);
  World& world = pair.world;
  pair.one.service->TestConnection();
  Must(world.Until([&] { return pair.one.State().tests_finished == 1; }) && pair.one.State().test && pair.one.State().test->ready, kReported, "");
  PlayOnce(world, pair.one, pair.two, Way::kRelay, "the PC of the report hosts");

  auto launcher = std::make_unique<Player>(world, "Three", kReportedPc);
  BecomeFriends(world, *launcher, pair.two);
  const std::string token = launcher->token;
  launcher.reset();
  Player game(world, "Three", kReportedPc, online::kGuestTu023, token);
  const auto knows_two = [&] {
    return std::ranges::any_of(game.State().friends, [&](const online::Friend& f) { return f.player == pair.two.id && f.online; });
  };
  Must(world.Until(knows_two), kReturns, "from the launcher to the game");
  PlayOnce(world, pair.two, game, Way::kRelay, "after the launcher");
  PlayOnce(world, game, pair.two, Way::kRelay, "a second match, without a restart");
}

void NoWayThenOne() {
  const auto alone = [](Home& home) { home.relay = false; };
  Pair pair(With(kReportedPc, alone), With(kOtherCarrier, alone));
  World& world = pair.world;
  Host(world, pair.one, "no relay");
  Join(world, pair.two, pair.one, kJoins, "no relay");
  BothEnter(world, pair.one, pair.two, "no relay");
  Must(world.Until([&] { return !pair.one.InMatch() && !pair.two.InMatch(); }) && !pair.one.service->Assignment() &&
           !pair.two.service->Assignment() && pair.two.service->GuestWaitState() == online::GuestWait::kFailed,
       kFails, "no relay and no direct path");
  pair.one.home.router = Router::kOpen;
  Must(world.Until([&] { return !pair.one.State().player_match.session.empty(); }), kFoundAgain, "the host's lobby");
  Join(world, pair.two, pair.one, kFoundAgain, "the friend's search");
  BothEnter(world, pair.one, pair.two, "the second try");
  Play(world, pair.one, pair.two, Way::kDirect, "the second try");
}

void ServiceGoesAway() {
  Pair pair(kReportedPc, kOtherCarrier);
  World& world = pair.world;
  const auto back = [&](Player& player, const std::string& where) {
    player.wire.down = false;
    Must(world.Until([&] { return player.SignedIn(); }), kReturns, where);
  };
  Host(world, pair.one, "lost while it is chosen");
  Join(world, pair.two, pair.one, kJoins, "lost while it is chosen");
  BothEnter(world, pair.one, pair.two, "lost while it is chosen");
  pair.two.wire.down = true;
  Must(world.Until([&] { return !pair.two.InMatch(); }), kFails, "the relay is lost while it is chosen");
  // The service holds a seat that was never used: the host is freed when the guest returns without the match.
  back(pair.two, "the guest");
  Must(world.Until([&] { return !pair.one.InMatch(); }), kFails, "the relay is lost while it is chosen");
  Join(world, pair.two, pair.one, kFoundAgain, "after the relay was lost");
  BothEnter(world, pair.one, pair.two, "after the relay was lost");
  Play(world, pair.one, pair.two, Way::kRelay, "after the relay was lost");

  Host(world, pair.one, "the host's service goes away");
  pair.one.wire.down = true;
  world.Until([&] { return !pair.one.SignedIn(); });
  back(pair.one, "the host");
  Must(world.Until([&] { return !pair.one.State().player_match.session.empty(); }), kHosts, "after the host's service went away");
  Join(world, pair.two, pair.one, kJoins, "after the host's service went away");
  BothEnter(world, pair.one, pair.two, "lost while the game loads");
  {
    Match match(world, pair.one, pair.two);
    Must(world.Until([&] { return match.Both([](Side& s) { return s.session.state() == SessionState::kConnected; }); }), kTogether,
         "lost while the game loads");
    for (Player* player : match.players) player->service->SetNetplayLink(online::NetplayLink::kConnected, 40);
    pair.two.wire.down = true;
    Must(world.Until([&] { return !pair.one.InMatch() && !pair.two.InMatch(); }), kFree, "the guest is lost while the game loads");
  }
  for (Player* player : {&pair.one, &pair.two}) player->service->SetNetplayLink(online::NetplayLink::kNone, std::nullopt);
  back(pair.two, "the guest again");
  PlayOnce(world, pair.two, pair.one, Way::kRelay, "after the guest was lost");
}

void Decline() {
  Pair pair(kHouse, kOtherHouse);
  World& world = pair.world;
  Host(world, pair.one, "declined");
  const online::Invite invite = Invited(world, pair.one, pair.two, "declined");
  pair.two.service->DeclineInvite(invite.id);
  Must(world.Until([&] { return pair.one.Logged("invite ended") && pair.two.service->Invites().empty(); }), kDeclined, "");
  Must(pair.one.State().player_match.hosting && !pair.two.InMatch(), kDeclined, "the host still waits");
  const online::Invite again = Invited(world, pair.one, pair.two, "after a refusal");
  const auto ad = pair.two.service->AcceptInvite(again.id);
  Must(ad && pair.two.service->JoinPlayerMatch(ad->session), kJoins, "after a refusal");
  BothEnter(world, pair.one, pair.two, "after a refusal");
  Must(pair.two.service->PlayerMatchResults().empty() && pair.two.service->Invites().empty(), kUsedOnce, "");
  Play(world, pair.one, pair.two, Way::kDirect, "after a refusal");
}

void Repeated() {
  Pair pair(kHouse, kOtherHouse);
  pair.two.wire.repeats_invites = true;
  Host(pair.world, pair.one, "repeated");
  Invited(pair.world, pair.one, pair.two, "delivered twice");
  Invited(pair.world, pair.one, pair.two, "sent twice");
}

void ClosedInvite() {
  Pair pair(kHouse, kOtherHouse);
  World& world = pair.world;
  Player& two = pair.two;
  Host(world, pair.one, "closed");
  const online::Invite seen = Invited(world, pair.one, two, "closed before it is accepted");
  pair.one.service->CancelPlayerMatch();
  Must(world.Until([&] { return two.service->Invites().empty(); }) && !two.service->AcceptInvite(seen.id) &&
           two.State().notice == "The match was closed.", kClosedInvite, "before it is accepted");

  Host(world, pair.one, "closed again");
  const online::Invite accepted = Invited(world, pair.one, two, "closed after it is accepted");
  two.wire.held = true;
  const auto ad = two.service->AcceptInvite(accepted.id);
  pair.one.service->CancelPlayerMatch();
  world.For(0.5);
  Must(ad && two.service->JoinPlayerMatch(ad->session), kClosedInvite, "the friend still tries");
  two.wire.held = false;
  Must(world.Until([&] { return two.Logged("join failed code=not_found"); }) && two.State().notice == "The match was closed." &&
           !two.InMatch() && two.service->PlayerMatchResults().empty(), kClosedInvite, "after it is accepted");

  PlayOnce(world, two, pair.one, Way::kDirect, "after closed invites");
}

void InviteWhileAway() {
  Pair pair(kHouse, kOtherHouse);
  World& world = pair.world;
  Host(world, pair.one, "away");
  pair.two.wire.down = true;
  const auto online_now = [&] { return pair.one.State().friends.front().online; };
  Must(world.Until([&] { return !online_now(); }), kReturns, "the friend is seen to leave");
  pair.one.service->SendInvite(pair.two.id);
  Must(world.Until([&] { return pair.one.Logged("invite failed"); }), kInvited, "the sender learns that the friend is away");
  pair.two.wire.down = false;
  Must(world.Until([&] { return pair.two.SignedIn() && online_now(); }) && pair.two.service->Invites().empty(), kReturns, "the friend");
  const online::Invite invite = Invited(world, pair.one, pair.two, "after the friend is back");
  const auto ad = pair.two.service->AcceptInvite(invite.id);
  Must(ad && pair.two.service->JoinPlayerMatch(ad->session), kJoins, "after the friend is back");
  BothEnter(world, pair.one, pair.two, "after the friend is back");
  Play(world, pair.one, pair.two, Way::kDirect, "after the friend is back");
}

// Someone joins the player's own Online Match just as the player accepts a friend's invite.
void InviteMeetsMatch() {
  Pair pair(kHouse, kOtherHouse);
  World& world = pair.world;
  Player& busy = pair.two;
  Player third(world, "Third", {"203.0.113.60", 7001, Router::kCone});
  BecomeFriends(world, third, busy);
  Host(world, busy, "the player's own");
  Host(world, pair.one, "the friend's");
  const online::Invite invite = Invited(world, pair.one, busy, "a match starts meanwhile");
  const auto ad = busy.service->AcceptInvite(invite.id);
  Join(world, third, busy, kJoins, "the third player");
  BothEnter(world, busy, third, "the third player");
  busy.service->LeaveMatch();
  Must(ad && world.Until([&] { return !third.InMatch(); }) && busy.service->JoinPlayerMatch(ad->session), kNewInvite, "");
  BothEnter(world, pair.one, busy, "the accepted invite");
  Play(world, pair.one, busy, Way::kDirect, "the accepted invite");
}

void LeftWhileJoining() {
  Pair pair(kHouse, kOtherHouse);
  World& world = pair.world;
  const std::string before = Host(world, pair.one, "left while joining");
  Join(world, pair.two, pair.one, kJoins, "left while joining");
  pair.two.wire.held = true;
  Must(world.Until([&] { return pair.one.InMatch(); }), kJoins, "the host's side");
  pair.two.service->LeaveMatch();
  pair.two.wire.held = false;
  bool ghost = false;
  const bool offered = world.Until([&] {
    ghost = ghost || pair.two.InMatch();
    const std::string session = pair.one.State().player_match.session;
    return ghost || (!pair.one.InMatch() && !session.empty() && session != before);
  });
  Must(!ghost && offered, kNoGhostJoin, "");
  Join(world, pair.two, pair.one, kJoins, "the next try");
  BothEnter(world, pair.one, pair.two, "the next try");
  Play(world, pair.one, pair.two, Way::kDirect, "the next try");
}

void CancelledWhileJoined() {
  Pair pair(kHouse, kOtherHouse);
  World& world = pair.world;
  const std::string before = Host(world, pair.one, "cancelled while joined");
  pair.one.wire.held = true;
  Join(world, pair.two, pair.one, kJoins, "cancelled while joined");
  Must(world.Until([&] { return pair.two.InMatch(); }), kJoins, "the guest's side");
  pair.one.service->CancelPlayerMatch();
  pair.one.service->HostPlayerMatch({{"rounds", 1}});
  world.For(0.3);
  pair.one.wire.held = false;
  bool ghost = false;
  const bool offered = world.Until([&] {
    ghost = ghost || pair.one.InMatch();
    const std::string session = pair.one.State().player_match.session;
    return ghost || (!pair.two.InMatch() && !session.empty() && session != before);
  });
  Must(!ghost && offered, kNoGhostHost, "");
  Join(world, pair.two, pair.one, kJoins, "the new Online Match");
  BothEnter(world, pair.one, pair.two, "the new Online Match");
  Play(world, pair.one, pair.two, Way::kDirect, "the new Online Match");
}

void DifferentVersions() {
  Pair pair(kHouse, kOtherHouse);
  World& world = pair.world;
  Player base(world, "Base", {"203.0.113.60", 7001, Router::kCone}, online::kGuestBase013);
  BecomeFriends(world, pair.one, base);
  Host(world, pair.one, "different versions");
  base.service->SetPlayerMatchSearch(true);
  Must(world.Until([&] { return base.State().player_match.search_generation > 1; }) && base.service->PlayerMatchResults().empty(), kVersions, "search");
  pair.one.service->SendInvite(base.id);
  Must(world.Until([&] { return pair.one.Logged("invite failed"); }) && base.service->Invites().empty() && !base.InMatch(), kVersions, "invite");
  Join(world, pair.two, pair.one, kJoins, "the same version");
  BothEnter(world, pair.one, pair.two, "the same version");
  Play(world, pair.one, pair.two, Way::kDirect, "the same version");
}

void OnTheRelay() { PlayBothWays({"both behind carriers' NATs", kReportedPc, kOtherCarrier, Way::kRelay}, online::kGuestTu023); }

constexpr Scenario kScenarios[] = {
    {"every network", EveryNetwork},
    {"the PC of the report", ReportedPlayer},
    {"no connection, then one", NoWayThenOne},
    {"the service goes away", ServiceGoesAway},
    {"a declined invite", Decline},
    {"a repeated invite", Repeated},
    {"an invite to a closed Online Match", ClosedInvite},
    {"an invite while the friend is away", InviteWhileAway},
    {"an invite and another match", InviteMeetsMatch},
    {"left while joining", LeftWhileJoining},
    {"cancelled while joined", CancelledWhileJoined},
    {"different versions", DifferentVersions},
};

struct Counterproof {
  DefectProof proof;
  void (*scenario)();
};
const Counterproof kCounterproofs[] = {
    {{"relay_never_chosen", {kTogether}}, OnTheRelay},
    {{"stun_taken_for_path", {kTogether}}, OnTheRelay},
    {{"only_one_on_relay", {kTogether}}, OnTheRelay},
    {{"old_session_reused", {kNewSession}}, OnTheRelay},
    {{"peer_leave_ignored", {kFree}}, OnTheRelay},
    {{"starts_alone", {kWaits}}, OnTheRelay},
    {{"inputs_not_sent", {kFight}}, OnTheRelay},
    {{"lobby_not_found_again", {kFoundAgain}}, NoWayThenOne},
    {{"declined_invite_stays", {kDeclined}}, Decline},
    {{"invite_used_twice", {kUsedOnce}}, Decline},
    {{"repeated_invite_kept", {kInvited}}, Repeated},
    {{"new_invite_dropped", {kNewInvite}}, InviteMeetsMatch},
    {{"join_outlives_lobby", {kNoGhostJoin}}, LeftWhileJoining},
    {{"cancelled_match_opens", {kNoGhostHost}}, CancelledWhileJoined},
};

}  // namespace

int main(int argc, char** argv) {
  NoCrashDialogs();
  if (ServiceUrl().empty()) {
    std::printf("skipped: SSF2T_LOBBY_TEST_URL is not set\n");
    return 77;
  }
  FailIfStuck(std::chrono::seconds(480));
  const std::string_view asked = argc > 1 ? argv[1] : "";
  if (asked.empty()) {
    for (const Scenario& scenario : kScenarios) Run(scenario.name, scenario.run);
    std::printf("two friends, from the invite to the fight: %d checks, %d failures\n", g_checks, g_failures);
    return g_checks > 0 && g_failures == 0 ? 0 : 1;
  }
#if defined(SSF2T_HAS_DEFECTS)
  for (const Counterproof& known : kCounterproofs) {
    if (asked != "--defect=" + std::string(known.proof.name)) continue;
    return ProveDefect(known.proof, [&] {
      g_defective = !ssf2t::test::g_defect.empty();
      Run(known.proof.name.data(), known.scenario);
    }, g_failed);
  }
#endif
  return SetupFailed("no such defect in this build");
}
