// Whole starts of the program in processes of their own: the real ReXGlue runtime without a game, the launcher's real
// window host inside OnConfigure on SDL's dummy video driver, and the real recovery file. No window appears.
// Run: ssf2t_launcher_process_tests

#include <chrono>
#include <cstdio>
#include <filesystem>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>

#if !defined(_WIN32)
#include <sys/prctl.h>
#endif

#include <SDL3/SDL.h>
#include <imgui.h>

#include <rex/app/app.h>

#include "launcher_host.h"
#include "launcher_journal.h"
#include "launcher_sdl.h"
#include "launcher_session.h"
#include "process_tree.h"
#include "session_log.h"
#include "title_runtime_support.h"

namespace {

using namespace ssf2t;
using std::chrono::milliseconds;
using test::ProcessTree;
using test::WaitUntil;
using test::WriteText;
namespace fs = std::filesystem;
using Facts = std::map<std::string, long long>;

constexpr milliseconds kHelperLife{60000};
constexpr milliseconds kEndLimit{15000};
constexpr int kDriverCrash = 42;

int g_failures = 0;
int g_checks = 0;

void Check(bool passed, const std::string& what) {
  ++g_checks;
  if (!passed) {
    ++g_failures;
    std::printf("  FAIL %s\n", what.c_str());
  }
}

// ---- One start of the program ------------------------------------------------------------------------------------

struct StartOptions {
  fs::path dir;
  std::string scenario;
  std::string renderer = std::string(kRendererAuto);
  std::string version = "1";
};

// Chooses after a few turns, as a player would.
class ScriptedLauncher final : public LauncherView {
 public:
  ScriptedLauncher(LauncherSession& session, bool play) : session_(session), play_(play) {}

  bool open() const override { return session_.open(); }
  void RequestClose() override { session_.Quit(); }
  void Tick() override {
    if (++ticks_ < 4) return;
    play_ ? session_.Play() : session_.Quit();
  }
  bool Busy() const override { return false; }
  bool PollController(int64_t) override { return false; }
  bool ControllerConnected() const override { return false; }
  void Draw() override { ImGui::GetBackgroundDrawList()->AddText(ImVec2(10, 10), IM_COL32_WHITE, "SSF2T"); }

 private:
  LauncherSession& session_;
  bool play_;
  int ticks_ = 0;
};

class StartedApp final : public test::HeadlessApp {
 public:
  explicit StartedApp(StartOptions options) : HeadlessApp("ssf2t_launcher_process_tests"), options_(std::move(options)) {}

  Facts facts;

 protected:
  rex::Result<void> OnConfigure(rex::SettingsRegistry&) override {
    SDL_SetHint(SDL_HINT_VIDEO_DRIVER, "dummy");
    launcher_sdl::Get().creating = [this](const std::string& renderer) {
      if (!IsAccelerated(renderer)) return;
      if (options_.scenario == "crash") HardExit(kDriverCrash);
      if (options_.scenario == "hang") {
        WriteText(options_.dir / "hanging", "1");
        WaitUntil([this] { return fs::exists(options_.dir / "release"); }, kHelperLife);
      }
    };
    LauncherHostOptions options;
    options.title = "SSF2T";
    options.width = 800;
    options.height = 600;
    options.renderer = options_.renderer;
    options.version = options_.version;
    options.journal = RendererJournalPath(options_.dir, options_.dir);

    LauncherHost host;
    facts["opened"] = host.Open(std::move(options));
    facts["accelerated"] = IsAccelerated(host.renderer());
    ScriptedLauncher launcher(session_, options_.scenario != "quit");
    host.Run(launcher);
    host.Close();
    const launcher_sdl::State& left = launcher_sdl::Get();
    facts["clean"] = left.windows == 0 && left.renderers.empty() && !SDL_WasInit(SDL_INIT_VIDEO) && !ImGui::GetCurrentContext();
    if (session_.choice() != LauncherChoice::kPlay) rex::app::RequestShutdown(0);
    return rex::Ok();
  }

  rex::Result<void> OnInit() override {
    ++facts["game_starts"];
    return rex::Ok();
  }

 private:
  StartOptions options_;
  LauncherSession session_;
};

int RunStart(const StartOptions& options, const fs::path& report) {
  std::thread([] {
    std::this_thread::sleep_for(kHelperLife);
    HardExit(99);
  }).detach();
  StartedApp app(options);
  const bool started = app.Start();
  const int code = app.Shutdown();
  std::string text = "started=" + std::to_string(started) + "\n";
  for (const auto& [name, value] : app.facts) text += name + "=" + std::to_string(value) + "\n";
  WriteText(report, text);
  return code;
}

// ---- The test's side ---------------------------------------------------------------------------------------------

class TestFolder {
 public:
  explicit TestFolder(std::string_view name)
      : path_(fs::temp_directory_path() /
              ("ssf2t_launcher_process_" + std::to_string(CurrentProcessId()) + "_" + std::string(name))) {
    std::error_code ec;
    fs::remove_all(path_, ec);
    fs::create_directories(path_);
  }
  ~TestFolder() {
    std::error_code ec;
    fs::remove_all(path_, ec);
  }
  const fs::path& path() const { return path_; }

 private:
  fs::path path_;
};

class Start {
 public:
  Start(const fs::path& dir, const std::string& scenario, const std::string& renderer = "auto", const std::string& version = "1")
      : report_(dir / ("start_" + std::to_string(++count_) + ".report")),
        tree_({"--dir=" + dir.string(), "--report=" + report_.string(), "--scenario=" + scenario, "--renderer=" + renderer,
               "--version=" + version}) {}

  bool Ends() {
    return WaitUntil([this] { return tree_.Ended().has_value(); }, kEndLimit) &&
           WaitUntil([this] { return tree_.Running() == 0; }, kEndLimit);
  }
  std::optional<int> Code() { return tree_.Ended(); }
  long long Fact(const std::string& name) const {
    const Facts facts = test::ReadFacts(report_);
    const auto found = facts.find(name);
    return found == facts.end() ? -1 : found->second;
  }
  // The launcher came up, was closed whole and the game started once in the same process.
  bool Played() { return Ends() && Code() == 0 && Fact("opened") == 1 && Fact("clean") == 1 && Fact("game_starts") == 1; }

 private:
  static inline int count_ = 0;
  fs::path report_;
  ProcessTree tree_;
};

void TestPlayAndQuit() {
  std::printf("Play and Quit\n");
  const TestFolder folder("play");
  Start play(folder.path(), "play");
  Check(play.Ends(), "Play: the process ends, and nothing it started is left");
  Check(play.Code() == 0 && play.Fact("started") == 1, "Play: with success");
  Check(play.Fact("accelerated") == 1, "Play: the launcher was drawn by the accelerated renderer");
  Check(play.Fact("clean") == 1, "Play: its window, renderer and ImGui context are gone before the game's exist");
  Check(play.Fact("game_starts") == 1, "Play: the game starts once, in the same process");

  Start quit(folder.path(), "quit");
  Check(quit.Ends() && quit.Code() == 0, "Quit: the process ends with success");
  Check(quit.Fact("clean") == 1 && quit.Fact("game_starts") == -1, "Quit: no part of the game starts");
}

void TestCrash() {
  std::printf("a driver that ends the process\n");
  const TestFolder folder("crash");
  Start crash(folder.path(), "crash");
  Check(crash.Ends() && crash.Code() == kDriverCrash, "crash: the first start ends inside the driver");
  for (const char* time : {"next", "third"}) {
    Start start(folder.path(), "play");
    Check(start.Played() && start.Fact("accelerated") == 0, std::string("crash: the ") + time + " start opens with software and plays");
  }
  Start updated(folder.path(), "play", "auto", "2");
  Check(updated.Played() && updated.Fact("accelerated") == 1, "crash: another version tries acceleration again");
#if defined(_WIN32)
  Start again(folder.path(), "crash", "auto", "3");
  Check(again.Ends() && again.Code() == kDriverCrash, "crash: it can happen again");
  Start named(folder.path(), "play", "direct3d11", "3");
  Check(named.Played() && named.Fact("accelerated") == 1, "crash: Direct3D 11 asked for by name is tried");
  Start healed(folder.path(), "play", "auto", "3");
  Check(healed.Played() && healed.Fact("accelerated") == 1, "crash: and used again from then on");
#endif
}

void TestHang() {
  std::printf("a driver that does not return\n");
  const TestFolder folder("hang");
  const fs::path& dir = folder.path();
  {
    Start hanging(dir, "hang");
    Check(WaitUntil([&] { return fs::exists(dir / "hanging"); }, kEndLimit), "hang: the first launcher is inside the driver");
    Start second(dir, "play");
    Check(second.Played() && second.Fact("accelerated") == 0, "hang: a second launcher opens beside it, with software");
    WriteText(dir / "release", "1");
    Check(hanging.Played() && hanging.Fact("accelerated") == 1, "hang: the first one goes on when the driver answers");
    Start next(dir, "play");
    Check(next.Played() && next.Fact("accelerated") == 1, "hang: a start that was only slow is not held against the driver");
  }
  std::error_code ec;
  fs::remove(dir / "hanging", ec);
  fs::remove(dir / "release", ec);
  {
    Start hanging(dir, "hang");
    Check(WaitUntil([&] { return fs::exists(dir / "hanging"); }, kEndLimit), "hang: another start gets stuck");
  }
  Start after(dir, "play");
  Check(after.Played() && after.Fact("accelerated") == 0, "hang: the start after it was ended uses software");
}

}  // namespace

int main(int argc, char** argv) {
  std::map<std::string, std::string> options;
  for (int i = 1; i < argc; ++i) {
    const std::string argument = argv[i];
    const size_t equals = argument.find('=');
    options[argument.substr(0, equals)] = equals == std::string::npos ? "" : argument.substr(equals + 1);
  }
  if (options.contains("--report")) {
    return RunStart({options["--dir"], options["--scenario"], options["--renderer"], options["--version"]}, options["--report"]);
  }
#if !defined(_WIN32)
  prctl(PR_SET_CHILD_SUBREAPER, 1);
#endif
  TestPlayAndQuit();
  TestCrash();
  TestHang();
  std::printf("%d checks, %d failures\n", g_checks, g_failures);
  return g_failures == 0 ? 0 : 1;
}
