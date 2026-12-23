#include "launcher_achievements.h"

#include <format>
#include <fstream>
#include <set>
#include <span>
#include <string>
#include <utility>

#include <toml++/toml.hpp>

#include <rex/filesystem/file_system_factory.h>
#include <rex/kernel/types/content.h>
#include <rex/logging/log_category.h>
#include <rex/module.h>

namespace ssf2t {
namespace {

namespace fs = std::filesystem;

std::vector<uint8_t> ReadFile(const fs::path& file) {
  std::ifstream stream(file, std::ios::binary | std::ios::ate);
  if (!stream) return {};
  std::vector<uint8_t> bytes(size_t(stream.tellg()));
  stream.seekg(0);
  stream.read(reinterpret_cast<char*>(bytes.data()), std::streamsize(bytes.size()));
  return stream ? bytes : std::vector<uint8_t>();
}

// <user_dir>/achievements/<TITLEID>.toml holds one [unlocked.<id>] table, or one id in an array, per unlock.
std::set<uint32_t> ReadUnlockedIds(const fs::path& user_dir, uint32_t title_id) {
  std::set<uint32_t> ids;
  const std::vector<uint8_t> bytes = ReadFile(user_dir / "achievements" / std::format("{:08X}.toml", title_id));
  if (bytes.empty()) return ids;
  try {
    const toml::table parsed = toml::parse(std::string_view(reinterpret_cast<const char*>(bytes.data()), bytes.size()));
    if (const toml::table* unlocked = parsed["unlocked"].as_table()) {
      for (const auto& entry : *unlocked) ids.insert(uint32_t(std::stoul(std::string(entry.first.str()))));
    } else if (const toml::array* list = parsed["unlocked"].as_array()) {
      for (const toml::node& node : *list) ids.insert(uint32_t(node.value_or<int64_t>(0)));
    }
  } catch (const std::exception& error) {
    REXLOG_WARN("Launcher achievements: the unlock file is not readable: {}", error.what());
  }
  return ids;
}

}  // namespace

LauncherAchievements::LauncherAchievements(const fs::path& game_dir, const fs::path& user_dir, uint32_t language)
    : language_(language) {
  auto* factory = REX_INTERFACE(rex::filesystem::IFileSystemFactory);
  const std::vector<uint8_t> xex = ReadFile(game_dir / "default.xex");
  if (!factory || xex.empty()) {
    REXLOG_WARN("Launcher achievements: default.xex could not be loaded");
    return;
  }
  auto opened = factory->OpenXEXTitleXDBF(std::span<const uint8_t>(xex));
  if (!opened || !opened->xdbf || !opened->xdbf->IsValid()) {
    REXLOG_WARN("Launcher achievements: default.xex has no readable achievement data");
    return;
  }
  const rex::filesystem::IXDBFTitleData& xdbf = *opened->xdbf;
  const rex::kernel::XLanguage text = xdbf.GetSupportedLanguage(rex::kernel::ToXLanguage(language));
  const std::set<uint32_t> unlocked = ReadUnlockedIds(user_dir, opened->title_id);
  std::vector<AchievementEntry> entries;
  for (const auto& raw : xdbf.GetAchievements()) {
    rex::Achievement info;
    info.id = uint16_t(raw.id);
    if (info.id == 0) continue;
    info.label = xdbf.GetStringTableEntry(text, uint16_t(raw.label_id));
    info.description = xdbf.GetStringTableEntry(text, uint16_t(raw.description_id));
    info.unachieved_description = xdbf.GetStringTableEntry(text, uint16_t(raw.unachieved_id));
    info.image_id = uint32_t(raw.image_id);
    info.gamerscore = uint16_t(raw.gamerscore);
    info.flags = uint32_t(raw.flags);
    info.unlocked = unlocked.contains(info.id);
    icons_.AddFromXdbf(xdbf, info.image_id);
    const bool is_unlocked = info.unlocked;
    entries.push_back({std::move(info), is_unlocked});
  }
  entries_ = InGameOrder(std::move(entries));
}

ImTextureID LauncherAchievements::Icon(const rex::Achievement& info) {
  UiTexture* icon = icons_.GetIcon(info);
  return icon ? icon->Id() : ImTextureID{};
}

}  // namespace ssf2t
