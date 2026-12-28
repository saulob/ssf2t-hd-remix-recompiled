#pragma once

// Two friends with the port's own online services, sockets and sessions, against the local lobby (SSF2T_LOBBY_TEST_URL).
// The STUN server, the routers, the network's delays and the fighters are stand-ins, all on loopback.

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <deque>
#include <functional>
#include <memory>
#include <optional>
#include <regex>
#include <set>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>

// winsock2.h must come before the windows.h of native_checks.h.
#include "online/connection_test.h"

#include "defect_proof.h"
#include "native_checks.h"
#include "netplay/guest_netplay.h"
#include "netplay/lobby_mux.h"
#include "netplay/online_game_socket.h"
#include "netplay/session.h"
#include "netplay_test_support.h"
#include "online/identity.h"
#include "online/online_service.h"
#include "player_match_net.h"

namespace ssf2t::test::friends {

namespace online = ssf2t::online;
namespace netplay = ssf2t::netplay;
using netplay::SessionState;
using netplay_test::Reference;
using netplay_test::Sample;

inline constexpr char kFriends[] = "a friend request that is accepted makes two friends";
inline constexpr char kHosts[] = "an Online Match is offered to friends";
inline constexpr char kJoins[] = "a friend finds the Online Match and enters it";
inline constexpr char kEndpoint[] = "each player is told the other's public address and port, as STUN saw them";
inline constexpr char kTogether[] = "both players of a match get a connection, and the same kind";
inline constexpr char kProven[] = "a match is direct only where the two routers let it, and relayed elsewhere";
inline constexpr char kNewSession[] = "every match has a session of its own";
inline constexpr char kLobby[] = "what a game's lobby sends reaches the other game";
inline constexpr char kWaits[] = "no fight starts before both players are ready";
inline constexpr char kFight[] = "a fight goes on, frame after frame, on both sides";
inline constexpr char kButtons[] = "both games show the fight both players' buttons make";
inline constexpr char kCorrected[] = "buttons that arrive late are corrected";
inline constexpr char kTraffic[] = "a relayed match uses the relay both ways and a direct one never does";
inline constexpr char kEnd[] = "the end of a match reaches the other player";
inline constexpr char kFree[] = "a player whose match ended is free for the next one";
inline constexpr char kInvited[] = "an invite reaches the friend once";

struct ScenarioFailed {};

inline std::function<void()> g_explain;  // prints what the players logged

// The first thing that goes wrong ends its scenario, so a counterproof fails exactly one check.
inline void Must(bool ok, const char* what, const std::string& where) {
  Expect(ok, what, where);
  if (ok) return;
  if (!g_defective && g_explain) g_explain();
  throw ScenarioFailed{};
}

enum class Router {
  kOpen,       // a public port anyone can reach
  kCone,       // one public port, open only to those the player has sent to
  kCarrier,    // another public port for each destination, as a double or carrier-grade NAT gives
  kUdpBlocked,
};

struct Home {
  const char* address = "198.51.100.10";
  uint16_t port = 11609;
  Router router = Router::kCone;
  bool stun = true;
  bool relay = true;
};

enum class Neighbours { kApart, kSameAddress, kSameHome };
enum class Way { kDirect, kRelay };

inline uint32_t AddressOf(const std::string& text) {
  uint32_t address = 0;
  netplay::ParseIPv4(text, address);
  return address;
}

inline netplay::Endpoint Loopback(uint16_t port) { return {0x7F000001, port}; }

struct Player;

struct World {
  explicit World(std::string service) : url(std::move(service)) {
    Must(stun.Open(0, true) && silent.Open(0, true), "loopback sockets", "World");
  }
  bool Until(const std::function<bool()>& done, double seconds = 25.0);
  void For(double seconds) {
    const double until = now + seconds;
    Until([&] { return now >= until; }, seconds + 1.0);
  }
  uint64_t Millis() const { return uint64_t(now * 1000.0); }
  // Moves the players' clock at once. The service has one of its own.
  void Jump(double seconds) { now += seconds; }
  std::string Reroute(std::string text);

  std::string url;
  std::vector<Player*> players;
  Neighbours neighbours = Neighbours::kApart;
  double now = 100.0;
  std::function<void()> fights;  // what the fight threads do on every step
  std::function<void()> games;   // what the games do about invites on every step
  bool wrong_endpoint = false;

 private:
  void Step();
  void AnswerStun();
  void Route();
  Player* AtPort(uint16_t port) const;

  netplay::UdpTransport stun;
  netplay::UdpTransport silent;  // where nothing answers
  std::optional<std::chrono::steady_clock::time_point> last_;
};

// The player's real link to the local service, which a test can cut, hold or repeat.
struct Wire {
  bool down = false;
  bool held = false;
  bool sends_held = false;
  bool repeats_invites = false;
  bool repeats_events = false;
  bool events_come_late = false;
  std::vector<std::string> match_events;  // every one about an open match
  std::deque<std::string> replay;         // delivered again before anything new
};

class Link final : public online::LobbyChannel {
 public:
  inline static int open = 0;

  Link(World& world, Wire& wire, const std::string& url) : world_(world), wire_(wire) {
    ++open;
    if (!wire_.down) inner_ = online::OpenLobbyLink(url);
  }
  ~Link() override { --open; }
  bool Poll(online::ChannelEvent& out) override {
    if (wire_.down || !inner_) {
      if (closed_) return false;
      closed_ = true;
      if (inner_) inner_->Close();
      out = {online::ChannelEvent::Kind::kClosed, "cut"};
      return true;
    }
    if (wire_.held) return false;
    if (!wire_.sends_held) SendWaiting();
    if (!wire_.replay.empty()) {
      out = {online::ChannelEvent::Kind::kText, wire_.replay.front()};
      wire_.replay.pop_front();
      return true;
    }
    if (!Next(out)) return false;
    if (out.kind != online::ChannelEvent::Kind::kText) return true;
    if (out.text.contains("\"ev\":\"match.peer\"")) out.text = world_.Reroute(out.text);
    const bool of_match = out.text.contains("\"ev\":\"match.") || out.text.contains("\"ev\":\"relay.");
    if (of_match && !out.text.contains("\"ev\":\"match.created\"")) wire_.match_events.push_back(out.text);
    return true;
  }
  void Send(const std::string& text) override {
    if (wire_.sends_held) waiting_.push_back(text);
    else if (inner_ && !wire_.down) inner_->Send(text);
  }
  bool SendBinary(std::vector<uint8_t>&& bytes) override {
    return inner_ && !wire_.down && inner_->SendBinary(std::move(bytes));
  }
  void Close() override {
    if (inner_) inner_->Close();
  }

 private:
  World& world_;
  Wire& wire_;
  void SendWaiting() {
    for (const std::string& text : std::exchange(waiting_, {})) inner_->Send(text);
  }
  bool Next(online::ChannelEvent& out) {
    if (!queue_.empty()) {
      out = queue_.front();
      queue_.pop_front();
      return true;
    }
    if (!inner_->Poll(out)) return false;
    const bool invites = out.text.contains("\"ev\":\"invite");
    if (!invites && !out.text.contains("\"ev\":\"match.created\"")) return true;
    if (wire_.events_come_late) Postpone(out);
    else if (wire_.repeats_events || (wire_.repeats_invites && invites)) queue_.push_back(out);
    return true;
  }
  // After everything that is here already, but before what the service says about an open match.
  void Postpone(online::ChannelEvent& event) {
    std::optional<online::ChannelEvent> about_match;
    for (online::ChannelEvent next; !about_match && inner_->Poll(next);) {
      if (next.text.contains("\"ev\":\"match.")) about_match = next;
      else queue_.push_back(next);
    }
    queue_.push_back(event);
    if (about_match) queue_.push_back(*about_match);
    event = queue_.front();
    queue_.pop_front();
  }

  std::unique_ptr<online::LobbyChannel> inner_;
  std::deque<online::ChannelEvent> queue_;
  std::vector<std::string> waiting_;
  bool closed_ = false;
};

// What the Connection test of the report found.
inline online::ConnectionFacts ReportedPc() {
  online::ConnectionFacts facts;
  facts.lobby_ok = true;
  facts.lobby_latency_ms = 368;
  facts.udp_ok = true;
  facts.second_answer = true;
  facts.same_mapping = true;
  facts.router = online::ConnectionFacts::Router::kMappedBehindNat;
  facts.udp_port = 7001;
  facts.relay_ok = true;
  return facts;
}

inline int g_players = 0;

inline std::string NewToken() {
  char token[65];
  std::snprintf(token, sizeof token, "%064x", 0x9000 + ++g_players);
  return token;
}

struct Player {
  Player(World& in, std::string named, Home at, const char* guest = online::kGuestTu023, std::string known = NewToken())
      : world(in), name(std::move(named)), home(at), token(std::move(known)), id(online::DerivePlayerId(token)) {
    Must(socket.Open({0}, true) && outside.Open(0, true) && elsewhere.Open(0, true), "loopback sockets", name);
    online::ServiceConfig config;
    config.url = world.url;
    config.guest = guest;
    config.version = "0.4.0";
    config.platform = "Windows";
    config.upnp = false;
    config.synchronous_probes = true;
    config.game_socket = &socket;
    config.host_port = config.join_port = socket.bound_port();
    config.relay = home.relay;
    config.resolve_stun = [this](const std::string&) {
      return home.stun ? std::vector<netplay::Endpoint>{world_stun} : std::vector<netplay::Endpoint>{};
    };
    config.log = [this](const std::string& line) { log.push_back(line); };
    config.identity = [this] {
      online::Identity identity;
      identity.token = token;
      identity.player_id = id;
      return identity;
    };
    config.open_channel = [this](const std::string& url) -> std::unique_ptr<online::LobbyChannel> {
      return std::make_unique<Link>(world, wire, url);
    };
    config.test = [](const online::ConnectionTestRequest&) { return online::SummarizeConnection(ReportedPc()); };
    title_update = config.guest == online::kGuestTu023;
    service = std::make_unique<online::OnlineService>(std::move(config));
    service->Apply({true, name});
    world.players.push_back(this);
  }
  ~Player() { std::erase(world.players, this); }
  Player(const Player&) = delete;
  Player& operator=(const Player&) = delete;

  // The public port the player's datagrams to another player come from.
  netplay::UdpTransport& Source() { return home.router == Router::kCarrier ? elsewhere : outside; }
  online::Snapshot State() const { return service->snapshot(); }
  bool InMatch() const { return State().match.has_value(); }
  bool SignedIn() const { return service->SignedIn() && !State().friend_code.empty(); }
  bool Logged(std::string_view text, size_t since = 0) const {
    return std::any_of(log.begin() + std::ptrdiff_t(std::min(since, log.size())), log.end(),
                       [&](const std::string& line) { return line.contains(text); });
  }

  World& world;
  std::string name;
  Home home;
  std::string token;
  std::string id;
  bool title_update = false;
  Wire wire;
  netplay::Endpoint world_stun;
  netplay::OnlineGameSocket socket;
  netplay::UdpTransport outside;    // the router's public port, as STUN sees it
  netplay::UdpTransport elsewhere;  // the one a carrier's router uses towards anyone else
  std::set<std::pair<uint16_t, uint16_t>> flows;  // public port, whom it has sent to
  uint32_t last_generation = 0;
  std::vector<std::string> log;
  std::unique_ptr<online::OnlineService> service;
};

inline Player* World::AtPort(uint16_t port) const {
  const auto found = std::ranges::find(players, port, [](const Player* p) { return p->socket.bound_port(); });
  return found == players.end() ? nullptr : *found;
}

inline void World::AnswerStun() {
  uint8_t request[64];
  netplay::Endpoint from;
  while (const size_t size = stun.Receive(request, sizeof request, from)) {
    const Player* player = AtPort(from.port);
    if (!player || !player->home.stun || size < 20) continue;
    const uint32_t address = AddressOf(player->home.address) ^ 0x2112A442u;
    const uint16_t port = player->home.port ^ 0x2112;
    std::vector<uint8_t> answer = {0x01, 0x01, 0, 12};
    answer.insert(answer.end(), request + 4, request + 20);
    answer.insert(answer.end(), {0x00, 0x20, 0, 8, 0, 1, uint8_t(port >> 8), uint8_t(port), uint8_t(address >> 24),
                                 uint8_t(address >> 16), uint8_t(address >> 8), uint8_t(address)});
    stun.Send(from, answer.data(), answer.size());
  }
}

// Each router forwards what its player may receive, from the public port of whoever sent it.
inline void World::Route() {
  uint8_t data[2048];
  netplay::Endpoint from;
  while (silent.Receive(data, sizeof data, from)) {
  }
  for (Player* to : players) {
    for (netplay::UdpTransport* port : {&to->outside, &to->elsewhere}) {
      while (const size_t size = port->Receive(data, sizeof data, from)) {
        Player* sender = AtPort(from.port);
        if (!sender || sender == to) continue;
        const uint16_t source = sender->Source().bound_port();
        sender->flows.insert({source, port->bound_port()});
        const bool blocked = sender->home.router == Router::kUdpBlocked || to->home.router == Router::kUdpBlocked;
        if (blocked || (to->home.router != Router::kOpen && !to->flows.contains({port->bound_port(), source}))) continue;
        sender->Source().Send(Loopback(to->socket.bound_port()), data, size);
      }
    }
  }
}

// The peer's address as the service gave it, checked, then moved to that router's port on loopback.
inline std::string World::Reroute(std::string text) {
  const auto peer = std::ranges::find_if(players, [&](const Player* p) { return text.contains("\"player\":\"" + p->id + "\""); });
  if (peer == players.end()) return text;
  const Home& home = (*peer)->home;
  const auto replace = [&text](const char* what, const std::string& by) { text = std::regex_replace(text, std::regex(what), by); };
  if (home.stun) {
    const bool right = text.contains("\"public_ip\":\"" + std::string(home.address) + "\"") &&
                       text.contains("\"public_port\":" + std::to_string(home.port));
    wrong_endpoint = wrong_endpoint || !right;
  }
  replace("\"public_ip\":\"[^\"]*\"", "\"public_ip\":\"127.0.0.1\"");
  replace("\"public_port\":\\d+", "\"public_port\":" + std::to_string((*peer)->outside.bound_port()));
  if (neighbours != Neighbours::kSameHome) replace("\"port\":\\d+", "\"port\":" + std::to_string(silent.bound_port()));
  if (neighbours == Neighbours::kApart) replace("\"same_network\":true", "\"same_network\":false");
  return text;
}

// The players' clock runs faster than the real one, but never far in a single step, however slow the computer is.
inline void World::Step() {
  constexpr double kSpeed = 3.0, kLongestStep = 0.010;
  constexpr auto kPause = std::chrono::milliseconds(2);
  const auto due = last_.value_or(std::chrono::steady_clock::now()) + kPause;
  while (std::chrono::steady_clock::now() < due) std::this_thread::yield();
  const auto real = std::chrono::steady_clock::now();
  if (last_) now += std::min(std::chrono::duration<double>(real - *last_).count() * kSpeed, kLongestStep);
  last_ = real;
  for (Player* player : players) {
    player->world_stun = Loopback(stun.bound_port());
    player->service->Update(now);
  }
  AnswerStun();
  Route();
  if (games) games();
  if (fights) fights();
}

inline bool World::Until(const std::function<bool()>& done, double seconds) {
  const double deadline = now + seconds;
  while (!done()) {
    if (now >= deadline) return false;
    Step();
  }
  return true;
}

// Delays, reorders, repeats and loses what one player sends.
class RoughNetwork final : public netplay::Transport {
 public:
  RoughNetwork(netplay::Transport& inner, uint64_t seed) : inner_(inner), chance_(seed) {}
  bool Send(const netplay::Endpoint& to, const uint8_t* data, size_t size) override {
    if (lossy && chance_.Chance(5)) return true;
    const int copies = lossy && chance_.Chance(3) ? 2 : 1;
    for (int i = 0; i < copies; ++i) waiting_.push_back({now_ + 35 + chance_.Below(26), to, {data, data + size}});
    return true;
  }
  size_t Receive(uint8_t* buffer, size_t capacity, netplay::Endpoint& from) override {
    return inner_.Receive(buffer, capacity, from);
  }
  void Advance(uint64_t now) {
    now_ = now;
    std::erase_if(waiting_, [&](const Datagram& d) {
      if (d.due > now) return false;
      inner_.Send(d.to, d.data.data(), d.data.size());
      return true;
    });
  }
  bool lossy = true;

 private:
  struct Datagram {
    uint64_t due = 0;
    netplay::Endpoint to;
    std::vector<uint8_t> data;
  };
  netplay::Transport& inner_;
  netplay_test::Lcg chance_;
  std::deque<Datagram> waiting_;
  uint64_t now_ = 0;
};

inline netplay::SessionConfig ConfigOf(const Player& player, const online::NetplayAssignment& given, uint64_t now) {
  netplay::SessionConfig config;
  config.role = given.host ? netplay::Role::kHost : netplay::Role::kJoin;
  config.guest = player.title_update ? netplay::GuestId::kTitleUpdate023 : netplay::GuestId::kBase013;
  config.peer = {AddressOf(given.peer_ip), given.peer_port};
  config.session_id = netplay::MatchSessionId(given.generation, now);
  config.nonce = uint32_t(now) ^ 0x9E3779B9u;
  config.verify_frame_zero = true;
  return config;
}

// One player's side of a match, wired as the fight hook wires it, with a toy for the fighters.
struct Side {
  Side(Player& of, const online::NetplayAssignment& assignment, uint64_t now)
      : player(of), given(assignment), network(of.socket, 7919u * uint64_t(++g_seed)), mux(network),
        session(ConfigOf(of, assignment, now), mux) {
    network.Advance(now);
    if (const auto route = ssf2t::RouteFor(of.service->Peer())) mux.SetRoute(route->tag, ConfigOf(of, assignment, now).peer);
    of.service->SetNetplayLink(online::NetplayLink::kConnecting, std::nullopt);
    session.Start(now);
  }
  bool Fighting() const { return session.state() == SessionState::kRunning; }
  void Step(uint64_t now) {
    network.Advance(now);
    if (session.state() != SessionState::kRunning) {
      session.Poll(now);
      if (session.local_ready() && session.ReadyToBeginFight()) Begin(now);
      return;
    }
    if (now < next_frame) return;
    next_frame = now + 16;
    const int me = session.local_player();
    if (session.RunFrame(Sample(me, accepted), now) == netplay::TickStatus::kAdvanced) ++accepted;
  }

  void Begin(uint64_t now) {
    if (!toy) {
      toy = std::make_unique<netplay_test::ToySim>();
      accepted = 0;
      session.OfferFrameZero(std::vector<uint8_t>(netplay::kSimBlobSize, 7), 0, {3, 99});
    }
    if (session.BeginFight(*toy, now)) player.service->SetNetplayLink(online::NetplayLink::kFighting, 40);
  }

  inline static int g_seed = 0;
  Player& player;
  online::NetplayAssignment given;
  RoughNetwork network;
  netplay::LobbyMux mux;
  netplay::Session session;
  std::unique_ptr<netplay_test::ToySim> toy;
  uint32_t accepted = 0;
  uint64_t next_frame = 0;
};

// Each side exists as soon as its own service has a connection, as in the game.
struct Match {
  Match(World& in, Player& host, Player& guest) : world(in), players{&host, &guest} {
    world.fights = [this] {
      for (int i = 0; i < 2; ++i) {
        const auto given = players[i]->service->Assignment();
        if (!sides[i] && given) sides[i] = std::make_unique<Side>(*players[i], *given, world.Millis());
        if (sides[i]) sides[i]->Step(world.Millis());
      }
    };
  }
  ~Match() { world.fights = nullptr; }
  bool Both(const std::function<bool(Side&)>& test) { return sides[0] && sides[1] && test(*sides[0]) && test(*sides[1]); }

  World& world;
  Player* players[2];
  std::unique_ptr<Side> sides[2];
};

inline void LobbiesTalk(World& world, Match& match, const std::string& where) {
  uint64_t next = 0;
  bool heard[2] = {};
  Must(world.Until([&] {
         for (int i = 0; i < 2; ++i) {
           netplay::LobbyDatagram got;
           while (match.sides[i]->mux.TakeLobby(got)) {
             heard[i] = heard[i] || (got.from_port == 1000 && got.to_port == 1001 && got.data == std::vector<uint8_t>{uint8_t(2 - i), 9});
           }
         }
         if (heard[0] && heard[1]) return true;
         if (world.Millis() < next) return false;
         next = world.Millis() + 50;
         for (int i = 0; i < 2; ++i) match.sides[i]->mux.SendLobby({1000, 1001, {uint8_t(i + 1), 9}});
         return false;
       }), kLobby, where);
}

inline void PlayFight(World& world, Match& match, int fight, const std::string& where) {
  constexpr uint32_t kFrames = 60;
  Side& first = *match.sides[fight % 2];
  Side& second = *match.sides[1 - fight % 2];
  first.session.SetLocalReady(true, world.Millis());
  world.For(0.3);
  Must(!match.sides[0]->Fighting() && !match.sides[1]->Fighting(), kWaits, where);
  second.session.SetLocalReady(true, world.Millis());
  const bool started = world.Until([&] { return match.Both([](Side& s) { return s.Fighting(); }); });
  std::string states;
  for (const auto& side : match.sides) {
    states += side ? " state " + std::to_string(int(side->session.state())) + " ready " + std::to_string(side->session.local_ready()) +
                         std::to_string(side->session.remote_ready()) + " frame0 " + std::to_string(int(side->session.frame_zero()))
                   : " no side";
  }
  Must(started, kFight, where + ", the first frame:" + states);
  // Past the deepest rollback, the first frames are final.
  const auto enough = [](Side& s) { return s.toy->counter > kFrames + netplay::kMaxRollback; };
  const bool reached = world.Until([&] { return match.Both(enough); });
  Must(reached, kFight,
       where + ", frames " + std::to_string(first.toy->counter) + " and " + std::to_string(second.toy->counter));
  bool same = true;
  for (uint32_t frame = 1; frame <= kFrames; ++frame) {
    same = same && match.Both([&](Side& s) { return s.toy->after[frame] == Reference(frame, 1); });
  }
  Must(same && match.Both([](Side& s) { return s.session.core() && !s.session.core()->desync(); }), kButtons, where);
  Must(first.toy->replayed + second.toy->replayed > 0, kCorrected, where);
  first.session.SetLocalReady(false, world.Millis());
  second.session.SetLocalReady(false, world.Millis());
  Must(world.Until([&] { return match.Both([](Side& s) { return s.session.state() == SessionState::kConnected && !s.session.remote_ready(); }); }),
       kFight, where + ", its end");
  world.For(0.2);
  match.Both([](Side& s) { return s.toy.reset(), true; });
}

// From a match both services have opened to its end, after two fights.
inline void Play(World& world, Player& host, Player& guest, Way way, const std::string& where) {
  Match match(world, host, guest);
  world.Until([&] { return (match.sides[0] && match.sides[1]) || (!host.InMatch() && !guest.InMatch()); });
  Must(match.Both([](Side&) { return true; }) && match.sides[0]->given.relay == match.sides[1]->given.relay, kTogether, where);
  Must(match.sides[0]->given.relay == (way == Way::kRelay), kProven, where);
  Must(!world.wrong_endpoint, kEndpoint, where);
  Must(match.Both([](Side& s) { return s.given.generation > std::exchange(s.player.last_generation, s.given.generation); }), kNewSession, where);
  Must(match.sides[0]->given.host && !match.sides[1]->given.host, kTogether, where + ", host and guest");
  Must(world.Until([&] { return match.Both([](Side& s) { return s.session.state() == SessionState::kConnected; }); }), kTogether,
       where + ", the sessions");
  Must(match.sides[0]->session.session_id() == match.sides[1]->session.session_id(), kNewSession, where);
  for (Player* player : match.players) player->service->SetNetplayLink(online::NetplayLink::kConnected, 40);
  LobbiesTalk(world, match, where);
  for (int fight = 0; fight < 2; ++fight) PlayFight(world, match, fight, where + ", fight " + std::to_string(fight + 1));
  Must(match.Both([&](Side& s) {
         const netplay::MatchTraffic traffic = s.player.socket.traffic();
         return traffic.relay_rejected == 0 && (way == Way::kRelay ? traffic.relay_tx_packets > 0 && traffic.relay_rx_packets > 0
                                                                   : traffic.relay_tx_packets == 0 && traffic.udp_rx_packets > 0);
       }), kTraffic, where);

  const int leaving = host.last_generation % 2 ? 1 : 0;
  Side& leaver = *match.sides[leaving];
  Side& other = *match.sides[1 - leaving];
  leaver.network.lossy = false;
  leaver.session.Stop(world.Millis());
  Must(world.Until([&] { return other.session.state() == SessionState::kClosed && other.session.peer_bye().has_value(); }), kEnd, where);
  for (Player* player : match.players) player->service->SetNetplayLink(online::NetplayLink::kNone, std::nullopt);
  leaver.player.service->LeaveMatch();
  Must(world.Until([&] { return !host.InMatch() && !guest.InMatch(); }), kFree, where + (leaving ? ", the guest leaves" : ", the host leaves"));
}

inline std::string Host(World& world, Player& host, const std::string& where) {
  host.service->HostPlayerMatch({{"rounds", 3}});
  Must(world.Until([&] { return !host.State().player_match.session.empty(); }), kHosts, where);
  return host.State().player_match.session;
}

inline void Join(World& world, Player& guest, Player& host, const char* what, const std::string& where) {
  guest.service->SetPlayerMatchSearch(true);
  std::string session;
  const auto listed = [&] {
    const std::string offered = host.State().player_match.session;
    for (const online::PlayerMatchAd& ad : guest.service->PlayerMatchResults()) {
      if (ad.player == host.id && ad.session == offered) session = ad.session;
    }
    return !session.empty();
  };
  Must(world.Until(listed) && guest.service->JoinPlayerMatch(session), what, where);
}

inline void BothEnter(World& world, Player& host, Player& guest, const std::string& where) {
  Must(world.Until([&] { return host.InMatch() && guest.InMatch(); }), kJoins, where);
}

inline void PlayOnce(World& world, Player& host, Player& guest, Way way, const std::string& where) {
  Host(world, host, where);
  Join(world, guest, host, kJoins, where);
  BothEnter(world, host, guest, where);
  Play(world, host, guest, way, where);
}

inline void BecomeFriends(World& world, Player& a, Player& b) {
  Must(world.Until([&] { return a.SignedIn() && b.SignedIn(); }), kFriends, "sign-in");
  Must(a.service->AddFriend(b.State().friend_code) == online::FriendRequestResult::kSent, kFriends, "the request");
  Must(world.Until([&] { return std::ranges::any_of(b.State().incoming, [&](const online::Request& r) { return r.player == a.id; }); }), kFriends,
       "the request arrives");
  b.service->AcceptFriend(a.id);
  const auto knows = [](const Player& one, const Player& other) {
    return std::ranges::any_of(one.State().friends, [&](const online::Friend& f) { return f.player == other.id && f.online; });
  };
  Must(world.Until([&] { return knows(a, b) && knows(b, a); }), kFriends, "both see each other online");
}

inline online::Invite Invited(World& world, Player& host, Player& guest, const std::string& where) {
  const std::string session = host.State().player_match.session;
  const bool sent = host.service->SendInvite(guest.id);
  const auto here = [&] {
    const auto invites = guest.service->Invites();
    return std::ranges::any_of(invites, [&](const online::Invite& i) { return i.ad.session == session; });
  };
  Must(sent && world.Until(here), kInvited, where);
  world.For(0.3);
  const auto invites = guest.service->Invites();
  Must(std::ranges::count(invites, session, [](const online::Invite& i) { return i.ad.session; }) == 1, kInvited, where + ", once");
  return *std::ranges::find(invites, session, [](const online::Invite& i) { return i.ad.session; });
}

inline const std::string& ServiceUrl() {
  static const std::string url = [] {
    const char* value = std::getenv("SSF2T_LOBBY_TEST_URL");
    return std::string(value ? value : "");
  }();
  return url;
}

struct Pair {
  Pair(Home a, Home b, const char* guest = online::kGuestTu023, Neighbours distance = Neighbours::kApart)
      : world(ServiceUrl()), one(world, "One", a, guest), two(world, "Two", b, guest) {
    world.neighbours = distance;
    g_explain = [this] {
      for (const Player* player : world.players) {
        const size_t from = player->log.size() > 40 ? player->log.size() - 40 : 0;
        for (size_t i = from; i < player->log.size(); ++i) std::printf("    [%s] %s\n", player->name.c_str(), player->log[i].c_str());
      }
    };
    try {
      BecomeFriends(world, one, two);
    } catch (...) {
      g_explain = nullptr;
      throw;
    }
  }
  ~Pair() { g_explain = nullptr; }

  World world;
  Player one, two;
};

inline const Home kOpen{"198.51.100.10", 7001, Router::kOpen};
inline const Home kHouse{"198.51.100.20", 7001, Router::kCone};
inline const Home kOtherHouse{"203.0.113.30", 7002, Router::kCone};
inline const Home kReportedPc{"198.51.100.40", 11609, Router::kCarrier};
inline const Home kOtherCarrier{"203.0.113.50", 11609, Router::kCarrier};

inline Home With(Home home, const std::function<void(Home&)>& change) {
  change(home);
  return home;
}

struct Scenario {
  const char* name;
  void (*run)();
};

inline void Run(const char* name, void (*run)()) {
  const auto start = std::chrono::steady_clock::now();
  const int before = g_failures;
  try {
    run();
  } catch (const ScenarioFailed&) {
  }
  const double seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
  std::printf("%s %s (%.1f s)\n", g_failures == before ? "ok  " : g_defective ? "caught" : "FAIL", name, seconds);
}

}  // namespace ssf2t::test::friends
