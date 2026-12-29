// The launcher's updater in normal play and in a test instance (src/launcher_updater.h). The updater is the real one, on a
// release file of this PC: nothing here can reach the network.
//
// Run: ssf2t_local_updater_tests
//      ssf2t_local_updater_defect_tests --defect=<name>

#include <chrono>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <map>
#include <memory>
#include <string>
#include <string_view>
#include <system_error>
#include <thread>

#include "defect_proof.h"
#include "launcher_updater.h"
#include "native_checks.h"
#include "updater/update_controller.h"

namespace fs = std::filesystem;
using namespace ssf2t::test;
using namespace ssf2t::local_session;
using trg::update::UpdateConfig;
using trg::update::UpdateController;
using trg::update::UpdateState;

namespace {

constexpr char kNormal[] = "the launcher of normal play finds the new version, again after each return";
constexpr char kLocal[] = "a test instance never creates the updater";

using Variables = std::map<std::string, std::string>;

const fs::path g_folder = fs::temp_directory_path() / ("ssf2t_local_updater_" + std::to_string(
    std::chrono::steady_clock::now().time_since_epoch().count()));

const Variables kComplete = {
    {kPlayerEnv, "1"}, {kInputEnv, "keyboard"}, {kMuteEnv, "1"},
};

UpdateConfig Release() {
  UpdateConfig config;
  config.current_version = "0.4.0";
  config.releases_url = "https://updates.invalid/latest";
  config.allowed_hosts = {"updates.invalid"};
  config.download_url_prefix = "https://updates.invalid/";
  config.asset_name = [](const trg::update::SemanticVersion&) { return std::string("package.zip"); };
  config.release_json_override = g_folder / "release.json";
  return config;
}

struct Launch {
  int created = 0;
  bool available = false;
};

// The start of a launcher with these variables, until its check ends.
Launch Start(const Variables& variables) {
  const Parsed session = Parse([&](const char* name) {
    const auto found = variables.find(name);
    return found == variables.end() ? std::string() : found->second;
  });
  Launch launch;
  const std::unique_ptr<UpdateController> updater = ssf2t::StartUpdater(session, [&launch] {
    ++launch.created;
    return std::make_unique<UpdateController>(Release());
  });
  const auto end = std::chrono::steady_clock::now() + std::chrono::seconds(20);
  while (updater && updater->snapshot().state == UpdateState::kChecking && std::chrono::steady_clock::now() < end) {
    updater->Poll();
    std::this_thread::sleep_for(std::chrono::milliseconds(5));
  }
  launch.available = updater && updater->snapshot().state == UpdateState::kAvailable;
  return launch;
}

void Everything() {
  for (const char* when : {"the first start", "after a game", "after a second game"}) {
    const Launch launch = Start({});
    Expect(launch.created == 1 && launch.available, kNormal, when);
  }

  Variables complete = kComplete;
  const fs::path logs = fs::absolute(g_folder);
  complete[kLogsEnv] = logs.string();
  for (const char* player : {"1", "2"}) {
    complete[kPlayerEnv] = player;
    for (const char* when : {"the first start", "after a game", "restarted"}) {
      Expect(Start(complete).created == 0, kLocal, std::string("player ") + player + ", " + when);
    }
  }
  for (const char* name : {kInputEnv, kLogsEnv}) {
    Variables incomplete = complete;
    incomplete.erase(name);
    Expect(Start(incomplete).created == 0, kLocal, std::string("without ") + name);
  }
  complete[kPlayerEnv] = "3";
  Expect(Start(complete).created == 0, kLocal, "a wrong player");
}

const DefectProof kDefects[] = {
    {"local_updater_enabled", {kLocal}},
    {"normal_updater_disabled", {kNormal}},
};

// The updater clears its own old folders where temporary files go: here, only this run's.
bool MakeFolder() {
  std::error_code error;
  fs::create_directories(g_folder, error);
#if defined(_WIN32)
  const bool set = _putenv_s("TMP", g_folder.string().c_str()) == 0;
#else
  const bool set = setenv("TMPDIR", g_folder.c_str(), 1) == 0;
#endif
  std::ofstream(g_folder / "release.json") <<
      R"({"tag_name": "v9.0.0", "draft": false, "prerelease": false, "html_url": "https://updates.invalid/v9.0.0",)"
      R"( "assets": [{"name": "package.zip", "browser_download_url": "https://updates.invalid/package.zip", "size": 1000}]})";
  return !error && set && fs::exists(g_folder / "release.json");
}

int Main(std::string_view asked) {
  if (asked.empty()) {
    Everything();
    std::printf("the updater of the launcher: %d checks, %d failures\n", g_checks, g_failures);
    return g_checks > 0 && g_failures == 0 ? 0 : 1;
  }
#if defined(SSF2T_HAS_DEFECTS)
  for (const DefectProof& known : kDefects) {
    if (asked != "--defect=" + std::string(known.name)) continue;
    return ProveDefect(known, [] {
      g_defective = !ssf2t::test::g_defect.empty();
      Everything();
    }, g_failed);
  }
#endif
  return SetupFailed("no such defect in this build");
}

}  // namespace

int main(int argc, char** argv) {
  NoCrashDialogs();
  FailIfStuck(std::chrono::seconds(120));
  const int result = MakeFolder() ? Main(argc > 1 ? argv[1] : "") : SetupFailed("a temporary folder");
  std::error_code ignored;
  fs::remove_all(g_folder, ignored);
  return result;
}
