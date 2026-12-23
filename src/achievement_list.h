#pragma once

#include <algorithm>
#include <string>
#include <utility>
#include <vector>

#include <rex/title.h>

#include "overlay_rules.h"

namespace ssf2t {

struct AchievementEntry {
  rex::Achievement info;
  bool unlocked = false;
};

inline std::vector<AchievementEntry> InGameOrder(std::vector<AchievementEntry> entries) {
  std::stable_sort(entries.begin(), entries.end(),
                   [](const AchievementEntry& a, const AchievementEntry& b) { return a.info.id < b.info.id; });
  return entries;
}

// The store's achievements in the game's own order with their unlock state. The in-game overlay and the launcher
// both list this, and nothing else holds achievement state.
template <typename Manager>
std::vector<AchievementEntry> ListAchievements(Manager& manager) {
  std::vector<AchievementEntry> entries;
  for (auto& info : manager.ListAchievements()) {
    const bool unlocked = manager.IsUnlocked(info.id);
    entries.push_back({std::move(info), unlocked});
  }
  return InGameOrder(std::move(entries));
}

inline AchievementSummary Summarize(const std::vector<AchievementEntry>& entries) {
  std::vector<uint32_t> gamerscores;
  std::vector<bool> unlocked;
  for (const AchievementEntry& entry : entries) {
    gamerscores.push_back(entry.info.gamerscore);
    unlocked.push_back(entry.unlocked);
  }
  return Summarize(gamerscores, unlocked);
}

// The earned description once unlocked, the locked one before, falling back when the title has no locked text.
inline const std::string& EntryDescription(const AchievementEntry& entry) {
  return entry.unlocked || entry.info.unachieved_description.empty() ? entry.info.description
                                                                      : entry.info.unachieved_description;
}

}  // namespace ssf2t
