// The work rollbacks cost on links from good to bad, counted on two real rollback cores: frames played again, saves, loads
// and lines in the log. Times are never judged. Run: ssf2t_rollback_work_tests [--defect=every_rollback_logged]

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <memory>
#include <string_view>

#include "defect_switch.h"
#include "netplay_test_support.h"

namespace {

using namespace netplay_test;
using ssf2t::netplay::CoreStats;

constexpr uint32_t kTicks = 60 * 99, kDelay = 2, kDepth = 8;

struct Link {
  const char* name;
  Network net;
  bool bad;  // rolls back all the time
};
constexpr Link kLinks[] = {
    {"same room", {}, false},
    {"near", {3, 1, 0, 0, false}, false},
    {"far", {6, 2, 2, 0, false}, true},
    {"far, jitter and loss", {6, 4, 15, 5, false}, true},
};

int g_log_failures = 0;

struct Player {
  PeerT<ToySim> peer;
  CoreStats before{};
  uint32_t lines = 0;

  explicit Player(int side) : peer(side, kDelay, kDepth, 0) {}

  void Tick(int side) {
    if (peer.core.Tick(Sample(side, peer.accepted)) == TickStatus::kAdvanced) ++peer.accepted;
    const CoreStats now = peer.core.stats();
    lines += ssf2t::netplay::DeeperRollback(before, now);
    before = now;
  }
};

void CheckWork(const Link& link, const Player& player) {
  const CoreStats& stats = player.before;
  const ToySim& sim = player.peer.sim;
  std::printf("%-22s %5u frames, %5u rollbacks, %6u played again, %6u saves, %5u loads, %u log lines\n", link.name,
              stats.frames, stats.rollbacks, stats.resimulated, sim.saves, sim.loads, player.lines);
  CHECK(!player.peer.core.faulted() && stats.mismatches == 0);
  CHECK(stats.frames > kTicks / 2);
  // The core's counters are the work the simulation really did.
  CHECK(sim.effects == stats.frames);
  CHECK(sim.replayed == stats.resimulated);
  CHECK(sim.loads == stats.rollbacks);
  CHECK(stats.resimulated <= stats.rollbacks * stats.max_depth);
  CHECK(sim.saves == sim.effects + sim.replayed + 1);
  CHECK(stats.max_depth <= kDepth);
  CHECK(!link.bad || stats.rollbacks > 100);
  if (player.lines <= kDepth && (stats.rollbacks == 0 || player.lines > 0)) return;
  ++g_log_failures;
  std::printf("  failed: a fight logs no more lines than the deepest rollback, and at least its first one\n");
}

void Play(const Link& link) {
  Lcg rng(11);
  std::deque<Message> to_right, to_left;
  const auto left = std::make_unique<Player>(0), right = std::make_unique<Player>(1);
  CHECK(left->peer.core.Start() && right->peer.core.Start());
  for (uint32_t now = 0; now < kTicks; ++now) {
    Deliver(left->peer, to_left, now);
    Deliver(right->peer, to_right, now);
    left->Tick(0);
    right->Tick(1);
    Send(left->peer, to_right, link.net, rng, now);
    Send(right->peer, to_left, link.net, rng, now);
  }
  CheckWork(link, *left);
  CheckWork(link, *right);
}

void RunChecks() {
  g_failures = g_log_failures = 0;
  for (const Link& link : kLinks) Play(link);
}

}  // namespace

int main(int argc, char** argv) {
  const std::string_view option = argc > 1 ? argv[1] : "";
#ifdef SSF2T_HAS_DEFECTS
  const bool known = option == "--defect=every_rollback_logged";
#else
  const bool known = false;
#endif
  if (argc > 2 || (argc == 2 && !known)) {
    std::printf("usage: %s [--defect=every_rollback_logged]\n", argv[0]);
    return 2;
  }
  RunChecks();
  std::printf("%d checks, %d failures\n", g_checks, g_failures + g_log_failures);
  if (g_failures + g_log_failures != 0) return 1;
  if (!known) return 0;

  std::printf("with the defect\n");
  ssf2t::test::g_defect = "every_rollback_logged";
  RunChecks();
  const bool caught = g_log_failures > 0 && g_failures == 0;
  std::printf("%s\n", caught ? "the defect is detected" : "the defect went unnoticed, or broke something else");
  return caught ? 0 : 1;
}
