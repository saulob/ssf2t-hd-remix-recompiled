// The life of the launcher process around Play, with the port's own relaunch, session log and instance lock and the real
// ReXGlue runtime, headless. This program starts itself again: once as the launcher, which starts it once more as the
// game with the port's own code.
// Run: ssf2t_launcher_lifecycle_tests [--defect=old-exit|waits-for-game|game-dies]

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iterator>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <csignal>
#include <spawn.h>
#include <sys/prctl.h>
#include <sys/wait.h>
#include <unistd.h>
extern char** environ;
#endif

#include <rex/gpu/graphics_system.h>
#include <rex/hid/input_system.h>
#include <rex/logging/log_category.h>
#include <rex/logging/logger.h>
#include <rex/ui/ui_system.h>

#include "launcher_session.h"
#include "log_filter.h"
#include "log_path.h"
#include "online/instance.h"
#include "port_settings.h"
#include "relaunch.h"
#include "session_log.h"
#include "setting_access.h"
#include "title_runtime_support.h"

namespace {

using Clock = std::chrono::steady_clock;
using std::chrono::milliseconds;
namespace fs = std::filesystem;

constexpr wchar_t kSkipLauncher[] = L"--ssf2t_skip_launcher=true";
constexpr milliseconds kHelperLife{60000};
constexpr milliseconds kEndLimit{10000};
constexpr milliseconds kHangProof{3000};
constexpr milliseconds kWaitLimit{5000};
constexpr int kGameDiesCode = 42;

int g_failures = 0;
int g_checks = 0;

void Check(bool passed, const std::string& what) {
  ++g_checks;
  if (!passed) {
    ++g_failures;
    std::printf("  FAIL %s\n", what.c_str());
  }
}

long long Since(Clock::time_point start) {
  return std::chrono::duration_cast<milliseconds>(Clock::now() - start).count();
}

bool WaitUntil(const std::function<bool()>& done, milliseconds limit) {
  const auto end = Clock::now() + limit;
  while (!done()) {
    if (Clock::now() >= end) return done();
    std::this_thread::sleep_for(milliseconds(10));
  }
  return true;
}

std::string ReadText(const fs::path& file) {
  std::ifstream in(file, std::ios::binary);
  return {std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
}

// Written under another name first, so a reader never sees half of it.
void WriteText(const fs::path& file, const std::string& text) {
  fs::path partial = file;
  partial += ".part";
  std::ofstream(partial, std::ios::binary) << text;
  fs::rename(partial, file);
}

std::vector<fs::path> FilesWith(const fs::path& dir, std::string_view extension) {
  std::vector<fs::path> files;
  for (const auto& entry : fs::directory_iterator(dir)) {
    if (entry.path().extension() == extension) files.push_back(entry.path());
  }
  return files;
}

// ---- The helper processes ----------------------------------------------------------------------------------------

// A helper never outlives its test, even when the test itself is killed.
void LimitHelperLife() {
  std::thread([] {
    std::this_thread::sleep_for(kHelperLife);
    ssf2t::HardExit(99);
  }).detach();
}

bool OpenLog(const fs::path& file) {
  return ssf2t::Settings().detailed_logging.Set(rex::SettingLayer::kRuntime, true).has_value() &&
         ssf2t::AttachSessionLog(file);
}

int RunGame(const fs::path& dir, std::string_view scenario) {
  const auto start = Clock::now();
  const std::optional<fs::path> inherited = ssf2t::TakeInheritedSessionLog({dir});
  const long long waited = Since(start);
  if (!OpenLog(inherited.value_or(ssf2t::NextLogFile(dir, "ssf2t_hd_remix")))) return 4;
  REXLOG_INFO("game running");
  const bool owns_user_folder = ssf2t::online::InstanceLock::TryAcquire(dir) != nullptr;
  const std::string pid = std::to_string(ssf2t::CurrentProcessId());
  WriteText(dir / (pid + ".game"), "waited=" + std::to_string(waited) + "\ninherited=" +
                                       (inherited ? "1" : "0") + "\nlock=" + (owns_user_folder ? "1" : "0") + "\n");
  if (scenario == "game-dies") {
    WaitUntil([&] { return fs::exists(dir / "watched"); }, kHelperLife);
    ssf2t::HardExit(kGameDiesCode);
  }
  if (!WaitUntil([&] { return fs::exists(dir / "stop"); }, kHelperLife)) return 5;
  REXLOG_INFO("game ended");
  ssf2t::PrepareHardExit();
  WriteText(dir / (pid + ".ended"), "1");
  return 0;
}

// The runtime with its real present thread, which is what a launcher process has to end.
class LauncherApp final : public ssf2t::test::HeadlessApp {
 public:
  explicit LauncherApp(bool stalls) : HeadlessApp("ssf2t_launcher_lifecycle_tests"), stalls_(stalls) {}
  rex::ui::IUISystem& ui() { return GetUI(); }

 protected:
  rex::AppSysRequirements GetRequirements() const override {
    rex::AppSysRequirements needs;
    needs.graphics_family = rex::GraphicsFamily::kXenos;
    return needs;
  }
  rex::Result<void> OnConfigure(rex::SettingsRegistry&) override {
    REX_TRY_VOID(GetInput().GetSettings().drivers.SetText(rex::SettingLayer::kTitle, "none"));
    return GetGraphics().GetSettings().driver.SetText(rex::SettingLayer::kTitle, "null");
  }
  void OnShutdown() override {
    if (stalls_) std::this_thread::sleep_for(kHelperLife);
  }

 private:
  bool stalls_;
};

void WaitForEnd(ssf2t::ProcessId pid) {
#if defined(_WIN32)
  if (const HANDLE process = OpenProcess(SYNCHRONIZE, FALSE, pid)) {
    WaitForSingleObject(process, INFINITE);
    CloseHandle(process);
  }
#else
  waitpid(pid_t(pid), nullptr, 0);
#endif
}

int RunLauncher(const fs::path& dir, std::string_view scenario) {
  if (!OpenLog(ssf2t::NextLogFile(dir, "ssf2t_hd_remix"))) return 4;
  LauncherApp app(scenario == "stalled-shutdown");
  if (!app.Start()) return 6;
  const auto lock = ssf2t::online::InstanceLock::TryAcquire(dir);
  if (!lock) return 7;
  REXLOG_INFO("launcher running");

  ssf2t::LauncherSession session;
  ssf2t::ProcessId game = 0;
  const auto start_game = [&] {
    const std::optional<ssf2t::ProcessId> pid = ssf2t::RelaunchSelf(kSkipLauncher);
    game = pid.value_or(0);
    return pid.has_value();
  };
  // Longer than any system accepts for a command line.
  const auto start_impossible = [] { return ssf2t::RelaunchSelf(std::wstring(200000, L'x')).has_value(); };

  app.ui().PostTask([&] {
    if (scenario == "close") ssf2t::HardExit(0);
    if (scenario == "refused") {
      const bool refused = !session.Restart(start_impossible) && session.open();
      WriteText(dir / "refused", refused ? "1" : "0");
      app.ui().PostTask([&] { session.Restart(start_game); });
      return;
    }
    session.Restart(start_game);
    if (scenario == "repeated-play") {
      session.Restart(start_game);
      session.Play();
    }
    if (scenario == "stalled-shutdown") ssf2t::LimitShutdown(milliseconds(500));
    if (scenario == "hard-exit") ssf2t::HardExit(0);
    if (scenario == "old-exit") {
      ssf2t::PrepareHardExit();
      std::_Exit(0);
    }
  });
  while (session.open() && app.RunFrame()) {
  }
  if (session.choice() != ssf2t::LauncherChoice::kRestart) return 8;
  const int code = app.Shutdown();
  REXLOG_INFO("launcher ended");
  if (scenario == "waits-for-game") WaitForEnd(game);
  return code;
}

// ---- The test's side ---------------------------------------------------------------------------------------------

// A helper process and everything it starts. All of them end with this object.
class ProcessTree {
 public:
  explicit ProcessTree(const std::vector<std::string>& arguments) {
#if defined(_WIN32)
    job_ = CreateJobObjectW(nullptr, nullptr);
    JOBOBJECT_EXTENDED_LIMIT_INFORMATION limits{};
    limits.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
    SetInformationJobObject(job_, JobObjectExtendedLimitInformation, &limits, sizeof(limits));
    wchar_t exe[MAX_PATH];
    GetModuleFileNameW(nullptr, exe, MAX_PATH);
    std::wstring command = L"\"" + std::wstring(exe) + L"\"";
    for (const std::string& argument : arguments) command += L" \"" + fs::path(argument).wstring() + L"\"";
    STARTUPINFOW startup{};
    startup.cb = sizeof(startup);
    if (CreateProcessW(exe, command.data(), nullptr, nullptr, FALSE, CREATE_SUSPENDED | CREATE_NO_WINDOW, nullptr,
                       nullptr, &startup, &process_)) {
      if (AssignProcessToJobObject(job_, process_.hProcess)) {
        ResumeThread(process_.hThread);
        started_ = true;
      } else {
        TerminateProcess(process_.hProcess, 98);
      }
    }
#else
    std::vector<std::string> all{fs::read_symlink("/proc/self/exe").string()};
    all.insert(all.end(), arguments.begin(), arguments.end());
    std::vector<char*> argv;
    for (std::string& argument : all) argv.push_back(argument.data());
    argv.push_back(nullptr);
    posix_spawnattr_t attributes;
    posix_spawnattr_init(&attributes);
    posix_spawnattr_setflags(&attributes, POSIX_SPAWN_SETPGROUP);
    posix_spawnattr_setpgroup(&attributes, 0);
    started_ = posix_spawn(&pid_, argv[0], nullptr, &attributes, argv.data(), environ) == 0;
    posix_spawnattr_destroy(&attributes);
#endif
  }

  ~ProcessTree() {
#if defined(_WIN32)
    CloseHandle(job_);
    for (const auto& [pid, process] : watched_) CloseHandle(process);
    if (process_.hProcess) {
      CloseHandle(process_.hThread);
      CloseHandle(process_.hProcess);
    }
#else
    if (!started_) return;
    kill(-pid_, SIGKILL);
    while (waitpid(-pid_, nullptr, 0) > 0) {
    }
#endif
  }

  ProcessTree(const ProcessTree&) = delete;
  ProcessTree& operator=(const ProcessTree&) = delete;

  bool started() const { return started_; }
  ssf2t::ProcessId first() const {
#if defined(_WIN32)
    return process_.dwProcessId;
#else
    return ssf2t::ProcessId(pid_);
#endif
  }

  // The exit code of the first process, or nothing while it runs. The processes it started do not count.
  std::optional<int> Ended() {
    if (code_ || !started_) return code_;
#if defined(_WIN32)
    DWORD code = 0;
    if (WaitForSingleObject(process_.hProcess, 0) == WAIT_OBJECT_0 && GetExitCodeProcess(process_.hProcess, &code)) {
      code_ = int(code);
    }
#else
    int status = 0;
    if (waitpid(pid_, &status, WNOHANG) == pid_) code_ = ExitCode(status);
#endif
    return code_;
  }

  // Keeps the exit code of a process of the tree. Call it while the process runs.
  void Watch(ssf2t::ProcessId pid) {
#if defined(_WIN32)
    if (watched_.contains(pid)) return;
    if (const HANDLE process = OpenProcess(SYNCHRONIZE | PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid)) {
      watched_[pid] = process;
    }
#else
    (void)pid;  // this test reaps every process of the tree
#endif
  }

  // Nothing while the process runs, or when it could not be watched.
  std::optional<int> CodeOf(ssf2t::ProcessId pid) {
#if defined(_WIN32)
    DWORD code = 0;
    const auto found = watched_.find(pid);
    if (found == watched_.end() || WaitForSingleObject(found->second, 0) != WAIT_OBJECT_0 ||
        !GetExitCodeProcess(found->second, &code)) {
      return std::nullopt;
    }
    return int(code);
#else
    if (pid_t(pid) == pid_) return Ended();
    int status = 0;
    if (waitpid(pid_t(pid), &status, WNOHANG) == pid_t(pid)) codes_[pid] = ExitCode(status);
    const auto found = codes_.find(pid);
    return found == codes_.end() ? std::nullopt : std::optional<int>(found->second);
#endif
  }

  // The running processes of the tree that are this program. Windows also has a console host for each of them.
  std::vector<ssf2t::ProcessId> Helpers() {
    std::vector<ssf2t::ProcessId> helpers;
#if defined(_WIN32)
    struct {
      JOBOBJECT_BASIC_PROCESS_ID_LIST list;
      ULONG_PTR more[63];
    } ids{};
    QueryInformationJobObject(job_, JobObjectBasicProcessIdList, &ids, sizeof(ids), nullptr);
    wchar_t self[MAX_PATH];
    GetModuleFileNameW(nullptr, self, MAX_PATH);
    for (DWORD i = 0; i < ids.list.NumberOfProcessIdsInList; ++i) {
      const DWORD pid = DWORD(ids.list.ProcessIdList[i]);
      const HANDLE process = OpenProcess(SYNCHRONIZE | PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
      if (!process) continue;
      wchar_t exe[MAX_PATH];
      DWORD length = MAX_PATH;
      if (WaitForSingleObject(process, 0) == WAIT_TIMEOUT && QueryFullProcessImageNameW(process, 0, exe, &length) &&
          lstrcmpiW(exe, self) == 0) {
        helpers.push_back(pid);
      }
      CloseHandle(process);
    }
#else
    std::error_code ec;
    const fs::path self = fs::read_symlink("/proc/self/exe", ec);
    for (const ssf2t::ProcessId pid : Members()) {
      if (fs::read_symlink("/proc/" + std::to_string(pid) + "/exe", ec) == self) helpers.push_back(pid);
    }
#endif
    std::sort(helpers.begin(), helpers.end());
    return helpers;
  }

  // Processes of the tree that still run, the first one included.
  int Running() {
#if defined(_WIN32)
    JOBOBJECT_BASIC_ACCOUNTING_INFORMATION info{};
    QueryInformationJobObject(job_, JobObjectBasicAccountingInformation, &info, sizeof(info), nullptr);
    return int(info.ActiveProcesses);
#else
    return int(Members().size());
#endif
  }

 private:
#if !defined(_WIN32)
  static int ExitCode(int status) { return WIFEXITED(status) ? WEXITSTATUS(status) : 128 + WTERMSIG(status); }

  std::vector<ssf2t::ProcessId> Members() {
    Ended();
    std::vector<ssf2t::ProcessId> members;
    for (const auto& entry : fs::directory_iterator("/proc")) {
      const pid_t pid = pid_t(std::atoi(entry.path().filename().c_str()));
      if (pid <= 0 || getpgid(pid) != pid_) continue;
      const std::string stat = ReadText(entry.path() / "stat");
      const size_t state = stat.rfind(") ");
      if (state != std::string::npos && stat[state + 2] == 'Z') {
        CodeOf(ssf2t::ProcessId(pid));
        continue;
      }
      members.push_back(ssf2t::ProcessId(pid));
    }
    return members;
  }

  pid_t pid_ = 0;
  std::map<ssf2t::ProcessId, int> codes_;
#else
  HANDLE job_ = nullptr;
  PROCESS_INFORMATION process_{};
  std::map<ssf2t::ProcessId, HANDLE> watched_;
#endif
  bool started_ = false;
  std::optional<int> code_;
};

class TestFolder {
 public:
  explicit TestFolder(std::string_view name)
      : path_(fs::temp_directory_path() /
              ("ssf2t_launcher_lifecycle_" + std::to_string(ssf2t::CurrentProcessId()) + "_" + std::string(name))) {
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

struct Run {
  std::optional<int> launcher_code;
  long long launcher_ms = 0;
  int games = 0;
  ssf2t::ProcessId launcher_pid = 0;
  ssf2t::ProcessId game_pid = 0;
  std::vector<ssf2t::ProcessId> helpers;  // once the launcher ended and the game reported
  std::optional<int> game_code;
  bool game_outlives_launcher = false;
  bool game_ends_itself = false;
  int left_running = 0;
  std::map<std::string, long long> game;
  int logs = 0;
  std::string log;
  std::string refused;
};

std::map<std::string, long long> ReadFacts(const fs::path& file) {
  std::map<std::string, long long> facts;
  std::ifstream in(file);
  for (std::string line; std::getline(in, line);) {
    if (const size_t equals = line.find('='); equals != std::string::npos) {
      facts[line.substr(0, equals)] = std::atoll(line.c_str() + equals + 1);
    }
  }
  return facts;
}

ssf2t::ProcessId PidOf(const fs::path& file) { return std::strtoul(file.stem().string().c_str(), nullptr, 10); }

Run RunScenario(const std::string& scenario, milliseconds end_limit = kEndLimit, bool wants_game = true) {
  const TestFolder folder(scenario);
  const fs::path& dir = folder.path();
  Run run;
  std::vector<std::string> arguments{"--dir=" + dir.string(), "--role=launcher", "--scenario=" + scenario};
  if (scenario == "no-launcher") arguments.push_back("--ssf2t_skip_launcher=true");
  ProcessTree tree(arguments);
  if (!tree.started()) return run;

  run.launcher_pid = tree.first();
  const auto start = Clock::now();
  if (scenario == "no-launcher") {
    WaitUntil([&] { return !FilesWith(dir, ".game").empty(); }, end_limit);
  } else {
    WaitUntil([&] { return tree.Ended().has_value(); }, end_limit);
  }
  run.launcher_ms = Since(start);
  run.launcher_code = tree.Ended();
  if (!run.launcher_code && scenario != "no-launcher") return run;

  if (wants_game) {
    WaitUntil([&] { return !FilesWith(dir, ".game").empty(); }, end_limit);
    for (const fs::path& game : FilesWith(dir, ".game")) tree.Watch(PidOf(game));
    WriteText(dir / "watched", "1");
    // A second game, if one was started, had as much time as the first to appear.
    std::this_thread::sleep_for(milliseconds(300));
    const std::vector<fs::path> games = FilesWith(dir, ".game");
    run.games = int(games.size());
    if (!games.empty()) {
      run.game = ReadFacts(games.front());
      run.game_pid = PidOf(games.front());
    }
    if (scenario == "game-dies") WaitUntil([&] { return tree.CodeOf(run.game_pid).has_value(); }, kWaitLimit);
    run.helpers = tree.Helpers();
    run.game_outlives_launcher = run.helpers == std::vector{run.game_pid} && FilesWith(dir, ".ended").empty();
    WriteText(dir / "stop", "1");
    run.game_ends_itself = WaitUntil([&] { return tree.CodeOf(run.game_pid).has_value(); }, kWaitLimit) &&
                           !FilesWith(dir, ".ended").empty();
    run.game_code = tree.CodeOf(run.game_pid);
  }
  WaitUntil([&] { return tree.Running() == 0; }, kWaitLimit);
  run.left_running = tree.Running();
  const std::vector<fs::path> logs = FilesWith(dir, ".log");
  run.logs = int(logs.size());
  if (!logs.empty()) run.log = ReadText(logs.front());
  run.refused = ReadText(dir / "refused");
  return run;
}

bool InOrder(const std::string& text, std::initializer_list<const char*> parts) {
  size_t at = 0;
  for (const char* part : parts) {
    at = text.find(part, at);
    if (at == std::string::npos) return false;
    ++at;
  }
  return true;
}

std::string DescribeGame(const Run& run) {
  std::string text = "launcher process " + std::to_string(run.launcher_pid) + ", game process " +
                     std::to_string(run.game_pid) + ", then running:";
  for (const ssf2t::ProcessId pid : run.helpers) text += " " + std::to_string(pid);
  return text + ", game exit code " + (run.game_code ? std::to_string(*run.game_code) : "unknown");
}

void CheckGame(const std::string& name, const Run& run) {
  Check(run.game_outlives_launcher, name + ": the game, and nothing else, keeps running (" + DescribeGame(run) + ")");
  Check(run.game_ends_itself && run.game_code == 0, name + ": the game ends by itself (" + DescribeGame(run) + ")");
}

void CheckHandoff(const std::string& name, const Run& run, int expected_code = 0) {
  std::printf("%s: launcher process ended after %lld ms, the game waited %lld ms for it\n", name.c_str(),
              run.launcher_ms, run.game.contains("waited") ? run.game.at("waited") : -1);
  Check(run.launcher_code.has_value(), name + ": the launcher process ends while the game runs");
  Check(run.launcher_code == expected_code, name + ": the launcher process ends with code " +
                                                std::to_string(expected_code) + ", not " +
                                                std::to_string(run.launcher_code.value_or(-1)));
  Check(run.games == 1, name + ": one game was started, not " + std::to_string(run.games));
  Check(run.game_pid != run.launcher_pid, name + ": the game is a process of its own");
  CheckGame(name, run);
  Check(run.left_running == 0, name + ": no process is left");
  if (run.game.empty()) return;
  Check(run.game.at("waited") < kWaitLimit.count(), name + ": the game does not wait for a launcher that stays");
  Check(run.game.at("inherited") == 1, name + ": the game continues the launcher's log");
  Check(run.game.at("lock") == 1, name + ": the launcher's hold on the user folder is released");
  Check(run.logs == 1, name + ": both write one log");
  Check(InOrder(run.log, {"launcher running", "continues process ", "game running", "game ended"}),
        name + ": the log has both processes, in order");
}

void TestHandoff() {
  for (const char* scenario : {"restart", "repeated-play", "hard-exit"}) CheckHandoff(scenario, RunScenario(scenario));

  const Run refused = RunScenario("refused");
  Check(refused.refused == "1", "refused: a game that cannot start leaves the launcher open");
  Check(refused.log.find("Relaunch failed") != std::string::npos, "refused: the log has the reason");
  CheckHandoff("refused, then started", refused);

  CheckHandoff("stalled-shutdown", RunScenario("stalled-shutdown"), 1);
}

void TestWithoutHandoff() {
  const Run close = RunScenario("close", kEndLimit, false);
  std::printf("close: the process ended after %lld ms\n", close.launcher_ms);
  Check(close.launcher_code == 0, "close: closing the window during startup ends the process");
  Check(close.left_running == 0, "close: no process is left");

  const Run direct = RunScenario("no-launcher");
  Check(direct.games == 1 && direct.game_pid == direct.launcher_pid, "no-launcher: the game starts without a launcher");
  CheckGame("no-launcher", direct);
  Check(!direct.game.empty() && direct.game.at("inherited") == 0 && direct.game.at("waited") < 1000,
        "no-launcher: the game waits for no other process");
  Check(direct.left_running == 0, "no-launcher: no process is left");
}

void TestCycles() {
  constexpr int kCycles = 5;
  for (int cycle = 1; cycle <= kCycles; ++cycle) CheckHandoff("cycle " + std::to_string(cycle), RunScenario("restart"));
}

// Reads a settings file of the first development builds, which has both names of the launcher's settings.
class SettingsApp final : public ssf2t::test::HeadlessApp {
 public:
  explicit SettingsApp(fs::path file) : HeadlessApp("ssf2t_launcher_lifecycle_tests"), file_(std::move(file)) {}

 protected:
  rex::Result<void> OnConfigure(rex::SettingsRegistry& registry) override {
    ssf2t::RegisterSettingAliases(registry);
    REX_TRY_VOID(registry.Register(ssf2t::Settings()));
    Check(ssf2t::LoadSettingsFile(file_, rex::SettingLayer::kFile), "settings: the file is read");
    return rex::Ok();
  }
  void OnRelease() override { REX_SETTINGS().Unregister(ssf2t::Settings()); }

 private:
  fs::path file_;
};

void TestOldSettingNames() {
  std::printf("settings with the old prefix\n");
  const TestFolder folder("settings");
  const fs::path file = folder.path() / "settings.toml";
  const fs::path log = folder.path() / "settings.log";
  WriteText(file,
            "ssf2t_launcher_x = 167\nssf2t_launcher_maximized = true\nhcu_launcher_height = 1375\n"
            "hcu_launcher_maximized = false\nhcu_launcher_width = 2332\nhcu_launcher_x = 114\nhcu_launcher_y = 7\n"
            "hcu_aspect_ratio = \"16:9\"\nhcu_language = \"pt-BR\"\nhcu_show_frame_counter = true\n"
            "hcu_show_render_resolution = true\nssf2t_cheat_unlock_hidden_characters = false\n"
            "hcu_never_a_setting = 1\n");
  Check(OpenLog(log), "settings: the log opens");
  SettingsApp app(file);
  Check(app.Start(), "settings: the runtime starts");
  const ssf2t::PortSettings& settings = ssf2t::Settings();
  Check(settings.launcher_width.Get() == 2332 && settings.launcher_height.Get() == 1375 && settings.launcher_y.Get() == 7,
        "settings: a size and position stored under the old names alone are kept");
  Check(settings.launcher_x.Get() == 167 && settings.launcher_maximized.Get(),
        "settings: the current name wins over the old one, wherever it stands in the file");
  Check(settings.language.Get() == "pt-BR" && settings.show_frame_counter.Get(), "settings: the other old names are read");
  Check(app.Shutdown() == 0, "settings: the runtime stops");
  ssf2t::CloseLogFile();
  const std::string text = ReadText(log);
  Check(text.find("unknown setting 'hcu_never_a_setting'") != std::string::npos,
        "settings: a name that never was a setting is still reported");
  for (const char* name : {"hcu_launcher", "hcu_aspect", "hcu_language", "hcu_show", "ssf2t_cheat"}) {
    Check(text.find(std::string("unknown setting '") + name) == std::string::npos,
          std::string("settings: no warning about ") + name);
  }
}

// Passes when a game that ends early is noticed, with the exit code it had.
int RunGameDies() {
  const Run run = RunScenario("game-dies");
  const bool caught = run.games == 1 && !run.game_outlives_launcher && !run.game_ends_itself && run.game_code == kGameDiesCode;
  std::printf("%sgame-dies: %s\n", caught ? "caught, " : "  FAIL not caught, ", DescribeGame(run).c_str());
  return caught ? 0 : 1;
}

// Passes when the launcher process stays for as long as the game does.
int RunDefect(const std::string& defect) {
  if (defect == "game-dies") return RunGameDies();
#if !defined(_WIN32)
  if (defect == "old-exit") {
    const Run run = RunScenario(defect);
    std::printf("old-exit: std::_Exit runs no library code on Linux, the launcher process ended after %lld ms\n",
                run.launcher_ms);
    return run.launcher_code == 0 ? 0 : 1;
  }
#endif
  // A thread that dies holding a lock makes Windows end the process after all, so one hang in a few tries is the proof.
  constexpr int kTries = 4;
  for (int attempt = 1; attempt <= kTries; ++attempt) {
    const Run run = RunScenario(defect, kHangProof);
    if (!run.launcher_code) {
      std::printf("%s: caught, the launcher process still ran after %lld ms\n", defect.c_str(), run.launcher_ms);
      return 0;
    }
  }
  std::printf("  FAIL %s was not caught\n", defect.c_str());
  return 1;
}

}  // namespace

int main(int argc, char** argv) {
  std::map<std::string, std::string> options;
  for (int i = 1; i < argc; ++i) {
    const std::string argument = argv[i];
    const size_t equals = argument.find('=');
    options[argument.substr(0, equals)] = equals == std::string::npos ? "" : argument.substr(equals + 1);
  }
  if (options.contains("--role")) {
    LimitHelperLife();
    if (options.contains("--ssf2t_skip_launcher")) return RunGame(options["--dir"], options["--scenario"]);
    return RunLauncher(options["--dir"], options["--scenario"]);
  }
#if !defined(_WIN32)
  prctl(PR_SET_CHILD_SUBREAPER, 1);
#endif
  if (const std::string defect = options["--defect"]; !defect.empty()) {
    if (defect == "old-exit" || defect == "waits-for-game" || defect == "game-dies") {
      return RunDefect(defect);
    }
    std::printf("unknown defect %s\n", defect.c_str());
    return 2;
  }
  TestHandoff();
  TestWithoutHandoff();
  TestCycles();
  TestOldSettingNames();
  std::printf("%d checks, %d failures\n", g_checks, g_failures);
  return g_failures == 0 ? 0 : 1;
}
