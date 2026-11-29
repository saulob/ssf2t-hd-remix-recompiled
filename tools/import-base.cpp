// The command-line entry point for the launcher's XBLA installer.
#include <cstdio>

#include "game_files.h"
#include "updater/sha256.h"

int main(int argc, char** argv) {
  if (argc != 3) {
    std::fprintf(stderr, "Usage: import-base PACKAGE GAME_DIRECTORY\n");
    return 2;
  }
  const std::filesystem::path target = argv[2];
  const auto result = ssf2t::InstallFromPackage(argv[1], target, ssf2t::InstallKind::kGame);
  if (!result.ok()) {
    const auto message = ssf2t::DescribeInstall(result);
    std::fprintf(stderr, "%s\n%s\n%s\n", message.title.c_str(), message.text.c_str(), result.detail.c_str());
    return 1;
  }
  std::string error;
  const auto digest = trg::update::Sha256FileHex(target / "default.xex", error);
  if (digest != ssf2t::kXexSha256) {
    std::fprintf(stderr, "default.xex SHA-256 verification failed: %s\n", error.empty() ? digest.c_str() : error.c_str());
    return 1;
  }
  std::printf("Installed %zu files (%llu bytes). default.xex SHA-256 %s\n", result.files,
              static_cast<unsigned long long>(result.bytes), digest.c_str());
}
