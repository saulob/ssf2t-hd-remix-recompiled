// Game file checks for a program that holds only the 0.0.1.3 image (SSF2T_TITLE_UPDATE_IMAGE=0): the base game alone is
// ready, and a valid Title Update file stays a valid file that this program simply cannot run.
// Run: ssf2t_game_files_base_only_tests [default.xex]

#include <cstdio>
#include <filesystem>
#include <fstream>

#include "game_files.h"
#include "localization/active_language.h"

#if SSF2T_TITLE_UPDATE_IMAGE
#error build this test with SSF2T_TITLE_UPDATE_IMAGE=0
#endif

using namespace ssf2t;
namespace fs = std::filesystem;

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

void TestPackageInstructions() {
  const std::string help = GamePackageHelp();
  CHECK(help.find(kXexVersion) != std::string::npos && help.find("Title Update") == std::string::npos);
  GameCheck files;
  CHECK(DescribeGameFilesProblem(files).find("Install Game") != std::string::npos);
  CHECK(DescribePlayCard(files).detail.find("Title Update") == std::string::npos);
  files.state = GameFiles::kUnsupported;
  CHECK(DescribeGameFilesProblem(files).find(kTitleUpdateVersion) == std::string::npos);
  files.state = GameFiles::kUpdateOnly;
  CHECK(DescribeGameFilesProblem(files).find("Click Remove Title Update") != std::string::npos);
  CHECK(DescribePlayCard(files).detail.find(kTitleUpdateVersion) == std::string::npos);
  files.state = GameFiles::kUpdateUnsupported;
  CHECK(DescribeGameFilesProblem(files).find("Click Remove Title Update") != std::string::npos);
  CHECK(DescribePlayCard(files).detail.find(kXexVersion) != std::string::npos);
  files.state = GameFiles::kReady;
  files.guest = GuestVersion::kTitleUpdate023;
  CHECK(DescribeInstalled({}, files).text.find("Click Remove Title Update") != std::string::npos);
  files.guest = GuestVersion::kBase013;
  CHECK(DescribeInstalled({}, files).text == "Press Play to start the game.");
  CHECK(DescribeRemoved({true, files}).text == "The game is back to version 0.0.1.3.");
  CHECK(DescribeInstall(InstallStatus::kSelectedTitleUpdate).text.find("Install Game") != std::string::npos);
  CHECK(DescribeInstall(InstallStatus::kNotGamePackage).text.find("Title Update") == std::string::npos);

  localization::SetActiveLanguage("pt-BR");
  CHECK(std::string(GamePackageHelp()).find("pacote original") != std::string::npos);
  CHECK(DescribeGameFilesProblem({}).find("Instalar Jogo") != std::string::npos);
  files.state = GameFiles::kUpdateOnly;
  CHECK(DescribeGameFilesProblem(files).find("Remover Title Update") != std::string::npos);
  localization::SetActiveLanguage("en-US");
}

void TestBaseAloneIsReady(const fs::path& xex, const fs::path& xexp) {
  CHECK(!kTitleUpdateImageBuilt);
  const fs::path dir = fs::temp_directory_path() / "ssf2t_game_files_base_only_tests";
  std::error_code ec;
  fs::remove_all(dir, ec);
  fs::create_directories(dir, ec);
  fs::copy_file(xex, dir / "default.xex");
  std::ofstream(dir / kAssetArchive, std::ios::binary).close();
  fs::resize_file(dir / kAssetArchive, kAssetArchiveSize);

  GameCheck check = CheckGameFiles(dir);
  CHECK(check.state == GameFiles::kReady);
  CHECK(SelectGuest(check) == GuestVersion::kBase013);
  CHECK(DescribePlayCard(check).title == "Ready to play");
  CHECK(!DescribeGameButtons(check).update_available);

  if (!xexp.empty()) {
    fs::copy_file(xexp, dir / kTitleUpdateFile);
    check = CheckGameFiles(dir);
    CHECK(check.state == GameFiles::kReady && check.guest == GuestVersion::kTitleUpdate023);
    CHECK(check.xexp_crc32 == 0x38DE2310);
    CHECK(!SelectGuest(check));
    CHECK(DescribePlayCard(check).title != "Different Title Update");
    CHECK(DescribeGameButtons(check).update_label == "Remove Title Update");

    const RemoveResult removed = RemoveTitleUpdate(dir);
    CHECK(removed.removed);
    CHECK(SelectGuest(removed.files) == GuestVersion::kBase013);
  }
  fs::remove_all(dir, ec);
}

}  // namespace

int main(int argc, char** argv) {
  TestPackageInstructions();
  fs::path xex = fs::path(SSF2T_SOURCE_DIR) / "game" / "extracted" / "default.xex";
  if (argc > 1) xex = argv[1];
  std::error_code ec;
  if (!fs::exists(xex, ec)) {
    std::printf("skipped: no default.xex at %s\n", xex.string().c_str());
    return g_failures ? 1 : 0;
  }
  const fs::path xexp = xex.parent_path() / kTitleUpdateFile;
  TestBaseAloneIsReady(xex, fs::exists(xexp, ec) ? xexp : fs::path());
  std::printf("%d checks, %d failures\n", g_checks, g_failures);
  return g_failures ? 1 : 0;
}
