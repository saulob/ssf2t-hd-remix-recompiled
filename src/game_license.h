#pragma once

#include <cstdint>
#include <filesystem>
#include <optional>

#include "game_files.h"

namespace ssf2t {

inline constexpr char kLicenseSetting[] = "license_mask";
inline constexpr uint32_t kNoLicense = 0;

// The game is a trial unless bit 0 is set. Verified files without a readable license record keep the full game.
constexpr uint32_t LicenseFor(GameFiles state, std::optional<uint32_t> record = std::nullopt) {
  const bool licensed = state == GameFiles::kReady && (!record || (*record & kFullLicense));
  return licensed ? kFullLicense : kNoLicense;
}

// Sets the license the game reads, over every settings file and the command line.
// False when the runtime does not hold the value afterwards.
bool ApplyGameLicense(GameFiles state, std::optional<uint32_t> record = std::nullopt, bool unreadable_record = false);

// The launcher can install or replace the files, so they are checked and licensed right before the title launches.
// `refuse` takes the place of `launch` when they are not ready, not licensed or the license was not applied: there is no
// trial to fall back to.
template <typename Launch, typename Refuse>
auto StartTitle(const std::filesystem::path& game_dir, Launch&& launch, Refuse&& refuse) -> decltype(launch()) {
  const GameCheck check = CheckGameFiles(game_dir);
  const std::optional<uint32_t> record = ReadLicenseRecord(game_dir);
  const bool applied = ApplyGameLicense(check.state, record, !record && HasLicenseRecord(game_dir));
  if (!applied || LicenseFor(check.state, record) != kFullLicense) return refuse(check);
  return launch();
}

}  // namespace ssf2t
