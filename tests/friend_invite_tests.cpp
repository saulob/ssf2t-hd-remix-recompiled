// Bug report SSF2-9VLGXF: invites that cross, expire or meet a lost connection, and players who change their minds. Exits
// 77 without the local lobby of tests/match_lobby.mjs (SSF2T_LOBBY_TEST_URL, SSF2T_LOBBY_TEST_CONTROL), which runs this
// tree's service or the public one of 0.4.0. Only the first gives lost matches, rooms and invites back.
//
// Run: ssf2t_friend_invite_tests
//      ssf2t_friend_invite_defect_tests --defect=<name>

#include "friend_world.h"
#include "process_load.h"

using namespace ssf2t::test;
using namespace ssf2t::test::friends;

namespace {

constexpr char kCrossed[] = "two friends who accept each other's invite end up in one match";
constexpr char kOneMatch[] = "the same match never opens twice";
constexpr char kNothingWaits[] = "a match leaves no lobby and no invite behind";
constexpr char kThird[] = "a third friend is not held by the others' match";
constexpr char kReopened[] = "both lobbies are open again when the game does not take the match";
constexpr char kRestored[] = "an invite outlives a lost connection while its Online Match is offered";
constexpr char kNotRestored[] = "an invite whose Online Match is gone does not come back, and the player is told";
constexpr char kDeclinedStays[] = "an invite declined without a connection does not come back";
constexpr char kInviteAgain[] = "a host whose connection was lost is told to invite again";
constexpr char kJoinKept[] = "a join outlives a lost connection";
constexpr char kServiceDies[] = "players find each other again after the service was gone";
constexpr char kRenamed[] = "a new name keeps the invites";
constexpr char kNextLobby[] = "a player who leaves a lobby enters the next one at once";
constexpr char kSeat[] = "a match left without a connection is left once it is back";
constexpr char kTrueBusy[] = "a player the service still holds in a match is told so, and is free soon after";
constexpr char kInTime[] = "an invite accepted in time starts its match";
constexpr char kExpired[] = "an expired invite cannot be accepted";
constexpr char kClosed[] = "an Online Match closed during the acceptance says so and holds nobody";
constexpr char kNewInvite[] = "a new invite is not touched by what happened to the old one";
constexpr char kOldEvents[] = "a match ignores what the service says about the last one";
constexpr char kNothingLeft[] = "nothing of a player's connection outlives it";
constexpr char kSurvivor[] = "a player whose friend is gone is free";
constexpr char kNoLeak[] = "threads and handles do not pile up";
constexpr char kControl[] = "the local lobby obeys the test";
constexpr char kKnows[] = "the client knows what its service can do";
constexpr char kMatchBack[] = "a match whose start a player never heard of is found again";
constexpr char kRoomBack[] = "an Online Match and its invites outlive the host's lost connection";
constexpr char kAway[] = "a player who accepts while the host reconnects is told, and can accept again";
constexpr char kStaysClosed[] = "an Online Match closed without a connection stays closed";
constexpr char kToldOnce[] = "a player is told once, and rightly, why an invite ended";
constexpr char kLateEnd[] = "the end of an old invite says nothing about the new Online Match";
constexpr char kNewRun[] = "a game started again does not take over the match, room or invites of the one before";
constexpr char kNothingKept[] = "the service keeps nothing of what has ended";

// The lobby's clock and its death.
class Lobby {
 public:
  explicit Lobby(World& world) : world_(world), channel_(online::OpenLobbyLink(std::getenv("SSF2T_LOBBY_TEST_CONTROL"))) {
    Must(Hears(online::ChannelEvent::Kind::kOpen), kControl, "connects");
    recovers = Do("\"do\":\"service\"").contains("\"service\":\"current\"");
  }
  // Rooms, invites and matches the service still holds.
  int Kept() {
    const std::string answer = Do("\"do\":\"kept\"");
    const size_t at = answer.find("\"kept\":");
    Must(at != std::string::npos, kControl, answer);
    return std::atoi(answer.c_str() + at + 7);
  }
  ~Lobby() { channel_->Close(); }
  void Advance(double seconds) { Do("\"do\":\"advance\",\"ms\":" + std::to_string(int(seconds * 1000))); }
  void Stop() { Do("\"do\":\"stop\""); }
  void Start() { Do("\"do\":\"start\""); }
  // Time goes by for the players and the lobby.
  void Pass(double seconds) {
    Advance(seconds);
    world_.Jump(seconds);
  }

  bool recovers = false;  // this tree's service, not the one of 0.4.0

 private:
  std::string Do(const std::string& command) {
    channel_->Send("{" + command + "}");
    Must(Hears(online::ChannelEvent::Kind::kText), kControl, command);
    return heard_;
  }
  bool Hears(online::ChannelEvent::Kind kind) {
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(10);
    online::ChannelEvent event;
    while (std::chrono::steady_clock::now() < deadline) {
      if (channel_->Poll(event)) {
        heard_ = event.text;
        return event.kind == kind && !event.text.contains("\"error\"");
      }
      std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    return false;
  }

  World& world_;
  std::unique_ptr<online::LobbyChannel> channel_;
  std::string heard_;
};

// What the game does with an accepted invite: it leaves its lobby, one step after the other, then joins.
class Games {
 public:
  explicit Games(World& world) : world_(world) {
    world_.games = [this] { Step(); };
  }
  ~Games() { world_.games = nullptr; }
  Games(const Games&) = delete;
  Games& operator=(const Games&) = delete;

  bool Accept(Player& player, const std::string& invite) {
    const auto ad = player.service->AcceptInvite(invite);
    if (ad) Follow(player, ad->session);
    return ad.has_value();
  }
  bool Idle() const { return steps_.empty(); }

 private:
  void Follow(Player& player, const std::string& session) {
    online::OnlineService* service = player.service.get();
    const std::function<void()> steps[] = {
        [service] { service->LeaveMatch(); },
        [service] { service->CancelPlayerMatch(); },
        [service] { service->LeaveMatch(); },
        [service] { service->SetPlayerMatchSearch(false); },
        [service, session] { service->JoinPlayerMatch(session); },
    };
    double due = world_.now;
    for (const auto& step : steps) steps_.push_back({due += 0.1, step});
  }
  void Step() {
    for (Player* player : world_.players) {
      if (const auto ad = player->service->TakeReservedInvite()) Follow(*player, ad->session);
    }
    std::erase_if(steps_, [this](const auto& step) {
      if (step.first > world_.now) return false;
      step.second();
      return true;
    });
  }

  World& world_;
  std::deque<std::pair<double, std::function<void()>>> steps_;
};

void Lose(World& world, Player& player) {
  player.wire.down = true;
  Must(world.Until([&] { return !player.SignedIn(); }), kServiceDies, player.name + " notices");
}

void Back(World& world, Player& player) {
  player.wire = {};
  Must(world.Until([&] { return player.SignedIn(); }), kServiceDies, player.name + " is back");
  world.For(1.5);
}

bool Told(World& world, Player& player, std::string_view text) {
  return world.Until([&] {
    const std::vector<std::string> notices = player.service->TakeNotices();
    return std::ranges::any_of(notices, [&](const std::string& notice) { return notice.contains(text); });
  });
}

// How often the player is told exactly this, until a second after the first time.
int TimesTold(World& world, Player& player, const std::string& text) {
  int times = 0;
  const auto listen = [&] {
    for (const std::string& notice : player.service->TakeNotices()) times += notice == text;
    return times > 0;
  };
  world.Until(listen, 10.0);
  world.For(1.0);
  listen();
  return times;
}

// Threads, handles and memory after `times` more rounds of `round`, against what the first ones left as caches. A thing
// leaked in every round counts `times`; half of that is far above what a system's own thread pools move.
void DoesNotPileUp(World& world, int times, const std::string& where, const std::function<void()>& round) {
  constexpr int kWarmUp = 4;
  constexpr int64_t kMemoryPerRound = 256 * 1024;  // the players' logs, and what the allocator keeps
  for (int i = 0; i < kWarmUp; ++i) round();
  const ProcessLoad before = ThisProcess();
  for (int i = 0; i < times; ++i) round();
  ProcessLoad after;
  const bool settled = world.Until([&] {
    after = ThisProcess();
    return after.threads < before.threads + times / 2 && after.handles < before.handles + times / 2 &&
           after.memory < before.memory + kMemoryPerRound * times;
  }, 30.0);
  Must(settled, kNoLeak, where + ": threads " + std::to_string(before.threads) + " -> " + std::to_string(after.threads) + ", handles " +
                             std::to_string(before.handles) + " -> " + std::to_string(after.handles) + ", KB " +
                             std::to_string(before.memory / 1024) + " -> " + std::to_string(after.memory / 1024));
}

int Opened(const Player& player) {
  return int(std::ranges::count_if(player.log, [](const std::string& line) { return line.contains("online match created"); }));
}

bool Waiting(const Player& player) { return !player.State().player_match.session.empty(); }

struct Two {
  Two(Home a = kHouse, Home b = kOtherHouse) : pair(a, b), world(pair.world), one(pair.one), two(pair.two), lobby(world), games(world) {
    Must(one.service->Capabilities().match_recovery == lobby.recovers, kKnows, "");
  }
  void Enter(const std::string& where) { BothEnter(world, one, two, where); }
  void Finish(const std::string& where) {
    Must(one.service->Invites().empty() && two.service->Invites().empty(), kNothingWaits, where);
    Play(world, one, two, Way::kDirect, where);
  }
  // `one` hosts and `two` accepts a fresh invite.
  void InviteWorks(const char* what, const std::string& where) {
    if (!Waiting(one)) Host(world, one, where);
    const online::Invite invite = Invited(world, one, two, where);
    Must(games.Accept(two, invite.id) && world.Until([&] { return one.InMatch() && two.InMatch(); }), what, where);
    Finish(where);
  }

  Pair pair;
  World& world;
  Player &one, &two;
  Lobby lobby;
  Games games;
};

struct Order {
  const char* what;
  std::function<void(Two&)> before = [](Two&) {};
  std::function<void(Two&)> after = [](Two&) {};
};

// From two lobbies whose hosts invited each other to the one match that comes out of it.
void Cross(Two& t, const Order& order) {
  const std::string where = order.what;
  Player& one = t.one;
  Player& two = t.two;
  for (Player* player : {&one, &two}) Host(t.world, *player, where);
  const online::Invite to_two = Invited(t.world, one, two, where);
  const online::Invite to_one = Invited(t.world, two, one, where);
  const int before[] = {Opened(one), Opened(two)};
  order.before(t);
  t.games.Accept(one, to_one.id);
  t.games.Accept(two, to_two.id);
  order.after(t);
  Must(t.world.Until([&] { return one.InMatch() && two.InMatch() && one.State().match->host != two.State().match->host; }), kCrossed, where);
  t.world.For(1.0);
  Must(t.games.Idle() && one.InMatch() && two.InMatch() && one.State().match->peer_player == two.id &&
           two.State().match->peer_player == one.id, kCrossed, where + ", and stay there");
  Must(Opened(one) == before[0] + 1 && Opened(two) == before[1] + 1, kOneMatch, where);
  one.wire = {};
  two.wire = {};
  Must(!one.State().player_match.hosting && !two.State().player_match.hosting && one.service->Invites().empty() &&
           two.service->Invites().empty(), kNothingWaits, where);
}

void CrossAndPlay(const Order& order) {
  Two t;
  Player watcher(t.world, "Watcher", {"203.0.113.60", 7001, Router::kCone});
  BecomeFriends(t.world, watcher, t.one);
  BecomeFriends(t.world, watcher, t.two);
  Cross(t, order);
  watcher.service->SetPlayerMatchSearch(true);
  Must(t.world.Until([&] { return watcher.State().player_match.search_generation > 0; }) &&
           watcher.service->PlayerMatchResults().empty(), kNothingWaits, std::string(order.what) + ", as a friend sees it");
  Player& host = t.one.State().match->host ? t.one : t.two;
  Player& guest = &host == &t.one ? t.two : t.one;
  Play(t.world, host, guest, Way::kDirect, order.what);
  PlayOnce(t.world, guest, host, Way::kDirect, std::string(order.what) + ", the next match");
}

const Order kAtOnce{"both accept at once"};
const Order kRepeated{"events arrive twice", [](Two& t) { t.one.wire.repeats_events = t.two.wire.repeats_events = true; }};

void Crossed() {
  const Order orders[] = {
      kAtOnce,
      kRepeated,
      {"events arrive after what follows them", [](Two& t) { t.one.wire.events_come_late = t.two.wire.events_come_late = true; }},
      {"both answers are late", [](Two& t) { t.one.wire.held = t.two.wire.held = true; },
       [](Two& t) {
         t.world.For(0.6);
         t.two.wire.held = false;
         t.world.For(0.6);
         t.one.wire.held = false;
       }},
      {"one player's requests are late", [](Two& t) { t.one.wire.sends_held = true; },
       [](Two& t) {
         t.world.For(1.5);
         t.one.wire.sends_held = false;
       }},
      {"both players' requests are late", [](Two& t) { t.one.wire.sends_held = t.two.wire.sends_held = true; },
       [](Two& t) {
         t.world.For(1.0);
         t.two.wire.sends_held = false;
         t.one.wire.sends_held = false;
       }},
  };
  for (const Order& order : orders) CrossAndPlay(order);
}

void CrossedAtOnce() {
  Two t;
  Cross(t, kAtOnce);
}

void CrossedAndRepeated() {
  Two t;
  Cross(t, kRepeated);
}

// Each of three friends accepts the invite of the next one.
void CrossedByThree() {
  Two t;
  Player three(t.world, "Three", {"203.0.113.60", 7001, Router::kCone});
  BecomeFriends(t.world, three, t.one);
  BecomeFriends(t.world, three, t.two);
  Player* const all[] = {&t.one, &t.two, &three};
  for (Player* player : all) Host(t.world, *player, "three friends");
  std::string invites[3];
  for (int i = 0; i < 3; ++i) invites[i] = Invited(t.world, *all[(i + 1) % 3], *all[i], "three friends").id;
  for (int i = 0; i < 3; ++i) t.games.Accept(*all[i], invites[i]);
  const auto paired = [&] { return std::ranges::count_if(all, [](const Player* player) { return player->InMatch(); }) == 2 && t.games.Idle(); };
  Must(t.world.Until(paired), kCrossed, "three friends");
  t.world.For(1.0);
  Must(paired(), kCrossed, "three friends, and stay there");
  Player& left_out = **std::ranges::find_if(all, [](const Player* player) { return !player->InMatch(); });
  Must(t.world.Until([&] { return Waiting(left_out); }), kThird, "their lobby is still open");
  Player& host = **std::ranges::find_if(all, [](const Player* player) { return player->InMatch() && player->State().match->host; });
  Player& guest = **std::ranges::find_if(all, [](const Player* player) { return player->InMatch() && !player->State().match->host; });
  Play(t.world, host, guest, Way::kDirect, "three friends");
  Join(t.world, guest, left_out, kThird, "the third friend's lobby");
  BothEnter(t.world, left_out, guest, "the third friend's lobby");
}

void ReservedAndNotTaken() {
  for (const bool declined : {true, false}) {
    const std::string where = declined ? "the player says no in the game" : "the game never answers";
    Pair pair(kHouse, kOtherHouse);
    World& world = pair.world;
    for (Player* player : world.players) Host(world, *player, where);
    const online::Invite to_two = Invited(world, pair.one, pair.two, where);
    const online::Invite to_one = Invited(world, pair.two, pair.one, where);
    pair.one.service->AcceptInvite(to_one.id);
    pair.two.service->AcceptInvite(to_two.id);
    Player* taken = nullptr;
    Must(world.Until([&] {
           for (Player* player : world.players) taken = player->service->TakeReservedInvite() ? player : taken;
           return taken != nullptr;
         }), kCrossed, where);
    Must(!taken->service->Assignment() && !taken->service->Peer(), kCrossed, where + ", unknown to the game until it joins");
    if (declined) taken->service->GiveUpAcceptedInvite();
    else world.Jump(31);
    Must(world.Until([&] { return !pair.one.InMatch() && !pair.two.InMatch() && Waiting(pair.one) && Waiting(pair.two); }), kReopened, where);
    pair.two.service->CancelPlayerMatch();
    Join(world, pair.two, pair.one, kReopened, where);
    BothEnter(world, pair.one, pair.two, where);
    Play(world, pair.one, pair.two, Way::kDirect, where);
  }
}

void Restored() {
  Two t;
  Host(t.world, t.one, "the friend reconnects");
  const online::Invite invite = Invited(t.world, t.one, t.two, "the friend reconnects");
  Lose(t.world, t.two);
  Must(t.two.service->Invites().empty(), kRestored, "not offered without a connection");
  Back(t.world, t.two);
  const auto invites = t.two.service->Invites();
  Must(invites.size() == 1 && invites.front().ad.session == invite.ad.session, kRestored, "");
  Must(t.games.Accept(t.two, invites.front().id), kRestored, "it can be accepted");
  t.Enter("the friend reconnects");
  t.Finish("the friend reconnects");
}

void NotRestored() {
  Two t;
  Host(t.world, t.one, "cancelled while the friend is away");
  const online::Invite invite = Invited(t.world, t.one, t.two, "cancelled while the friend is away");
  Lose(t.world, t.two);
  t.one.service->CancelPlayerMatch();
  t.world.For(0.3);
  t.two.wire = {};
  Must(Told(t.world, t.two, "An invite ended while you were reconnecting") && t.two.service->Invites().empty() &&
           !t.games.Accept(t.two, invite.id), kNotRestored, "cancelled");
  t.InviteWorks(kNewInvite, "after a cancelled one");
}

void DeclinedWhileAway() {
  Two t;
  Host(t.world, t.one, "declined while away");
  const online::Invite invite = Invited(t.world, t.one, t.two, "declined while away");
  Lose(t.world, t.two);
  t.two.service->DeclineInvite(invite.id);
  Back(t.world, t.two);
  Must(t.two.service->Invites().empty(), kDeclinedStays, "");
  t.InviteWorks(kNewInvite, "after a declined one");
}

void HostReconnects() {
  Two t;
  Host(t.world, t.one, "the host reconnects");
  const online::Invite invite = Invited(t.world, t.one, t.two, "the host reconnects");
  if (t.lobby.recovers) {
    Lose(t.world, t.one);
    // Until the service has seen the host's connection close, it still answers for them.
    Must(t.world.Until([&] {
      return std::ranges::none_of(t.two.State().friends, [&](const online::Friend& f) { return f.player == t.one.id && f.online; });
    }), kAway, "the service notices");
    t.games.Accept(t.two, invite.id);
    Must(Told(t.world, t.two, "Your friend is reconnecting.") && !t.two.InMatch(), kAway, "");
    Must(t.two.service->Invites().size() == 1 && t.two.service->Invites().front().id == invite.id, kAway, "the invite is still there");
    Back(t.world, t.one);
    Must(t.one.State().player_match.session == invite.ad.session, kRoomBack, "the same one");
    Must(std::ranges::none_of(t.one.service->TakeNotices(), [](const std::string& notice) { return notice.contains("is open again"); }), kRoomBack,
         "no need to invite again");
    Must(t.games.Accept(t.two, invite.id), kRoomBack, "the invite");
    t.Enter("the host reconnects");
    t.Finish("the host reconnects");
    return;
  }
  Lose(t.world, t.one);
  Must(t.world.Until([&] { return t.two.service->Invites().empty(); }) && !t.games.Accept(t.two, invite.id), kClosed, "the host is gone");
  t.one.wire = {};
  Must(Told(t.world, t.one, "Your Online Match is open again. Invite your friends again."), kInviteAgain, "");
  t.InviteWorks(kNewInvite, "the host invites again");
}

// The connection goes away between the acceptance and the service's answer.
void JoinKept() {
  Two t;
  Host(t.world, t.one, "accepted, then lost");
  const online::Invite invite = Invited(t.world, t.one, t.two, "accepted, then lost");
  const auto ad = t.two.service->AcceptInvite(invite.id);
  Lose(t.world, t.two);
  Must(ad && t.two.service->JoinPlayerMatch(ad->session), kJoinKept, "asked for without a connection");
  t.two.wire = {};
  Must(t.world.Until([&] { return t.one.InMatch() && t.two.InMatch(); }), kJoinKept, "accepted, then lost");
  t.Finish("accepted, then lost");
}

void JoinLostOnTheWay() {
  Two t;
  Host(t.world, t.one, "lost on the way");
  const online::Invite invite = Invited(t.world, t.one, t.two, "lost on the way");
  t.two.wire.sends_held = true;
  t.games.Accept(t.two, invite.id);
  t.world.For(1.0);
  Lose(t.world, t.two);
  t.two.wire = {};
  Must(t.world.Until([&] { return t.one.InMatch() && t.two.InMatch(); }), kJoinKept, "lost on the way");
  t.Finish("lost on the way");
}

// The service opened the match, but its answer was lost. Without a relay the host does not learn at once that the friend is
// gone. The service of 0.4.0 frees the player only with the end of that match.
void AnswerLost() {
  Two t(With(kHouse, [](Home& home) { home.relay = false; }));
  Player three(t.world, "Three", {"203.0.113.60", 7001, Router::kCone});
  BecomeFriends(t.world, three, t.two);
  Host(t.world, three, "another lobby");
  Host(t.world, t.one, "the answer is lost");
  const online::Invite invite = Invited(t.world, t.one, t.two, "the answer is lost");
  t.two.wire.held = true;
  t.games.Accept(t.two, invite.id);
  Must(t.world.Until([&] { return t.one.InMatch(); }), kJoins, "the host's side");
  Lose(t.world, t.two);
  t.two.wire = {};
  if (t.lobby.recovers) {
    Must(t.world.Until([&] { return t.one.InMatch() && t.two.InMatch(); }) && Opened(t.one) == 1, kMatchBack, "the answer is lost");
    t.Finish("the answer is lost");
    return;
  }
  Must(Told(t.world, t.two, "The match was closed."), kTrueBusy, "the join is asked for again");
  Join(t.world, t.two, three, kTrueBusy, "another lobby");
  Must(Told(t.world, t.two, online::DescribeServiceError("busy")), kTrueBusy, "another lobby");
  Must(t.world.Until([&] { return !t.one.InMatch() && Waiting(t.one); }), kTrueBusy, "the host's lobby is open again");
  Join(t.world, t.two, three, kTrueBusy, "free again");
  BothEnter(t.world, three, t.two, "free again");
  t.two.service->LeaveMatch();
  t.world.For(0.5);
  t.InviteWorks(kTrueBusy, "after the answer was lost");
}

void ServiceDies() {
  Two t;
  Host(t.world, t.one, "the service dies");
  Invited(t.world, t.one, t.two, "the service dies");
  const auto all_back = [&](const char* where) {
    Must(t.world.Until([&] { return !t.one.SignedIn() && !t.two.SignedIn(); }), kServiceDies, where);
    t.world.For(1.0);
    t.lobby.Start();
    Must(t.world.Until([&] { return t.one.SignedIn() && t.two.SignedIn(); }, 60.0), kServiceDies, where);
  };
  t.lobby.Stop();
  all_back("with an invite out");
  Must(t.world.Until([&] { return Waiting(t.one); }), kServiceDies, "the lobby is open again");
  t.world.For(1.0);
  for (const online::Invite& left : t.two.service->Invites()) t.two.service->DeclineInvite(left.id);
  t.InviteWorks(kServiceDies, "after the service died");

  Host(t.world, t.one, "the service dies while the players connect");
  Join(t.world, t.two, t.one, kJoins, "the service dies while the players connect");
  t.Enter("the service dies while the players connect");
  t.lobby.Stop();
  Must(t.world.Until([&] { return !t.one.InMatch() && !t.two.InMatch(); }), kServiceDies, "nobody is held");
  all_back("while the players connect");
  t.InviteWorks(kServiceDies, "after the service died twice");
}

void Renamed() {
  Two t;
  Host(t.world, t.one, "a new name");
  Invited(t.world, t.one, t.two, "a new name");
  t.two.service->Apply({true, "Renamed"});
  Must(t.world.Until([&] { return t.two.Logged("online name changed"); }) && t.world.Until([&] { return t.two.SignedIn(); }), kRenamed, "signs in again");
  t.world.For(1.5);
  const auto invites = t.two.service->Invites();
  Must(invites.size() == 1 && t.games.Accept(t.two, invites.front().id), kRenamed, "");
  t.Enter("a new name");
  t.Finish("a new name");
}

// A join the player gives up at once, for another lobby, for the same one, and for a lobby of their own.
void SwitchLobbies() {
  Two t;
  Player three(t.world, "Three", {"203.0.113.60", 7001, Router::kCone});
  BecomeFriends(t.world, three, t.two);
  Host(t.world, t.one, "two lobbies");
  Host(t.world, three, "two lobbies");
  t.two.service->SetPlayerMatchSearch(true);
  Must(t.world.Until([&] { return t.two.service->PlayerMatchResults().size() == 2; }), kNextLobby, "both are listed");
  Must(t.two.service->JoinPlayerMatch(t.one.State().player_match.session), kNextLobby, "the first");
  t.two.service->LeaveMatch();
  Must(t.two.service->JoinPlayerMatch(three.State().player_match.session), kNextLobby, "the second is asked for");
  const auto entered = [&] { return t.two.InMatch() && three.InMatch(); };
  Must(t.world.Until(entered) && t.two.State().match->peer_player == three.id && Opened(t.two) == 1, kNextLobby, "the second");
  Must(t.world.Until([&] { return Waiting(t.one); }), kNextLobby, "the first is open again");
  Play(t.world, three, t.two, Way::kDirect, "the second lobby");
}

void SameLobbyAgain() {
  Two t;
  Host(t.world, t.one, "the same lobby");
  for (int i = 0; i < 3; ++i) {
    Join(t.world, t.two, t.one, kNextLobby, "in, " + std::to_string(i));
    t.two.service->LeaveMatch();
  }
  Join(t.world, t.two, t.one, kNextLobby, "the same lobby again");
  Must(t.world.Until([&] { return t.one.InMatch() && t.two.InMatch(); }), kNextLobby, "the same lobby again");
  Must(!t.two.Logged("join failed code=busy"), kNextLobby, "never busy");
  t.Finish("the same lobby again");
}

void HostAfterJoin() {
  Two t;
  Host(t.world, t.one, "a lobby of their own");
  Join(t.world, t.two, t.one, kNextLobby, "a lobby of their own");
  t.two.service->LeaveMatch();
  t.two.service->HostPlayerMatch({{"rounds", 1}});
  Must(t.world.Until([&] { return Waiting(t.two); }, 3.0), kNextLobby, "a lobby of their own opens");
  t.one.service->CancelPlayerMatch();
  Join(t.world, t.one, t.two, kNextLobby, "a lobby of their own");
  BothEnter(t.world, t.two, t.one, "a lobby of their own");
}

void LeftWhileAway() {
  Two t;
  Host(t.world, t.one, "left while away");
  Join(t.world, t.two, t.one, kJoins, "left while away");
  t.Enter("left while away");
  Must(t.world.Until([&] { return t.one.service->Assignment() && t.two.service->Assignment(); }), kTogether, "left while away");
  t.two.wire.down = true;
  t.world.Until([&] { return !t.two.SignedIn(); });
  t.two.service->LeaveMatch();
  t.two.wire = {};
  Must(t.world.Until([&] { return t.two.SignedIn() && !t.one.InMatch(); }, 8.0), kSeat, "the friend is free");
  t.InviteWorks(kSeat, "the next match");
}

void AcceptedInTime() {
  Two t;
  Host(t.world, t.one, "before it expires");
  online::Invite invite = Invited(t.world, t.one, t.two, "before it expires");
  t.lobby.Pass(50);
  t.world.For(0.3);
  Must(t.games.Accept(t.two, invite.id), kInTime, "before it expires");
  t.Enter("before it expires");
  t.Finish("before it expires");

  Host(t.world, t.one, "expires on the way");
  invite = Invited(t.world, t.one, t.two, "expires on the way");
  t.two.wire.sends_held = true;
  Must(t.games.Accept(t.two, invite.id), kInTime, "expires on the way");
  t.world.For(1.0);
  t.lobby.Pass(61);
  t.world.For(0.5);
  t.two.wire.sends_held = false;
  if (t.lobby.recovers) {
    Must(Told(t.world, t.two, "The invite expired.") && !t.one.InMatch() && !t.two.InMatch(), kExpired, "by the service, when the player enters");
    t.InviteWorks(kNewInvite, "after one that expired on the way");
    return;
  }
  Must(t.world.Until([&] { return t.one.InMatch() && t.two.InMatch(); }), kInTime, "expires on the way");
  t.Finish("expires on the way");
}

void ExpiresWhileTheGameMoves() {
  Two t;
  Host(t.world, t.one, "expires on the way through the menus");
  const online::Invite invite = Invited(t.world, t.one, t.two, "expires on the way through the menus");
  t.lobby.Pass(45);
  t.world.For(0.3);
  const auto ad = t.two.service->AcceptInvite(invite.id);
  t.world.For(0.5);
  t.lobby.Pass(20);
  t.world.For(0.5);
  Must(ad && t.two.service->JoinPlayerMatch(ad->session) && t.world.Until([&] { return t.one.InMatch() && t.two.InMatch(); }), kInTime,
       "expires on the way through the menus");
  t.Finish("expires on the way through the menus");
}

// The player's own clock ends an invite even when the service's word is late, and the other way round.
void Expired() {
  Two t;
  Host(t.world, t.one, "the player's clock");
  online::Invite invite = Invited(t.world, t.one, t.two, "the player's clock");
  t.world.Jump(61);
  t.world.For(0.1);
  Must(!t.games.Accept(t.two, invite.id) && t.two.service->Invites().empty() && !t.two.InMatch(), kExpired, "by the player's clock");
  invite = Invited(t.world, t.one, t.two, "the service's clock");
  t.lobby.Advance(61);
  Must(t.world.Until([&] { return t.two.service->Invites().empty(); }) && !t.games.Accept(t.two, invite.id) && Waiting(t.one), kExpired,
       "by the service's clock");
  invite = Invited(t.world, t.one, t.two, "while away");
  Lose(t.world, t.two);
  t.lobby.Pass(61);
  Back(t.world, t.two);
  Must(t.two.service->Invites().empty() && !t.games.Accept(t.two, invite.id), kExpired, "while the friend was away");
  t.InviteWorks(kNewInvite, "after expired ones");
}

void ClosedDuringAcceptance() {
  Two t;
  Host(t.world, t.one, "closed on the way");
  const online::Invite invite = Invited(t.world, t.one, t.two, "closed on the way");
  t.two.wire.sends_held = true;
  t.games.Accept(t.two, invite.id);
  t.world.For(1.0);
  t.one.service->CancelPlayerMatch();
  t.world.For(0.5);
  t.two.wire.sends_held = false;
  Must(Told(t.world, t.two, "The match was closed.") && !t.two.InMatch() && !t.one.InMatch(), kClosed, "after the join was sent");

  Host(t.world, t.one, "closed in the menus");
  const auto ad = t.two.service->AcceptInvite(Invited(t.world, t.one, t.two, "closed in the menus").id);
  t.one.service->CancelPlayerMatch();
  t.world.For(0.5);
  Must(ad && !t.two.service->JoinPlayerMatch(ad->session) && !t.two.InMatch(), kClosed, "before the join");
  t.InviteWorks(kNewInvite, "after closed ones");
}

void OldAndNewInvite() {
  Two t;
  Host(t.world, t.one, "the old one");
  const online::Invite old = Invited(t.world, t.one, t.two, "the old one");
  t.two.wire.held = true;
  t.two.wire.events_come_late = true;
  const std::string session = t.one.State().player_match.session;
  t.lobby.Advance(61);
  t.world.For(0.3);
  Must(t.one.service->SendInvite(t.two.id), kInvited, "the new one");
  t.world.For(0.5);
  t.two.wire.held = false;
  t.world.For(0.5);
  t.two.wire = {};
  auto invites = t.two.service->Invites();
  Must(invites.size() == 1 && invites.front().id != old.id && invites.front().ad.session == session, kNewInvite, "the old one's end is late");
  Must(!t.games.Accept(t.two, old.id), kExpired, "the old one");

  // The answer to an invite that already ended reaches the service after a new one.
  t.two.wire.sends_held = true;
  t.two.service->DeclineInvite(invites.front().id);
  t.lobby.Advance(61);
  t.world.For(0.3);
  Must(t.one.service->SendInvite(t.two.id) && t.world.Until([&] { return !t.two.service->Invites().empty(); }), kInvited, "a third one");
  t.two.wire.sends_held = false;
  t.world.For(0.5);
  invites = t.two.service->Invites();
  Must(invites.size() == 1 && t.games.Accept(t.two, invites.front().id), kNewInvite, "an old answer is late");
  t.Enter("the newest invite");
  t.Finish("the newest invite");
}

void ManyMatches() {
  Two t(kReportedPc, kOtherCarrier);
  for (int i = 0; i < 5; ++i) {
    Player& host = i % 2 ? t.two : t.one;
    PlayOnce(t.world, host, i % 2 ? t.one : t.two, Way::kRelay, "match " + std::to_string(i + 1));
  }
}

void BothLeaveAtOnce() {
  Two t;
  for (const bool connected : {false, true}) {
    const std::string where = connected ? "both leave a match" : "both leave while the players connect";
    Host(t.world, t.one, where);
    Join(t.world, t.two, t.one, kJoins, where);
    t.Enter(where);
    if (connected) Must(t.world.Until([&] { return t.one.service->Assignment() && t.two.service->Assignment(); }), kTogether, where);
    t.one.service->LeaveMatch();
    t.two.service->LeaveMatch();
    t.world.For(0.5);
    Must(!t.one.InMatch() && !t.two.InMatch(), kFree, where);
  }
  t.InviteWorks(kFree, "after both left");
}

void OldEvents() {
  Two t(kReportedPc, kOtherCarrier);
  PlayOnce(t.world, t.one, t.two, Way::kRelay, "the last match");
  std::deque<std::string> old;
  for (const Player* player : {&t.one, &t.two}) old.insert(old.end(), player->wire.match_events.begin(), player->wire.match_events.end());
  Host(t.world, t.one, "the new match");
  Join(t.world, t.two, t.one, kJoins, "the new match");
  t.Enter("the new match");
  Must(std::ranges::any_of(old, [](const std::string& event) { return event.contains("\"ev\":\"match.ended\""); }), kOldEvents, "the last match had an end");
  for (Player* player : {&t.one, &t.two}) player->wire.replay = old;
  t.world.For(0.5);
  Must(t.one.InMatch() && t.two.InMatch(), kOldEvents, "");
  Play(t.world, t.one, t.two, Way::kRelay, "the new match");
}

// The player's service goes away first, as in the game, while its socket still receives.
void Quit(World& world, Player& player) {
  const int open = Link::open;
  std::erase(world.players, &player);
  player.service.reset();
  const size_t said = player.log.size();
  world.For(0.1);
  player.socket.Pump();
  Must(Link::open == open - 1 && player.log.size() == said, kNothingLeft, player.name);
}

// A player who closes the game with every kind of work under way.
void QuitAnytime() {
  Two t(kReportedPc, kOtherCarrier);
  const std::function<void(Player&)> stages[] = {
      [](Player&) {},
      [](Player& leaver) { leaver.service->SetPlayerMatchSearch(true); },
      [&](Player& leaver) {
        Host(t.world, leaver, "leaves a lobby");
        leaver.service->SendInvite(t.one.id);
      },
      [&](Player& leaver) { Join(t.world, leaver, t.one, kJoins, "leaves on the way in"); },
      [&](Player& leaver) {
        Join(t.world, leaver, t.one, kJoins, "leaves while the players connect");
        BothEnter(t.world, t.one, leaver, "leaves while the players connect");
      },
      [&](Player& leaver) {
        Join(t.world, leaver, t.one, kJoins, "leaves on the relay");
        BothEnter(t.world, t.one, leaver, "leaves on the relay");
        Must(t.world.Until([&] { return leaver.socket.relay_selected(); }), kTogether, "leaves on the relay");
      },
      [&](Player& leaver) {
        leaver.service->AcceptInvite(Invited(t.world, t.one, leaver, "leaves with an accepted invite").id);
        leaver.wire.sends_held = true;
        leaver.service->LeaveMatch();
      },
  };
  int number = 0;
  for (const auto& stage : stages) {
    if (!Waiting(t.one)) Host(t.world, t.one, "for the one who quits");
    Player leaver(t.world, "Leaver " + std::to_string(++number), {"203.0.113.70", 11609, Router::kCarrier});
    BecomeFriends(t.world, leaver, t.one);
    stage(leaver);
    Quit(t.world, leaver);
    t.world.For(0.5);
    t.lobby.Advance(31);
    Must(t.world.Until([&] { return !t.one.InMatch() && Waiting(t.one); }), kSurvivor, leaver.name);
  }
  t.one.service->CancelPlayerMatch();
  t.world.For(0.3);
  DoesNotPileUp(t.world, 24, "visitors", [&] {
    Player visitor(t.world, "Visitor", kReportedPc);
    std::erase(t.world.players, &visitor);
    visitor.service->Update(t.world.now);
    std::this_thread::sleep_for(std::chrono::milliseconds(20));
    visitor.service->Update(t.world.now + 0.1);
  });
}

// ---- Only with a service that gives back what a lost connection interrupted ---------------------------------------------

// The match opens while its host is unreachable.
void HostFindsTheMatch() {
  Two t;
  Host(t.world, t.one, "the host never hears of the match");
  const online::Invite invite = Invited(t.world, t.one, t.two, "the host never hears of the match");
  t.one.wire.held = true;
  t.games.Accept(t.two, invite.id);
  Must(t.world.Until([&] { return t.two.InMatch(); }), kJoins, "the guest's side");
  Lose(t.world, t.one);
  t.one.wire = {};
  Must(t.world.Until([&] { return t.one.InMatch() && t.two.InMatch(); }) && Opened(t.two) == 1, kMatchBack, "the host");
  t.Finish("the host never hears of the match");
}

void BothFindTheMatch() {
  Two t;
  Host(t.world, t.one, "neither hears of the match");
  const online::Invite invite = Invited(t.world, t.one, t.two, "neither hears of the match");
  t.one.wire.held = t.two.wire.held = true;
  t.games.Accept(t.two, invite.id);
  t.world.For(1.0);
  t.one.wire.down = t.two.wire.down = true;
  Lose(t.world, t.one);
  Lose(t.world, t.two);
  t.one.wire = t.two.wire = {};
  Must(t.world.Until([&] { return t.one.InMatch() && t.two.InMatch(); }), kMatchBack, "both");
  t.Finish("neither hears of the match");
}

void ClosedWhileAway() {
  Two t;
  Host(t.world, t.one, "closed while away");
  Invited(t.world, t.one, t.two, "closed while away");
  Lose(t.world, t.one);
  t.one.service->CancelPlayerMatch();
  t.one.wire = {};
  Must(TimesTold(t.world, t.two, "One closed the Online Match.") == 1, kStaysClosed, "the friend is told once");
  t.two.service->SetPlayerMatchSearch(true);
  Must(t.world.Until([&] { return t.two.State().player_match.search_generation > 0; }) && t.two.service->PlayerMatchResults().empty() &&
           t.two.service->Invites().empty() && !Waiting(t.one), kStaysClosed, "nobody finds it");
  t.InviteWorks(kNewInvite, "after one closed while away");
}

void WhyItEnded() {
  Two t;
  const auto invited = [&](const char* where) {
    const online::Invite invite = Invited(t.world, t.one, t.two, where);
    t.one.service->TakeNotices();
    t.two.service->TakeNotices();
    return invite.id;
  };
  Player three(t.world, "Three", {"203.0.113.60", 7001, Router::kCone});
  BecomeFriends(t.world, three, t.one);
  Host(t.world, t.one, "declined");
  t.two.service->DeclineInvite(invited("declined"));
  Must(TimesTold(t.world, t.one, "Two declined your invite.") == 1, kToldOnce, "declined");

  invited("expired");
  t.lobby.Pass(61);
  Must(TimesTold(t.world, t.two, "One's invite expired.") == 1, kToldOnce, "expired, the friend");
  invited("expired");
  t.lobby.Advance(61);
  Must(TimesTold(t.world, t.one, "Two did not answer your invite in time.") == 1, kToldOnce, "expired, the host");

  invited("the friend goes offline");
  t.two.service->Apply({false, "Two"});
  Must(TimesTold(t.world, t.one, "Two is no longer online. The invite ended.") == 1, kToldOnce, "the friend goes offline");
  t.two.service->Apply({true, "Two"});
  Must(t.world.Until([&] { return t.two.SignedIn(); }), kServiceDies, "the friend is back");

  invited("someone else was faster");
  Join(t.world, three, t.one, kJoins, "someone else was faster");
  Must(TimesTold(t.world, t.two, "One started a match with another player.") == 1, kToldOnce, "someone else was faster");
  three.service->LeaveMatch();
  Must(t.world.Until([&] { return !t.one.InMatch() && Waiting(t.one); }), kFree, "someone else was faster");

  invited("the host goes offline");
  t.one.service->Apply({false, "One"});
  Must(TimesTold(t.world, t.two, "One is no longer online. The invite ended.") == 1, kToldOnce, "the host goes offline");
  t.one.service->Apply({true, "One"});
  Must(t.world.Until([&] { return t.one.SignedIn(); }), kServiceDies, "the host is back");
  t.InviteWorks(kNewInvite, "after every kind of end");
}

void LateEnd() {
  Two t;
  Host(t.world, t.one, "an old invite ends late");
  Invited(t.world, t.one, t.two, "an old invite ends late");
  t.one.service->TakeNotices();
  t.one.wire.replay.push_back("{\"ev\":\"invite.ended\",\"invite\":\"00000000000000aa\",\"session\":\"00000000000000bb\",\"reason\":\"expired\",\"player\":\"" +
                              t.two.id + "\"}");
  t.world.For(0.5);
  Must(t.one.wire.replay.empty() && t.one.service->TakeNotices().empty() && Waiting(t.one), kLateEnd, "");
}

void StartedAgain() {
  Two t;
  Host(t.world, t.one, "the host's game starts again");
  Invited(t.world, t.one, t.two, "the host's game starts again");
  Lose(t.world, t.one);
  Player again(t.world, "One", kHouse, online::kGuestTu023, t.one.token);
  Must(t.world.Until([&] { return again.SignedIn(); }), kNewRun, "signs in");
  Must(TimesTold(t.world, t.two, "One is no longer online. The invite ended.") == 1 && t.two.service->Invites().empty(), kNewRun, "the invite ends");
  Must(!again.InMatch() && !again.State().player_match.hosting && !Waiting(again), kNewRun, "nothing opens by itself");
  t.two.service->SetPlayerMatchSearch(true);
  Must(t.world.Until([&] { return t.two.State().player_match.search_generation > 0; }) && t.two.service->PlayerMatchResults().empty(), kNewRun,
       "the room is gone");
}

void ServiceRestarts() {
  Two t;
  Host(t.world, t.one, "the service restarts");
  const online::Invite invite = Invited(t.world, t.one, t.two, "the service restarts");
  t.lobby.Stop();
  Must(t.world.Until([&] { return !t.one.SignedIn() && !t.two.SignedIn(); }), kServiceDies, "the service restarts");
  t.lobby.Start();
  Must(t.world.Until([&] { return t.one.SignedIn() && t.two.SignedIn() && Waiting(t.one); }, 25.0), kServiceDies, "the service restarts");
  t.world.For(1.0);
  const auto invites = t.two.service->Invites();
  Must(invites.size() == 1 && invites.front().id == invite.id && t.one.State().player_match.session == invite.ad.session, kRoomBack, "the service restarts");
  Must(t.games.Accept(t.two, invite.id), kRoomBack, "the invite, after the service restarted");
  t.Enter("the service restarts");
  t.Finish("the service restarts");
}

// Every way an invite, a room and a match can end, again and again.
void NothingPilesUp() {
  Two t;
  DoesNotPileUp(t.world, 10, "matches and invites", [&] {
    const std::string where = "again and again";
    Host(t.world, t.one, where);
    t.two.service->DeclineInvite(Invited(t.world, t.one, t.two, where).id);
    Invited(t.world, t.one, t.two, where);
    Lose(t.world, t.two);
    Back(t.world, t.two);
    Must(t.games.Accept(t.two, t.two.service->Invites().front().id) && t.world.Until([&] { return t.one.InMatch() && t.two.InMatch(); }), kJoins, where);
    t.two.service->LeaveMatch();
    Must(t.world.Until([&] { return !t.one.InMatch() && Waiting(t.one); }), kFree, where);
    t.one.service->CancelPlayerMatch();
    t.world.For(0.5);
    for (Player* player : {&t.one, &t.two}) player->log.clear(), player->service->TakeNotices();
    t.lobby.Advance(40);  // the service allows two new Online Matches in that time
  });
  Must(t.lobby.Kept() == 0, kNothingKept, "after everything ended");
  Host(t.world, t.one, "never answered");
  Invited(t.world, t.one, t.two, "never answered");
  Quit(t.world, t.one);
  t.world.For(0.3);
  t.lobby.Pass(61);
  Must(t.lobby.Kept() == 0, kNothingKept, "after its players are gone");
}

void QuitOnTheRelay() {
  Two t(kReportedPc, kOtherCarrier);
  Host(t.world, t.one, "quits on the relay");
  Join(t.world, t.two, t.one, kJoins, "quits on the relay");
  t.Enter("quits on the relay");
  Must(t.world.Until([&] { return t.two.socket.relay_selected(); }), kTogether, "quits on the relay");
  Quit(t.world, t.two);
}

constexpr Scenario kScenarios[] = {
    {"invites that cross", Crossed},
    {"invites that cross among three", CrossedByThree},
    {"a match the game does not take", ReservedAndNotTaken},
    {"an invite over a lost connection", Restored},
    {"an invite cancelled meanwhile", NotRestored},
    {"an invite declined meanwhile", DeclinedWhileAway},
    {"the host reconnects", HostReconnects},
    {"accepted, then lost", JoinKept},
    {"the join is lost on the way", JoinLostOnTheWay},
    {"the answer is lost on the way", AnswerLost},
    {"the service dies", ServiceDies},
    {"a new name", Renamed},
    {"from one lobby to another", SwitchLobbies},
    {"back to the same lobby", SameLobbyAgain},
    {"from a lobby to one of their own", HostAfterJoin},
    {"left while away", LeftWhileAway},
    {"accepted in time", AcceptedInTime},
    {"expires in the menus", ExpiresWhileTheGameMoves},
    {"expired", Expired},
    {"closed during the acceptance", ClosedDuringAcceptance},
    {"an old invite and a new one", OldAndNewInvite},
    {"one match after another", ManyMatches},
    {"both leave at once", BothLeaveAtOnce},
    {"events of the last match", OldEvents},
    {"the game closes at any time", QuitAnytime},
};

constexpr Scenario kRecoveryScenarios[] = {
    {"the host never hears of the match", HostFindsTheMatch},
    {"neither player hears of the match", BothFindTheMatch},
    {"closed while away", ClosedWhileAway},
    {"why an invite ended", WhyItEnded},
    {"an old invite ends late", LateEnd},
    {"the host's game starts again", StartedAgain},
    {"the service restarts", ServiceRestarts},
    {"nothing piles up", NothingPilesUp},
};

struct Counterproof {
  DefectProof proof;
  void (*scenario)();
  bool public_service = false;  // the defect only shows with the service of 0.4.0
};
const Counterproof kCounterproofs[] = {
    {{"crossed_invites_lost", {kCrossed}}, CrossedAtOnce},
    {{"reserved_match_left", {kCrossed}}, CrossedAtOnce},
    {{"match_opens_twice", {kOneMatch}}, CrossedAndRepeated},
    {{"invite_lost_on_reconnect", {kRestored}}, Restored, true},
    {{"declined_invite_returns", {kDeclinedStays}}, DeclinedWhileAway},
    {{"join_lost_with_connection", {kJoinKept}}, JoinLostOnTheWay},
    {{"old_lobby_answers", {kNextLobby}}, SwitchLobbies},
    {{"busy_is_final", {kNextLobby}}, SwitchLobbies, true},
    {{"seat_never_left", {kSeat}}, LeftWhileAway},
    {{"accepted_invite_expires", {kInTime}}, ExpiresWhileTheGameMoves, true},
    {{"expired_invite_accepted", {kExpired}}, Expired},
    {{"old_answer_ends_new_invite", {kNewInvite}}, OldAndNewInvite},
    {{"old_event_ends_new_match", {kOldEvents}}, OldEvents},
    {{"connection_outlives_player", {kNothingLeft}}, QuitOnTheRelay},
    {{"match_not_recovered", {kMatchBack}}, HostFindsTheMatch},
    {{"run_not_named", {kRoomBack}}, ServiceRestarts},
    {{"closed_room_returns", {kStaysClosed}}, ClosedWhileAway},
    {{"end_not_told", {kToldOnce}}, WhyItEnded},
    {{"old_end_told", {kLateEnd}}, LateEnd},
};

// Which service the lobby runs; nothing when it does not answer.
std::optional<bool> RunsPublicService() {
  std::optional<bool> answer;
  try {
    World world(ServiceUrl());
    answer = !Lobby(world).recovers;
  } catch (const ScenarioFailed&) {
  }
  return answer;
}

}  // namespace

int main(int argc, char** argv) {
  NoCrashDialogs();
  if (ServiceUrl().empty() || !std::getenv("SSF2T_LOBBY_TEST_CONTROL")) {
    std::printf("skipped: SSF2T_LOBBY_TEST_URL or SSF2T_LOBBY_TEST_CONTROL is not set\n");
    return 77;
  }
  FailIfStuck(std::chrono::seconds(540));
  const std::string_view asked = argc > 1 ? argv[1] : "";
  const std::optional<bool> public_service = RunsPublicService();
  if (!public_service) return SetupFailed("the local lobby");
  if (asked.empty()) {
    std::printf("the service of %s\n", *public_service ? "0.4.0" : "this tree");
    for (const Scenario& scenario : kScenarios) Run(scenario.name, scenario.run);
    for (const Scenario& scenario : kRecoveryScenarios) {
      if (!*public_service) Run(scenario.name, scenario.run);
    }
    std::printf("invites that cross, expire or lose their connection: %d checks, %d failures\n", g_checks, g_failures);
    return g_checks > 0 && g_failures == 0 ? 0 : 1;
  }
#if defined(SSF2T_HAS_DEFECTS)
  for (const Counterproof& known : kCounterproofs) {
    if (asked != "--defect=" + std::string(known.proof.name)) continue;
    if (known.public_service != *public_service) return SetupFailed("this defect needs the other service");
    return ProveDefect(known.proof, [&] {
      g_defective = !ssf2t::test::g_defect.empty();
      Run(known.proof.name.data(), known.scenario);
    }, g_failed);
  }
#endif
  return SetupFailed("no such defect in this build");
}
