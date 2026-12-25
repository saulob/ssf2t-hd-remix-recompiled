#pragma once

#include <filesystem>
#include <optional>
#include <string>
#include <string_view>

#include <rex/cli.h>
#include <rex/setting.h>
#include <rex/settings_registry.h>

#include "setting_names.h"

namespace ssf2t {

// Every function takes the flat or the current name of a setting.

// Lets the command line, the environment and a --config_file use the flat names.
void RegisterSettingAliases(rex::SettingsRegistry& registry);

// Null when no loaded module has the setting.
rex::SettingBase* FindSetting(std::string_view key);

// The setting's text, empty when nothing has the setting. The game's renderer registers its settings only once it is
// loaded, after the launcher: until then this is the value it will start with.
std::string SettingText(std::string_view key);

struct SettingTraits {
  bool quoted = false;  // a string in the settings file
  std::string default_text;
};
// Nothing when no module has the setting, nor will have it once the renderer is loaded.
std::optional<SettingTraits> DescribeSetting(std::string_view key);
bool SettingBool(std::string_view key);
int SettingInt(std::string_view key, int fallback = 0);

// Sets the value at the layer. A setting whose module is not loaded yet takes it once it is. False when the setting
// refuses the value.
bool SetSettingText(std::string_view key, std::string_view text, rex::SettingLayer layer = rex::SettingLayer::kRuntime);

// Reads a TOML file of flat or current names into the layer. A refused line is reported and the others still apply.
// False when the file cannot be read.
bool LoadSettingsFile(const std::filesystem::path& file, rex::SettingLayer layer);

// Applies the command line's settings now, before ReXGlue does, so settings derived from them can be set.
void ApplyCommandLineSettings(const rex::CLIArgList& args);

}  // namespace ssf2t
