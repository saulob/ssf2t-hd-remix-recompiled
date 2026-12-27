// Play as the program has it: one start for any number of commands, a launcher that stays when nothing started, the
// player's folder free again, and the place of the launcher in the app's start.

#include <chrono>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <string_view>

#include "launcher_scenarios.h"
#include "launcher_session.h"
#include "online/instance.h"

namespace ssf2t::test {
namespace {

namespace fs = std::filesystem;
using launcher_scenarios::Result;

std::string Source(const char* name) {
  fs::path file = fs::path(SSF2T_FLOW_DIR) / name;
  if (!fs::exists(file)) file = fs::path(SSF2T_SOURCE_DIR) / "src" / name;
  std::ifstream in(file, std::ios::binary);
  std::string text{std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
  std::erase(text, '\r');
  return text;
}

bool Has(const std::string& text, std::string_view part) { return text.find(part) != std::string::npos; }

// From the function's name to the brace that closes it.
std::string Body(const std::string& text, std::string_view name) {
  const size_t start = text.find(name);
  size_t at = start == std::string::npos ? start : text.find('{', text.find(')', start));
  if (at == std::string::npos) return {};
  int depth = 0;
  for (size_t end = at; end < text.size(); ++end) {
    depth += text[end] == '{' ? 1 : text[end] == '}' ? -1 : 0;
    if (depth == 0) return text.substr(at, end - at);
  }
  return {};
}

bool InOrder(const std::string& text, std::initializer_list<std::string_view> parts) {
  size_t at = 0;
  for (const std::string_view part : parts) {
    at = text.find(part, at);
    if (at == std::string::npos) return false;
    at += part.size();
  }
  return true;
}

void RepeatedPlay(Result& result) {
  int games = 0;
  LauncherSession session;
  const auto start = [&games] {
    ++games;
    return true;
  };
  session.Restart(start);
  session.Restart(start);
  result.Check(games == 1, "repeated Play starts one game");
  LauncherSession played;
  played.Play();
  played.Quit();
  result.Check(played.choice() == LauncherChoice::kPlay && !played.open(), "the first choice stands");
}

void RefusedStart(Result& result) {
  LauncherSession session;
  const bool started = session.Restart([] { return false; });
  result.Check(!started, "a game that did not start is noticed");
  result.Check(session.open(), "the launcher stays open when the game did not start");
}

void FolderReleased(Result& result) {
  const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
  const fs::path folder = fs::temp_directory_path() / ("ssf2t_launcher_session_" + std::to_string(stamp));
  bool held = false;
  {
    const auto first = online::InstanceLock::TryAcquire(folder);
    held = first && !online::InstanceLock::TryAcquire(folder);
  }
  result.Check(held, "one instance at a time holds the player's folder");
  result.Check(online::InstanceLock::TryAcquire(folder) != nullptr, "the next one finds it free");
  std::error_code ec;
  fs::remove_all(folder, ec);
}

void OwnRenderer(Result& result) {
  const std::string app = Source("ssf2t_hd_remix_app.h");
  const std::string configure = Body(app, "rex::Result<void> OnConfigure(");
  result.Check(InOrder(configure, {"ReadLauncherArguments(", "ShowLauncher(arguments.renderer);", "ApplyWindow("}),
               "the launcher runs while no window, renderer or audio of the game exists");
  result.Check(InOrder(configure, {"show_launcher_ = ", "} else {", "ApplyStartupSettings();"}),
               "the game's graphics driver is not asked for its cards before the launcher");
  const std::string launcher = Source("launcher.cpp");
  const size_t cards = launcher.find("ListGraphicsAdapters()");
  result.Check(launcher.find("ListGraphicsAdapters()", cards + 1) == std::string::npos &&
                   Has(Body(launcher, "void PageGraphics("), "ListGraphicsAdapters()"),
               "only the Graphics page asks for them");
  result.Check(InOrder(Body(launcher, "std::optional<std::string> RunLauncher("), {"LauncherHost host;", "host.Open(", "host.Run(", "host.Close();"}),
               "it has a window of its own and closes it");
  bool heavy = false;
  for (const char* source : {"launcher.cpp", "launcher.h", "launcher_host.cpp", "launcher_host.h"}) {
    const std::string text = Source(source);
    for (const char* part : {"GetGraphics(", "AddDialog(", "GetUI(", "rex/gpu", "d3d12.h", "vulkan"}) heavy = heavy || Has(text, part);
  }
  result.Check(!heavy, "and uses none of the game's renderer");
}

void PlayFlow(Result& result) {
  const std::string app = Source("ssf2t_hd_remix_app.h");
  const std::string configure = Body(app, "rex::Result<void> OnConfigure(");
  result.Check(InOrder(configure, {"launcher_.choice() != LauncherChoice::kPlay", "rex::app::RequestShutdown(", "return rex::Ok();",
                                   "game_settings_.Apply();", "ApplyWindow("}),
               "Quit ends the program; Play applies the settings before the game's window opens");
  result.Check(InOrder(Body(app, "void RunSession("), {"if (returning_) {", "return;", "LauncherChoice::kPlay", "StartTitle(", "ReturnToLauncher();"}),
               "a game that did not load brings the launcher back");
  result.Check(Has(Body(app, "void ReportGameGraphicsFailure("), "ReturnToLauncher();"), "and so do graphics that did not start");
  const std::string back = Body(Source("unsafe_menus_end.h"), "inline bool OpenLauncherAgain(");
  result.Check(Has(app, "return OpenLauncherAgain(returning_, kRestartShutdownLimit);") &&
                   InOrder(back, {"if (returning) {", "RelaunchSelf(L\"--launcher\")", "LimitShutdown("}) && !Has(back, "HardExit("),
               "once, in a new process, with an orderly end of this one");
}

void Fullscreen(Result& result) {
  const std::string launcher = Source("launcher.cpp");
  result.Check(Has(launcher, "ImGui::IsKeyPressed(ImGuiKey_F11, false)") && Has(launcher, "host_.SetFullscreen("),
               "F11 switches the launcher's own window");
  result.Check(Has(launcher, "io.ClearInputKeys();"), "keys pressed after Play do not reach the pages");
}

constexpr launcher_scenarios::Scenario kScenarios[] = {
    {"repeated_play", RepeatedPlay}, {"refused_start", RefusedStart}, {"folder_released", FolderReleased},
    {"own_renderer", OwnRenderer},   {"play_flow", PlayFlow},         {"fullscreen", Fullscreen},
};

}  // namespace

std::span<const launcher_scenarios::Scenario> Scenarios() { return kScenarios; }

}  // namespace ssf2t::test
