// Achievement metadata and persistence from the game's own XDBF, read the way the launcher reads it: with
// ReXGlue's modules loaded but not started, and no title. It needs game\extracted and skips without it. All writes go to a temporary
// user data folder.
// Run: ssf2t_achievement_metadata_tests [game folder]

#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

#include "launcher_achievements.h"
#include "launcher_services.h"
#include "title_runtime_support.h"

using namespace ssf2t;
using rex::filesystem::IFileSystemFactory;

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

constexpr uint32_t kEnglish = 1;
constexpr uint32_t kGerman = 3;

std::filesystem::path MakeTempUserData(const char* name) {
  const std::filesystem::path root = std::filesystem::temp_directory_path() / "ssf2t_achievement_tests" / name;
  std::error_code ec;
  std::filesystem::remove_all(root, ec);
  std::filesystem::create_directories(root, ec);
  return root;
}

bool HasAnyFile(const std::filesystem::path& folder) {
  std::error_code ec;
  for (const auto& entry : std::filesystem::recursive_directory_iterator(folder, ec)) {
    if (entry.is_regular_file(ec)) return true;
  }
  return false;
}

void TestCleanUserDataStartsLocked(IFileSystemFactory* files, const std::filesystem::path& game) {
  const std::filesystem::path user = MakeTempUserData("clean");
  LauncherAchievements list(files, game, user, kEnglish);
  CHECK(list.ok());
  const std::vector<AchievementEntry>& entries = list.entries();
  CHECK(entries.size() == 12);
  for (size_t i = 0; i < entries.size(); ++i) {
    CHECK(entries[i].info.id == i + 1);
    CHECK(entries[i].info.image_id == i + 1);
    CHECK(!entries[i].info.label.empty());
    CHECK(!entries[i].info.description.empty());
    CHECK(!entries[i].info.unachieved_description.empty());
    CHECK(!entries[i].unlocked);
  }
  const AchievementSummary summary = Summarize(entries);
  CHECK(summary.total == 12 && summary.unlocked == 0);
  CHECK(summary.total_gamerscore == 200 && summary.earned_gamerscore == 0);
  CHECK(!HasAnyFile(user));
}

// The file ReXGlue writes when the game unlocks achievement 10 (0x0A).
void TestPersistedUnlockIsRead(IFileSystemFactory* files, const std::filesystem::path& game) {
  const std::filesystem::path user = MakeTempUserData("unlocked");
  std::filesystem::create_directories(user / "achievements");
  {
    std::ofstream out(user / "achievements" / "584108A4.toml");
    out << "# Achievement unlock state - managed by ReXGlue runtime\n\n[unlocked.10]\nfiletime = 134368092736222312\n";
  }
  LauncherAchievements list(files, game, user, kEnglish);
  CHECK(list.ok());
  const AchievementSummary summary = Summarize(list.entries());
  CHECK(summary.unlocked == 1 && summary.total == 12);
  CHECK(summary.earned_gamerscore == 15 && summary.total_gamerscore == 200);
  for (const AchievementEntry& entry : list.entries()) CHECK(entry.unlocked == (entry.info.id == 10));
}

// Each list reads the strings for the language it is given.
void TestLanguageSelectsStrings(IFileSystemFactory* files, const std::filesystem::path& game) {
  const std::filesystem::path user = MakeTempUserData("language");
  for (const uint32_t language : {kEnglish, kGerman}) {
    LauncherAchievements list(files, game, user, language);
    CHECK(list.ok() && list.language() == language);
    CHECK(list.entries().size() == 12);
    CHECK(!list.entries().empty() && !list.entries()[0].info.label.empty());
  }
}

void TestMissingGameFilesFailCleanly(IFileSystemFactory* files) {
  const std::filesystem::path user = MakeTempUserData("missing");
  LauncherAchievements list(files, user / "no_game", user, kEnglish);
  CHECK(!list.ok());
  CHECK(list.entries().empty());
}

// The launcher runs here, before the modules start.
class LauncherTime final : public test::HeadlessApp {
 public:
  explicit LauncherTime(std::filesystem::path game)
      : HeadlessApp("ssf2t_achievement_metadata_tests"), game_(std::move(game)) {}
  bool ran = false;

 protected:
  void OnRegisterModules(std::vector<rex::IModule*>& modules) override {
    HeadlessApp::OnRegisterModules(modules);
    modules.push_back(&services_);
  }
  rex::Result<void> OnConfigure(rex::SettingsRegistry&) override {
    IFileSystemFactory* const files = services_.files();
    CHECK(files != nullptr);
    TestCleanUserDataStartsLocked(files, game_);
    TestPersistedUnlockIsRead(files, game_);
    TestLanguageSelectsStrings(files, game_);
    TestMissingGameFilesFailCleanly(files);
    ran = true;
    return rex::Ok();
  }

 private:
  std::filesystem::path game_;
  LauncherServices services_;
};

}  // namespace

int main(int argc, char** argv) {
  std::filesystem::path game = std::filesystem::path(SSF2T_SOURCE_DIR) / "game" / "extracted";
  if (argc > 1) game = argv[1];
  std::error_code ec;
  if (!std::filesystem::exists(game / "default.xex", ec)) {
    std::printf("skipped: no default.xex in %s\n", game.string().c_str());
    return 77;
  }
  LauncherTime app(game);
  if (!app.Start() || !app.ran) {
    std::printf("ReXGlue's modules did not start\n");
    return 1;
  }
  std::printf("%d checks, %d failures\n", g_checks, g_failures);
  return g_failures ? 1 : 0;
}
