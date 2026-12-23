// The ReXGlue console overlay (Backtick) is not in the game; file logging and crash reports stay.
// Source and documentation checks only; nothing is started.
// Run: ssf2t_console_removed_tests

#include <cstdio>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>

#include "sdk_source.h"

namespace {

namespace fs = std::filesystem;

int g_failures = 0;
int g_checks = 0;

void Check(bool condition, const char* what) {
  ++g_checks;
  if (condition) return;
  std::printf("FAIL %s\n", what);
  ++g_failures;
}

std::string ReadText(const fs::path& path) {
  return ssf2t::test::ReadUnixText(path);
}

bool Has(const std::string& text, const std::string& needle) { return text.find(needle) != std::string::npos; }

fs::path Root() { return fs::path(SSF2T_SOURCE_DIR); }

std::vector<fs::path> Files(const char* folder, std::initializer_list<const char*> extensions) {
  std::vector<fs::path> files;
  for (const auto& entry : fs::recursive_directory_iterator(Root() / folder)) {
    if (!entry.is_regular_file()) continue;
    for (const char* extension : extensions) {
      if (entry.path().extension() == extension) files.push_back(entry.path());
    }
  }
  return files;
}

std::string Between(const std::string& text, const char* begin, const char* end) {
  const size_t start = text.find(begin);
  if (start == std::string::npos) return {};
  const size_t stop = text.find(end, start);
  return stop == std::string::npos ? std::string() : text.substr(start, stop - start);
}

// ReXGlue registers the console, settings and debug overlays, and their keys, only when a program adds them.
void TestNoSdkOverlayIsAdded() {
  std::printf("the program adds none of the SDK's overlays\n");
  for (const fs::path& path : Files("src", {".cpp", ".h"})) {
    const std::string text = ReadText(path);
    const std::string name = path.filename().string();
    Check(!Has(text, "AddOverlays") && !Has(text, "OverlayConfig"), (name + ": adds no SDK overlay").c_str());
    Check(!Has(text, "ui.bind"), (name + ": binds no SDK overlay key").c_str());
  }
}

void TestNoApplicationConsole() {
  std::printf("no application listener or configuration opens a console\n");
  for (const fs::path& path : Files("src", {".cpp", ".h"})) {
    const std::string text = ReadText(path);
    const std::string name = path.filename().string();
    Check(!Has(text, "bind_console"), (name + ": no bind_console").c_str());
    Check(!Has(text, "ConsoleDialog") && !Has(text, "console_overlay"), (name + ": no console dialog").c_str());
    Check(!Has(text, "ShowConsole") && !Has(text, "ToggleConsole") && !Has(text, "console_enabled"),
          (name + ": no console toggle").c_str());
    Check(!Has(text, "VirtualKey::kOem3"), (name + ": no listener on the Backtick key").c_str());
  }
  const std::string toml = ReadText(Root() / "config/ssf2t_hd_remix.toml");
  Check(!Has(toml, "bind_console") && !Has(toml, "console"), "the shipped configuration names no console");
}

void TestBacktickIsNotReserved() {
  std::printf("Backtick is no longer reserved\n");
  const std::string keybinds = ReadText(Root() / "src/keybinds.h");
  const std::string reserved = Between(keybinds, "inline bool KeyboardBindingIsReserved(", "\n}");
  Check(!reserved.empty() && !Has(reserved, "GraveAccent"), "the reserved keys do not include Backtick");
  Check(Has(keybinds, "case ImGuiKey_GraveAccent:\n      return \"Backtick\";") ||
            Has(keybinds, "case ImGuiKey_GraveAccent:\r\n      return \"Backtick\";"),
        "Backtick still has a binding name");
  Check(!Has(keybinds, "Backtick console"), "keybinds.h does not describe a Backtick console");
}

void TestDocumentationDoesNotAdvertiseConsole() {
  std::printf("documentation no longer advertises the console\n");
  for (const fs::path& path : Files("docs", {".md"})) {
    Check(!Has(ReadText(path), "Backtick"), (path.filename().string() + ": no Backtick console").c_str());
  }
  Check(!Has(ReadText(Root() / "README.md"), "Backtick"), "README.md: no Backtick console");
  const std::string achievements = ReadText(Root() / "docs/save-and-achievements.md");
  Check(Has(achievements, "Host keys in use: F2 frame counter, F3 ping display, F7 achievements, F11 window mode."),
        "the host key list names the keys still in use");
}

void TestLoggingRemains() {
  std::printf("file logging and crash reports are untouched\n");
  const std::string app = ReadText(Root() / "src/ssf2t_hd_remix_app.h");
  const std::string open = Between(app, "void OpenSessionLog(", "\n  }\n");
  Check(Has(open, "args_.Get(\"log_file\")"), "the log file is still configured at start");
  Check(Has(open, "IsAppImage(port_folder)"), "the AppImage log file is still configured");
  Check(Has(open, "AttachSessionLog(file)"), "the session log is still opened");
  Check(Has(app, "InstallCrashReports();"), "crash reports are still installed");
  for (const char* file : {"src/session_log.cpp", "src/active_log.cpp", "src/log_filter.cpp", "src/crash_report.cpp",
                           "src/log_path.cpp"}) {
    Check(fs::exists(Root() / file), file);
  }
  Check(Has(ReadText(Root() / "src/active_log.cpp"), "SessionLogFile()"), "the active log is the opened session log");
  Check(Has(ReadText(Root() / "src/ssf2t_hd_remix_app.h"), "REXLOG_WARN"), "the application still logs through REXLOG");
}

void TestSdkHasOneConsolePath() {
  const fs::path sdk = ssf2t::test::SdkSource(Root());
  const std::string registry = sdk.empty() ? std::string() : ReadText(sdk / "src/ui/overlay/overlay_registry.cpp");
  if (registry.empty()) {
    std::printf("note: the SDK source is not on this machine, its console path is not checked\n");
    return;
  }
  std::printf("the SDK creates its console only as an overlay a program adds\n");
  Check(Has(registry, "{\"console\", &BuildStandard<ConsoleOverlayDialog>}"), "the console is a standard overlay");
  const std::string add = Between(registry, "OverlayRegistry::Add(", "\n}\n");
  Check(Has(add, "binds_.Register(entry.name, config.default_key"), "a key is registered only for an added overlay");
  for (const char* file : {"src/app/app.cpp", "src/app/title_app.cpp", "src/ui/ui_system.cpp", "src/ui/ui_module.cpp"}) {
    Check(!Has(ReadText(sdk / file), "\"console\""), (std::string(file) + ": adds no console").c_str());
  }
}

}  // namespace

int main() {
  TestNoSdkOverlayIsAdded();
  TestNoApplicationConsole();
  TestBacktickIsNotReserved();
  TestDocumentationDoesNotAdvertiseConsole();
  TestLoggingRemains();
  TestSdkHasOneConsolePath();
  std::printf("%d checks, %d failures\n", g_checks, g_failures);
  return g_failures == 0 ? 0 : 1;
}
