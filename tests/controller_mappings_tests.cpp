// The controller mappings of the SDL3 driver the port ships, without a controller and without a window: SDL's own list,
// the optional file and the player's own mapping, asked from SDL as it does for a controller that connects.
// Run: ssf2t_controller_mappings_tests [--defect=<name in kDefects>]

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <filesystem>
#include <format>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>

#include <SDL3/SDL_gamepad.h>
#include <SDL3/SDL_guid.h>
#include <SDL3/SDL_hints.h>
#include <SDL3/SDL_platform.h>
#include <SDL3/SDL_stdinc.h>

#include <rex/string/text.h>

#include "child_process.h"
#include "log_digest.h"
#include "native_checks.h"
#include "title_runtime_support.h"

namespace fs = std::filesystem;

namespace {

using rex::log::Level;
using ssf2t::test::Expect;

constexpr const char* kFile = "the mappings of the file reach SDL";
constexpr const char* kBuiltIn = "SDL's own mappings are always there";
constexpr const char* kOwn = "the player's own mapping wins over the file";
constexpr const char* kQuiet = "the port starts without a line about the optional file";
constexpr const char* kReported = "a file that is missing or cannot be read has one line with its path";
constexpr const char* kPartly = "the good lines of a damaged file are used";
constexpr const char* kAlone = "another run of the suite leaves the fixtures of this one alone";

struct Defect {
  const char* name;
  const char* scenario;
  int broken;  // the exit code of the scenario, which names the check that broke
};

// A child runs one scenario and answers with the number of its first broken check.
constexpr const char* kChecks[] = {kFile, kBuiltIn, kOwn, kQuiet, kReported, kPartly, kAlone};
constexpr int kFirstCheck = 10;
constexpr int Code(int check) { return kFirstCheck + check; }

constexpr Defect kDefects[] = {
    {"controller-db-missing", "valid", Code(0)},
    {"controller-db-invalid", "valid", Code(0)},
    {"controller-mapping-lost", "own", Code(2)},
    {"optional-file-warned", "shipped", Code(3)},
    {"failed-file-hidden", "unreadable", Code(4)},
    {"shared-fixture-folder", "neighbour", Code(6)},
};

constexpr const char* kScenarios[] = {"shipped", "valid", "folder name", "again", "own", "missing",
                                      "unreadable", "garbage", "damaged", "empty", "neighbour"};

// Controllers that no list knows.
std::string Guid(int product) { return std::format("03000000feca0000{:02x}{:02x}000000000000", product & 255, product >> 8); }
std::string Mapping(int product, int button, const char* platform) {
  return std::format("{},SSF2T Test Pad,a:b{},b:b1,start:b9,platform:{},", Guid(product), button, platform);
}
std::string Mapping(int product, int button) { return Mapping(product, button, SDL_GetPlatform()); }

std::string Known(int product) {
  char* const text = SDL_GetGamepadMappingForGUID(SDL_StringToGUID(Guid(product).c_str()));
  const std::string known = text ? text : "";
  SDL_free(text);
  return known;
}
bool Uses(int product, int button) { return Known(product).find(std::format("a:b{},", button)) != std::string::npos; }

int BuiltIn() {
  int count = 0;
  SDL_free(SDL_GetGamepadMappings(&count));
  return count;
}

bool Save(const fs::path& path, const std::string& text) {
  std::error_code ec;
  fs::create_directories(path.parent_path(), ec);
  std::ofstream out(path, std::ios::binary | std::ios::trunc);
  out << text;
  return out.good();
}

// The value the port ships, as its config file has it.
bool ShippedFile(std::string& value) {
  std::ifstream in(fs::path(SSF2T_SOURCE_DIR) / "config" / "ssf2t_hd_remix.toml", std::ios::binary);
  const std::string text{std::istreambuf_iterator<char>(in), {}};
  const std::string key = "\nhid_mappings_file = \"";
  const size_t at = text.find(key);
  if (at == std::string::npos) return false;
  const size_t start = at + key.size();
  value = text.substr(start, text.find('"', start) - start);
  return true;
}

// The gate runs this suite and its counterproofs at the same time, so every process has folders of its own.
fs::path FixtureFolder(const std::string& scenario, bool shared) {
#if defined(_WIN32)
  const auto process = GetCurrentProcessId();
#else
  const auto process = getpid();
#endif
  const std::string name = "ssf2t_controller_mappings " + scenario;
  return fs::temp_directory_path() / (shared ? name : name + " " + std::to_string(process));
}

struct RemovedFolder {
  fs::path path;
  ~RemovedFolder() {
    std::error_code ec;
    fs::remove_all(path, ec);
  }
};

bool RunChild(const char* self, const std::string& scenario, const std::string& defect, int expected);

struct Session {
  ssf2t::test::LogDigest digest;
  rex::ScopeGuard listening = REX_LOGGER().AddSink(digest);
  ssf2t::test::HeadlessApp app{"ssf2t_controller_mappings_tests"};

  explicit Session(const std::string& declared = {}, Level level = Level::kWarn) {
    if (!declared.empty()) digest.Declare(level, declared);
    digest.Declare(Level::kInfo, "SDL GameControllerDB: loaded");
    digest.Declare(Level::kInfo, "SDL input driver initialized");
  }
  bool Start(const std::string& file) {
    return app.Start({"--log.console=false", "--hid.sdl.mappings_file=" + file}) &&
           digest.Seen("SDL input driver initialized") == 1;
  }
};

int RunScenario(const char* self, const std::string& scenario, const std::string& defect) {
  const bool shared = defect == "shared-fixture-folder";
  std::error_code ec;
  // Another run of the suite, which clears its folders as each one does when it starts.
  if (scenario == "intruder") {
    fs::remove_all(FixtureFolder("neighbour", shared), ec);
    return 0;
  }
  const RemovedFolder removed{FixtureFolder(scenario, shared)};
  const fs::path& folder = removed.path;
  fs::remove_all(folder, ec);
  fs::path file = folder / "gamecontrollerdb.txt";
  if (scenario == "folder name") file = folder / fs::path(u8"João 手柄 folder") / "my pads.txt";
  const std::string name = rex::string::PathToUTF8(fs::path(file).make_preferred());
  const std::string good = "# comment\n\n" + Mapping(1, 7) + "\r\n" + Mapping(2, 8) + "\n" + Mapping(3, 6, "Mac OS X") + "\n";

  if (scenario == "shipped") {
    std::string value;
    if (!ShippedFile(value)) return ssf2t::test::SetupFailed("no mappings setting in the port's config");
    if (!defect.empty()) value = name;
    Session session("GameControllerDB");
    if (!session.Start(value)) return ssf2t::test::SetupFailed("the driver did not start");
    Expect(session.digest.Seen("GameControllerDB") == 0 && session.digest.Unexpected() == 0, kQuiet, scenario);
    Expect(BuiltIn() > 100, kBuiltIn, scenario);
    session.app.Shutdown();
  } else if (scenario == "valid" || scenario == "folder name" || scenario == "again") {
    if (!Save(file, defect == "controller-db-invalid" ? "not a list of controllers\n" : good)) {
      return ssf2t::test::SetupFailed("the file was not written");
    }
    if (defect == "controller-db-missing") fs::remove(file, ec);
    for (int start = 0; start < (scenario == "again" ? 3 : 1); ++start) {
      const std::string where = scenario + ", start " + std::to_string(start + 1);
      Session session(defect.empty() ? "" : "GameControllerDB");
      if (!session.Start(name)) return ssf2t::test::SetupFailed("the driver did not start");
      Expect(Uses(1, 7) && Uses(2, 8), kFile, where);
      Expect(Known(3).empty(), kFile, where + ", another system's line");
      Expect(session.digest.Unexpected() == 0 && session.digest.Seen("SDL GameControllerDB: loaded") == 1, kReported, where);
      Expect(BuiltIn() > 100, kBuiltIn, where);
      session.app.Shutdown();
    }
  } else if (scenario == "neighbour") {
    if (!Save(file, good)) return ssf2t::test::SetupFailed("the file was not written");
    if (!RunChild(self, "intruder", defect, 0)) return ssf2t::test::SetupFailed("the other run failed");
    Expect(fs::exists(file, ec), kAlone, scenario);
  } else if (scenario == "own") {
    if (!Save(file, good)) return ssf2t::test::SetupFailed("the file was not written");
    const std::string own = Mapping(1, 3);
    if (defect.empty()) SDL_SetHint(SDL_HINT_GAMECONTROLLERCONFIG, own.c_str());
    Session session;
    if (!session.Start(name)) return ssf2t::test::SetupFailed("the driver did not start");
    Expect(Uses(1, 3), kOwn, scenario);
    Expect(Uses(2, 8), kFile, scenario);
    session.app.Shutdown();
  } else if (scenario == "missing" || scenario == "unreadable") {
    // A folder in the file's place cannot be read on any system, by any user.
    if (scenario == "unreadable" && !fs::create_directories(file, ec)) return ssf2t::test::SetupFailed("no folder");
    Session session(name, scenario == "missing" ? Level::kWarn : Level::kError);
    if (!session.Start(defect.empty() ? name : "")) return ssf2t::test::SetupFailed("the driver did not start");
    Expect(session.digest.Seen(name) == 1 && session.digest.Unexpected() == 0, kReported, scenario);
    Expect(BuiltIn() > 100, kBuiltIn, scenario);
    session.app.Shutdown();
  } else {
    const bool damaged = scenario == "damaged";
    const std::string text = scenario == "empty" ? "" : damaged ? "03000000feca,broken,a:b1,platform:" + std::string(SDL_GetPlatform()) + ",\n\x01\x02\xff\n" + good
                                                                : std::string("\0\x01\xff garbage, platform:nowhere,\n", 32);
    if (!Save(file, text)) return ssf2t::test::SetupFailed("the file was not written");
    Session session;
    if (!session.Start(name)) return ssf2t::test::SetupFailed("the driver did not start");
    Expect(!damaged || (Uses(1, 7) && Uses(2, 8)), kPartly, scenario);
    Expect(BuiltIn() > 100, kBuiltIn, scenario);
    session.app.Shutdown();
  }
  for (int i = 0; i < int(std::size(kChecks)); ++i) {
    if (ssf2t::test::g_failed.contains(kChecks[i])) return Code(i);
  }
  return ssf2t::test::g_checks > 0 ? 0 : 1;
}

bool RunChild(const char* self, const std::string& scenario, const std::string& defect, int expected) {
  std::string mode = "child:" + scenario + ":" + defect;
  std::ranges::replace(mode, ' ', '_');
  const auto result = ssf2t::test::RunChildProcess(self, mode.c_str(), std::chrono::seconds(30));
  const bool ok = result.Exited(expected);
  std::printf("%s %s%s%s: %s\n", ok ? "ok  " : "FAIL", scenario.c_str(), defect.empty() ? "" : " with ", defect.c_str(),
              result.Describe().c_str());
  return ok;
}

}  // namespace

int main(int argc, char** argv) {
  ssf2t::test::NoCrashDialogs();
  const std::string mode = argc > 1 ? argv[1] : "";
  if (mode.starts_with("child:")) {
    std::string scenario = mode.substr(6);
    const std::string defect = scenario.substr(scenario.find(':') + 1);
    scenario.resize(scenario.find(':'));
    std::ranges::replace(scenario, '_', ' ');
    return RunScenario(argv[0], scenario, defect);
  }
  if (mode.starts_with("--defect=")) {
    for (const Defect& defect : kDefects) {
      if (mode.substr(9) != defect.name) continue;
      if (!RunChild(argv[0], defect.scenario, "", 0)) return ssf2t::test::SetupFailed("the scenario fails without the defect");
      const bool caught = RunChild(argv[0], defect.scenario, defect.name, defect.broken);
      std::printf("%s: %s\n", caught ? "the defect is detected" : "the defect went unnoticed", kChecks[defect.broken - kFirstCheck]);
      return caught ? 0 : 1;
    }
    return ssf2t::test::SetupFailed("no such defect");
  }
  int failures = 0;
  for (const char* scenario : kScenarios) failures += !RunChild(argv[0], scenario, "", 0);
  std::printf("%s: %d of %d scenarios failed\n", failures ? "FAIL" : "PASS", failures, int(std::size(kScenarios)));
  return failures ? 1 : 0;
}
