// The player's settings from the launcher to the game, with the real settings code and file: every change arrives, and
// how the launcher was drawn changes nothing of the game's.

#include <chrono>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <rex/settings_registry.h>

#include "crash_report.h"
#include "diagnostics.h"
#include "fight_area.h"
#include "game_files.h"
#include "graphics_adapters.h"
#include "infinite_time.h"
#include "launcher_arguments.h"
#include "launcher_scenarios.h"
#include "localization/active_language.h"
#include "platform.h"
#include "settings.h"
#include "system_info.h"

// The machine and the game's hooks, which the settings code also talks to.
namespace ssf2t {
void ApplyAspectRatio(rex::SettingLayer) {}
void SetFightAreaFill(bool) {}
void SetInfiniteTimeEnabled(bool) {}
void SetCrashRuntimeState(const char*, const char*, const char*, const char*) {}
std::vector<GraphicsAdapter> ListGraphicsAdapters() {
  std::vector<GraphicsAdapter> adapters(2);
  adapters[0].index = 0;
  adapters[0].name = "First card";
  adapters[1].index = 1;
  adapters[1].name = "Second card";
  return adapters;
}
GraphicsAdapterDetails EffectiveGraphicsAdapter(int) { return {}; }
GameCheck CheckGameFiles(const std::filesystem::path&) { return {}; }
std::vector<std::string> FormatStartupDiagnostics(const StartupDiagnostics&) { return {}; }
std::string PresentationText(bool) { return {}; }
std::string OsDescription() { return {}; }
std::string CpuDescription() { return {}; }
int LogicalProcessorCount() { return 1; }
int UsableProcessorCount() { return 1; }
const char* GraphicsBackendName() { return ""; }
namespace localization {
std::string g_active_language;
void SetActiveLanguage(std::string_view key) { g_active_language = key; }
}  // namespace localization
}  // namespace ssf2t

namespace ssf2t::test {
namespace {

namespace fs = std::filesystem;
using launcher_scenarios::Result;

constexpr const char* kKeys[] = {"fullscreen",
                                 "window_width",
                                 "window_height",
                                 "monitor",
                                 kTearingSetting,
                                 "present_letterbox",
                                 "swap_post_effect",
                                 "ssf2t_graphics_adapter",
                                 "ssf2t_aspect_ratio",
                                 "ssf2t_language",
                                 "resolution_scale",
                                 "ssf2t_internal_render_scale",
                                 "ssf2t_msaa_compatibility",
                                 "ssf2t_skip_intro",
                                 "ssf2t_player_1_name"};

// One start of the program, up to the launcher, with this settings file.
class Start {
 public:
  explicit Start(const std::string& settings) {
    std::error_code ec;
    fs::remove_all(dir_, ec);
    fs::create_directories(dir_);
    std::ofstream(shipped_) << "swap_post_effect = \"none\"\nssf2t_aspect_ratio = \"16:9\"\n";
    std::ofstream(file_) << "present_letterbox = true\nswap_post_effect = \"none\"\n" << settings;
    registered_ = rex::GetSettingsRegistry().Register(Settings()).has_value();
    for (const char* key : kKeys) {
      if (rex::SettingBase* setting = FindSetting(key)) (void)setting->Reset();
    }
    LoadPlayerSettings(file_);
    game.Capture(file_, shipped_);
  }
  ~Start() {
    rex::GetSettingsRegistry().Unregister(Settings());
    std::error_code ec;
    fs::remove_all(dir_, ec);
  }

  bool ready() const { return registered_; }
  std::string File() const {
    std::ifstream in(file_, std::ios::binary);
    std::string text{std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
    std::erase(text, '\r');
    return text;
  }
  static std::map<std::string, std::string> InGame() {
    std::map<std::string, std::string> values;
    for (const char* key : kKeys) values[key] = SettingText(key);
    return values;
  }

  GameSettings game;

 private:
  fs::path dir_ = fs::temp_directory_path() /
                  ("ssf2t_launcher_handover_" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
  fs::path file_ = dir_ / "settings.toml";
  fs::path shipped_ = dir_ / "shipped.toml";
  bool registered_ = false;
};

const std::string kTearing = kTearingSetting;

void ChangesArrive(Result& result) {
  Start start(kTearing + " = false\nssf2t_aspect_ratio = \"16:9\"\nfullscreen = true\n");
  result.Check(start.ready() && start.game.Get(kTearing) == "false", "the launcher shows the player's settings");
  const std::map<std::string, std::string> wanted = {{"ssf2t_aspect_ratio", "21:9"}, {"ssf2t_language", "pt-BR"},
                                                     {"fullscreen", "false"},        {"window_width", "1280"},
                                                     {kTearing, "true"},             {"swap_post_effect", "fxaa"},
                                                     {"present_letterbox", "false"}, {"ssf2t_player_1_name", "SAGAT"}};
  const auto before = Start::InGame();
  for (const auto& [key, value] : wanted) start.game.Set(key, value);
  result.Check(Start::InGame() == before, "nothing changes in the game while the launcher is open");
  result.Check(start.game.Save(), "Play saves them");
  const std::string file = start.File();
  result.Check(file.find("ssf2t_aspect_ratio = \"21:9\"") != std::string::npos && file.find(kTearing + " = true") != std::string::npos &&
                   file.find("swap_post_effect = \"fxaa\"") != std::string::npos,
               "in the player's file, the settings of a renderer that is not loaded included");
  start.game.Apply();
  const auto after = Start::InGame();
  bool all = true;
  for (const auto& [key, value] : wanted) all = all && after.at(key) == value;
  result.Check(all, "every change made in the launcher reaches the game");
}

void NothingChanged(Result& result) {
  const Start start(kTearing + " = true\nssf2t_graphics_adapter = \"1\"\nresolution_scale = 2\nwindow_width = 1600\n");
  const auto before = Start::InGame();
  start.game.Apply();
  result.Check(start.ready() && Start::InGame() == before, "Play without a change leaves every setting as it was");
}

struct Option {
  std::string_view name;
  std::optional<std::string_view> value;
};

void GraphicsCardKept(Result& result) {
  const Start start("ssf2t_graphics_adapter = \"1\"\n");
  const LauncherArguments arguments = ReadLauncherArguments(std::vector<Option>{{"launcher-renderer", "software"}}, true);
  result.Check(arguments.renderer == kRendererSoftware, "the launcher is asked to use software");
  start.game.Apply();
  result.Check(SettingText("ssf2t_graphics_adapter") == "1", "the game keeps the graphics card the player chose");
}

void MissingCardKept(Result& result) {
  Start start("ssf2t_graphics_adapter = \"7\"\n");
  start.game.Substitute("ssf2t_graphics_adapter", "0");
  result.Check(start.game.Get("ssf2t_graphics_adapter") == "0", "the launcher shows the card that stands in for a missing one");
  start.game.Set("resolution_scale", "2");
  result.Check(start.game.Save() && start.File().find("ssf2t_graphics_adapter = \"7\"") != std::string::npos,
               "the player's file keeps the missing card");
  start.game.Set("ssf2t_graphics_adapter", "1");
  result.Check(start.game.Save() && start.File().find("ssf2t_graphics_adapter = \"1\"") != std::string::npos,
               "until another one is chosen");
}

void FrameLimitKept(Result& result) {
  const Start start(kTearing + " = false\nresolution_scale = 3\n");
  start.game.Apply();
  result.Check(SettingText(kTearing) == "false", "the game keeps the VSync the player chose, its only frame limit");
  result.Check(SettingText("resolution_scale") == "3", "and its resolution");
}

void DefaultsBeforeTheRenderer(Result& result) {
  Start start(kTearing + " = false\nssf2t_aspect_ratio = \"21:9\"\n");
  start.game.ResetToDefaults();
  result.Check(start.game.Get("ssf2t_aspect_ratio") == "16:9" && start.game.Get(kTearing) == "true" &&
                   start.game.Get("present_letterbox") == "true" && start.game.Get("swap_post_effect") == "none",
               "Reset all settings knows the renderer's defaults before the renderer is loaded");
}

void MessagesInSavedLanguage(Result& result) {
  for (const auto& [saved, language] : {std::pair{"ssf2t_language = \"pt-BR\"\n", "pt-BR"}, std::pair{"", "en-US"},
                                        std::pair{"ssf2t_language = \"xx\"\n", "en-US"}}) {
    const Start start(saved);
    localization::g_active_language = "none";
    SelectSavedLanguage();
    result.Check(localization::g_active_language == language,
                 std::string("a start that ends before the launcher speaks ") + language);
  }
}

constexpr launcher_scenarios::Scenario kScenarios[] = {
    {"messages_in_saved_language", MessagesInSavedLanguage},
    {"nothing_changed", NothingChanged},
    {"graphics_card_kept", GraphicsCardKept},
    {"missing_card_kept", MissingCardKept},
    {"frame_limit_kept", FrameLimitKept},
    {"defaults_before_the_renderer", DefaultsBeforeTheRenderer},
    // Last: what it sets while the game runs outlives its settings file.
    {"changes_arrive", ChangesArrive},
};

}  // namespace

std::span<const launcher_scenarios::Scenario> Scenarios() { return kScenarios; }

}  // namespace ssf2t::test
