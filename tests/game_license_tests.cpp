// Issues #19 and #26: verified files run as the full game unless their record says otherwise, and every purchase screen
// needs a missing license. The real game documents are checked when they are on this machine. Headless.
// Run: ssf2t_game_license_tests
//      ssf2t_game_license_defect_tests --defect=refusal_ignored

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <map>
#include <optional>
#include <random>
#include <regex>
#include <set>
#include <sstream>
#include <string>
#include <vector>

#include <rex/init.h>
#include <rex/settings_registry.h>

#include "defect_proof.h"
#include "game_license.h"
#include "menu_flow.h"
#include "online/connection_test.h"
#include "player_match.h"
#include "setting_access.h"
#include "title_runtime_support.h"

namespace fs = std::filesystem;

namespace {

int g_failures = 0;
int g_checks = 0;
std::set<std::string> g_failed;

#define CHECK(cond)                                                 \
  do {                                                              \
    ++g_checks;                                                     \
    if (!(cond)) {                                                  \
      ++g_failures;                                                 \
      g_failed.insert(#cond);                                       \
      std::printf("  FAIL %s:%d  %s\n", __FILE__, __LINE__, #cond); \
    }                                                               \
  } while (0)

using ssf2t::GameFiles;

fs::path Root() { return fs::path(SSF2T_SOURCE_DIR); }

std::string ReadText(const fs::path& path) {
  std::ifstream in(path, std::ios::binary);
  std::ostringstream text;
  text << in.rdbuf();
  return text.str();
}

bool Has(const std::string& text, const std::string& needle) { return text.find(needle) != std::string::npos; }

std::string Effective() { return ssf2t::SettingText(ssf2t::kLicenseSetting); }

void ClearLicense() {
  rex::SettingBase* setting = ssf2t::FindSetting(ssf2t::kLicenseSetting);
  CHECK(setting != nullptr);
  if (setting) CHECK(setting->Reset().has_value());
}

void TestLicenseFollowsTheVerifiedFiles() {
  std::printf("license follows the verified game files\n");
  for (const GameFiles invalid :
       {GameFiles::kMissing, GameFiles::kUnsupported, GameFiles::kUpdateUnsupported, GameFiles::kUpdateOnly,
        GameFiles::kUnlicensed}) {
    ClearLicense();
    CHECK(ssf2t::ApplyGameLicense(invalid));
    CHECK(Effective() == "0");
  }
  ClearLicense();
  CHECK(Effective() == "0");
  CHECK(ssf2t::ApplyGameLicense(GameFiles::kReady));
  CHECK(Effective() == "1");
}

// Ready files alone are not the proof: the record of an unlicensed package refuses the full game.
void TestTheLicenseRecordDecides() {
  std::printf("the package license on record decides; installs without one keep the full game\n");
  for (const auto& [record, licensed] : {std::pair{std::optional<uint32_t>(), true},
                                         std::pair{std::optional<uint32_t>(1u), true},
                                         std::pair{std::optional<uint32_t>(3u), true},
                                         std::pair{std::optional<uint32_t>(0u), false},
                                         std::pair{std::optional<uint32_t>(2u), false}}) {
    ClearLicense();
    CHECK(ssf2t::ApplyGameLicense(GameFiles::kReady, record));
    CHECK(Effective() == (licensed ? "1" : "0"));
    ClearLicense();
    CHECK(ssf2t::ApplyGameLicense(GameFiles::kMissing, record));
    CHECK(Effective() == "0");
  }
  ClearLicense();
}

void TestNoSettingsFileCanLockTheGame(const fs::path& dir) {
  std::printf("a missing, broken or stale settings file does not lock the game\n");
  const fs::path file = dir / "ssf2t_hd_remix.toml";
  CHECK(!ssf2t::LoadSettingsFile(dir / "missing.toml", rex::SettingLayer::kTitle));
  for (const char* text : {"license_mask = 0\n", "license_mask = \"x\"\n", "license_mask = [\n", ""}) {
    ClearLicense();
    std::ofstream(file, std::ios::binary) << text;
    ssf2t::LoadSettingsFile(file, rex::SettingLayer::kTitle);
    ssf2t::LoadSettingsFile(file, rex::SettingLayer::kFile);
    CHECK(Effective() == "0");
    CHECK(ssf2t::ApplyGameLicense(GameFiles::kReady));
    CHECK(Effective() == "1");
  }
  ClearLicense();
  CHECK(ssf2t::SetSettingText(ssf2t::kLicenseSetting, "0", rex::SettingLayer::kCommandLine));
  CHECK(ssf2t::ApplyGameLicense(GameFiles::kReady));
  CHECK(Effective() == "1");
  ClearLicense();
}

// 0.4.0 lost its whole settings file, the license with it, in a folder like these.
void TestSettingsLoadFromAccentedFolders(const fs::path& dir) {
  std::printf("settings load from folders with accents\n");
  for (const char8_t* leaf : {u8"Vers\u00E3o \u00C1rea", u8"\u30B2\u30FC\u30E0", u8"Jogos (x86) \u00C7\u00D1 \U0001F3AE"}) {
    const fs::path folder = dir / leaf;
    fs::create_directories(folder);
    const fs::path file = folder / "ssf2t_hd_remix.toml";
    std::ofstream(file, std::ios::binary) << "license_mask = 1\n";
    ClearLicense();
    CHECK(ssf2t::LoadSettingsFile(file, rex::SettingLayer::kTitle));
    CHECK(Effective() == "1");
  }
  ClearLicense();
}

// What StartTitle did with an install: the license the game would read, or that the start was refused.
std::string Started(const fs::path& install) {
  return ssf2t::StartTitle(install, [] { return Effective(); }, [](const ssf2t::GameCheck&) { return std::string("refused"); });
}

// No settings file or missing piece gets an install that is not ready into the game, not even as a trial.
void TestAnInstallThatIsNotReadyNeverStarts(const fs::path& dir) {
  std::printf("an install that is not ready never starts\n");
  const auto folder = [&dir](const char* name) {
    fs::create_directories(dir / name);
    return dir / name;
  };
  const auto write = [](const fs::path& file, const char* text) { std::ofstream(file, std::ios::binary) << text; };
  folder("empty");
  write(folder("other_game") / "default.xex", "another executable");
  write(folder("update_only") / ssf2t::kTitleUpdateFile, "an update without its game");
  for (const char* name : {"empty", "other_game", "update_only", "not there"}) {
    for (const char* license : {"0", "1"}) {
      ClearLicense();
      CHECK(ssf2t::SetSettingText(ssf2t::kLicenseSetting, license, rex::SettingLayer::kFile));
      CHECK(Started(dir / name) == "refused");
      CHECK(Effective() == "0");
    }
  }
  ClearLicense();
}

void TestAnInstallInAnAccentedFolderKeepsItsLicense(const fs::path& dir) {
  std::printf("an install in a folder with accents keeps its license\n");
  const fs::path xex = Root() / "game/extracted/default.xex";
  if (!fs::exists(xex)) {
    std::printf("  game files not on this machine, skipped\n");
    return;
  }
  const fs::path install = dir / u8"Instala\u00E7\u00E3o (x86) \u30B2\u30FC\u30E0 \U0001F3AE";
  std::error_code ec;
  fs::create_directories(install, ec);
  CHECK(fs::copy_file(xex, install / "default.xex", ec));
  std::ofstream(install / ssf2t::kAssetArchive, std::ios::binary).close();
  fs::resize_file(install / ssf2t::kAssetArchive, ssf2t::kAssetArchiveSize, ec);
  CHECK(!ec);
  CHECK(ssf2t::CheckGameFiles(install).state == GameFiles::kReady);
  for (const auto& [record, licensed] : {std::pair{std::optional<uint32_t>(), true},
                                         std::pair{std::optional<uint32_t>(1u), true},
                                         std::pair{std::optional<uint32_t>(0u), false}}) {
    ClearLicense();
    if (record) std::ofstream(install / ssf2t::kLicenseRecord, std::ios::binary) << "license_mask=" << *record << '\n';
    CHECK(ssf2t::CheckGameFiles(install).state == (licensed ? GameFiles::kReady : GameFiles::kUnlicensed));
    CHECK(Started(install) == (licensed ? "1" : "refused"));
  }
  ClearLicense();
}

void TestLicenseIsAppliedBeforeEveryLaunch() {
  std::printf("the program applies the license before the title launches\n");
  const std::string app = ReadText(Root() / "src/ssf2t_hd_remix_app.h");
  // The app needs a window, so only its one way into the title is checked here; StartTitle itself runs in the
  // online access tests.
  const size_t launch = app.find("LaunchTitle()");
  CHECK(Has(app, "StartTitle(game_data_root_, [this] { return LaunchTitle(); },"));
  CHECK(Has(app, "[this](const GameCheck& check) { return RefuseStart(check); })"));
  CHECK(launch != std::string::npos && app.find("LaunchTitle()", launch + 1) == std::string::npos);
  CHECK(!Has(ReadText(Root() / "config/ssf2t_hd_remix.toml"), "license_mask"));
}

void TestTheProgramEndsForUnsafeMenus() {
  std::printf("the program ends the game when its menu files are not safe to run\n");
  const std::string app = ReadText(Root() / "src/ssf2t_hd_remix_app.h");
  // The app needs a window, so only its wiring is checked here; the unsafe menu tests run what it calls.
  CHECK(Has(app, "WatchForUnsafeMenus([this](auto end) { GetUI().PostTask(std::move(end)); }, [this] { EndForUnsafeMenus(); });"));
  CHECK(Has(app, "SetUnsafeMenuHandler({});"));
  const size_t end = app.find("void EndForUnsafeMenus() {");
  const std::string body = end == std::string::npos ? std::string() : app.substr(end, app.find("\n  }", end) - end);
  CHECK(Has(body, "EndForUnsafeMenuFiles(") && Has(body, "ShowMessageBox(") && Has(body, "ReturnToLauncher();"));
}

void TestRefusalsAreNamed() {
  std::printf("refusals are named in the log\n");
  using ssf2t::OnlineGate;
  using ssf2t::OnlineRefusalReason;
  CHECK(std::string(OnlineRefusalReason(OnlineGate::kOnlineOff, 0)) == "online_off");
  CHECK(std::string(OnlineRefusalReason(OnlineGate::kServiceUnavailable, 0)) == "service_not_signed_in");
  CHECK(std::string(OnlineRefusalReason(OnlineGate::kLive, 13)) == "sign_in_required");
  CHECK(std::string(OnlineRefusalReason(OnlineGate::kLive, 14)) == "connection_required");
  CHECK(std::string(OnlineRefusalReason(OnlineGate::kLive, 15)) == "privilege_required");
  CHECK(std::string(OnlineRefusalReason(OnlineGate::kLive, 16)) == "guest_profile");
  CHECK(std::string(OnlineRefusalReason(OnlineGate::kLive, 0)) == "guest_refused");
  CHECK(std::string(ssf2t::online::ConnectionName(ssf2t::online::Connection::kChecking)) == "connecting");

  const std::string hook = ReadText(Root() / "src/player_match_hook.cpp");
  const size_t line = hook.find("online_match refused reason={}");
  CHECK(line != std::string::npos);
  const std::string statement = hook.substr(line, hook.find(';', line) - line);
  for (const char* secret : {"xuid", "friend_code", "token", "name()", "address"}) CHECK(!Has(statement, secret));
}

// A service that comes back lets the next attempt through; nothing is remembered from the refusal.
void TestARetryAfterReconnectingIsAllowed() {
  std::printf("a retry after the service reconnects is allowed\n");
  using ssf2t::DecideOnlineGate;
  using ssf2t::LiveAvailable;
  using ssf2t::OnlineGate;
  CHECK(DecideOnlineGate(1, true, LiveAvailable(true, false)) == OnlineGate::kServiceUnavailable);
  CHECK(DecideOnlineGate(1, true, LiveAvailable(true, true)) == OnlineGate::kLive);
  CHECK(DecideOnlineGate(1, true, LiveAvailable(true, false)) == OnlineGate::kServiceUnavailable);
  CHECK(DecideOnlineGate(1, false, LiveAvailable(false, true)) == OnlineGate::kOnlineOff);
}

struct Transition {
  std::string from;
  std::string to;
  std::string signal;
  bool after_full_version = false;  // an earlier exit of the same state takes every licensed game
};

std::vector<Transition> Transitions(const std::string& document) {
  std::vector<Transition> out;
  const std::regex state("<State name=\"(\\w+)\">([\\s\\S]*?)</State>");
  const std::regex exit("<Transition dst=\"(\\w+)\">([\\s\\S]*?)</Transition>");
  const std::regex signal("<signal>\\s*([\\s\\S]*?)\\s*</signal>");
  for (std::sregex_iterator it(document.begin(), document.end(), state), end; it != end; ++it) {
    const std::string body = (*it)[2];
    bool licensed_left = false;
    for (std::sregex_iterator exit_it(body.begin(), body.end(), exit); exit_it != end; ++exit_it) {
      const std::string inner = (*exit_it)[2];
      std::smatch match;
      const std::string text = std::regex_search(inner, match, signal) ? match[1].str() : std::string();
      out.push_back({(*it)[1], (*exit_it)[1], text, licensed_left});
      const bool unconditional = !Has(inner, "<guard>");
      if (unconditional && (text == "IsFullVersion();" || text.starts_with("if(IsFullVersion()) { return 1; }") ||
                            text.starts_with("if (IsFullVersion() and not IsPS3()) { return true; }"))) {
        licensed_left = true;
      }
    }
  }
  return out;
}

// True when a licensed game can reach `state` from the start of its flow.
bool ReachableWhenLicensed(const std::vector<Transition>& all, const std::string& target) {
  std::vector<std::string> open{target};
  for (size_t i = 0; i < open.size(); ++i) {
    bool entered = false;
    for (const Transition& t : all) {
      if (t.to != open[i]) continue;
      entered = true;
      if (t.after_full_version || t.signal == "accept_UnlockFullGame") continue;
      if (std::find(open.begin(), open.end(), t.from) == open.end()) open.push_back(t.from);
    }
    if (!entered) return true;
  }
  return false;
}

void TestPurchaseScreenNeedsAMissingLicense() {
  std::printf("no licensed route reaches the purchase screen\n");
  const std::map<std::string, std::string> documents = ssf2t::test::FlowDocuments(Root() / "game/extracted/flog_x360.fpg");
  if (documents.empty()) {
    std::printf("  game files not on this machine, skipped\n");
    return;
  }
  const std::regex purchase("<State name=\"(\\w+)\">(?:(?!</State>)[\\s\\S])*?GameFlowPush\\(upsell_fsm\\)");
  int routes = 0;
  for (const char* name :
       {"gameflow_fsm", "pause_menu_fsm", "multiplayer_game_fsm", "versus_mode_fsm", "single_player_game_fsm"}) {
    const auto found = documents.find(name);
    CHECK(found != documents.end());
    if (found == documents.end()) continue;
    const std::vector<Transition> all = Transitions(found->second);
    CHECK(!all.empty());
    for (std::sregex_iterator it(found->second.begin(), found->second.end(), purchase), end; it != end; ++it) {
      ++routes;
      const std::string route = (*it)[1];
      // Exit Game shares the purchase flow, which only asks a licensed game to confirm leaving.
      CHECK(ReachableWhenLicensed(all, route) == (route == "gameflow_fsm_upsell_i001"));
      if (route != "gameflow_fsm_upsell_i001") continue;
      for (const Transition& t : all) {
        if (t.to != "gameflow_fsm_Outro_Wait_i000") continue;
        CHECK(t.signal == "accept_ReturnToArcade" || t.signal == "accept_UnlockFullGame");
      }
    }
  }
  CHECK(routes == 9);

  // The screens that sell the game: the trial's menus, and the offer itself.
  const std::regex shop("<State name=\"(\\w+)\">(?:(?!</State>)[\\s\\S])*?UIScreen_Push\\((?:MainMenuTrial(?:_ps3)?|PauseMenu_Demo)\\)");
  int shops = 0;
  for (const char* name : {"gameflow_fsm", "pause_menu_fsm"}) {
    const std::string& document = documents.at(name);
    const std::vector<Transition> all = Transitions(document);
    for (std::sregex_iterator it(document.begin(), document.end(), shop), end; it != end; ++it, ++shops) {
      const std::string state = (*it)[1];
      std::printf("  %s licensed=%d\n", state.c_str(), int(ReachableWhenLicensed(all, state)));
      CHECK(!ReachableWhenLicensed(all, state));
    }
  }
  CHECK(shops > 0);

  const auto flow = documents.find("upsell_fsm");
  CHECK(flow != documents.end());
  if (flow == documents.end()) return;
  const std::vector<Transition> all = Transitions(flow->second);
  const std::regex offer("<State name=\"(\\w+)\">(?:(?!</State>)[\\s\\S])*?(?:UIScreen_Push\\(Upsell\\)|BuyFullVersion\\(\\))");
  int offers = 0;
  for (std::sregex_iterator it(flow->second.begin(), flow->second.end(), offer), end; it != end; ++it, ++offers) {
    CHECK(!ReachableWhenLicensed(all, (*it)[1]));
  }
  CHECK(offers == 4);
  CHECK(ReachableWhenLicensed(all, "upsell_fsm_Confirm_Leaving_i000"));
}

struct Build {
  const char* image;
  uint32_t is_full_version;
  uint32_t cached;
  uint32_t get_license;
};

// Both games read bit 0 of the mask and keep it only once the license is full.
void TestBothGamesReadTheLicenseBit() {
  std::printf("base013 and tu023 read bit 0 of the license\n");
  constexpr Build kBuilds[] = {{"game/analysis/default-0.0.1.3.image.bin", 0x823C9668, 0x83E37F60, 0x839C3E78},
                               {"game/analysis/default.image.bin", 0x823C9C60, 0x83E38478, 0x839C45D8}};
  for (const Build& build : kBuilds) {
    const std::string bytes = ReadText(Root() / build.image);
    if (bytes.size() < 0x1000000) {
      std::printf("  image not on this machine, skipped\n");
      continue;
    }
    const auto word = [&bytes](uint32_t address) {
      uint32_t value = 0;
      for (int i = 0; i < 4; ++i) value = value << 8 | uint8_t(bytes[address - 0x82000000 + uint32_t(i)]);
      return value;
    };
    const uint32_t at = build.is_full_version;
    const uint32_t cached = (word(at + 12) << 16) + uint32_t(int32_t(int16_t(word(at + 16) & 0xFFFF)));
    CHECK(cached == build.cached);
    const uint32_t call = word(at + 36);
    CHECK((call & 0xFC000003) == 0x48000001);
    CHECK(at + 36 + uint32_t(int32_t((call & 0x03FFFFFC) << 6) >> 6) == build.get_license);
    CHECK(word(at + 52) == 0x556B07FE);
  }
}

#ifdef SSF2T_EXPECT_FAILURE
// Each mutant build is named after its defect. Only checks that need no game files run, so the failures are the same on
// every machine.
int RunMutant(const fs::path& program, const fs::path& dir) {
  const std::string by_record = "Effective() == (licensed ? \"1\" : \"0\")";
  const ssf2t::test::DefectProof proofs[] = {
      {"fix_removed", {"Effective() == \"1\"", by_record}},
      {"trial_unlocked", {"Effective() == \"0\"", by_record}},
      {"record_ignored", {by_record}},
  };
  for (const ssf2t::test::DefectProof& proof : proofs) {
    if (program.stem().string() != "ssf2t_game_license_" + std::string(proof.name) + "_mutant_tests") continue;
    TestLicenseFollowsTheVerifiedFiles();
    TestTheLicenseRecordDecides();
    TestNoSettingsFileCanLockTheGame(dir);
    return ssf2t::test::ProveMutant(proof, g_failed);
  }
  std::printf("no mutant is named %s\n", program.stem().string().c_str());
  return 2;
}
#endif

}  // namespace

int main(int argc, char** argv) {
#if !defined(SSF2T_HAS_DEFECTS)
  if (argc > 1) {
    std::printf("usage: %s\n", argv[0]);
    return 2;
  }
#endif
  // The mutant builds of this suite run at the same time, so each process needs its own folder.
  const std::string name = "ssf2t_game_license_tests_" + std::to_string(std::random_device{}());
  const fs::path root = fs::temp_directory_path() / name;
  ssf2t::test::HeadlessApp app(name.c_str());
  if (!app.Start()) {
    std::printf("the runtime's modules did not start\n");
    return 1;
  }
  const fs::path dir = root / "files";
  std::error_code ec;
  fs::create_directories(dir, ec);
#if defined(SSF2T_HAS_DEFECTS)
  const ssf2t::test::DefectProof proof{"refusal_ignored", {"Started(dir / name) == \"refused\""}};
  const int result = argc == 2 && std::string(argv[1]) == "--defect=refusal_ignored"
                         ? ssf2t::test::ProveDefect(proof, [&dir] { TestAnInstallThatIsNotReadyNeverStarts(dir); }, g_failed)
                         : 2;
  app.Shutdown();
  rex::Shutdown();
  fs::remove_all(root, ec);
  return result;
#endif
#ifdef SSF2T_EXPECT_FAILURE
  const int mutant = RunMutant(argv[0], dir);
  app.Shutdown();
  rex::Shutdown();
  fs::remove_all(root, ec);
  return mutant;
#endif
  TestLicenseFollowsTheVerifiedFiles();
  TestTheLicenseRecordDecides();
  TestNoSettingsFileCanLockTheGame(dir);
  TestSettingsLoadFromAccentedFolders(dir);
  TestAnInstallThatIsNotReadyNeverStarts(dir / "not ready");
  TestAnInstallInAnAccentedFolderKeepsItsLicense(dir);
  TestLicenseIsAppliedBeforeEveryLaunch();
  TestTheProgramEndsForUnsafeMenus();
  TestRefusalsAreNamed();
  TestARetryAfterReconnectingIsAllowed();
  TestPurchaseScreenNeedsAMissingLicense();
  TestBothGamesReadTheLicenseBit();
  app.Shutdown();
  rex::Shutdown();  // closes the log file inside the folder
  fs::remove_all(root, ec);
  CHECK(!fs::exists(root));
  std::printf("%d checks, %d failures\n", g_checks, g_failures);
  return g_checks > 0 && g_failures == 0 ? 0 : 1;
}
