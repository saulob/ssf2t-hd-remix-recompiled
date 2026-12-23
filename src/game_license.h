#pragma once

#include <cstdint>
#include <filesystem>
#include <optional>

#include "game_files.h"

namespace ssf2t {

inline constexpr char kLicenseSetting[] = "license_mask";
inline constexpr uint32_t kNoLicense = 0;

// The game shows its purchase screens and locks its online modes unless bit 0 is set. Installs that predate the
// license record keep the full game.
constexpr uint32_t LicenseFor(GameFiles state, std::optional<uint32_t> record = std::nullopt) {
  const bool licensed = state == GameFiles::kReady && (!record || (*record & kFullLicense));
  return licensed ? kFullLicense : kNoLicense;
}

// Sets the license the game reads, over every settings file and the command line.
// False when the runtime does not hold the value afterwards.
bool ApplyGameLicense(GameFiles state, std::optional<uint32_t> record = std::nullopt);

// The launcher can install or replace the files, so the license is decided right before the title launches.
template <typename Launch>
auto StartTitle(const std::filesystem::path& game_dir, Launch&& launch) {
  ApplyGameLicense(CheckGameFiles(game_dir).state, ReadLicenseRecord(game_dir));
  return launch();
}

}  // namespace ssf2t
