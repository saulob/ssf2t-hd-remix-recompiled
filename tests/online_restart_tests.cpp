// Bug report SSF2-7365LS: from the Connection test in the launcher to Online Match in the game, which is a new process. The
// settings file, the test's verdict and the sign-in rule are the port's own. No window opens and nothing is sent.
//
// Run: ssf2t_online_restart_tests
//      ssf2t_online_restart_defect_tests --defect=<name>

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <filesystem>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "process_tree.h"

#include <rex/logging/logger.h>
#include <rex/platform/file.h>
#include <rex/settings_registry.h>

#include "connection_test_gate.h"
#include "defect_proof.h"
#include "native_checks.h"
#include "online/connection_test.h"
#include "player_match.h"
#include "port_settings.h"
#include "setting_access.h"
#include "settings.h"
#include "settings_machine.h"

namespace fs = std::filesystem;

namespace ssf2t {
void SetCrashRuntimeState(const char*, const char*, const char*, const char*) {}
}  // namespace ssf2t

using namespace ssf2t;
using namespace ssf2t::test;
using online::ConnectionFacts;
using online::ConnectionReport;

namespace {

constexpr char kReady[] = "a PC without UPnP, with another public port, is ready when the service has a relay";
constexpr char kNotProven[] = "an answer from a STUN server is not reported as a direct connection to a player";
constexpr char kUnlocks[] = "a finished test lets the game start, whatever it found";
constexpr char kRestart[] = "the game's own process has what the launcher saved, and Online Match opens";
constexpr char kOldFile[] = "the settings of 0.4.0 stay as they were";

const DefectProof kDefects[] = {
    {"relay_ignored", {kReady}},
    {"nat_taken_for_refusal", {kReady}},
    {"upnp_required", {kReady}},
    {"stun_taken_for_direct", {kNotProven}},
    {"test_not_saved", {kRestart}},
    {"old_settings_dropped", {kRestart, kOldFile}},
};

const std::string kRunOption = "--run=";
constexpr const char8_t* kFolders[] = {u8"portable", u8"Jo\u00e3o Gon\u00e7alves", u8"\u6e38\u620f \u0418\u0433\u0440\u0430"};

// What the launcher of 0.4.0 wrote, before its Connection test.
constexpr std::string_view kOldLines[] = {"ssf2t_online_enabled = true", "ssf2t_online_name = \"Riven\"", "resolution_scale = 2",
                                          "ssf2t_language = \"pt-BR\"", "detailed_logging = true", "a_name_of_another_version = 7"};

std::string g_run = "healthy";  // each run has files of its own

fs::path Folder(size_t index) {
  return rex::platform::GetExecutableFolder() / "online-restart-tmp" / g_run / fs::path(kFolders[index]);
}

bool ReadTheSettings(const fs::path& folder) {
  RegisterSettingAliases(rex::GetSettingsRegistry());
  if (!REX_LOGGER().console.Set(rex::SettingLayer::kTitle, false) || !rex::GetSettingsRegistry().Register(Settings())) return false;
  (void)LoadSettingsFile(fs::path(SSF2T_SOURCE_DIR) / "config/ssf2t_hd_remix.toml", rex::SettingLayer::kTitle);
  LoadPlayerSettings(PlayerSettingsPath(folder));
  return true;
}

// The PC of the report: the service answers in 657 ms and has a relay, no router opens a port, and both STUN servers see
// a public port that is not 7001.
ConnectionFacts ReportedPc() {
  ConnectionFacts facts;
  facts.lobby_ok = true;
  facts.lobby_latency_ms = 657;
  facts.relay_ok = true;
  facts.udp_ok = true;
  facts.second_answer = true;
  facts.same_mapping = true;
  facts.udp_port = 7001;
  return facts;
}

void Verdicts() {
  for (const bool same_mapping : {true, false}) {
    ConnectionFacts facts = ReportedPc();
    facts.same_mapping = same_mapping;
    const std::string where = same_mapping ? "one public port" : "a public port for each destination";
    const ConnectionReport report = online::SummarizeConnection(facts);
    Expect(report.ready && report.verdict == "Ready for online play", kReady, where + ": " + report.verdict);
    Expect(std::ranges::any_of(report.details, [](const std::string& line) {
             return line.starts_with("peer: direct UDP is only proven by a match's punch");
           }), kNotProven, where);
  }
}

struct GameProcess {
  bool ended = false;
  std::map<std::string, long long> facts;
};
GameProcess StartTheGame(size_t folder) {
  const fs::path facts = Folder(folder) / "game.txt";
  std::error_code ec;
  fs::remove(facts, ec);
  GameProcess game;
  ProcessTree process({"--game=" + std::to_string(folder), kRunOption + g_run});
  game.ended = WaitUntil([&process] { return process.Ended().has_value(); }, std::chrono::seconds(30)) && process.Ended() == 0;
  game.facts = ReadFacts(facts);
  return game;
}

void LauncherThenGame(size_t index) {
  const fs::path folder = Folder(index), file = PlayerSettingsPath(folder);
  const std::string where = "folder " + std::to_string(index + 1);
  std::error_code ec;
  fs::remove_all(folder, ec);
  fs::create_directories(folder, ec);
  std::string old = "# written by 0.4.0\n";
  for (const std::string_view line : kOldLines) old += std::string(line) + "\n";
  WriteText(file, old);

  LoadPlayerSettings(file);
  GameSettings launcher;
  launcher.Capture(file, {});
  const auto save_now = [&launcher](std::string_view key, const std::string& value) {
    return launcher.SaveNow({{std::string(key), value}});
  };
  Expect(ConnectionTestNeeded(launcher, false) && ConnectionTestNeeded(launcher, true), kUnlocks, where + ", before the test");
  Expect(RecordConnectionTest(launcher, save_now) && !ConnectionTestNeeded(launcher, false), kUnlocks, where + ", after it");

  const std::string text = ReadText(file);
  for (const std::string_view line : kOldLines) Expect(text.contains(std::string(line) + "\n"), kOldFile, where + ", " + std::string(line));
  for (const char* start : {"the first start", "the second start"}) {
    GameProcess game = StartTheGame(index);
    const bool kept = game.facts["online"] == 1 && game.facts["name"] == 1 && game.facts["test"] == 1;
    Expect(game.ended && kept && game.facts["opens"] == 1, kRestart, where + ", " + start);
  }
}

// The game's process: what it reads, and what Online Match asks once the service signed the player in.
int PlayTheGame(size_t index) {
  const fs::path folder = Folder(index);
  if (!ReadTheSettings(folder)) return 1;
  const bool online = Settings().online_enabled.Get();
  const auto fact = [](const char* name, bool value) { return std::string(name) + (value ? "=1\n" : "=0\n"); };
  WriteText(folder / "game.txt",
            fact("online", online) + fact("name", Settings().online_name.Get() == "Riven") +
                fact("test", Settings().online_connection_test.Get() == OnlineUdpConfiguration()) +
                fact("opens", DecideOnlineGate(1, online, LiveAvailable(online, true)) == OnlineGate::kLive));
  return 0;
}

void RunTests() {
  Verdicts();
  for (size_t i = 0; i < std::size(kFolders); ++i) LauncherThenGame(i);
}

}  // namespace

int main(int argc, char** argv) {
  NoCrashDialogs();
  constexpr std::string_view kGame = "--game=", kDefect = "--defect=";
  std::optional<size_t> game;
  const DefectProof* proof = nullptr;
  for (int i = 1; i < argc; ++i) {
    const std::string_view option = argv[i];
    if (option.starts_with(kGame)) game = size_t(option.back() - '0');
    if (option.starts_with(kRunOption)) g_run = option.substr(kRunOption.size());
    for (const DefectProof& known : kDefects) {
      if (option.starts_with(kDefect) && option.substr(kDefect.size()) == known.name) proof = &known;
    }
  }
  if (game) return *game < std::size(kFolders) ? PlayTheGame(*game) : 2;
  if (argc > 2 || (argc == 2 && !proof)) {
    std::printf("usage: %s [--defect=<name>], where <name> is one of:\n", argv[0]);
    for (const DefectProof& known : kDefects) std::printf("  %.*s\n", int(known.name.size()), known.name.data());
    return 2;
  }
  if (proof) g_run = proof->name;
  FailIfStuck(std::chrono::seconds(300));
  std::error_code ec;
  fs::remove_all(Folder(0).parent_path(), ec);  // a settings file of the last run would be read as this one's
  if (!ReadTheSettings(Folder(0))) return SetupFailed("the settings");
  int result = 0;
  if (proof) {
    result = ProveDefect(*proof, RunTests, g_failed);
  } else {
    RunTests();
  }
  std::printf("from the Connection test to Online Match: %d checks, %d failures\n", g_checks, g_failures);
  return proof ? result : g_failures == 0 ? 0 : 1;
}
