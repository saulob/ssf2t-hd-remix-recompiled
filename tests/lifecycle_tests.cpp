// Window-close lifecycle policy: a host window close hard-exits without runtime teardown, while a normal
// guest exit keeps the graceful teardown. The launcher reaches the game only through Play, and a
// controller drives it only while the program is in front. Read from the sources (the calls need the running
// game and a window).
// Run: ssf2t_lifecycle_tests

#include <cstdio>
#include <string>

#include "sdk_source.h"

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
  return ssf2t::test::ReadUnixText(std::string(SSF2T_SRC_DIR) + "/" + name);
}

bool Has(const std::string& text, const char* needle) {
  return text.find(needle) != std::string::npos;
}

int Count(const std::string& text, const char* needle) {
  int count = 0;
  for (size_t at = text.find(needle); at != std::string::npos; at = text.find(needle, at + 1)) {
    ++count;
  }
  return count;
}

std::string Between(const std::string& source, const char* from, const char* to) {
  const size_t start = source.find(from);
  if (start == std::string::npos) {
    return {};
  }
  const size_t end = source.find(to, start + 1);
  return source.substr(start, end == std::string::npos ? std::string::npos : end - start);
}

// The text of the member function that starts at `declaration`, up to its column-2 closing brace.
std::string FunctionBody(const std::string& source, const char* declaration) {
  const size_t start = source.find(declaration);
  if (start == std::string::npos) {
    return {};
  }
  const size_t end = source.find("\n  }\n", start);
  return source.substr(start, end == std::string::npos ? std::string::npos : end - start);
}

void TestHostWindowCloseHardExits() {
  std::printf("host window close hard-exits without runtime teardown\n");
  const std::string app = ReadSource("ssf2t_hd_remix_app.h");
  const std::string event = FunctionBody(app, "void OnUIEvent(");
  CHECK(Has(Between(event, "Type::kClose)", "}"), "OnWindowClose();"));
  CHECK(Has(app, "listener_guard_ = ui.AddEventListener(*this);"));
  const std::string body = FunctionBody(app, "static void OnWindowClose(");
  CHECK(Has(body, "HardExit(0);"));
  CHECK(!Has(body, "TerminateTitle"));
  CHECK(!Has(body, "Unload("));
  CHECK(!Has(body, "Shutdown("));
  CHECK(!Has(body, "DetachWindowHost"));
}

void TestNormalExitKeepsTeardown() {
  std::printf("normal guest exit keeps the graceful teardown\n");
  const std::string app = ReadSource("ssf2t_hd_remix_app.h");
  CHECK(Has(app, "void OnShutdown() override"));
  const std::string body = FunctionBody(app, "void OnShutdown(");
  CHECK(Has(body, "CloseTitleUi();"));
  CHECK(Has(body, "DetachWindowHost();"));
  // The window host's input callback goes before the runtime releases the input system.
  CHECK(Has(Between(ReadSource("window_host.cpp"), "void DetachWindowHost(", "GuestFrameStats GetGuestFrameStats("), "rex::hid::SetInputActivityCallback(nullptr);"));
  const std::string exit = FunctionBody(app, "void OnTitleExit(");
  CHECK(Has(exit, "rex::app::RequestShutdown("));
  CHECK(!Has(exit, "HardExit(") && !Has(exit, "_Exit(") && !Has(exit, "TerminateProcess("));
  CHECK(Has(FunctionBody(app, "void OnTitleUnload("), "CloseTitleUi();") ||
        Has(app, "void OnTitleUnload(rex::kernel::TitleRuntime&) override { CloseTitleUi(); }"));
}

void TestCrashReportsInstalled() {
  std::printf("single-log crash reporting is installed once logging starts\n");
  const std::string app = ReadSource("ssf2t_hd_remix_app.h");
  const std::string configure = FunctionBody(app, "rex::Result<void> OnConfigure(");
  const size_t log = configure.find("OpenSessionLog(port_folder);");
  const size_t crash = configure.find("InstallCrashReports();");
  CHECK(log != std::string::npos && crash != std::string::npos && log < crash);
  CHECK(Count(app, "InstallCrashReports();") == 1);
  CHECK(Has(app, "GetCrashOptions() override { return {.show_dialog = false}; }"));

  const std::string platform = ReadSource("platform.cpp");
  const std::string install = Between(platform, "void InstallCrashReports(", "UiFontFiles FindUiFonts(");
  CHECK(Has(install, "ActiveLogFile()"));
  CHECK(Has(install, "InstallCrashReporting("));
  CHECK(Has(install, "\"Windows crash reporting enabled for current log.\""));
  CHECK(!Has(platform, "trg::InstallCrashReports("));
  CHECK(!Has(platform, "MiniDump"));

  const std::string header = ReadSource("platform.h");
  CHECK(Has(header, "void InstallCrashReports();"));

  const std::string report = ReadSource("crash_report.cpp");
  CHECK(Has(report, "STATUS_HEAP_CORRUPTION"));
  CHECK(Has(report, "SetUnhandledExceptionFilter("));
  CHECK(!Has(report, "MiniDump"));
}

void TestSessionLogFinalizationWiring() {
  std::printf("clean-session log deletion is wired to the normal and hard exits\n");
  const std::string app = ReadSource("ssf2t_hd_remix_app.h");
  CHECK(Has(FunctionBody(app, "rex::Result<void> OnConfigure("), "InstallSessionLogCleanup();"));

  const std::string closing = FunctionBody(app, "static void OnWindowClose(");
  CHECK(Has(closing, "DiscardSessionLogBeforeHardExit();"));
  CHECK(Has(closing, "HardExit(0);"));
  CHECK(!Has(closing, "FinalizeSessionLog"));
  CHECK(!Has(FunctionBody(app, "void OnShutdown("), "FinalizeSessionLog();"));
  CHECK(Has(FunctionBody(app, "void OnRelease("), "FinalizeSessionLog();"));

  const std::string session = ReadSource("session_log.cpp");
  CHECK(Has(session, "ActiveLogFile()"));
  CHECK(Has(session, "DetailedLoggingEnabled()"));
  CHECK(Has(session, "CRASH REPORT"));
  CHECK(Has(session, "std::atexit("));
  CHECK(Has(session, "CloseLogFile()"));
  CHECK(Has(session, "std::filesystem::remove("));
}

void TestOneDumpWriter() {
  std::printf("no separate crash text is written, and one source alone writes a small minidump on Windows\n");
  for (const char* source : {"platform.cpp", "crash_report.cpp", "ssf2t_hd_remix_app.h"}) {
    const std::string text = ReadSource(source);
    CHECK(!Has(text, "MiniDump"));
    CHECK(!Has(text, "crash-"));
    CHECK(!Has(text, ".dmp"));
  }
  CHECK(Count(ReadSource("ssf2t_hd_remix_app.h"), "TidyCrashDumps(ActiveLogFile().parent_path());") == 1);

  const std::string writer = ReadSource("crash_dump_writer.cpp");
  CHECK(Has(writer, "#if defined(_WIN32)"));
  CHECK(Has(writer, "MiniDumpFilterMemory") && Has(writer, "MiniDumpFilterModulePaths"));
  for (const char* memory : {"MiniDumpWithFullMemory |", "MiniDumpWithFullMemory)", "MiniDumpWithDataSegs", "MiniDumpWithPrivateReadWriteMemory",
                             "MiniDumpWithIndirectlyReferencedMemory", "MiniDumpWithProcessThreadData", "MiniDumpWithHandleData"}) {
    CHECK(!Has(writer, memory));
  }
}

void TestIntentionalExitsWriteNoCrashBlock() {
  std::printf("window close and normal shutdown never write a crash block\n");
  const std::string app = ReadSource("ssf2t_hd_remix_app.h");
  const std::string closing = FunctionBody(app, "static void OnWindowClose(");
  CHECK(Has(closing, "HardExit(0);"));
  CHECK(!Has(closing, "CrashReport"));
  const std::string shutdown = FunctionBody(app, "void OnShutdown(");
  CHECK(!Has(shutdown, "CrashReport"));
}

void TestOnlyPlayStartsTheGame() {
  std::printf("only an explicit Play resumes the runtime; the updater cannot\n");
  const std::string app = ReadSource("ssf2t_hd_remix_app.h");
  CHECK(Count(app, "LaunchTitle()") == 1);
  CHECK(Count(app, "launcher_.Play();") == 1);
  CHECK(Has(Between(app, "callbacks.play =", "callbacks.guest_changed ="), "launcher_.Play();"));
  const std::string session = FunctionBody(app, "void RunSession(");
  const size_t gate = session.find("if (launcher_.choice() != LauncherChoice::kPlay) {");
  CHECK(gate != std::string::npos && gate < session.find("LaunchTitle()"));

  const std::string launcher = ReadSource("launcher.cpp");
  CHECK(Count(launcher, "cb_.play") == 1);
  CHECK(Has(FunctionBody(launcher, "void StartGame("), "Finish(cb_.play);"));
  CHECK(Count(launcher, "StartGame();") == 1);
  CHECK(Has(Between(launcher, "if (starting_ && SecondsNow() - play_started_ >=", "}"), "StartGame();"));
  CHECK(Count(launcher, "starting_ = true;") == 1);
  CHECK(Has(FunctionBody(launcher, "void RequestPlay("), "starting_ = true;"));
  CHECK(Count(launcher, "RequestPlay();") == 1);
  CHECK(Has(Between(launcher, "case trg::Result::kPlay:", "break;"), "RequestPlay();"));

  const std::string updater = Between(launcher, "void ReleaseUpdater(", "void* WindowHandle()");
  CHECK(!updater.empty());
  for (const char* start : {"cb_.play", "RequestPlay", "StartGame", "starting_"}) {
    CHECK(!Has(updater, start));
  }
  CHECK(Has(FunctionBody(launcher, "void RestartToUpdate("), "Finish(cb_.quit);"));
}

// ssf2t_launcher_lifecycle_tests runs these calls in real processes; here only the app is seen to use them.
void TestRestartEndsTheLauncher() {
  std::printf("a restart ends the launcher process through the runtime's own shutdown\n");
  const std::string app = ReadSource("ssf2t_hd_remix_app.h");
  CHECK(Has(Between(app, "callbacks.restart =", "callbacks.quit ="), "launcher_.Restart([this] { return RestartForGame(); })"));
  const std::string restart = FunctionBody(app, "bool RestartForGame(");
  CHECK(Has(restart, "RelaunchSelf(L\"--ssf2t_skip_launcher=true\")"));
  CHECK(Has(restart, "LimitShutdown(kRestartShutdownLimit);"));
  CHECK(!Has(restart, "HardExit("));
  const std::string entry = FunctionBody(app, "static int Main(");
  const size_t session = entry.find("app.RunSession();");
  CHECK(session != std::string::npos && session < entry.find("app.Shutdown();"));

  // std::_Exit can leave the process running on Windows, so nothing but HardExit calls it.
  for (const char* source : {"ssf2t_hd_remix_app.h", "launcher.cpp", "platform.cpp", "relaunch.cpp"}) {
    CHECK(!Has(ReadSource(source), "_Exit("));
  }
  CHECK(Count(ReadSource("session_log.cpp"), "_Exit(") == 1);
}

void TestLauncherAchievementsRuntimeOnlyFromItsPage() {
  std::printf("the launcher builds its achievements runtime only on the Achievements page\n");
  const std::string launcher = ReadSource("launcher.cpp");
  CHECK(Count(launcher, "std::make_unique<LauncherAchievements>(") == 1);
  CHECK(Has(FunctionBody(launcher, "void PageAchievements("), "std::make_unique<LauncherAchievements>("));
}

void TestControllerIgnoredInBackground() {
  std::printf("a controller drives the launcher and overlays only while the program is in front, or in a local session\n");
  const std::string gamepad = ReadSource("imgui_gamepad.cpp");
  const std::string foreground = Between(gamepad, "bool ProgramInForeground()", "}  // namespace");
  CHECK(Has(foreground, "GetForegroundWindow()"));
  CHECK(Has(foreground, "GetCurrentProcessId()"));

  const std::string update = Between(gamepad, "void ImGuiGamepad::Update(", "void ImGuiGamepad::Release(");
  const size_t gate = update.find(
      "if (!ProgramInForeground() && !local_session::NavigatesInBackground(local_session::Current())) {");
  const size_t feed = update.find("io.AddKeyEvent(kButtons[i].key");
  CHECK(feed != std::string::npos);
  CHECK(gate < feed);
  const std::string ignored = gate < feed ? update.substr(gate, feed - gate) : std::string();
  CHECK(Has(ignored, "down = {};"));
  CHECK(Has(ignored, "amount = {};"));
}

}  // namespace

int main() {
  TestHostWindowCloseHardExits();
  TestNormalExitKeepsTeardown();
  TestCrashReportsInstalled();
  TestSessionLogFinalizationWiring();
  TestOneDumpWriter();
  TestIntentionalExitsWriteNoCrashBlock();
  TestOnlyPlayStartsTheGame();
  TestRestartEndsTheLauncher();
  TestLauncherAchievementsRuntimeOnlyFromItsPage();
  TestControllerIgnoredInBackground();
  std::printf("%d checks, %d failures\n", g_checks, g_failures);
  return g_failures == 0 ? 0 : 1;
}
