// The start of an online fight on two real sessions and a clock the test drives: it begins from one state on both sides
// or ends for both in a limited time, and the next match plays. Run: ssf2t_fight_start_tests [--defect=<name in kDefects>]

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <deque>
#include <functional>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <variant>
#include <vector>

#include "defect_switch.h"
#include "defect_verdict.h"
#include "native_checks.h"
#include "netplay/fight_start_limit.h"
#include "netplay/frame_zero.h"
#include "netplay/guest_netplay.h"
#include "netplay/session.h"
#include "netplay_test_support.h"

namespace {

using namespace ssf2t::netplay;
using namespace ssf2t::test;

constexpr char kStarts[] = "two players in the same state start, however late one of them is";
constexpr char kRefuses[] = "a fight from two different states never starts";
constexpr char kRefusalEnds[] = "a refused fight ends for both within seconds";
constexpr char kSilenceEnds[] = "a fight whose other side says nothing ends in a limited time";
constexpr char kNextOne[] = "the match after a refused one plays";
constexpr char kGivesUp[] = "only a host that can never accept ends the match";
constexpr char kAsksAgain[] = "a joiner held at the start asks a late or busy host again";

struct Case {
  const char* name;
  std::set<std::string> caught;  // exactly the checks that fail with it
};
const Case kDefects[] = {
    {"refusal_never_ends", {kRefusalEnds}},
    {"no_answer_never_ends", {kSilenceEnds}},
    // Whatever begins after the first seconds of the match is given up at once.
    {"stage_time_carried", {kStarts, kNextOne, kAsksAgain}},
    {"different_state_accepted", {kRefuses, kRefusalEnds}},
    {"busy_host_given_up", {kGivesUp}},
    {"held_start_dropped", {kAsksAgain}},
};

constexpr uint64_t kStepMs = 16;
constexpr uint32_t kGlobalsAddress = 0x83E0E7E0;
const Endpoint kHostAt{0x0A000001, 7000}, kJoinAt{0x0A000002, 7001}, kThirdAt{0x0A000003, 7002};

struct Datagram {
  Endpoint from, to;
  std::vector<uint8_t> data;
};

struct Net {
  uint64_t now = 0;
  std::deque<Datagram> waiting;
  std::function<int(const Endpoint& from, const Body& body)> copies;  // that arrive; one when it is not set
};

class Wire final : public Transport {
 public:
  Wire(Net& net, const Endpoint& self) : net_(net), self_(self) {}
  bool Send(const Endpoint& to, const uint8_t* data, size_t size) override {
    const std::optional<Packet> packet = Decode(data, size);
    for (int left = net_.copies && packet ? net_.copies(self_, packet->body) : 1; left > 0; --left) {
      net_.waiting.push_back({self_, to, {data, data + size}});
    }
    return true;
  }
  size_t Receive(uint8_t* buffer, size_t capacity, Endpoint& from) override {
    const auto found = std::ranges::find_if(net_.waiting, [this](const Datagram& each) { return each.to == self_; });
    if (found == net_.waiting.end()) return 0;
    const size_t size = std::min(capacity, found->data.size());
    std::memcpy(buffer, found->data.data(), size);
    from = found->from;
    net_.waiting.erase(found);
    return size;
  }

 private:
  Net& net_;
  Endpoint self_;
};

std::vector<uint8_t> FirstState() {
  std::vector<uint8_t> blob(kSimBlobSize);
  for (size_t i = 0; i < blob.size(); ++i) blob[i] = uint8_t(i * 131 + 7);
  return blob;
}

SessionConfig ConfigOf(bool host, uint32_t match, GuestId guest = GuestId::kBase013) {
  SessionConfig config;
  config.role = host ? Role::kHost : Role::kJoin;
  config.guest = guest;
  config.peer = host ? Endpoint{} : kHostAt;
  config.session_id = 0x5000 + match;
  config.nonce = 0x70 + match;
  config.verify_frame_zero = true;
  return config;
}

// One player's side of the start, in the order of src/netplay_hook.cpp.
struct Game {
  Net& net;
  Wire wire;
  Session session;
  FightStartLimit limit;
  HeldStartRetry retry;
  bool peer_seen = false;
  netplay_test::ToySim sim;
  std::vector<uint8_t> blob = FirstState();
  std::vector<uint32_t> setup = {3, 0x00020000, 0, 7};
  std::optional<size_t> load_keeps;  // a byte the game's load does not take
  uint64_t ready_at = 0;
  bool offered = false, adopted = false;
  std::string ended;
  uint64_t ended_at = 0, frames = 0;

  Game(Net& n, bool host, uint32_t match) : net(n), wire(n, host ? kHostAt : kJoinAt), session(ConfigOf(host, match), wire) {
    ready_at = net.now;
    session.Start(net.now);
  }

  void End(const char* reason) {
    ended = reason;
    ended_at = net.now;
    session.Stop(net.now);
  }

  FightStart TryToStart() {
    if (!session.local_ready() || session.core()) return FightStart::kNone;
    if (!session.ReadyToBeginFight()) return FightStart::kWaiting;
    if (!offered) session.OfferFrameZero(FrameZeroView(blob), kGlobalsAddress, setup);
    offered = true;
    if (!adopted && session.FrameZeroAdoptionReady() && session.AdoptFrameZero(blob)) {
      if (load_keeps) blob[*load_keeps] ^= 0xFF;
      adopted = true;
      session.ReofferFrameZero(FrameZeroView(blob));
    }
    if (session.frame_zero() == FrameZeroVerdict::kMismatch) return FightStart::kRefused;
    if (session.frame_zero() == FrameZeroVerdict::kMatch && session.BeginFight(sim, net.now)) return FightStart::kNone;
    return FightStart::kAgreeing;
  }

  void Step() {
    if (!ended.empty()) return;
    if (net.now >= ready_at && !session.local_ready()) session.SetLocalReady(true, net.now);
    if (session.RunFrame(0, net.now) == TickStatus::kAdvanced) ++frames;
    const SessionState state = session.state();
    if (state == SessionState::kConnected || state == SessionState::kRunning) peer_seen = true;
    if (retry.Run(session, true, peer_seen, net.now)) {
      if (limit.Expired(FightStart::kWaiting, net.now)) End(FightStartLimit::Reason(FightStart::kWaiting));
      return;
    }
    if (state == SessionState::kClosed) return End("peer_left");
    if (state == SessionState::kRejected) return End("host_busy");
    if (state == SessionState::kTimedOut || state == SessionState::kFaulted) return End("connection_lost");
    const FightStart stage = TryToStart();
    if (limit.Expired(stage, net.now)) End(FightStartLimit::Reason(stage));
  }
};

struct Match {
  Net net;
  std::unique_ptr<Game> host, join;
  uint32_t number = 0;

  Match() { Again(); }
  void Again() {
    ++number;
    host = std::make_unique<Game>(net, true, number);
    join = std::make_unique<Game>(net, false, number);
  }
  // Until both ended, or `ms` later.
  void Run(uint64_t ms) {
    for (const uint64_t end = net.now + ms; net.now < end && (host->ended.empty() || join->ended.empty()); net.now += kStepMs) {
      host->Step();
      join->Step();
    }
  }
  bool Plays() const { return host->ended.empty() && join->ended.empty() && host->frames > 60 && join->frames > 60; }
  bool Over() const { return !host->ended.empty() && !join->ended.empty(); }
  std::string Tell(const std::string& where) const {
    const auto one = [](const Game& game) {
      return (game.ended.empty() ? "still there" : game.ended + " at " + std::to_string(game.ended_at)) + ", " +
             std::to_string(game.frames) + " frames";
    };
    return where + ": host " + one(*host) + "; joiner " + one(*join);
  }
};

int DigestCopies(const Body& body, int copies) { return std::holds_alternative<StateDigest>(body) ? copies : 1; }

void CheckStarts() {
  Match match;
  match.Run(3000);
  Expect(match.Plays(), kStarts, match.Tell("the same state"));

  Match behind;  // what the joiner's last fight left is replaced by the host's
  behind.join->blob[0x30] ^= 0xFF;
  behind.Run(5000);
  Expect(behind.Plays() && behind.join->adopted, kStarts, behind.Tell("a joiner with an older state"));

  Match twice;
  twice.net.copies = [](const Endpoint&, const Body& body) { return DigestCopies(body, 3); };
  twice.Run(3000);
  Expect(twice.Plays() && twice.host->session.fight_index() == 0, kStarts, twice.Tell("every answer three times"));

  constexpr uint64_t kSlowLoad = FightStartLimit::kWaitingMs - 8000, kLateAnswer = FightStartLimit::kAgreeingMs - 4000;
  for (const bool host_is_slow : {true, false}) {
    Match late;
    (host_is_slow ? late.host : late.join)->ready_at = kSlowLoad;
    late.net.copies = [&late](const Endpoint&, const Body& body) {
      return DigestCopies(body, late.net.now >= kSlowLoad + kLateAnswer);
    };
    late.Run(kSlowLoad + kLateAnswer + 5000);
    Expect(late.Plays(), kStarts, late.Tell(host_is_slow ? "a slow host and late answers" : "a slow joiner and late answers"));
  }
}

void CheckRefusals() {
  struct Odd {
    const char* name;
    std::function<void(Match&)> make;
  };
  const Odd kOdd[] = {
      {"the host's setup differs", [](Match& match) { match.host->setup[3] = 8; }},
      {"the joiner's setup differs", [](Match& match) { match.join->setup[3] = 8; }},
      {"the joiner cannot take the host's state", [](Match& match) { match.join->blob[0x3F0] ^= 0xFF, match.join->load_keeps = 0x3F0; }},
      {"the states have nothing in common",
       [](Match& match) {
         for (size_t block = 0; block <= kMaxAdoptedBlocks; ++block) match.join->blob[block * kStateBlockBytes] ^= 0xFF;
       }},
  };
  for (const Odd& odd : kOdd) {
    for (const int copies : {1, 3}) {
      Match match;
      match.net.copies = [copies](const Endpoint&, const Body& body) { return DigestCopies(body, copies); };
      odd.make(match);
      match.Run(20000);
      const std::string where = match.Tell(std::string(odd.name) + (copies > 1 ? ", said three times" : ""));
      Expect(match.host->frames == 0 && match.join->frames == 0, kRefuses, where);
      const bool told = match.host->ended == "frame0_refused" || match.join->ended == "frame0_refused";
      Expect(match.Over() && told && match.net.now < FightStartLimit::kRefusedMs + 3000, kRefusalEnds, where);
      match.Again();
      match.Run(3000);
      Expect(match.Plays(), kNextOne, match.Tell(std::string("after ") + odd.name));
    }
  }
}

void CheckSilence() {
  for (const Endpoint& silent : {kHostAt, kJoinAt}) {
    Match match;
    match.net.copies = [silent](const Endpoint& from, const Body& body) { return DigestCopies(body, !(from == silent)); };
    match.Run(40000);
    const Game& waits = silent == kHostAt ? *match.join : *match.host;
    const std::string where = match.Tell(silent == kHostAt ? "the host never answers" : "the joiner never answers");
    Expect(match.Over() && waits.ended == "frame0_timeout" && match.net.now < FightStartLimit::kAgreeingMs + 1000, kSilenceEnds, where);
    Expect(waits.frames == 0, kRefuses, where);
    match.net.copies = nullptr;
    match.Again();
    match.Run(3000);
    Expect(match.Plays(), kNextOne, match.Tell("after a silent player"));
  }

  Match cut;
  cut.net.copies = [&cut](const Endpoint&, const Body& body) { return cut.net.now > 500 ? 0 : DigestCopies(body, 0); };
  cut.Run(40000);
  Expect(cut.Over() && cut.net.now < 6500, kSilenceEnds, cut.Tell("the connection breaks while they agree"));

  Match absent;
  absent.join->ready_at = ~uint64_t{0};
  absent.Run(FightStartLimit::kWaitingMs * 2);
  Expect(absent.Over() && absent.host->ended == "peer_not_ready" && absent.net.now < FightStartLimit::kWaitingMs + 1000, kSilenceEnds,
         absent.Tell("a joiner who never gets to the fight"));
}

void CheckRejections() {
  Match match;
  match.Run(500);
  for (const bool other_version : {true, false}) {
    Net& net = match.net;
    Wire wire(net, kThirdAt);
    Session third(ConfigOf(false, 9, other_version ? GuestId::kTitleUpdate023 : GuestId::kBase013), wire);
    third.Start(net.now);
    for (int i = 0; i < 60; ++i, net.now += kStepMs) match.host->Step(), match.join->Step(), third.Poll(net.now);
    const std::string where = other_version ? "a player of the other game version" : "a player who meets a busy host";
    Expect(third.state() == SessionState::kRejected, kGivesUp, where + " is rejected");
    Expect(RejectedForGood(third.state(), third.reject_reason()) == other_version, kGivesUp, where);
  }
  Expect(match.Plays(), kStarts, match.Tell("the match others knock at"));
  Expect(!RejectedForGood(SessionState::kConnected, RejectReason::kNone), kGivesUp, "a connected session");
}

void CheckAsksAgain() {
  const uint64_t kHandshake = SessionConfig{}.handshake_timeout_ms;

  Match late;
  late.net.copies = [&late](const Endpoint&, const Body&) { return int(late.net.now > kHandshake + 3000); };
  late.net.waiting.clear();
  late.Run(kHandshake + 10000);
  Expect(late.Plays(), kAsksAgain, late.Tell("a host that answers only after the handshake time"));

  Match busy;
  busy.net.waiting.clear();
  {
    Wire wire(busy.net, kThirdAt);
    Session third(ConfigOf(false, busy.number), wire);
    third.Start(busy.net.now);
    for (int i = 0; i < 10; ++i, busy.net.now += kStepMs) busy.host->session.Poll(busy.net.now), third.Poll(busy.net.now);
    busy.join->session.Start(busy.net.now);
    for (int i = 0; i < 30; ++i, busy.net.now += kStepMs) busy.join->Step(), busy.host->session.Poll(busy.net.now);
  }
  Expect(busy.join->ended.empty() && busy.join->session.state() == SessionState::kRejected, kAsksAgain,
         busy.Tell("a joiner that meets a busy host"));
  busy.host = std::make_unique<Game>(busy.net, true, busy.number);
  busy.Run(8000);
  Expect(busy.Plays(), kAsksAgain, busy.Tell("after the host is free again"));

  Match never;
  never.net.waiting.clear();
  never.net.copies = [](const Endpoint&, const Body&) { return 0; };
  never.Run(FightStartLimit::kWaitingMs * 2);
  Expect(never.Over() && never.join->ended == "peer_not_ready" && never.join->frames == 0 &&
             never.net.now < FightStartLimit::kWaitingMs + 1000,
         kAsksAgain, never.Tell("a host that never answers"));
}

void RunChecks() {
  CheckAsksAgain();
  CheckStarts();
  CheckRefusals();
  CheckSilence();
  CheckRejections();
}

}  // namespace

int main(int argc, char** argv) {
  NoCrashDialogs();
  const std::string option = argc > 1 ? argv[1] : "";
  const Case* known = nullptr;
#ifdef SSF2T_HAS_DEFECTS
  for (const Case& each : kDefects) {
    if (option == std::string("--defect=") + each.name) known = &each;
  }
#endif
  if (argc > 2 || (argc == 2 && !known)) {
    std::printf("usage: %s [--defect=<name>], where <name> is one of:\n", argv[0]);
    for (const Case& each : kDefects) std::printf("  %s\n", each.name);
    return 2;
  }
  FailIfStuck(std::chrono::seconds(100));
  RunChecks();
  std::printf("%d checks, %d failures\n", g_checks, g_failures);
  if (!known) return g_checks > 0 && g_failures == 0 ? 0 : 1;
#ifdef SSF2T_HAS_DEFECTS
  const WalkEvidence healthy{{ChildResult::State::kExited, 0}, true, g_checks, g_failures, g_failed, g_defect_reached};
  std::printf("with the defect\n");
  g_defective = true;
  g_defect = known->name;
  RunChecks();
  const WalkEvidence defective{{ChildResult::State::kExited, 0}, true, g_checks - healthy.checks, g_failures - healthy.failures,
                               g_failed, g_defect_reached};
  return DefectExitCode(RejectDefect(healthy, defective, known->caught));
#endif
}
