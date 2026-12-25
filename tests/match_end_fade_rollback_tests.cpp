// Issue #18: a session's rollback depth is its own, and the match end fade only waits for it. No game files.
// Run: ssf2t_match_end_fade_rollback_tests [--expect=depth|wait], the latter two on a build with a mutant.

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <deque>
#include <set>
#include <string>
#include <vector>

#include "match_end_fade.h"
#include "netplay/session.h"
#include "netplay_test_support.h"

namespace {

using namespace ssf2t::netplay;
using netplay_test::ToySim;

std::set<std::string> g_failed;
int g_checks = 0;

void Expect(bool ok, const char* check, const std::string& where) {
  ++g_checks;
  if (ok) return;
  g_failed.insert(check);
  std::printf("  FAIL %s (%s)\n", check, where.c_str());
}

struct Wire final : Transport {
  Endpoint self;
  Wire* peer = nullptr;
  bool cut = false;
  std::deque<std::vector<uint8_t>> arrived;

  explicit Wire(const Endpoint& address) : self(address) {}
  bool Send(const Endpoint&, const uint8_t* data, size_t size) override {
    if (!cut) peer->arrived.emplace_back(data, data + size);
    return true;
  }
  size_t Receive(uint8_t* buffer, size_t capacity, Endpoint& from) override {
    if (arrived.empty()) return 0;
    const size_t size = std::min(capacity, arrived.front().size());
    std::memcpy(buffer, arrived.front().data(), size);
    arrived.pop_front();
    from = peer->self;
    return size;
  }
};

void CheckDepth(uint32_t depth) {
  const std::string where = "a session set to " + std::to_string(depth) + " frames";
  Wire host_wire({0x0A000001, 7000}), join_wire({0x0A000002, 7001});
  host_wire.peer = &join_wire, join_wire.peer = &host_wire;
  SessionConfig host_config;
  host_config.role = Role::kHost;
  host_config.input_delay = 2;
  host_config.max_rollback = depth;
  SessionConfig join_config = host_config;
  join_config.role = Role::kJoin;
  join_config.peer = host_wire.self;
  ToySim host_sim, join_sim;
  Session host(host_config, host_wire), join(join_config, join_wire);

  uint64_t now = 0;
  host.Start(now), join.Start(now);
  host.SetLocalReady(true, now), join.SetLocalReady(true, now);
  const auto run = [&](int steps) {
    for (int i = 0; i < steps; ++i) {
      now += 16;
      if (!host.core() && host.ReadyToBeginFight()) host.BeginFight(host_sim, now);
      if (!join.core() && join.ReadyToBeginFight()) join.BeginFight(join_sim, now);
      host.RunFrame(0, now), join.RunFrame(0, now);
    }
  };
  run(120);
  host_wire.cut = join_wire.cut = true;
  run(60);
  const RollbackCore* core = host.core();
  if (!core) return Expect(false, "setup", where + ", no fight");
  const uint32_t ahead = uint32_t(core->current_frame() - core->confirmed_frame());
  Expect(core->config().max_rollback == depth && ahead == depth, "depth",
         where + ", predicts " + std::to_string(ahead));
  const int wanted = int(std::max(core->config().max_rollback, kMaxRollback)) + 1;
  Expect(ssf2t::FinalResultFrames() == wanted, "wait", where + ", waits " + std::to_string(ssf2t::FinalResultFrames()));
}

}  // namespace

int main(int argc, char** argv) {
  std::setvbuf(stdout, nullptr, _IONBF, 0);
  const std::string option = argc > 1 ? argv[1] : "";
  std::set<std::string> expected;
  if (option == "--expect=depth") expected = {"depth"};
  if (option == "--expect=wait") expected = {"wait"};
  if (argc > 2 || (argc == 2 && expected.empty())) {
    std::printf("usage: %s [--expect=depth|wait]\n", argv[0]);
    return 2;
  }

  for (const uint32_t depth : {4u, kMaxRollback, 12u}) CheckDepth(depth);
  Expect(ssf2t::FinalResultFrames() == ssf2t::kFinalResultFrames, "wait", "after the sessions end");

  std::printf("%d checks, %zu kinds failed\n", g_checks, g_failed.size());
  return g_failed == expected ? 0 : 1;
}
