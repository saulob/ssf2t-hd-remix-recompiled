// Bug report SSF2-PNZSUH: how long a press waits in an online fight, with two sessions of the port on a network in memory
// and a clock of their own. No socket, no service, no game.
// Run: ssf2t_online_latency_tests [--defect=peers-diverge | --expect=<name in kExpected>]

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <deque>
#include <map>
#include <memory>
#include <set>
#include <string>
#include <vector>

#include "native_checks.h"
#include "netplay/session.h"
#include "netplay_test_support.h"

using namespace ssf2t::netplay;
using ssf2t::test::Expect;
using ssf2t::test::g_checks;
using ssf2t::test::g_failed;

namespace {

constexpr char kDelay[] = "a press plays one frame after its sample, for both players at every latency";
constexpr char kOnce[] = "a tick takes one sample and a replay takes none";
constexpr char kReplay[] = "a replay plays the samples its frames had";
constexpr char kAgree[] = "both players see the same fight";
constexpr char kRecover[] = "after a cut the fight goes on with the same delay";
constexpr char kNext[] = "the next fight and the next match start with the same delay and no old input";
constexpr char kOffline[] = "outside a fight the session takes no pad and leaves no delay";

struct Expected {
  const char* name;
  std::set<std::string> failures;
};
const Expected kExpected[] = {
    {"delay-twice", {kDelay, kRecover, kNext}},
    {"delay-grows", {kNext}},
    {"new-input-in-replay", {kReplay, kAgree}},
    {"online-after-the-fight", {kOffline, kNext}},
};

constexpr uint32_t kDelayFrames = 1;
constexpr uint64_t kTickMs = 16;
bool g_peers_diverge = false;

// Each player changes the pad at a pace of their own, so a wrong prediction seldom starts where the own pad changes.
InputWord Pad(int player, uint32_t sample) {
  return InputWord((sample / (player == 0 ? 5 : 3) * 2654435761u) >> (player == 0 ? 9 : 5) & 0x7FF);
}

// Remembers the inputs of each frame as it was first played and as it was last replayed.
class Fight final : public Simulation {
 public:
  Fight(int local, bool diverges) : local_(local), diverges_(diverges) {}

  bool Save(std::vector<uint8_t>& out) override {
    out.resize(sizeof live_);
    std::memcpy(out.data(), &live_, sizeof live_);
    return true;
  }
  bool Load(const std::vector<uint8_t>& in) override {
    if (in.size() != sizeof live_) return false;
    std::memcpy(&live_, in.data(), sizeof live_);
    return true;
  }
  bool Advance(const InputWord (&inputs)[kPlayers], bool replay) override {
    if (!replay) {
      ++played;
      mine[live_.frame] = inputs[local_];
    } else {
      ++replayed;
      replays_agree &= mine[live_.frame] == inputs[local_];
    }
    live_.state = netplay_test::Mix(live_.state, inputs[0], inputs[1]);
    if (diverges_ && live_.frame == 100) live_.state ^= 1;
    after[++live_.frame] = live_.state;
    return true;
  }
  uint32_t Checksum() override { return uint32_t(live_.state ^ (live_.state >> 32)); }

  uint32_t played = 0, replayed = 0;
  bool replays_agree = true;
  std::map<uint32_t, InputWord> mine;
  std::map<uint32_t, uint64_t> after;

 private:
  struct {
    uint64_t state = 1;
    uint64_t frame = 0;
  } live_;
  int local_;
  bool diverges_;
};

struct Network {
  uint32_t latency = 0, jitter = 0;  // in frames
  uint32_t loss_percent = 0;
};

class Wire final : public Transport {
 public:
  Wire(Endpoint self, const uint64_t& now, const Network& network, uint64_t seed)
      : self_(self), now_(now), network_(network), rng_(seed) {}
  void Connect(Wire& peer) { peer_ = &peer; }

  bool Send(const Endpoint& to, const uint8_t* data, size_t size) override {
    if (cut || !(to == peer_->self_) || rng_.Chance(network_.loss_percent)) return true;
    const uint64_t due = now_ + (network_.latency + rng_.Below(network_.jitter + 1)) * kTickMs;
    peer_->waiting_.push_back({due, {data, data + size}});
    return true;
  }
  size_t Receive(uint8_t* buffer, size_t capacity, Endpoint& from) override {
    const auto due = std::ranges::find_if(waiting_, [this](const Packet& packet) { return packet.due <= now_; });
    if (due == waiting_.end()) return 0;
    const size_t size = std::min(capacity, due->bytes.size());
    std::memcpy(buffer, due->bytes.data(), size);
    from = peer_->self_;
    waiting_.erase(due);
    return size;
  }

  bool cut = false;

 private:
  struct Packet {
    uint64_t due;
    std::vector<uint8_t> bytes;
  };
  Endpoint self_;
  const uint64_t& now_;
  const Network& network_;
  netplay_test::Lcg rng_;
  Wire* peer_ = nullptr;
  std::deque<Packet> waiting_;
};

struct Player {
  Session session;
  int number;
  std::unique_ptr<Fight> fight{};
  std::map<uint32_t, InputWord> sampled{};  // by the frame that must play it
  uint32_t samples = 0;
};

class Match {
 public:
  explicit Match(const Network& network, uint64_t seed = 7)
      : network_(network),
        host_wire_({0x0A000001, 7001}, now_, network_, seed),
        join_wire_({0x0A000002, 7002}, now_, network_, seed + 1),
        players_{Player{Session(Config(Role::kHost), host_wire_), 0}, Player{Session(Config(Role::kJoin), join_wire_), 1}} {
    host_wire_.Connect(join_wire_), join_wire_.Connect(host_wire_);
    for (Player& player : players_) player.session.Start(now_);
    Ready(true);
  }

  void Ready(bool ready) {
    for (Player& player : players_) player.session.SetLocalReady(ready, now_);
  }
  void Cut(bool cut) { host_wire_.cut = join_wire_.cut = cut; }

  void Run(int ticks) {
    for (int i = 0; i < ticks; ++i) {
      now_ += kTickMs;
      for (Player& player : players_) Tick(player);
    }
  }

  void NewFight() {
    for (Player& player : players_) {
      old_fights_.push_back(std::move(player.fight));  // a core that outlives its fight still plays on it
      player.sampled.clear();
      player.samples = 0;
    }
  }

  // From frame `first` on, each sample was played input_delay frames later; the frames before the first are neutral.
  void CheckDelay(const char* check, const std::string& where, uint32_t first = 0) {
    for (const Player& player : players_) {
      const std::string who = where + ", player " + std::to_string(player.number + 1);
      if (!player.fight) {
        Expect(false, check, who + ": no fight");
        continue;
      }
      uint32_t compared = 0;
      bool same = true;
      for (const auto& [frame, played] : player.fight->mine) {
        if (frame < first) continue;
        const auto sample = player.sampled.find(frame);
        same &= played == (sample == player.sampled.end() ? InputWord(0) : sample->second);
        ++compared;
      }
      Expect(same && compared >= 60, check, who + ", " + std::to_string(compared) + " frames");
      Expect(player.fight->played == player.samples, kOnce, who);
      Expect(player.fight->replays_agree, kReplay, who);
    }
  }

  void CheckAgree(const std::string& where) {
    if (!players_[0].fight || !players_[1].fight || !players_[0].session.core() || !players_[1].session.core()) return;
    const uint32_t frames =
        std::min(players_[0].session.core()->confirmed_frame(), players_[1].session.core()->confirmed_frame());
    bool same = frames >= 60;
    for (uint32_t frame = 1; frame <= frames && same; ++frame) {
      same = players_[0].fight->after[frame] == players_[1].fight->after[frame];
    }
    for (const Player& player : players_) same &= !player.session.core()->desync();
    Expect(same, kAgree, where + ", " + std::to_string(frames) + " frames");
  }

  uint32_t Replayed() const { return players_[0].fight->replayed + players_[1].fight->replayed; }
  uint32_t Frame(int player) const { return players_[player].fight ? players_[player].fight->played : 0; }
  Player& At(int player) { return players_[player]; }

 private:
  static SessionConfig Config(Role role) {
    SessionConfig config;  // the port plays with the defaults
    config.role = role;
    config.session_id = 0xABCD1234;
    config.nonce = 0x55AA;
    if (role == Role::kJoin) config.peer = {0x0A000001, 7001};
    return config;
  }

  void Tick(Player& player) {
    Session& session = player.session;
    if (!player.fight && session.ReadyToBeginFight()) {
      player.fight = std::make_unique<Fight>(player.number, g_peers_diverge && player.number == 1);
      if (!session.BeginFight(*player.fight, now_)) player.fight.reset();
    }
    const RollbackCore* core = session.core();
    const uint32_t frame = core ? core->current_frame() : 0;
    const InputWord sample = Pad(player.number, player.samples);
    if (session.RunFrame(sample, now_) != TickStatus::kAdvanced) return;
    ++player.samples;
    player.sampled[frame + kDelayFrames] = sample;
  }

  uint64_t now_ = 0;
  Network network_;
  Wire host_wire_, join_wire_;
  std::vector<std::unique_ptr<Fight>> old_fights_;
  Player players_[2];
};

void TestLatencies() {
  uint32_t replayed = 0;
  for (const uint32_t latency : {0u, 1u, 2u, 4u, 8u}) {
    for (const Network& network : {Network{latency}, Network{latency, 2}, Network{latency, 1, 10}}) {
      const std::string where = "latency " + std::to_string(latency) + ", jitter " + std::to_string(network.jitter) + ", loss " +
                                std::to_string(network.loss_percent) + "%";
      Match match(network);
      match.Run(600);
      match.CheckDelay(kDelay, where);
      match.CheckAgree(where);
      for (const int player : {0, 1}) {
        const RollbackCore* core = match.At(player).session.core();
        Expect(core && core->config().input_delay == kDelayFrames, kDelay, where + ", the delay both agreed on");
      }
      if (match.At(0).fight && match.At(1).fight) replayed += match.Replayed();
    }
  }
  Expect(SessionConfig{}.input_delay == kDelayFrames, "the port asks for one frame of delay", "SessionConfig");
  Expect(replayed > 0, "the fights have wrong predictions to replay", "every latency");
  std::printf("%u frames were played again\n", replayed);
}

void TestCut() {
  for (const uint32_t latency : {1u, 4u}) {
    const std::string where = "a cut of 60 ticks at latency " + std::to_string(latency);
    Match match({latency});
    match.Run(200);
    match.Cut(true);
    match.Run(60);
    const uint32_t before[] = {match.Frame(0), match.Frame(1)};
    match.Cut(false);
    match.Run(300);
    match.CheckDelay(kRecover, where, std::max(before[0], before[1]) + kDelayFrames);
    match.CheckAgree(where);
  }
}

void TestNextFights() {
  Match match({2});
  match.Run(200);
  match.Ready(false);
  match.Run(5);
  const uint32_t played[] = {match.Frame(0), match.Frame(1)}, samples[] = {match.At(0).samples, match.At(1).samples};
  match.Run(30);
  for (const int player : {0, 1}) {
    const Player& now = match.At(player);
    Expect(match.Frame(player) == played[player] && now.samples == samples[player] && !now.session.core(), kOffline,
           "after a fight, player " + std::to_string(player + 1));
  }
  Expect(g_rollback_depth == kMaxRollback, kOffline, "the rollback depth after a fight");

  match.NewFight();
  match.Ready(true);
  match.Run(200);
  match.CheckDelay(kNext, "the second fight");
  match.CheckAgree("the second fight");

  for (const int player : {0, 1}) match.At(player).session.Stop(10'000);
  Match again({2}, 99);
  again.Run(200);
  again.CheckDelay(kNext, "a new match");
  again.CheckAgree("a new match");
}

void RunTests() {
  TestLatencies();
  TestCut();
  TestNextFights();
}

}  // namespace

int main(int argc, char** argv) {
  ssf2t::test::NoCrashDialogs();
  const std::string option = argc > 1 ? argv[1] : "";
  std::set<std::string> expected;
  if (option == "--defect=peers-diverge") {
    RunTests();
    if (!g_failed.empty()) return ssf2t::test::SetupFailed("the checks fail without the defect, so it proves nothing");
    g_peers_diverge = true;
    expected = {kAgree};
  }
  for (const Expected& mutant : kExpected) {
    if (option == std::string("--expect=") + mutant.name) expected = mutant.failures;
  }
  if (argc > 2 || (argc == 2 && expected.empty())) {
    std::printf("usage: %s [--defect=peers-diverge | --expect=<name>], where <name> is one of:\n", argv[0]);
    for (const Expected& mutant : kExpected) std::printf("  %s\n", mutant.name);
    return 2;
  }
  ssf2t::test::g_defective = !expected.empty();
  RunTests();
  for (const std::string& check : expected) {
    if (!g_failed.contains(check)) std::printf("  FAIL the defect was not caught by: %s\n", check.c_str());
  }
  std::printf("%d checks, %zu kinds failed, %zu expected\n", g_checks, g_failed.size(), expected.size());
  return g_failed == expected ? 0 : 1;
}
