// What a player of a test instance holds, when its program is replaced, killed or started twice: the profile, the
// controller and the gameplay port, in real processes with the port's own claim, relaunch and socket. The controllers are
// SDL virtual ones, alike in every process. No window, no fixed waits: the processes tell each other what they reached.
//
// Run: ssf2t_local_handover_tests
//      ssf2t_local_handover_defect_tests --defect=<name>

#include <chrono>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <system_error>
#include <vector>

#if !defined(_WIN32)
#include <sys/prctl.h>
#endif

#include "defect_proof.h"
#include "local_session_pads.h"
#include "native_checks.h"
#include "netplay/udp_transport.h"
#include "online/instance.h"
#include "process_tree.h"
#include "relaunch.h"
#include "session_log.h"
#include "virtual_pad.h"

using namespace ssf2t::test;
using namespace ssf2t::local_session;
using ssf2t::online::InstanceLock;
using std::chrono::milliseconds;
using std::chrono::seconds;
namespace fs = std::filesystem;

namespace {

constexpr char kSetup[] = "the processes start and answer";
constexpr char kLetsGo[] = "a program that is being replaced lets go of its controller first";
constexpr char kWaits[] = "the program that replaces it waits until the old one has ended";
constexpr char kTakesOver[] = "it then has the same profile, controller and port";
constexpr char kKeeps[] = "a program that could not be replaced keeps its controller";
constexpr char kKilled[] = "a killed program leaves everything to the next one";
constexpr char kOther[] = "the other player's program is not disturbed";
constexpr char kOnce[] = "a second program on a profile in use gives up and changes nothing";
constexpr char kGone[] = "every program ends";

constexpr seconds kPatience{40};
constexpr int kNoProfile = 3;
constexpr wchar_t kSuccessor[] = L"--next";

// ---- A player's program ---------------------------------------------------------------------------------------------

struct Player {
  fs::path root;
  int number = 1;
  uint16_t port = 0;
  int attempts = 40;

  fs::path profile() const { return root / ("player" + std::to_string(number)); }
};

fs::path FileOf(const Player& player, ssf2t::ProcessId pid, const char* what) {
  return player.root / (std::to_string(pid) + "." + what);
}

Session SessionOf(const Player& player) {
  Session session;
  session.player = player.number;
  session.pad = uint32_t(player.number - 1);
  session.logs = player.profile() / "logs";
  return session;
}

// In the order of the port: the profile, the controller, and the port last.
int RunPlayer(const Player& player) {
  const auto file = [&player](const char* what) { return FileOf(player, ssf2t::CurrentProcessId(), what); };
  const auto asked = [&file](const char* what) { return fs::exists(file(what)); };
  WriteText(file("started"), "player=" + std::to_string(player.number) + "\n");
  const auto profile = InstanceLock::Acquire(player.profile(), player.attempts, milliseconds(250));
  if (!profile) return kNoProfile;
  if (player.root.filename() == "dies-early") ssf2t::HardExit(5);

  if (!OnlyVirtualControllers()) return 6;
  VirtualPad one(1), two(2);
  const Session session = SessionOf(player);
  StartPads(session);
  ssf2t::netplay::UdpTransport socket;
  // The port asks again too, for a system that frees it a moment after the program ended.
  const bool port = WaitUntil([&] { return socket.Open(player.port, true); }, seconds(10));
  const uint16_t pad = SDL_GetJoystickProductForID(g_claimed_pad);
  WriteText(file("ready"), "pad=" + std::to_string(pad) + "\nport=" + std::to_string(port) + "\n");

  const auto relaunch = [] { return ssf2t::RelaunchSelf(kSuccessor).has_value(); };
  // Longer than any system accepts for a command line.
  const auto impossible = [] { return ssf2t::RelaunchSelf(std::wstring(200000, L'x')).has_value(); };
  if (!WaitUntil([&] { return asked("replace") || asked("fail") || asked("end"); }, kPatience)) return 7;
  if (asked("fail")) {
    const bool started = HandOver(&session, impossible);
    WriteText(file("failed"), "started=" + std::to_string(started) + "\n");
    if (!WaitUntil([&] { return asked("replace") || asked("end"); }, kPatience)) return 7;
  }
  if (asked("replace")) {
    if (!HandOver(&session, relaunch)) return 8;
    WriteText(file("replaced"), "1");
    if (!WaitUntil([&] { return asked("end"); }, kPatience)) return 7;
  }
  ssf2t::HardExit(0);  // as the port ends a program that is slow to close
}

// ---- The test's side ------------------------------------------------------------------------------------------------

bool PadIsFree(const Player& player, uint16_t product) {
  return InstanceLock::TryAcquire(player.root / "pads" / Claim(product)) != nullptr;
}
bool PortIsFree(uint16_t port) {
  ssf2t::netplay::UdpTransport socket;
  return socket.Open(port, true);
}

// Two ports nobody uses, held until both are known.
std::pair<uint16_t, uint16_t> FreePorts() {
  ssf2t::netplay::UdpTransport one, two;
  if (!one.Open(0, true) || !two.Open(0, true)) return {};
  return {one.bound_port(), two.bound_port()};
}

struct Program {
  Player player;
  ssf2t::ProcessId pid = 0;

  void Ask(const char* what) const { WriteText(FileOf(player, pid, what), "1"); }
  bool Reaches(const char* what) const {
    return WaitUntil([this, what] { return fs::exists(FileOf(player, pid, what)); }, kPatience);
  }
  bool Reached(const char* what) const { return fs::exists(FileOf(player, pid, what)); }
  std::map<std::string, long long> Facts(const char* what) const { return ReadFacts(FileOf(player, pid, what)); }
  bool HasItsOwn() const {
    auto facts = Facts("ready");
    return facts["pad"] == player.number && facts["port"] == 1;
  }
};

class Folder {
 public:
  explicit Folder(const char* name)
      : base_(fs::temp_directory_path() / ("ssf2t_local_handover_" + std::to_string(ssf2t::CurrentProcessId()))),
        root_(base_ / name) {
    std::error_code ec;
    fs::remove_all(base_, ec);
    fs::create_directories(root_);
  }
  ~Folder() {
    std::error_code ec;
    fs::remove_all(base_, ec);
  }
  const fs::path& path() const { return root_; }

 private:
  fs::path base_, root_;
};

std::unique_ptr<ProcessTree> Start(const Player& player) {
  std::vector<std::string> arguments{"--player", player.root.string(), std::to_string(player.number),
                                     std::to_string(player.port), std::to_string(player.attempts)};
  if (!g_defect.empty()) arguments.push_back("--defect=" + std::string(g_defect));
  return std::make_unique<ProcessTree>(arguments);
}

// The program that replaced `old`: the one of its player that started and is not in `known`. It may have ended already.
std::optional<Program> NextOf(const Program& old, const std::vector<ssf2t::ProcessId>& known) {
  Program next{old.player, 0};
  WaitUntil([&] {
    std::error_code ec;
    for (const fs::directory_entry& entry : fs::directory_iterator(old.player.root, ec)) {
      if (entry.path().extension() != ".started" || ReadFacts(entry.path())["player"] != old.player.number) continue;
      const auto pid = ssf2t::ProcessId(std::stoul(entry.path().stem().string()));
      if (std::ranges::find(known, pid) == known.end()) next.pid = pid;
    }
    return next.pid != 0;
  }, kPatience);
  return next.pid ? std::optional(next) : std::nullopt;
}

// One replacement while the old program still runs, and then without it.
std::optional<Program> Replace(const Program& old, ProcessTree& tree, std::vector<ssf2t::ProcessId>& known) {
  tree.Watch(old.pid);
  old.Ask("replace");
  const bool replaced = old.Reaches("replaced");
  const std::optional<Program> next = NextOf(old, known);
  Expect(replaced && next, kSetup, "a program replaced");
  if (!replaced || !next) return std::nullopt;
  known.push_back(next->pid);

  const bool free = PadIsFree(old.player, uint16_t(old.player.number));
  Expect(free, kLetsGo, "while the old program runs");
  Expect(!PortIsFree(old.player.port) && !next->Reached("ready"), kWaits, "the old program still has the profile and the port");
  old.Ask("end");
  if (!free) return std::nullopt;
  const bool ready = WaitUntil([&] { return next->Reached("ready") || !std::ranges::contains(tree.Helpers(), next->pid); }, kPatience) &&
                     next->Reached("ready");
  Expect(ready && next->HasItsOwn(), kTakesOver, "player " + std::to_string(old.player.number));
  return ready ? next : std::nullopt;
}

void End(const Program& program, ProcessTree& tree) {
  program.Ask("end");
  Expect(WaitUntil([&tree] { return tree.Helpers().empty(); }, kPatience), kGone, "player " + std::to_string(program.player.number));
}

// The launcher starts the game, and the game the launcher again.
void Replaced() {
  const Folder folder("replaced");
  const auto [port, other_port] = FreePorts();
  const auto tree = Start({folder.path(), 1, port}), other_tree = Start({folder.path(), 2, other_port});
  const Program launcher{{folder.path(), 1, port}, tree->first()}, other{{folder.path(), 2, other_port}, other_tree->first()};
  const bool ready = launcher.Reaches("ready") && other.Reaches("ready");
  Expect(ready && launcher.HasItsOwn() && other.HasItsOwn(), kSetup, "two players");
  if (!ready) return;

  std::vector<ssf2t::ProcessId> known{launcher.pid};
  const std::optional<Program> game = Replace(launcher, *tree, known);
  const std::optional<Program> back = game ? Replace(*game, *tree, known) : std::nullopt;
  if (back) End(*back, *tree);
  Expect(other_tree->Helpers() == std::vector{other.pid} && !PadIsFree(other.player, 2) && !PortIsFree(other_port), kOther,
         "after player 1 changed programs");
  End(other, *other_tree);
}

void CouldNotBeReplaced() {
  const Folder folder("fail");
  const Player player{folder.path(), 1, FreePorts().first};
  const auto tree = Start(player);
  const Program program{player, tree->first()};
  if (!program.Reaches("ready")) return Expect(false, kSetup, "one player");
  program.Ask("fail");
  const bool failed = program.Reaches("failed") && program.Facts("failed")["started"] == 0;
  Expect(failed, kSetup, "a start the system refuses");
  Expect(!PadIsFree(player, 1) && !PortIsFree(player.port), kKeeps, "after the refusal");
  End(program, *tree);
}

void Killed() {
  const Folder folder("killed");
  const Player player{folder.path(), 1, FreePorts().first};
  auto tree = Start(player);
  const bool ready = Program{player, tree->first()}.Reaches("ready");
  Expect(ready && !PadIsFree(player, 1), kSetup, "one player");
  tree.reset();
  tree = Start(player);
  const Program next{player, tree->first()};
  Expect(next.Reaches("ready") && next.HasItsOwn(), kKilled, "in the middle of a game");
  End(next, *tree);
}

void DiedWhileStarting() {
  const Folder folder("dies-early");
  Player player{folder.path(), 1, FreePorts().first};
  const auto tree = Start(player);
  WaitUntil([&] { return tree->Ended().has_value(); }, kPatience);
  Expect(tree->Ended() == 5, kSetup, "a program that dies with the profile alone");
  const auto profile = InstanceLock::TryAcquire(player.profile());
  Expect(profile && PadIsFree(player, 1) && PortIsFree(player.port), kKilled, "while starting");
}

void Twice() {
  const Folder folder("twice");
  const Player player{folder.path(), 1, FreePorts().first};
  const auto tree = Start(player);
  const Program first{player, tree->first()};
  const bool ready = first.Reaches("ready");
  Player impatient = player;
  impatient.attempts = 2;
  const auto second = Start(impatient);
  WaitUntil([&] { return second->Ended().has_value(); }, kPatience);
  Expect(ready && second->Ended() == kNoProfile, kOnce, "it ends");
  Expect(!PadIsFree(player, 1) && !PortIsFree(player.port) && tree->Helpers() == std::vector{first.pid}, kOnce, "the first goes on");
  End(first, *tree);
}

struct Counterproof {
  DefectProof proof;
  void (*scenario)();
};
const Counterproof kCounterproofs[] = {
    {{"controller_kept", {kLetsGo}}, Replaced},
    {{"does_not_wait", {kTakesOver}}, Replaced},
    {{"controller_lost", {kKeeps}}, CouldNotBeReplaced},
};

}  // namespace

int main(int argc, char** argv) {
  NoCrashDialogs();
  const std::vector<std::string> arguments(argv + 1, argv + argc);
#if defined(SSF2T_HAS_DEFECTS)
  // A program keeps the defect of the test that started it.
  for (int i = 1; i < argc; ++i) {
    constexpr std::string_view kOption = "--defect=";
    if (arguments[0] == "--player" && std::string_view(argv[i]).starts_with(kOption)) g_defect = argv[i] + kOption.size();
  }
#endif
  if (arguments.size() >= 5 && arguments[0] == "--player") {
    FailIfStuck(seconds(120));
    return RunPlayer({arguments[1], std::stoi(arguments[2]), uint16_t(std::stoi(arguments[3])), std::stoi(arguments[4])});
  }
#if !defined(_WIN32)
  prctl(PR_SET_CHILD_SUBREAPER, 1);
#endif
  FailIfStuck(seconds(480));
  if (arguments.empty()) {
    for (const auto scenario : {Replaced, CouldNotBeReplaced, Killed, DiedWhileStarting, Twice}) scenario();
    std::printf("the programs of a test instance: %d checks, %d failures\n", g_checks, g_failures);
    return g_checks > 0 && g_failures == 0 ? 0 : 1;
  }
#if defined(SSF2T_HAS_DEFECTS)
  for (const Counterproof& known : kCounterproofs) {
    if (arguments[0] != "--defect=" + std::string(known.proof.name)) continue;
    return ProveDefect(known.proof, [&known] {
      g_defective = !g_defect.empty();
      known.scenario();
    }, g_failed);
  }
#endif
  return SetupFailed("no such defect in this build");
}
