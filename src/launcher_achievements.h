#pragma once

#include <cstdint>
#include <filesystem>
#include <vector>

#include <imgui.h>

#include "achievement_icons.h"
#include "achievement_list.h"

namespace rex::filesystem {
class IFileSystemFactory;
}  // namespace rex::filesystem

namespace ssf2t {

// The achievements for the launcher, read before the title is loaded: the catalog and the icons come from
// default.xex and the unlocks from the file the title's own store writes.
class LauncherAchievements {
 public:
  // `language` is the XC_LANGUAGE the strings are read in.
  LauncherAchievements(rex::filesystem::IFileSystemFactory* files, const std::filesystem::path& game_dir,
                       const std::filesystem::path& user_dir, uint32_t language);

  bool ok() const { return !entries_.empty(); }
  uint32_t language() const { return language_; }
  const std::vector<AchievementEntry>& entries() const { return entries_; }
  // Call it while a dialog draws. Empty until the frame after the icon was first asked for.
  ImTextureID Icon(const rex::Achievement& info);

 private:
  std::vector<AchievementEntry> entries_;
  AchievementIconCache icons_;
  uint32_t language_ = 0;
};

}  // namespace ssf2t
