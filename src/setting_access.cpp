#include "setting_access.h"

#include <cstdint>
#include <cstdlib>
#include <optional>

#include <toml++/toml.hpp>

#include <rex/logging/log_category.h>

#include "platform.h"

namespace ssf2t {
namespace {

std::optional<std::string> NodeText(const toml::node& node) {
  if (const auto value = node.value_exact<bool>()) {
    return *value ? "true" : "false";
  }
  if (const auto value = node.value_exact<int64_t>()) {
    return std::to_string(*value);
  }
  if (const auto value = node.value_exact<double>()) {
    return std::to_string(*value);
  }
  return node.value_exact<std::string>();
}

void LoadTable(const toml::table& table, const std::string& prefix, rex::SettingLayer layer, bool old_names) {
  for (const auto& [key, node] : table) {
    const std::string name = prefix + std::string(key.str());
    if (!node.is_table() && HasOldPrefix(name) != old_names) {
      continue;
    }
    if (const toml::table* child = node.as_table()) {
      LoadTable(*child, name + ".", layer, old_names);
      continue;
    }
    const std::optional<std::string> text = NodeText(node);
    if (!text || !SetSettingText(name, *text, layer)) {
      REXLOG_WARN("Setting {} was refused and is ignored", name);
    }
  }
}

}  // namespace

void RegisterSettingAliases(rex::SettingsRegistry& registry) {
  for (const SettingAlias& alias : SettingAliases()) {
    registry.AddAlias(alias.flat, alias.name);
  }
}

rex::SettingBase* FindSetting(std::string_view key) {
  const std::string name = CanonicalSettingName(key);
  if (name.empty()) {
    return nullptr;
  }
  const auto found = rex::GetSettingsRegistry().Find(name);
  return found ? *found : nullptr;
}

std::string SettingText(std::string_view key) {
  const rex::SettingBase* setting = FindSetting(key);
  return setting ? setting->GetText() : std::string();
}

bool SettingBool(std::string_view key) { return SettingText(key) == "true"; }

int SettingInt(std::string_view key, int fallback) {
  const std::string text = SettingText(key);
  return text.empty() ? fallback : std::atoi(text.c_str());
}

bool SetSettingText(std::string_view key, std::string_view text, rex::SettingLayer layer) {
  const std::string name = CanonicalSettingName(key);
  return name.empty() || rex::GetSettingsRegistry().SetText(layer, name, text).has_value();
}

bool LoadSettingsFile(const std::filesystem::path& file, rex::SettingLayer layer) {
  try {
    // A file can hold both names of a setting; the current one is written last and wins.
    const toml::table table = toml::parse_file(Utf8(file));
    LoadTable(table, {}, layer, true);
    LoadTable(table, {}, layer, false);
    return true;
  } catch (const toml::parse_error& error) {
    REXLOG_ERROR("Cannot read {}: {}", Utf8(file.filename()), error.description());
    return false;
  }
}

void ApplyCommandLineSettings(const rex::CLIArgList& args) {
  for (const rex::CLIOption& option : args.GetOptions()) {
    std::string_view name = option.name;
    const bool negated = name.starts_with("no-");
    if (negated) {
      name.remove_prefix(3);
    }
    const std::string canonical = CanonicalSettingName(name);
    if (canonical.find('.') == std::string::npos) {
      continue;
    }
    const std::string text = negated ? "false" : std::string(option.value.value_or("true"));
    if (!SetSettingText(canonical, text, rex::SettingLayer::kCommandLine)) {
      REXLOG_WARN("Command line setting --{} was refused and is ignored", name);
    }
  }
}

}  // namespace ssf2t
