// Bug report SSF2-EU6TA6: which log the Bug Report page offers, chooses and shortens. The sessions are written by the port's
// own license, diagnostics and log code, or are lines of older versions. Nothing is sent and no window opens.
//
// Run: ssf2t_report_log_tests
//      ssf2t_report_log_defect_tests --defect=<name>

#include <chrono>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <functional>
#include <initializer_list>
#include <optional>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

#include <rex/logging/log_category.h>
#include <rex/logging/logger.h>
#include <rex/settings_registry.h>

#include "aspect_ratio.h"
#include "bug_report.h"
#include "defect_switch.h"
#include "fight_area_state.h"
#include "game_files.h"
#include "game_license.h"
#include "graphics_adapters.h"
#include "infinite_time.h"
#include "log_filter.h"
#include "log_scrubber.h"
#include "native_checks.h"
#include "platform.h"
#include "port_settings.h"
#include "setting_access.h"
#include "settings.h"
#include "synthetic_dump.h"
#include "system_info.h"

namespace fs = std::filesystem;

// The machine and the game's hooks, which the settings code also talks to.
namespace ssf2t {
void ApplyAspectRatio(rex::SettingLayer) {}
void SetFightAreaFill(bool) {}
void SetInfiniteTimeEnabled(bool) {}
std::vector<GraphicsAdapter> ListGraphicsAdapters() { return {}; }
GraphicsAdapterDetails EffectiveGraphicsAdapter(int) { return {.index = 0, .name = "Test card", .known = true}; }
GameCheck CheckGameFiles(const fs::path&) { return {.state = GameFiles::kReady, .guest = GuestVersion::kTitleUpdate023}; }
std::string OsDescription() { return "Test system"; }
std::string CpuDescription() { return "Test processor"; }
int LogicalProcessorCount() { return 8; }
int UsableProcessorCount() { return 8; }
const char* GraphicsBackendName() { return "Test"; }
}  // namespace ssf2t

using namespace ssf2t;
using namespace ssf2t::test;

namespace {

constexpr char kKnown[] = "a session that started the game is a gameplay session, whatever version and logging wrote it";
constexpr char kLauncherOnly[] = "a session that never left the launcher is no gameplay session";
constexpr char kCrowd[] = "launcher sessions never crowd out the last gameplay session";
constexpr char kRunning[] = "a game that ended in this launcher's own log is the one chosen";
constexpr char kManual[] = "the log the player chose stays chosen, and every listed log can be";
constexpr char kDump[] = "a crash dump belongs to the log it is offered with, and goes only when asked";
constexpr char kRefusal[] = "a shortened report keeps the last refused Online Match and the state of the game's files";
constexpr char kPreview[] = "what the player reads before sending is what is sent, without private data";

const DefectCase<const char*> kDefects[] = {
    {"old_mark_only", "old_mark_only", {kKnown}},
    {"everything_is_gameplay", "everything_is_gameplay", {kLauncherOnly}},
    {"crowded_out", "crowded_out", {kCrowd}},
    {"running_game_ignored", "running_game_ignored", {kRunning}},
    {"choice_lost", "choice_lost", {kManual}},
    {"dump_of_another_log", "dump_of_another_log", {kDump}},
    {"refusal_lost", "refusal_lost", {kRefusal}},
    {"preview_differs", "preview_differs", {kPreview}},
};
const DefectCase<const char*>* g_case = nullptr;

bool Has(std::string_view text, std::string_view part) { return text.find(part) != std::string_view::npos; }

// A logs folder, whose sessions are written one after the other. The last one is the newest.
class Logs {
 public:
  Logs() {
    static int number = 0;
    const auto now = std::chrono::steady_clock::now().time_since_epoch().count();
    dir_ = fs::temp_directory_path() / ("ssf2t_report_log_" + std::to_string(now) + "_" + std::to_string(++number));
    fs::create_directories(dir_);
  }
  ~Logs() {
    CloseLogFile();
    std::error_code ec;
    fs::remove_all(dir_, ec);
  }

  // A session the port logs itself.
  fs::path Session(bool detailed, const std::function<void()>& lines) {
    const fs::path file = Next();
    (void)Settings().detailed_logging.Set(rex::SettingLayer::kRuntime, detailed);
    Expect(AttachSessionLog(file), kKnown, "the log file");
    REX_LOGGER().Flush();
    std::error_code ec;
    fs::resize_file(file, 0, ec);  // a new sink first gets the lines of the sessions before it
    ApplyDetailedLogging();
    lines();
    REX_LOGGER().Flush();
    CloseLogFile();
    return Aged(file);
  }
  // A session of another version, or one whose lines do not matter.
  fs::path Text(const std::string& text) {
    const fs::path file = Next();
    std::ofstream(file, std::ios::binary) << text;
    return Aged(file);
  }
  fs::path Crashed(const std::string& crash) {
    const fs::path file = Next();
    dump_test::CrashedSession(dir_, sessions_, crash);
    return Aged(file);
  }
  const fs::path& dir() const { return dir_; }

 private:
  fs::path Next() { return dir_ / dump_test::LogName(++sessions_); }
  fs::path Aged(const fs::path& file) const {
    fs::last_write_time(file, fs::file_time_type::clock::now() - std::chrono::hours(100 - sessions_));
    return file;
  }

  fs::path dir_;
  int sessions_ = 0;
};

std::string Name(const fs::path& file) { return file.filename().string(); }

void LauncherLines() {
  REXLOG_INFO("Launcher shown");
  REXLOG_INFO("Game files: valid (default.xex, size 12955648)");
}
void GameLines() {
  LauncherLines();
  (void)ApplyGameLicense(GameFiles::kReady, 1u);
  LogStartupDiagnostics({}, {.width = 1920, .height = 1080, .scale = 1.0f, .refresh_hz = 60}, 1, {}, {});
}
void RefusedStart() {
  LauncherLines();
  (void)ApplyGameLicense(GameFiles::kUnlicensed, 0u);
}

const std::string kOldStamp = "[2026-11-20 21:22:22.000] [info] [core] [t1] ";
const std::string kLauncherText = kOldStamp + "Launcher shown\n" + kOldStamp + "Window closing, hard-exiting process.\n";
const std::string kGameText = kOldStamp + "Launcher shown\n[2026-11-20 21:22:24.000] [info] [sys] [t2] Guest memory arena mapped: virtual base\n";

void KnownSessions() {
  struct Case {
    const char* what;
    std::function<fs::path(Logs&)> write;
  };
  const Case cases[] = {
      {"Detailed", [](Logs& logs) { return logs.Session(true, [] { GameLines(); REXLOG_INFO("Launcher closed"); }); }},
      {"Minimal", [](Logs& logs) { return logs.Session(false, [] { GameLines(); REXLOG_INFO("Launcher closed"); }); }},
      {"a refused start, Detailed", [](Logs& logs) { return logs.Session(true, [] { RefusedStart(); REXLOG_INFO("Launcher closed"); }); }},
      {"a refused start, Minimal", [](Logs& logs) { return logs.Session(false, [] { RefusedStart(); REXLOG_INFO("Launcher closed"); }); }},
      {"0.4.0, Detailed", [](Logs& logs) { return logs.Text(kGameText + kOldStamp + "Launcher closed\n"); }},
      {"0.4.0, Minimal", [](Logs& logs) { return logs.Text(kOldStamp + "Runtime configuration:\n" + kOldStamp + "Launcher closed\n"); }},
  };
  for (const Case& known : cases) {
    Logs logs;
    known.write(logs);
    const std::vector<GameLog> found = FindGameLogs(logs.dir(), {});
    Expect(found.size() == 1 && found[0].activity == LogActivity::kGameplay && found[0].role == LogRole::kLastGameplay, kKnown, known.what);
  }
}

void LauncherSessions() {
  for (const bool detailed : {true, false}) {
    Logs logs;
    const std::string where = detailed ? "Detailed" : "Minimal";
    logs.Session(detailed, [] { LauncherLines(); REXLOG_INFO("Launcher closed"); });
    const fs::path left = logs.Session(detailed, [] { LauncherLines(); REXLOG_INFO("Window closing, hard-exiting process."); });
    const std::vector<GameLog> found = FindGameLogs(logs.dir(), {});
    Expect(found.size() == 1 && found[0].name == Name(left) && found[0].role == LogRole::kLauncherOnly, kLauncherOnly, where);
  }
  // The player of the report may have nothing else, and can still send it.
  Logs logs;
  const fs::path earlier = logs.Text(kLauncherText), running = logs.Text(kLauncherText);
  const std::vector<GameLog> found = FindGameLogs(logs.dir(), running);
  Expect(found.size() == 2 && found[DefaultGameLog(found)].name == Name(earlier) && found[0].role == LogRole::kCurrent &&
             found[1].role == LogRole::kLauncherOnly, kLauncherOnly, "a PC that never started the game");
}

void CrowdedFolder() {
  for (const size_t launchers : {size_t(3), size_t(4), size_t(5), size_t(12)}) {
    const std::string where = std::to_string(launchers) + " launcher sessions after the game";
    Logs logs;
    logs.Text(kGameText);
    const fs::path played = logs.Text(kGameText);
    std::vector<fs::path> after;
    for (size_t i = 0; i < launchers; ++i) after.push_back(logs.Text(kLauncherText));
    const fs::path running = logs.Text(kLauncherText);
    const std::vector<GameLog> found = FindGameLogs(logs.dir(), running);
    Expect(found.size() == kMostGameLogs && found[0].name == Name(running), kCrowd, where + ", the list");
    if (found.empty()) continue;
    const GameLog& chosen = found[DefaultGameLog(found)];
    Expect(chosen.name == Name(played) && chosen.role == LogRole::kLastGameplay, kCrowd, where + ", chosen: " + chosen.name);
    Expect(found.size() > 1 && found[1].name == Name(after.back()), kCrowd, where + ", the newest one is still listed");
  }
}

void RunningLog() {
  for (const bool refused : {false, true}) {
    const std::string where = refused ? "a refused start" : "a game that ended";
    Logs logs;
    const fs::path earlier = logs.Text(kGameText);
    const fs::path running = logs.Session(true, refused ? RefusedStart : GameLines);
    const std::vector<GameLog> found = FindGameLogs(logs.dir(), running);
    Expect(found.size() == 2 && found[0].role == LogRole::kCurrent && found[DefaultGameLog(found)].name == Name(running), kRunning, where);
    Expect(found.size() == 2 && found[1].name == Name(earlier) && found[1].role == LogRole::kLastGameplay, kRunning, where + ", the one before");
  }
  Logs logs;
  const fs::path earlier = logs.Text(kGameText), running = logs.Text(kLauncherText);
  const std::vector<GameLog> found = FindGameLogs(logs.dir(), running);
  Expect(found[DefaultGameLog(found)].name == Name(earlier), kRunning, "a launcher that started nothing");
}

void ManualChoice() {
  Logs logs;
  logs.Text(kGameText);
  for (int i = 0; i < 6; ++i) logs.Text(kLauncherText);
  const fs::path running = logs.Text(kLauncherText);
  LogChoice choice(logs.dir(), running);
  const auto scan = [&choice](bool newest) {
    choice.Scan(newest);
    for (int i = 0; i < 2000 && choice.scanning(); ++i) {
      (void)choice.Collect();
      std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
  };
  scan(true);
  const std::string first = choice.logs().empty() ? "" : choice.chosen().name;
  Expect(choice.logs().size() == kMostGameLogs, kManual, "the list");
  for (size_t i = 0; i < choice.logs().size(); ++i) {
    choice.Choose(i);
    const std::string chosen = choice.chosen().name;
    const BuildResult built = BuildBugReport("I cannot play the online modes", choice.chosen(), {}, {});
    scan(false);
    Expect(choice.chosen().name == chosen && built.package && built.package->Value("log_file") == chosen, kManual, chosen);
  }
  scan(true);
  Expect(!first.empty() && choice.chosen().name == first, kManual, "a new report starts over");
}

void DumpOfItsLog() {
  Logs logs;
  const fs::path older = logs.Crashed(dump_test::kCrash1);
  const fs::path newer = logs.Crashed(dump_test::kCrash2);
  logs.Text(kLauncherText);
  const std::vector<GameLog> found = FindGameLogs(logs.dir(), {});
  Expect(found.size() == 3 && found[DefaultGameLog(found)].name == Name(newer), kDump, "the last crash is chosen");
  for (const GameLog& log : found) {
    const bool crashed = log.name == Name(older) || log.name == Name(newer);
    Expect(log.crashed == crashed && log.dump.usable() == crashed, kDump, log.name);
    if (!crashed) continue;
    Expect(log.dump.name == CrashDumpName(log.name), kDump, log.name + " and " + log.dump.name);
    const BuildResult without = BuildBugReport("The game closed by itself", log, {}, {}, false);
    const BuildResult with = BuildBugReport("The game closed by itself", log, {}, {}, true);
    Expect(without.package && !without.package->crash_dump && without.package->dump_left_out, kDump, log.name + ", not asked for");
    Expect(with.package && with.package->crash_dump && with.package->crash_dump->name == CrashDumpName(log.name), kDump, log.name + ", asked for");
  }
}

void ShortenedReport() {
  for (const size_t lines : {size_t(1000), size_t(4000), size_t(40000)}) {
    const std::string where = std::to_string(lines) + " lines after the refusal";
    Logs logs;
    const fs::path file = logs.Session(true, [] {
      GameLines();
      REXLOG_INFO("Player settings: loaded from C:\\Users\\SauloB\\settings.toml");
      REXLOG_INFO("online_match refused reason=online_off service=offline license=1 guest=tu023");
      REXLOG_INFO("online_match refused reason=service_unavailable service=waiting license=1 guest=tu023");
      REXLOG_INFO("a routine line");
    });
    {
      std::ifstream in(file, std::ios::binary);
      const std::string log{std::istreambuf_iterator<char>(in), {}};
      const size_t end = log.rfind("a routine line"), start = log.rfind('\n', end) + 1;
      const std::string stamp = log.substr(start, end - start);
      std::ofstream out(file, std::ios::binary | std::ios::app);
      for (size_t i = 0; i < lines; ++i) out << stamp << "a routine line of a long session, which says nothing about it, number " << i << '\n';
    }
    GameLog log;
    log.path = file;
    log.name = Name(file);
    PrivateFacts facts;
    facts.user_names = {"SauloB"};
    facts.profile_folders = {"C:\\Users\\SauloB"};
    const BuildResult built = BuildBugReport("I cannot play the online modes", log, {}, facts);
    if (!built.package) {
      Expect(false, kRefusal, where + ", the report");
      continue;
    }
    const std::string& text = built.package->Value("log_text");
    Expect(built.package->Value("log_clipped") == "yes" && text.size() <= kMostLogBytes, kRefusal, where + ", the size");
    Expect(Has(text, "online_match refused reason=service_unavailable") && !Has(text, "reason=online_off"), kRefusal, where);
    Expect(Has(text, "Game files:") && Has(text, "Game license:"), kRefusal, where + ", the files and the license");
    Expect(Has(BugReportPreviewText(*built.package), text) && !Has(text, "SauloB"), kPreview, where);
  }
}

void RunTests() {
  struct Test {
    void (*run)();
    std::initializer_list<const char*> checks;
  };
  for (const Test& test : {Test{KnownSessions, {kKnown}}, {LauncherSessions, {kLauncherOnly}}, {CrowdedFolder, {kCrowd}},
                           {RunningLog, {kRunning}}, {ManualChoice, {kManual}}, {DumpOfItsLog, {kDump}},
                           {ShortenedReport, {kRefusal, kPreview}}}) {
    if (Needs(g_case, test.checks)) test.run();
  }
}

}  // namespace

int main(int argc, char** argv) {
  NoCrashDialogs();
  const std::string option = argc > 1 ? argv[1] : "";
  for (const auto& known : kDefects) {
    if (option == std::string("--defect=") + known.name) g_case = &known;
  }
  if (argc > 2 || (argc == 2 && !g_case)) {
    std::printf("usage: %s [--defect=<name>], where <name> is one of:\n", argv[0]);
    for (const auto& known : kDefects) std::printf("  %s\n", known.name);
    return 2;
  }
  FailIfStuck(std::chrono::seconds(100));
  if (!REX_LOGGER().console.Set(rex::SettingLayer::kTitle, false)) return SetupFailed("the console sink");
  RegisterSettingAliases(rex::GetSettingsRegistry());
  if (!rex::GetSettingsRegistry().Register(Settings())) return SetupFailed("the settings");
  int baseline_failures = 0;
  RunTests();
  if (g_case) {
    baseline_failures = g_failures;
    g_defect = g_case->name;
    g_defective = true;
    if (baseline_failures == 0) RunTests();
  }
  std::printf("the log of a bug report: %d checks, %d failures\n", g_checks, g_failures);
  return Verdict(g_case, baseline_failures);
}
