// Detailed logging: the setting value and fallback, the Minimal filter's classification and its
// effect on the rotating log file, and the session-log lifecycle that keeps a crash log but discards
// a normal-session log when Detailed logging is off. Run: ssf2t_log_filter_tests

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <regex>
#include <set>
#include <sstream>
#include <string>
#include <string_view>

#include <rex/logging/logger.h>
#include <rex/settings_registry.h>

#include "active_log.h"
#include "crash_report.h"
#include "log_filter.h"
#include "log_path.h"
#include "platform.h"
#include "port_settings.h"
#include "relaunch.h"
#include "session_log.h"
#include "setting_access.h"

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <shellapi.h>
#endif

namespace {

int g_failures = 0;
int g_checks = 0;

#define CHECK(cond)                                                 \
  do {                                                              \
    ++g_checks;                                                     \
    if (!(cond)) {                                                  \
      ++g_failures;                                                 \
      std::printf("  FAIL %s:%d  %s\n", __FILE__, __LINE__, #cond); \
    }                                                               \
  } while (0)

std::string ReadSource(const char* name) {
  std::ifstream in(std::string(SSF2T_SRC_DIR) + "/" + name, std::ios::binary);
  std::ostringstream text;
  text << in.rdbuf();
  return text.str();
}

bool Has(const std::string& text, const char* needle) {
  return text.find(needle) != std::string::npos;
}

int CountOf(const std::string& text, const char* needle) {
  int count = 0;
  for (size_t at = text.find(needle); at != std::string::npos; at = text.find(needle, at + 1)) {
    ++count;
  }
  return count;
}

std::string ReadText(const std::filesystem::path& file) {
  std::ifstream in(file, std::ios::binary);
  return std::string(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
}

void WriteText(const std::filesystem::path& file, const std::string& text) {
  std::ofstream out(file, std::ios::binary | std::ios::trunc);
  out << text;
}

void FlushLog() { REX_LOGGER().Flush(); }

void SetDetailedLogging(bool enabled) {
  CHECK(ssf2t::Settings().detailed_logging.Set(rex::SettingLayer::kRuntime, enabled).has_value());
  ssf2t::ApplyDetailedLogging();
}

void TestClassification() {
  std::printf("Minimal mode keeps failures and first-line diagnostics\n");
  constexpr rex::log::Level debug = rex::log::Level::kDebug;
  constexpr rex::log::Level err = rex::log::Level::kError;
  constexpr rex::log::Level info = rex::log::Level::kInfo;
  constexpr rex::log::Level trace = rex::log::Level::kTrace;
  constexpr rex::log::Level warn = rex::log::Level::kWarn;

  CHECK(!ssf2t::ShouldLogInMinimalMode(info, "core", "Launcher shown"));
  CHECK(!ssf2t::ShouldLogInMinimalMode(info, "core", "Scheduling: high priority"));
  CHECK(!ssf2t::ShouldLogInMinimalMode(info, "core", "Initializing shader storage for title 58410A18..."));
  CHECK(!ssf2t::ShouldLogInMinimalMode(info, "gpu", "GPU wait for idle = 00000000"));
  CHECK(!ssf2t::ShouldLogInMinimalMode(info, "krnl", "Function table initialized for module: code=..."));
  CHECK(!ssf2t::ShouldLogInMinimalMode(debug, "core", "RexApp starting"));
  CHECK(!ssf2t::ShouldLogInMinimalMode(trace, "core", "per-instruction detail"));

  CHECK(ssf2t::ShouldLogInMinimalMode(warn, "core", "Window opened on another display"));
  CHECK(ssf2t::ShouldLogInMinimalMode(err, "gpu", "Failed to create a Direct3D 12 device"));
  CHECK(ssf2t::ShouldLogInMinimalMode(rex::log::Level::kCritical, "core", "fatal"));

  CHECK(ssf2t::ShouldLogInMinimalMode(info, "core", "Super Street Fighter II Turbo HD Remix port 0.6.1"));
  CHECK(ssf2t::ShouldLogInMinimalMode(info, "core", "Build: RelWithDebInfo x86-64 | ReXGlue SDK 0.16.0"));
  CHECK(ssf2t::ShouldLogInMinimalMode(info, "core", "User data: portable path selected"));
  CHECK(ssf2t::ShouldLogInMinimalMode(info, "core", "Player settings: settings.toml"));
  CHECK(ssf2t::ShouldLogInMinimalMode(info, "core", "Game files: valid (default.xex, size 12955648, CRC32 3DF903B9)"));
  CHECK(ssf2t::ShouldLogInMinimalMode(info, "core", "online_match ended reason=player last_error=none service=online"));
  CHECK(!ssf2t::ShouldLogInMinimalMode(info, "core", "online_match find_match selected guest=base013"));
  CHECK(ssf2t::ShouldLogInMinimalMode(info, "core", "Purchase screens: removed from the 6 menu flows guest=base013"));
  CHECK(ssf2t::ShouldLogInMinimalMode(info, "core", "Title Update removed: yes"));
  CHECK(ssf2t::ShouldLogInMinimalMode(info, "core", "network smoothing row removed=true reason=the port's rollback sets its own delay guest=base013"));
  CHECK(ssf2t::ShouldLogInMinimalMode(info, "core", "File picker: using the launcher's own picker"));
  CHECK(ssf2t::ShouldLogInMinimalMode(info, "core", "Launcher Display: Display mode=Windowed"));
  CHECK(ssf2t::ShouldLogInMinimalMode(info, "core", "Launcher Gameplay: Skip intro=Off"));
  CHECK(ssf2t::ShouldLogInMinimalMode(info, "core", "Launcher Graphics: Graphics card=Automatic"));
  CHECK(ssf2t::ShouldLogInMinimalMode(info, "core", "Runtime configuration:"));
  CHECK(ssf2t::ShouldLogInMinimalMode(info, "core", "Runtime build: rexglue-v0.16.1-win-amd64-Release@20261228_1000"));
  CHECK(ssf2t::ShouldLogInMinimalMode(info, "core", "Runtime OS: Windows 11"));
  CHECK(ssf2t::ShouldLogInMinimalMode(info, "core", "Runtime CPU: Test CPU"));
  CHECK(ssf2t::ShouldLogInMinimalMode(info, "core", "Runtime GPU: selected=Automatic | resolved=Test GPU"));
  CHECK(ssf2t::ShouldLogInMinimalMode(info, "core", "Runtime display: 1920x1080"));
  CHECK(ssf2t::ShouldLogInMinimalMode(info, "core", "Runtime game: title_id=58410A18"));
  CHECK(ssf2t::ShouldLogInMinimalMode(info, "core", "Runtime game sha256: ABCDEF"));
  CHECK(ssf2t::ShouldLogInMinimalMode(info, "core", "Runtime timing: simulation=60Hz"));
  CHECK(ssf2t::ShouldLogInMinimalMode(info, "core", "Runtime renderer: render=100% 1280x720"));
  CHECK(ssf2t::ShouldLogInMinimalMode(info, "core", "Runtime input: keyboard_mode=On"));
  CHECK(ssf2t::ShouldLogInMinimalMode(info, "core", "Graphics card: Test GPU (adapter 0)"));
  CHECK(ssf2t::ShouldLogInMinimalMode(info, "core", "Internal render resolution: 75% 960x540 -> 1280x720"));
  CHECK(ssf2t::ShouldLogInMinimalMode(info, "gpu", "DXGI adapter: Test GPU (vendor 0x1002, device 0x1234)"));
  CHECK(ssf2t::ShouldLogInMinimalMode(info, "ui", "Swap chain: 1920x1080 | buffers=3 | present=flip discard | vsync=off"));
  CHECK(ssf2t::ShouldLogInMinimalMode(err, "gpu", "GPU device lost: operation=present | error=0x887A0006 DXGI_ERROR_DEVICE_HUNG"));
  CHECK(ssf2t::ShouldLogInMinimalMode(info, "core", "Vulkan device: Test GPU (type DiscreteGpu)"));
  CHECK(ssf2t::ShouldLogInMinimalMode(info, "core", "SDL video driver: windows"));
  CHECK(ssf2t::ShouldLogInMinimalMode(info, "apu", "Audio output: backend=wasapi | requested=6 | opened=2"));
  CHECK(ssf2t::ShouldLogInMinimalMode(info, "core", "Windows crash reporting enabled for current log."));
  CHECK(ssf2t::ShouldLogInMinimalMode(info, "core", "Execution complete: clean exit, uptime 00:00:12"));
  CHECK(ssf2t::ShouldLogInMinimalMode(info, "core", "Window closing, shutting down..."));
  CHECK(ssf2t::ShouldLogInMinimalMode(info, "core", "Launcher closed"));
  CHECK(ssf2t::ShouldLogInMinimalMode(info, "core", "Restart: process 1234 started in 12 ms"));
  CHECK(ssf2t::ShouldLogInMinimalMode(info, "core", "Process 1234 continues process 1200, which ended after 40 ms"));
  CHECK(ssf2t::ShouldLogInMinimalMode(info, "core", "Startup: loading the game took 1200 ms"));
}

void TestSettingValue(const std::filesystem::path& dir) {
  std::printf("setting default, persistence and malformed fallback\n");
  const std::filesystem::path file = dir / "settings.toml";

  CHECK(ssf2t::Settings().detailed_logging.Reset().has_value());
  CHECK(ssf2t::SettingText("detailed_logging") == "true");
  CHECK(ssf2t::DetailedLoggingEnabled());

  WriteText(file, "detailed_logging = false\n");
  ssf2t::LoadSettingsFile(file, rex::SettingLayer::kFile);
  CHECK(ssf2t::SettingText("detailed_logging") == "false");
  CHECK(!ssf2t::DetailedLoggingEnabled());

  WriteText(file, "detailed_logging = true\n");
  ssf2t::LoadSettingsFile(file, rex::SettingLayer::kFile);
  CHECK(ssf2t::SettingText("detailed_logging") == "true");
  CHECK(ssf2t::DetailedLoggingEnabled());

  CHECK(ssf2t::Settings().detailed_logging.Reset().has_value());
  WriteText(file, "# no detailed_logging here\nwindow_width = 1280\n");
  ssf2t::LoadSettingsFile(file, rex::SettingLayer::kFile);
  CHECK(ssf2t::SettingText("detailed_logging") == "true");
  CHECK(ssf2t::DetailedLoggingEnabled());

  CHECK(ssf2t::Settings().detailed_logging.Reset().has_value());
  WriteText(file, "detailed_logging = \"garbage\"\n");
  ssf2t::LoadSettingsFile(file, rex::SettingLayer::kFile);
  CHECK(ssf2t::SettingText("detailed_logging") == "true");
  CHECK(ssf2t::DetailedLoggingEnabled());

  CHECK(ssf2t::Settings().detailed_logging.Reset().has_value());
  WriteText(file, "detailed_logging = 1\n");
  ssf2t::LoadSettingsFile(file, rex::SettingLayer::kFile);
  CHECK(ssf2t::SettingText("detailed_logging") == "true");
  CHECK(ssf2t::DetailedLoggingEnabled());
}

// Before the game launches the runtime is not active yet, and the port must still win over the player's file.
void TestRuntimeWriteBeatsThePlayersFile(const std::filesystem::path& dir) {
  std::printf("runtime writes beat the player's file before launch\n");
  const std::filesystem::path file = dir / "layers.toml";
  WriteText(file, "detailed_logging = true\n");
  ssf2t::LoadSettingsFile(file, rex::SettingLayer::kFile);
  CHECK(ssf2t::Settings().detailed_logging.Set(rex::SettingLayer::kRuntime, false).has_value());
  CHECK(!ssf2t::DetailedLoggingEnabled());
  CHECK(ssf2t::Settings().detailed_logging.Reset().has_value());

  const std::regex write(R"((?:Settings\(\)|settings)\.(\w+)\.Set\(([^,)]*))");
  std::set<std::string> written;
  for (const auto& entry : std::filesystem::recursive_directory_iterator(SSF2T_SRC_DIR)) {
    if (!entry.is_regular_file()) continue;
    const std::string text = ReadText(entry.path());
    for (std::sregex_iterator it(text.begin(), text.end(), write), end; it != end; ++it) {
      written.insert((*it)[1].str());
      const std::string layer = (*it)[2].str();
      const bool named = layer.starts_with("rex::SettingLayer::") || layer == "layer" || layer == "kLayer";
      if (!named) std::printf("no setting layer: %s: %s\n", entry.path().filename().string().c_str(), it->str().c_str());
      CHECK(named);
    }
  }
  for (const char* setting : {"detailed_logging", "fullscreen", "online_ping_display", "show_frame_counter", "skip_launcher", "title"}) {
    if (!written.contains(setting)) std::printf("the scan missed the write of %s\n", setting);
    CHECK(written.contains(setting));
  }
}

void TestCrashReportIndependent() {
  std::printf("CRASH REPORT formatting does not depend on the setting\n");
  ssf2t::CrashReport report;
  report.time = {2026, 10, 19, 12, 0, 0, 0};
  report.code = 0xC0000005u;
  report.address = 0x00007FF6A1B2C3D4ull;
  report.thread_id = 7;
  report.process_id = 9;
  report.architecture = "x86-64";
  report.game_version = "0.6.1";

  char detailed[8192];
  const size_t detailed_length = ssf2t::FormatCrashReport(report, detailed, sizeof(detailed));

  SetDetailedLogging(false);
  char minimal[8192];
  const size_t minimal_length = ssf2t::FormatCrashReport(report, minimal, sizeof(minimal));
  CHECK(detailed_length == minimal_length);
  CHECK(std::string(detailed, detailed_length) == std::string(minimal, minimal_length));
  CHECK(Has(std::string(detailed, detailed_length), "CRASH REPORT\n"));
  CHECK(Has(std::string(detailed, detailed_length), "Exception code: 0xC0000005 (ACCESS_VIOLATION)"));
  CHECK(Has(std::string(detailed, detailed_length), "Thread ID: 7"));
}

// One logging session: content filtering, then the session-log outcome when Detailed logging is
// on (retained) and off (the exact active log is discarded, a decoy is left alone).
void TestSessionLifecycle(const std::filesystem::path& dir) {
  std::printf("Detailed retains the session log, Minimal discards only the active log\n");
  SetDetailedLogging(true);
  CHECK(ssf2t::AttachSessionLog(ssf2t::NextLogFile(dir, "ssf2t_session_test")));
  REXLOG_INFO("Super Street Fighter II Turbo HD Remix port 0.6.1 (x86-64, Direct3D 12, ReXGlue SDK 0.16.0)");
  FlushLog();

  const std::filesystem::path active = ssf2t::ActiveLogFile();
  CHECK(!active.empty());
  CHECK(std::filesystem::exists(active));

  SetDetailedLogging(true);
  CHECK(!ssf2t::MinimalLogFilterInstalled());
  REXLOG_INFO("launcher detailed segment");
  FlushLog();
  CHECK(ssf2t::ActiveLogFile() == active);

  SetDetailedLogging(false);
  CHECK(ssf2t::MinimalLogFilterInstalled());
  REXLOG_INFO("launcher minimal segment");
  REXLOG_INFO("Windows crash reporting enabled for current log.");
  REXLOG_INFO("ordinary detailed chatter two");

  // Play starts the game without replacing the session's log.
  CHECK(!ssf2t::AttachSessionLog(dir / "ssf2t_hd_remix_901.log"));
  CHECK(ssf2t::ActiveLogFile() == active);
  REXLOG_INFO("game minimal segment");
  REXLOG_WARN("a warning survives");
  REXLOG_ERROR("an error survives");
  REXLOG_INFO("Graphics card: Test GPU (adapter 0)");
  REXLOG_INFO("Internal render resolution: 75% 960x540 -> 1280x720");

  SetDetailedLogging(true);
  CHECK(!ssf2t::MinimalLogFilterInstalled());
  REXLOG_INFO("game detailed segment");
  REXLOG_INFO("ordinary detailed chatter one");
  REXLOG_INFO("Execution complete elsewhere");
  REXLOG_INFO("Execution complete: clean exit, uptime 00:00:01");
  FlushLog();

  CHECK(ssf2t::ActiveLogFile() == active);
  const std::string log = ReadText(active);
  CHECK(Has(log, "launcher detailed segment"));
  CHECK(!Has(log, "launcher minimal segment"));
  CHECK(Has(log, "game detailed segment"));
  CHECK(!Has(log, "game minimal segment"));
  CHECK(Has(log, "ordinary detailed chatter one"));
  CHECK(!Has(log, "ordinary detailed chatter two"));
  CHECK(CountOf(log, "Execution complete") == 2);
  CHECK(Has(log, "Execution complete elsewhere"));
  CHECK(Has(log, "Execution complete: clean exit, uptime 00:00:01"));
  CHECK(Has(log, "a warning survives"));
  CHECK(Has(log, "an error survives"));
  CHECK(Has(log, "Windows crash reporting enabled for current log."));
  CHECK(Has(log, "Graphics card: Test GPU"));
  CHECK(Has(log, "Internal render resolution:"));

  // Detailed on at exit: the same unified log is kept.
  SetDetailedLogging(true);
  ssf2t::FinalizeSessionLog();
  CHECK(std::filesystem::exists(active));

  // Detailed off at exit: a clean finalization removes exactly the active log, never the decoy.
  const std::filesystem::path decoy = dir / "ssf2t_hd_remix_900.log";
  WriteText(decoy, "decoy\n");
  SetDetailedLogging(false);
  ssf2t::FinalizeSessionLog();
  CHECK(!std::filesystem::exists(active));
  CHECK(std::filesystem::exists(decoy));
  CHECK(!ssf2t::MinimalLogFilterInstalled());
  CHECK(ssf2t::ActiveLogFile().empty());
}

void TestHardExitDiscard(const std::filesystem::path& dir) {
  std::printf("a window close discards a Minimal log without shutting logging down\n");
  const std::filesystem::path closed = dir / "ssf2t_hd_remix_801.log";
  const std::filesystem::path crashed = dir / "ssf2t_hd_remix_802.log";
  const std::filesystem::path next = dir / "ssf2t_hd_remix_803.log";
  const std::filesystem::path previous = dir / "ssf2t_hd_remix_804.log";
  const std::filesystem::path unrelated = dir / "notes.log";
  WriteText(closed, "normal session\n");
  WriteText(crashed, "run started\nCRASH REPORT\n");
  WriteText(next, "next session\n");
  WriteText(previous, "previous session\n");
  WriteText(unrelated, "unrelated\n");
  SetDetailedLogging(false);

  CHECK(ssf2t::AttachSessionLog(closed));
  ssf2t::DiscardSessionLogBeforeHardExit();
  CHECK(ssf2t::AttachSessionLog(crashed));
  ssf2t::DiscardSessionLogBeforeHardExit();
  CHECK(ssf2t::CloseLogFile());
  CHECK(std::filesystem::exists(crashed));
  CHECK(!std::filesystem::exists(crashed.string() + ".discard"));
  CHECK(!std::filesystem::exists(closed));
  CHECK(!std::filesystem::exists(closed.string() + ".discard"));

  const std::filesystem::path marked = dir / "ssf2t_hd_remix_805.log";
  WriteText(marked, "marked by an older build\n");
  WriteText(marked.string() + ".discard", "");
  WriteText(next.string() + ".discard", "");
  WriteText(unrelated.string() + ".discard", "");

  CHECK(ssf2t::AttachSessionLog(next));
  ssf2t::RemoveDiscardedSessionLogs();
  CHECK(!std::filesystem::exists(marked));
  CHECK(!std::filesystem::exists(marked.string() + ".discard"));
  CHECK(std::filesystem::exists(crashed));
  CHECK(std::filesystem::exists(next));
  CHECK(std::filesystem::exists(previous));
  CHECK(std::filesystem::exists(unrelated));
  CHECK(!std::filesystem::exists(next.string() + ".discard"));
  CHECK(ssf2t::CloseLogFile());

  SetDetailedLogging(true);
  WriteText(closed, "normal session\n");
  CHECK(ssf2t::AttachSessionLog(closed));
  ssf2t::DiscardSessionLogBeforeHardExit();
  CHECK(std::filesystem::exists(closed));
  CHECK(!std::filesystem::exists(closed.string() + ".discard"));
  CHECK(ssf2t::CloseLogFile());
}

void TestMissingAndRepeatedFinalization() {
  std::printf("a missing active log and a repeated finalization are harmless\n");
  SetDetailedLogging(false);
  CHECK(ssf2t::ActiveLogFile().empty());
  ssf2t::FinalizeSessionLog();
  ssf2t::FinalizeSessionLog();
  CHECK(ssf2t::ActiveLogFile().empty());
}

#if defined(_WIN32)

std::wstring SelfPath() {
  wchar_t path[MAX_PATH] = L"";
  GetModuleFileNameW(nullptr, path, MAX_PATH);
  return path;
}

DWORD RunChild(const std::wstring& arguments) {
  std::wstring command = L"\"" + SelfPath() + L"\" " + arguments;
  STARTUPINFOW startup{};
  startup.cb = sizeof(startup);
  PROCESS_INFORMATION process{};
  if (!CreateProcessW(nullptr, command.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr, nullptr, &startup,
                      &process)) {
    std::printf("  FAIL could not start child (%lu)\n", GetLastError());
    return 0xFFFFFFFFu;
  }
  DWORD exit_code = 0xFFFFFFFFu;
  if (WaitForSingleObject(process.hProcess, 30000) == WAIT_TIMEOUT) {
    TerminateProcess(process.hProcess, exit_code);
    std::printf("  FAIL the child did not exit\n");
  } else {
    GetExitCodeProcess(process.hProcess, &exit_code);
  }
  CloseHandle(process.hThread);
  CloseHandle(process.hProcess);
  return exit_code;
}

bool StartChild(const std::wstring& arguments) {
  std::wstring command = L"\"" + SelfPath() + L"\" " + arguments;
  STARTUPINFOW startup{};
  startup.cb = sizeof(startup);
  PROCESS_INFORMATION process{};
  if (!CreateProcessW(nullptr, command.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr, nullptr, &startup,
                      &process)) {
    return false;
  }
  CloseHandle(process.hThread);
  CloseHandle(process.hProcess);
  return true;
}

bool AnyFile(const std::filesystem::path& dir, const char* prefix, const char* extension) {
  std::error_code ec;
  for (const std::filesystem::directory_entry& entry : std::filesystem::directory_iterator(dir, ec)) {
    if (!entry.is_regular_file()) {
      continue;
    }
    const std::string name = entry.path().filename().string();
    if (name.starts_with(prefix) && entry.path().extension() == extension) {
      return true;
    }
  }
  return false;
}

std::filesystem::path OnlyLog(const std::filesystem::path& dir) {
  std::error_code ec;
  for (const std::filesystem::directory_entry& entry : std::filesystem::directory_iterator(dir, ec)) {
    if (entry.is_regular_file() && entry.path().extension() == ".log") {
      return entry.path();
    }
  }
  return {};
}

int CountFiles(const std::filesystem::path& dir, const char* extension) {
  int count = 0;
  std::error_code ec;
  for (const std::filesystem::directory_entry& entry : std::filesystem::directory_iterator(dir, ec)) {
    if (entry.is_regular_file() && entry.path().extension() == extension) {
      ++count;
    }
  }
  return count;
}

int CountLogs(const std::filesystem::path& dir) { return CountFiles(dir, ".log"); }

void TestInheritedSessionValidation(const std::filesystem::path& root) {
  std::printf("an inherited session log is accepted only from an allowed folder and name\n");
  const std::filesystem::path allowed = root / "inherited_allowed";
  const std::filesystem::path elsewhere = root / "inherited_elsewhere";
  std::filesystem::create_directories(allowed);
  std::filesystem::create_directories(elsewhere);
  WriteText(allowed / "ssf2t_hd_remix_042.log", "session\n");
  WriteText(elsewhere / "ssf2t_hd_remix_043.log", "session\n");
  WriteText(allowed / "other_044.log", "session\n");

  const auto inherit = [](const std::filesystem::path& file) {
    SetEnvironmentVariableW(L"SSF2T_SESSION_LOG", file.wstring().c_str());
    SetEnvironmentVariableW(L"SSF2T_SESSION_PARENT", L"0");
  };

  inherit(allowed / "ssf2t_hd_remix_042.log");
  const auto accepted = ssf2t::TakeInheritedSessionLog({allowed});
  CHECK(accepted.has_value());
  CHECK(accepted && *accepted == allowed / "ssf2t_hd_remix_042.log");

  inherit(elsewhere / "ssf2t_hd_remix_043.log");
  CHECK(!ssf2t::TakeInheritedSessionLog({allowed}).has_value());

  inherit(allowed / "other_044.log");
  CHECK(!ssf2t::TakeInheritedSessionLog({allowed}).has_value());

  SetEnvironmentVariableW(L"SSF2T_SESSION_LOG", L"");
  CHECK(!ssf2t::TakeInheritedSessionLog({allowed}).has_value());
}

bool WaitForLogText(const std::filesystem::path& dir, const char* needle) {
  for (int attempt = 0; attempt < 500; ++attempt) {
    const std::filesystem::path log = OnlyLog(dir);
    if (!log.empty() && Has(ReadText(log), needle)) {
      return true;
    }
    Sleep(20);
  }
  return false;
}

int RunChildMode(const std::wstring& mode, const std::filesystem::path& dir) {
  if (mode == L"handoff-child") {
    const auto inherited = ssf2t::TakeInheritedSessionLog({dir});
    if (!inherited) {
      return 3;
    }
    if (!ssf2t::AttachSessionLog(*inherited)) {
      return 4;
    }
    ssf2t::InstallSessionLogCleanup();
    SetDetailedLogging(true);
    REXLOG_INFO("game detailed segment");
    return 0;
  }

  if (!ssf2t::AttachSessionLog(ssf2t::NextLogFile(dir, "ssf2t_hd_remix"))) {
    return 4;
  }
  ssf2t::InstallSessionLogCleanup();

  const bool transition = mode.starts_with(L"transition-");
  if (!transition) {
    SetDetailedLogging(false);
    REXLOG_INFO("Super Street Fighter II Turbo HD Remix port 0.6.1 (x86-64, Direct3D 12, ReXGlue SDK 0.16.0)");
    REXLOG_WARN("pre-crash warning");
    REXLOG_INFO("Graphics card: Test GPU (adapter 0)");
  }

  if (mode == L"clean") {
    return 0;
  }
  if (mode == L"handoff-parent") {
    SetDetailedLogging(true);
    REXLOG_INFO("launcher detailed segment");
    ssf2t::BeginSessionLogHandoff();
    if (!StartChild(L"--child handoff-child \"" + dir.wstring() + L"\"")) {
      ssf2t::CancelSessionLogHandoff();
      return 2;
    }
    return 0;
  }
  if (mode == L"relaunch") {
    SetDetailedLogging(false);
    const auto child = ssf2t::RelaunchSelf(L"--relaunched");
    return child && *child != ssf2t::CurrentProcessId() ? 0 : 2;
  }
  if (mode == L"relaunch-refused") {
    SetDetailedLogging(false);
    // Longer than Windows accepts for a command line.
    if (ssf2t::RelaunchSelf(std::wstring(200000, L'x'))) return 2;
    wchar_t inherited[4];
    return GetEnvironmentVariableW(L"SSF2T_SESSION_LOG", inherited, 4) == 0 ? 0 : 3;
  }
  if (mode == L"hard-exit") {
    ssf2t::PrepareHardExit();
    std::_Exit(0);
  }
  if (mode == L"window-close" || mode == L"window-close-held") {
    HANDLE held = INVALID_HANDLE_VALUE;
    if (mode == L"window-close-held") {
      held = CreateFileW(ssf2t::ActiveLogFile().c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr,
                         OPEN_EXISTING, 0, nullptr);
    }
    ssf2t::DiscardSessionLogBeforeHardExit();
    REXLOG_WARN("straggler warning after window close");
    FlushLog();
    std::_Exit(0);
  }
  if (mode == L"straggler") {
    ssf2t::PrepareHardExit();
    REXLOG_WARN("straggler warning after hard exit preparation");
    FlushLog();
    std::_Exit(0);
  }
  if (mode == L"delete-fail") {
    const std::filesystem::path active = ssf2t::ActiveLogFile();
    const HANDLE held = CreateFileW(active.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr,
                                    OPEN_EXISTING, 0, nullptr);
    ssf2t::FinalizeSessionLog();
    if (held != INVALID_HANDLE_VALUE) {
      CloseHandle(held);
    }
    return 0;
  }
  if (mode == L"transition-on-off") {
    SetDetailedLogging(true);
    REXLOG_INFO("launcher detailed segment");
    SetDetailedLogging(false);
    REXLOG_INFO("game minimal segment");
    REXLOG_INFO("Windows crash reporting enabled for current log.");
    REXLOG_WARN("game warning kept");
    return 0;
  }
  if (mode == L"transition-off-on") {
    SetDetailedLogging(false);
    REXLOG_INFO("launcher minimal segment");
    REXLOG_INFO("Super Street Fighter II Turbo HD Remix port 0.6.1 (x86-64, Direct3D 12, ReXGlue SDK 0.16.0)");
    SetDetailedLogging(true);
    REXLOG_INFO("game detailed segment");
    return 0;
  }
  if (mode == L"transition-on-off-on") {
    SetDetailedLogging(true);
    REXLOG_INFO("launcher detailed segment");
    SetDetailedLogging(false);
    REXLOG_INFO("game minimal segment");
    SetDetailedLogging(true);
    REXLOG_INFO("game detailed segment");
    return 0;
  }
  if (mode == L"transition-off-on-off") {
    SetDetailedLogging(false);
    REXLOG_INFO("Super Street Fighter II Turbo HD Remix port 0.6.1 (x86-64, Direct3D 12, ReXGlue SDK 0.16.0)");
    SetDetailedLogging(true);
    REXLOG_INFO("game detailed segment");
    SetDetailedLogging(false);
    REXLOG_INFO("game minimal segment");
    return 0;
  }
  if (mode == L"crash" || mode == L"crash-transition") {
    if (mode == L"crash-transition") {
      SetDetailedLogging(true);
      REXLOG_INFO("launcher detailed segment");
      SetDetailedLogging(false);
      REXLOG_INFO("game minimal segment");
      REXLOG_INFO("Windows crash reporting enabled for current log.");
    }
    std::error_code ec;
    const std::filesystem::path active = ssf2t::ActiveLogFile();
    const std::filesystem::path absolute = std::filesystem::absolute(active, ec);
    ssf2t::InstallCrashReporting(ssf2t::Utf8(ec ? active : absolute).c_str());
    FlushLog();
    RaiseException(0xC0000374u, 0, 0, nullptr);
  }
  return 0;
}

void TestChildProcesses(const std::filesystem::path& root) {
  std::printf("clean, hard-exit, failed-delete and crash children\n");

  const std::filesystem::path clean = root / "child_clean";
  std::filesystem::create_directories(clean);
  CHECK(RunChild(L"--child clean \"" + clean.wstring() + L"\"") == 0);
  CHECK(!AnyFile(clean, "", ".log"));

  const std::filesystem::path hard_exit = root / "child_hard_exit";
  std::filesystem::create_directories(hard_exit);
  CHECK(RunChild(L"--child hard-exit \"" + hard_exit.wstring() + L"\"") == 0);
  CHECK(Has(ReadText(OnlyLog(hard_exit)), "pre-crash warning"));

  const std::filesystem::path straggler = root / "child_straggler";
  std::filesystem::create_directories(straggler);
  CHECK(RunChild(L"--child straggler \"" + straggler.wstring() + L"\"") == 0);
  CHECK(Has(ReadText(OnlyLog(straggler)), "straggler warning after hard exit preparation"));

  const std::filesystem::path window_close = root / "child_window_close";
  std::filesystem::create_directories(window_close);
  const std::filesystem::path previous_log = window_close / "ssf2t_hd_remix_900.log";
  const std::filesystem::path unrelated = window_close / "notes.txt";
  WriteText(previous_log, "previous session\n");
  WriteText(unrelated, "unrelated\n");
  for (int cycle = 0; cycle < 3; ++cycle) {
    CHECK(RunChild(L"--child window-close " + std::wstring(L"\"") + window_close.wstring() + L"\"") == 0);
    CHECK(CountLogs(window_close) == 1);
    CHECK(!AnyFile(window_close, "", ".discard"));
  }
  CHECK(std::filesystem::exists(previous_log));
  CHECK(std::filesystem::exists(unrelated));

  const std::filesystem::path window_close_held = root / "child_window_close_held";
  std::filesystem::create_directories(window_close_held);
  CHECK(RunChild(L"--child window-close-held \"" + window_close_held.wstring() + L"\"") == 0);
  CHECK(AnyFile(window_close_held, "", ".log"));
  CHECK(AnyFile(window_close_held, "", ".discard"));

  const std::filesystem::path delete_fail = root / "child_delete_fail";
  std::filesystem::create_directories(delete_fail);
  CHECK(RunChild(L"--child delete-fail \"" + delete_fail.wstring() + L"\"") == 0);
  CHECK(AnyFile(delete_fail, "", ".log"));

  const std::filesystem::path crash = root / "child_crash";
  std::filesystem::create_directories(crash);
  CHECK(RunChild(L"--child crash \"" + crash.wstring() + L"\"") == 0xC0000374u);
  const std::filesystem::path log = OnlyLog(crash);
  CHECK(!log.empty());
  CHECK(CountLogs(crash) == 1);
  CHECK(!AnyFile(crash, "crash-", ".log"));
  const std::string text = log.empty() ? std::string() : ReadText(log);
  CHECK(Has(text, "Super Street Fighter II Turbo HD Remix port 0.6.1"));
  CHECK(Has(text, "Graphics card: Test GPU"));
  CHECK(Has(text, "pre-crash warning"));
  CHECK(Has(text, "CRASH REPORT"));
  CHECK(Has(text, "Exception code: 0xC0000374 (STATUS_HEAP_CORRUPTION)"));
  CHECK(!AnyFile(crash, "crash-", ".txt"));
  CHECK(CountFiles(crash, ".dmp") == 1 && AnyFile(crash, log.stem().string().c_str(), ".dmp"));

  const std::filesystem::path on_off = root / "child_on_off";
  std::filesystem::create_directories(on_off);
  CHECK(RunChild(L"--child transition-on-off \"" + on_off.wstring() + L"\"") == 0);
  CHECK(!AnyFile(on_off, "", ".log"));

  const std::filesystem::path off_on = root / "child_off_on";
  std::filesystem::create_directories(off_on);
  CHECK(RunChild(L"--child transition-off-on \"" + off_on.wstring() + L"\"") == 0);
  const std::filesystem::path off_on_log = OnlyLog(off_on);
  CHECK(!off_on_log.empty());
  const std::string off_on_text = off_on_log.empty() ? std::string() : ReadText(off_on_log);
  CHECK(Has(off_on_text, "Super Street Fighter II Turbo HD Remix port 0.6.1"));
  CHECK(Has(off_on_text, "game detailed segment"));
  CHECK(!Has(off_on_text, "launcher minimal segment"));

  const std::filesystem::path on_off_on = root / "child_on_off_on";
  std::filesystem::create_directories(on_off_on);
  CHECK(RunChild(L"--child transition-on-off-on \"" + on_off_on.wstring() + L"\"") == 0);
  const std::filesystem::path on_off_on_log = OnlyLog(on_off_on);
  CHECK(!on_off_on_log.empty());
  const std::string on_off_on_text = on_off_on_log.empty() ? std::string() : ReadText(on_off_on_log);
  CHECK(Has(on_off_on_text, "launcher detailed segment"));
  CHECK(Has(on_off_on_text, "game detailed segment"));
  CHECK(!Has(on_off_on_text, "game minimal segment"));

  const std::filesystem::path off_on_off = root / "child_off_on_off";
  std::filesystem::create_directories(off_on_off);
  CHECK(RunChild(L"--child transition-off-on-off \"" + off_on_off.wstring() + L"\"") == 0);
  CHECK(!AnyFile(off_on_off, "", ".log"));

  const std::filesystem::path crash_transition = root / "child_crash_transition";
  std::filesystem::create_directories(crash_transition);
  CHECK(RunChild(L"--child crash-transition \"" + crash_transition.wstring() + L"\"") == 0xC0000374u);
  const std::filesystem::path crash_transition_log = OnlyLog(crash_transition);
  CHECK(!crash_transition_log.empty());
  const std::string crash_transition_text =
      crash_transition_log.empty() ? std::string() : ReadText(crash_transition_log);
  CHECK(Has(crash_transition_text, "launcher detailed segment"));
  CHECK(!Has(crash_transition_text, "game minimal segment"));
  CHECK(Has(crash_transition_text, "Windows crash reporting enabled for current log."));
  CHECK(Has(crash_transition_text, "CRASH REPORT"));
  CHECK(!AnyFile(crash_transition, "crash-", ".txt"));
  CHECK(CountFiles(crash_transition, ".dmp") == 1 &&
        AnyFile(crash_transition, crash_transition_log.stem().string().c_str(), ".dmp"));

  const std::filesystem::path handoff = root / "child_handoff";
  std::filesystem::create_directories(handoff);
  CHECK(RunChild(L"--child handoff-parent \"" + handoff.wstring() + L"\"") == 0);
  CHECK(WaitForLogText(handoff, "game detailed segment"));
  const std::filesystem::path handoff_log = OnlyLog(handoff);
  CHECK(!handoff_log.empty());
  CHECK(CountLogs(handoff) == 1);
  const std::string handoff_text = handoff_log.empty() ? std::string() : ReadText(handoff_log);
  CHECK(Has(handoff_text, "launcher detailed segment"));
  CHECK(Has(handoff_text, "game detailed segment"));
  CHECK(Has(handoff_log.filename().string(), "ssf2t_hd_remix_"));

  // With Detailed logging off the parent deletes its own log, unless the process it started took it over.
  const std::filesystem::path relaunch = root / "child_relaunch";
  std::filesystem::create_directories(relaunch);
  CHECK(RunChild(L"--child relaunch \"" + relaunch.wstring() + L"\"") == 0);
  CHECK(WaitForLogText(relaunch, "game detailed segment"));
  CHECK(CountLogs(relaunch) == 1);
  CHECK(Has(ReadText(OnlyLog(relaunch)), "pre-crash warning"));

  const std::filesystem::path relaunch_refused = root / "child_relaunch_refused";
  std::filesystem::create_directories(relaunch_refused);
  CHECK(RunChild(L"--child relaunch-refused \"" + relaunch_refused.wstring() + L"\"") == 0);
  CHECK(!AnyFile(relaunch_refused, "", ".log"));

  std::error_code ec;
  std::filesystem::remove_all(relaunch, ec);
  std::filesystem::remove_all(relaunch_refused, ec);
  std::filesystem::remove_all(root / "child_clean", ec);
  std::filesystem::remove_all(root / "child_hard_exit", ec);
  std::filesystem::remove_all(root / "child_delete_fail", ec);
  std::filesystem::remove_all(root / "child_crash", ec);
  std::filesystem::remove_all(root / "child_on_off", ec);
  std::filesystem::remove_all(root / "child_off_on", ec);
  std::filesystem::remove_all(root / "child_on_off_on", ec);
  std::filesystem::remove_all(root / "child_off_on_off", ec);
  std::filesystem::remove_all(root / "child_crash_transition", ec);
  std::filesystem::remove_all(root / "child_handoff", ec);
}

#endif

void TestWiring() {
  std::printf("setting, About page and lifecycle wiring\n");
  const std::string filter = ReadSource("log_filter.cpp");
  CHECK(Has(ReadSource("port_settings.h"), "REX_SETTING(bool, detailed_logging, true"));
  CHECK(Has(ReadSource("setting_names.h"), "{\"detailed_logging\", \"ssf2t.detailed_logging\"}"));
  CHECK(Has(filter, "kMaxLogBytes = 100ull * 1024 * 1024"));
  CHECK(Has(filter, "Windows crash reporting enabled for current log."));
  CHECK(Has(filter, "Super Street Fighter II Turbo HD Remix port "));

  const std::string settings = ReadSource("settings.cpp");
  CHECK(Has(settings, "      \"detailed_logging\",\n") || Has(settings, "      \"detailed_logging\",\r\n"));

  const std::string launcher = ReadSource("launcher.cpp");
  CHECK(Has(launcher, "ui.Heading(\"Diagnostics\")"));
  CHECK(Has(launcher, "ui.Toggle(\"Detailed logging\""));
  CHECK(Has(launcher, "Keeps logs for normal sessions. Crash diagnostics are always preserved."));
  CHECK(Has(launcher, "\"detailed_logging\", true"));
  CHECK(!Has(launcher, "ImGui::Checkbox(\"##detailed_logging\""));

  const std::string session = ReadSource("session_log.cpp");
  CHECK(Has(session, "ActiveLogFile()"));
  CHECK(Has(session, "DetailedLoggingEnabled()"));
  CHECK(Has(session, "CRASH REPORT"));
  CHECK(Has(session, "CloseLogFile()"));
  CHECK(Has(session, "SSF2T_SESSION_LOG"));
  CHECK(Has(session, "BeginSessionLogHandoff"));
  CHECK(Has(session, "TakeInheritedSessionLog"));
  CHECK(!Has(session, "remove_all"));

  const std::string diagnostics = ReadSource("diagnostics.cpp");
  CHECK(Has(diagnostics, "Runtime configuration:"));
  CHECK(Has(diagnostics, "Launcher Display:"));
  CHECK(Has(diagnostics, "Launcher Gameplay:"));
  CHECK(Has(diagnostics, "Launcher Graphics:"));
  CHECK(Has(diagnostics, "Runtime GPU: selected="));
  CHECK(Has(diagnostics, "Execution complete: clean exit, uptime "));
  // The log ends with one line about the exit: the bare one the old SDK wrote must not come back.
  CHECK(!Has(ReadSource("ssf2t_hd_remix_app.h"), "Execution complete"));

  const std::string app = ReadSource("ssf2t_hd_remix_app.h");
  CHECK(Has(app, "ApplyDetailedLogging();"));
  CHECK(Has(app, "InstallSessionLogCleanup();"));
  CHECK(Has(app, "HardExit(0);"));
  CHECK(Has(app, "DiscardSessionLogBeforeHardExit();"));
  CHECK(Has(app, "RemoveDiscardedSessionLogs();"));
  CHECK(Has(app, "TakeInheritedSessionLog({"));
  CHECK(Has(app, "OnTitleLaunch(rex::kernel::TitleRuntime& title) override"));
  CHECK(Has(app, "LogStartupDiagnostics("));
  CHECK(Has(app, "FormatCleanExit("));
  CHECK(Has(app, "Restart: launcher window destroyed"));
  CHECK(Has(launcher, "Launcher closed"));
  CHECK(Has(filter, "Execution complete: clean exit"));
  CHECK(Has(app, "args_.Get(\"log_file\")"));
  CHECK(Has(app, "AttachSessionLog(file)"));
  CHECK(Has(app, "LoadPlayerSettings("));
  CHECK(Has(app, "REX_LOGGER().file.SetText(rex::SettingLayer::kRuntime, \"false\")"));
  CHECK(!Has(app, "CloseLogFile("));
  CHECK(!Has(app, "crash-"));
  CHECK(!Has(app, ".dmp"));
  CHECK(!Has(app, "MiniDump"));

  const std::string relaunch = ReadSource("relaunch.cpp");
  CHECK(Has(relaunch, "BeginSessionLogHandoff();"));
  CHECK(Has(relaunch, "CancelSessionLogHandoff();"));
  CHECK(!Has(ReadSource("platform.cpp"), "SessionLogHandoff("));
  CHECK(!Has(ReadSource("launcher_achievements.cpp"), "AttachSessionLog("));
  CHECK(Has(launcher, "Settings().detailed_logging.Set("));
  CHECK(Has(launcher, "ApplyDetailedLogging();"));
}

}  // namespace

int main() {
  if (!rex::GetSettingsRegistry().Register(ssf2t::Settings())) {
    std::printf("the port settings could not be registered\n");
    return 1;
  }
#if defined(_WIN32)
  int wide_argc = 0;
  LPWSTR* wide_argv = CommandLineToArgvW(GetCommandLineW(), &wide_argc);
  if (wide_argv != nullptr && wide_argc >= 4 && std::wstring_view(wide_argv[1]) == L"--child") {
    const bool relaunched = std::wstring_view(wide_argv[wide_argc - 1]) == L"--relaunched";
    const std::wstring mode = relaunched ? L"handoff-child" : wide_argv[2];
    const std::filesystem::path dir = wide_argv[3];
    LocalFree(wide_argv);
    return RunChildMode(mode, dir);
  }
  if (wide_argv != nullptr) {
    LocalFree(wide_argv);
  }
#endif

  std::error_code ec;
  const std::filesystem::path dir =
      std::filesystem::temp_directory_path(ec) / "ssf2t_log_filter_tests";
  std::filesystem::remove_all(dir, ec);
  std::filesystem::create_directories(dir, ec);

  TestClassification();
  TestSettingValue(dir);
  TestRuntimeWriteBeatsThePlayersFile(dir);
  TestCrashReportIndependent();
  TestSessionLifecycle(dir);
  TestHardExitDiscard(dir);
  TestMissingAndRepeatedFinalization();
#if defined(_WIN32)
  TestInheritedSessionValidation(dir);
  TestChildProcesses(dir);
#endif
  TestWiring();

  std::filesystem::remove_all(dir, ec);
  std::printf("%d checks, %d failures\n", g_checks, g_failures);
  return g_failures == 0 ? 0 : 1;
}
