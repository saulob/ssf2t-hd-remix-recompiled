// The CPU Opponent Colors option of issue #20 outside the game: the settings file, the production settings code and the
// real launcher row in a headless ImGui context, with keyboard and controller, both languages and every display scale.
// Run: ssf2t_cpu_palette_setting_tests

#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <memory>
#include <sstream>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <imgui.h>
#include <imgui_internal.h>

#include <rex/settings_registry.h>

#include "character/cpu_palette.h"
#include "character/cpu_palette_row.h"
#include "crash_report.h"
#include "diagnostics.h"
#include "fight_area.h"
#include "game_files.h"
#include "graphics_adapters.h"
#include "infinite_time.h"
#include "language_setting.h"
#include "localization/active_language.h"
#include "localization/ui_text.h"
#include "online_setting.h"
#include "platform.h"
#include "settings.h"
#include "system_info.h"
#include "trg/launcher.h"
#include "updater/sha256.h"

namespace fs = std::filesystem;

// The machine and the game's hooks, which the settings code also talks to.
namespace ssf2t {
void ApplyAspectRatio(rex::SettingLayer) {}
void SetFightAreaFill(bool) {}
void SetInfiniteTimeEnabled(bool) {}
void SetCrashRuntimeState(const char*, const char*, const char*, const char*) {}
std::vector<GraphicsAdapter> ListGraphicsAdapters() { return {}; }
GraphicsAdapterDetails EffectiveGraphicsAdapter(int) { return {}; }
GameCheck CheckGameFiles(const fs::path&) { return {}; }
std::vector<std::string> FormatStartupDiagnostics(const StartupDiagnostics&) { return {}; }
std::string PresentationText(bool) { return {}; }
std::string OsDescription() { return {}; }
std::string CpuDescription() { return {}; }
int LogicalProcessorCount() { return 1; }
const char* GraphicsBackendName() { return ""; }
}  // namespace ssf2t
namespace trg::update {
std::string Sha256FileHex(const fs::path&, std::string&) { return {}; }
}  // namespace trg::update

using namespace ssf2t;
using character::CpuPalette;

namespace {

int g_failures = 0;
int g_checks = 0;

void Check(bool ok, const std::string& what) {
  ++g_checks;
  if (ok) return;
  ++g_failures;
  std::printf("  FAIL %s\n", what.c_str());
}

std::string ReadFile(const fs::path& path) {
  std::ifstream in(path, std::ios::binary);
  std::ostringstream text;
  text << in.rdbuf();
  std::string all = text.str();
  std::erase(all, '\r');
  return all;
}

size_t Count(const std::string& text, std::string_view part) {
  size_t count = 0;
  for (size_t at = text.find(part); at != std::string::npos; at = text.find(part, at + part.size())) ++count;
  return count;
}

// One start of the port with the player's settings file, and the launcher's view of it.
struct Session {
  fs::path dir = fs::temp_directory_path() / "ssf2t_cpu_palette_setting_tests";
  fs::path file = dir / "settings.toml";
  GameSettings settings;

  Session() {
    std::error_code ec;
    fs::remove_all(dir, ec);
    fs::create_directories(dir);
    std::ofstream(dir / "shipped.toml") << "# the shipped settings\n";
    Start();
  }
  ~Session() {
    std::error_code ec;
    fs::remove_all(dir, ec);
  }

  void Start() {
    for (const char* key : {character::kCpuPaletteSetting, kOnlineEnabledSetting}) {
      rex::SettingBase* setting = FindSetting(key);
      Check(setting && setting->Reset().has_value(), std::string(key) + " is registered");
    }
    LoadPlayerSettings(file);
    settings.Capture(file, dir / "shipped.toml");
    settings.MarkWindowCreated();
    settings.MarkRuntimeBuilt();
  }
  void StartWith(const std::string& text) {
    std::ofstream(file, std::ios::binary) << text;
    Start();
  }
  // What the hook in the game reads.
  static CpuPalette InGame() { return character::CpuPaletteFor(Settings().cpu_palette.Get()).palette; }
  std::string Stored() const { return settings.Get(character::kCpuPaletteSetting, character::kDefaultCpuPalette); }
};

// The row between two other controls, on a page of the real launcher.
class Screen {
 public:
  explicit Screen(trg::SettingsStore& settings, float scale = 1.0f) {
    context_ = ImGui::CreateContext();
    ImGuiIO& io = ImGui::GetIO();
    io.IniFilename = nullptr;
    io.DisplaySize = ImVec2(1280 * scale, 720 * scale);
    io.BackendFlags |= ImGuiBackendFlags_RendererHasTextures | ImGuiBackendFlags_HasGamepad;
    io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard | ImGuiConfigFlags_NavEnableGamepad;
    ImGui::GetStyle().FontScaleMain = scale;
    trg::SetTranslator([](const char* english) { return Tr(english); });
    trg::LauncherConfig config;
    config.fonts = trg::LoadSystemFonts();
    config.settings = &settings;
    config.theme = trg::Theme::Midnight();
    config.branding.title = "TEST";
    config.pages = {{"Gameplay", "", [this](trg::Ui& ui) { Page(ui); }, nullptr}};
    launcher_ = std::make_unique<trg::Launcher>(std::move(config));
    Frames(4);
  }
  ~Screen() {
    launcher_.reset();
    ImGui::DestroyContext(context_);
    trg::SetTranslator(nullptr);
  }

  void Frames(int count) {
    for (int i = 0; i < count; ++i) {
      ImGui::GetIO().DeltaTime = 1.0f / 60.0f;
      ImGui::NewFrame();
      if (launcher_->Frame() != trg::Result::kNone) ++left_launcher;
      ImGui::Render();
    }
  }
  void Press(ImGuiKey key) {
    ImGui::GetIO().AddKeyEvent(key, true);
    Frames(1);
    ImGui::GetIO().AddKeyEvent(key, false);
    Frames(4);
  }
  void FocusFirst() {
    focus_first_ = true;
    Frames(3);
  }
  const ImGuiWindow* Body() const {
    for (const ImGuiWindow* window : context_->Windows) {
      if (window->Active && std::strstr(window->Name, "##page_body")) return window;
    }
    return nullptr;
  }
  bool ListOpen() const { return context_->OpenPopupStack.Size > 0; }

  bool Fits(std::string* what) const {
    const auto fail = [what](const std::string& text) {
      *what = text;
      return false;
    };
    if (label_width > label_room) return fail("the label");
    for (size_t i = 0; i < std::size(option_widths); ++i) {
      if (option_widths[i] > option_room || option_widths[i] > list_room) return fail(character::kCpuPaletteOptions[i].label);
    }
    const ImGuiWindow* body = Body();
    if (!body || body->ScrollMax.x > 0.0f || body->ScrollMax.y > 0.0f) return fail("the page");
    if (row_bottom + 0.5f < row_top + label_height + help_height) return fail("the help text");
    return true;
  }

  bool first_focused = false, row_focused = false, last_focused = false;
  int left_launcher = 0;
  float label_width = 0, label_room = 0, label_height = 0, help_height = 0, row_top = 0, row_bottom = 0;
  float option_widths[std::size(character::kCpuPaletteOptions)] = {};
  float option_room = 0, list_room = 0;

 private:
  void Page(trg::Ui& ui) {
    ui.Row("First");
    ImGui::Button("first", ImVec2(-FLT_MIN, 0));
    if (std::exchange(focus_first_, false)) {
      ImGui::FocusItem();
      ImGui::SetNavCursorVisible(true);
    }
    first_focused = ImGui::IsItemFocused();
    row_top = ImGui::GetItemRectMax().y;

    character::CpuPaletteRow(ui);
    if (!ListOpen()) {
      row_focused = ImGui::IsItemFocused();
      Measure(ui, ImGui::GetItemRectMin(), ImGui::GetItemRectMax());
    }

    ui.Row("Last");
    ImGui::Button("last", ImVec2(-FLT_MIN, 0));
    last_focused = ImGui::IsItemFocused();
    row_bottom = ImGui::GetItemRectMin().y;
  }

  void Measure(trg::Ui& ui, ImVec2 min, ImVec2 max) {
    const ImGuiStyle& style = ImGui::GetStyle();
    const ImGuiTableColumn& labels = ImGui::GetCurrentTable()->Columns[0];
    label_room = labels.WorkMaxX - labels.WorkMinX;
    option_room = max.x - min.x - ImGui::GetFrameHeight() - style.FramePadding.x * 2;
    list_room = max.x - min.x - style.WindowPadding.x * 2;
    for (size_t i = 0; i < std::size(option_widths); ++i) {
      option_widths[i] = ImGui::CalcTextSize(Tr(character::kCpuPaletteOptions[i].label)).x;
    }
    ImGui::PushFont(ui.fonts().semibold, trg::layout::kTextLabel);
    const ImVec2 label = ImGui::CalcTextSize(Tr(character::kCpuPaletteLabel));
    ImGui::PopFont();
    label_width = label.x;
    label_height = label.y;
    ImGui::PushFont(nullptr, trg::layout::kTextHelp);
    help_height = ImGui::CalcTextSize(Tr(character::kCpuPaletteHelp), nullptr, false, label_room - 16 * ui.scale()).y;
    ImGui::PopFont();
  }

  ImGuiContext* context_ = nullptr;
  std::unique_ptr<trg::Launcher> launcher_;
  bool focus_first_ = false;
};

void TestTheOptions() {
  std::printf("the three options and their texts\n");
  using namespace character;
  Check(std::string_view(kCpuPaletteSetting) == "ssf2t_cpu_palette", "the setting's name");
  Check(std::size(kCpuPaletteOptions) == 3, "three options");
  struct Expected {
    CpuPalette palette;
    const char *value, *english, *portuguese;
  };
  constexpr Expected kExpected[] = {
      {CpuPalette::kRemix, "remix", "HD Remix Default", "Padr\xC3\xA3o HD Remix"},
      {CpuPalette::kClassic, "classic", "Classic SFII Colors", "Cores cl\xC3\xA1ssicas do SFII"},
      {CpuPalette::kRandom, "random", "Random Colors", "Cores aleat\xC3\xB3rias"},
  };
  for (size_t i = 0; i < std::size(kExpected); ++i) {
    const CpuPaletteOption& option = kCpuPaletteOptions[i];
    const Expected& expected = kExpected[i];
    Check(option.palette == expected.palette && std::string_view(option.value) == expected.value &&
              std::string_view(option.label) == expected.english,
          expected.english);
    localization::SetActiveLanguage(kPortugueseBrazilKey);
    Check(std::string_view(Tr(option.label)) == expected.portuguese, std::string(expected.english) + " in Portuguese");
    localization::SetActiveLanguage(kDefaultLanguage);
    Check(std::string_view(Tr(option.label)) == expected.english, std::string(expected.english) + " in English");
  }
  Check(std::string_view(kCpuPaletteLabel) == "CPU Opponent Colors", "the label");
  localization::SetActiveLanguage(kPortugueseBrazilKey);
  Check(std::string_view(Tr(kCpuPaletteLabel)) == "Cores dos advers\xC3\xA1rios da CPU", "the label in Portuguese");
  Check(std::string_view(Tr(kCpuPaletteHelp)) != kCpuPaletteHelp, "the help in Portuguese");
  localization::SetActiveLanguage(kDefaultLanguage);
}

void TestStarts() {
  std::printf("a start with each kind of settings file\n");
  Session session;
  const rex::SettingBase* setting = FindSetting(character::kCpuPaletteSetting);
  Check(setting && setting->GetDefaultText() == "remix", "the default is HD Remix");
  Check(session.InGame() == CpuPalette::kRemix, "no settings file keeps the HD Remix colors");
  session.StartWith("# an older version's file\nssf2t_enable_akuma = true\n");
  Check(session.InGame() == CpuPalette::kRemix && session.Stored() == "remix" && Settings().enable_akuma.Get(),
        "a file from before the option keeps the HD Remix colors");
  for (const character::CpuPaletteOption& option : character::kCpuPaletteOptions) {
    session.StartWith("ssf2t_cpu_palette = \"" + std::string(option.value) + "\"\n");
    Check(session.InGame() == option.palette && session.Stored() == option.value, std::string("a start with ") + option.value);
  }
  for (const char* text : {"\"purple\"", "\"\"", "\"Classic\"", "\"random \"", "1", "true"}) {
    session.StartWith("ssf2t_cpu_palette = " + std::string(text) + "\n");
    Check(session.InGame() == CpuPalette::kRemix, std::string("an invalid value plays as HD Remix: ") + text);
    Screen screen(session.settings);
    Check(session.Stored() == "remix", std::string("the launcher puts an invalid value back to the default: ") + text);
    Check(session.settings.Save() && !session.settings.RuntimeChanged() && !session.settings.WindowChanged(), "it is saved");
    session.Start();
    Check(session.Stored() == "remix" && session.InGame() == CpuPalette::kRemix, std::string("and stays there: ") + text);
  }
}

struct Pad {
  const char* name;
  ImGuiKey up, down, accept;
};
constexpr Pad kPads[] = {{"keyboard", ImGuiKey_UpArrow, ImGuiKey_DownArrow, ImGuiKey_Enter},
                         {"controller", ImGuiKey_GamepadDpadUp, ImGuiKey_GamepadDpadDown, ImGuiKey_GamepadFaceDown}};

void TestChoosing() {
  std::printf("choosing, saving and restoring in the launcher\n");
  for (const Pad& pad : kPads) {
    const std::string with = std::string(" with the ") + pad.name;
    Session session;
    session.StartWith("# mine\nssf2t_enable_akuma = true\n");
    {
      Screen screen(session.settings);
      screen.FocusFirst();
      Check(screen.first_focused, "the focus starts above the row" + with);
      screen.Press(pad.down);
      Check(screen.row_focused && !screen.first_focused, "down reaches the row" + with);
      screen.Press(pad.down);
      Check(screen.last_focused && !screen.row_focused, "down leaves the row" + with);
      screen.Press(pad.up);
      Check(screen.row_focused, "up comes back to the row" + with);
      for (const char* wanted : {"classic", "random"}) {
        screen.Press(pad.accept);
        Check(screen.ListOpen(), "the list opens" + with);
        screen.Press(pad.down);
        screen.Press(pad.accept);
        Check(!screen.ListOpen() && session.Stored() == wanted, std::string(wanted) + " is chosen" + with);
        Check(screen.row_focused, "the focus returns to the row" + with);
      }
      Check(screen.left_launcher == 0, "choosing neither plays nor quits" + with);
    }
    Check(session.InGame() == CpuPalette::kRemix, "nothing changes in the game before Play" + with);
    Check(session.settings.Save(), "the choice is saved" + with);
    Check(!session.settings.RuntimeChanged() && !session.settings.WindowChanged(), "the choice needs no restart" + with);
    session.settings.Apply();
    Check(session.InGame() == CpuPalette::kRandom, "Play hands the choice to the game" + with);
    const std::string saved = ReadFile(session.file);
    Check(Count(saved, "ssf2t_cpu_palette = \"random\"\n") == 1 && Count(saved, "cpu_palette") == 1, "one line in the file" + with);
    Check(Count(saved, "# mine\nssf2t_enable_akuma = true\n") == 1, "the rest of the file stays" + with);
    session.Start();
    Check(session.InGame() == CpuPalette::kRandom && session.Stored() == "random", "the next start keeps the choice" + with);
    session.settings.ResetToDefaults();
    Check(session.Stored() == "remix", "Reset all settings goes back to HD Remix" + with);
    Check(session.settings.Save(), "the reset is saved" + with);
    session.settings.Apply();
    Check(session.InGame() == CpuPalette::kRemix, "the reset reaches the game" + with);
    session.Start();
    Check(session.InGame() == CpuPalette::kRemix, "the next start keeps the reset" + with);
  }
}

void TestOnlinePlay() {
  std::printf("Online Play on and off\n");
  Session session;
  for (const char* online : {"true", "false"}) {
    session.StartWith("ssf2t_cpu_palette = \"classic\"\nssf2t_online_enabled = " + std::string(online) + "\n");
    Check(Settings().online_enabled.Get() == (std::string_view(online) == "true"), "Online Play is read");
    Screen screen(session.settings);
    session.settings.Apply();
    Check(session.Stored() == "classic" && session.InGame() == CpuPalette::kClassic,
          std::string("the choice stands with Online Play ") + online);
  }
  const std::string launcher = ReadFile(fs::path(SSF2T_SOURCE_DIR) / "src/launcher.cpp");
  const size_t page = launcher.find("static void PageGameplay("), end = launcher.find("void PageAchievements(", page);
  const size_t row = launcher.find("\n    character::CpuPaletteRow(ui);\n");
  const size_t extras = launcher.find("character::kEnableUltraFightersLabel", page);
  const size_t online = launcher.find("kOnlineEnabledSetting", page);
  Check(page != std::string::npos && end != std::string::npos && page < extras && extras < row && row < online && online < end,
        "the row is always on the Gameplay page, among the fighters' options");
  Check(Count(launcher, "CpuPaletteRow(") == 1, "the row is there once");
}

void TestLayout() {
  std::printf("both languages at every display scale\n");
  Session session;
  for (const char* language : {kDefaultLanguage, kPortugueseBrazilKey}) {
    localization::SetActiveLanguage(language);
    for (const float scale : {1.0f, 1.5f, 2.25f}) {
      const Screen screen(session.settings, scale);
      std::string what;
      const bool fits = screen.Fits(&what);
      Check(fits, "nothing is cut in " + std::string(language) + " at " + std::to_string(int(scale * 100)) + "%: " + what);
    }
  }
  localization::SetActiveLanguage(kDefaultLanguage);
}

}  // namespace

int main() {
  if (!rex::GetSettingsRegistry().Register(Settings())) {
    std::printf("setup failed: the port's settings\n");
    return 1;
  }
  TestTheOptions();
  TestStarts();
  TestChoosing();
  TestOnlinePlay();
  TestLayout();
  rex::GetSettingsRegistry().Unregister(Settings());
  std::printf("%d checks, %d failures\n", g_checks, g_failures);
  return g_failures == 0 ? 0 : 1;
}
