// The Match End Music Fade option of issue #18 outside the game: the settings file, the production settings code and the
// launcher row in a headless ImGui context, with keyboard and controller, both languages and every display scale.
// Run: ssf2t_match_end_fade_setting_tests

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

#include "crash_report.h"
#include "diagnostics.h"
#include "fight_area.h"
#include "game_files.h"
#include "graphics_adapters.h"
#include "infinite_time.h"
#include "language_setting.h"
#include "localization/active_language.h"
#include "localization/ui_text.h"
#include "match_end_fade_setting.h"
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
  fs::path dir = fs::temp_directory_path() / "ssf2t_match_end_fade_setting_tests";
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
    for (const char* key : {kMatchEndFadeSetting, kOnlineEnabledSetting}) {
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
  static bool InGame() { return Settings().match_end_music_fade.Get(); }
  bool Shown() const { return settings.GetBool(kMatchEndFadeSetting, kDefaultMatchEndFade); }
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

  bool Fits(std::string* what) const {
    const auto fail = [what](const char* text) {
      *what = text;
      return false;
    };
    if (label_width > label_room) return fail("the label");
    if (buttons_width > buttons_room) return fail("the Off and On buttons");
    const ImGuiWindow* body = nullptr;
    for (const ImGuiWindow* window : context_->Windows) {
      if (window->Active && std::strstr(window->Name, "##page_body")) body = window;
    }
    if (!body || body->ScrollMax.x > 0.0f || body->ScrollMax.y > 0.0f) return fail("the page");
    if (row_bottom + 0.5f < row_top + label_height + help_height) return fail("the help text");
    return true;
  }

  bool first_focused = false, off_focused = false, on_focused = false, last_focused = false;
  int left_launcher = 0;
  float label_width = 0, label_room = 0, label_height = 0, help_height = 0, row_top = 0, row_bottom = 0;
  float buttons_width = 0, buttons_room = 0;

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

    ui.Toggle(kMatchEndFadeLabel, kMatchEndFadeHelp, kMatchEndFadeSetting, kDefaultMatchEndFade, "Off", "On");
    on_focused = ImGui::IsItemFocused();
    const bool toggle_row = Focused().y == ImGui::GetItemRectMin().y;
    off_focused = toggle_row && Focused().x < ImGui::GetItemRectMin().x;
    Measure(ui);

    ui.Row("Last");
    ImGui::Button("last", ImVec2(-FLT_MIN, 0));
    last_focused = ImGui::IsItemFocused();
    row_bottom = ImGui::GetItemRectMin().y;
  }

  static ImVec2 Focused() {
    ImGuiWindow* window = ImGui::GetCurrentWindow();
    return ImGui::WindowRectRelToAbs(window, window->NavRectRel[ImGuiNavLayer_Main]).Min;
  }

  void Measure(trg::Ui& ui) {
    const ImGuiStyle& style = ImGui::GetStyle();
    const ImGuiTable* table = ImGui::GetCurrentTable();
    label_room = table->Columns[0].WorkMaxX - table->Columns[0].WorkMinX;
    buttons_room = table->Columns[1].WorkMaxX - table->Columns[1].WorkMinX;
    buttons_width = ImGui::CalcTextSize(Tr("Off")).x + ImGui::CalcTextSize(Tr("On")).x + style.FramePadding.x * 4 +
                    6 * ui.scale();
    ImGui::PushFont(ui.fonts().semibold, trg::layout::kTextLabel);
    const ImVec2 label = ImGui::CalcTextSize(Tr(kMatchEndFadeLabel));
    ImGui::PopFont();
    label_width = label.x;
    label_height = label.y;
    ImGui::PushFont(nullptr, trg::layout::kTextHelp);
    help_height = ImGui::CalcTextSize(Tr(kMatchEndFadeHelp), nullptr, false, label_room - 16 * ui.scale()).y;
    ImGui::PopFont();
  }

  ImGuiContext* context_ = nullptr;
  std::unique_ptr<trg::Launcher> launcher_;
  bool focus_first_ = false;
};

void TestTexts() {
  std::printf("the texts\n");
  struct Expected {
    const char *text, *english, *portuguese;
  };
  constexpr Expected kExpected[] = {
      {kMatchEndFadeLabel, "Match End Music Fade", "Fade-out da m\xC3\xBAsica ao fim da partida"},
      {kMatchEndFadeHelp, "Gradually fades out the stage music at the end of a match",
       "Reduz gradualmente o volume da m\xC3\xBAsica da fase ao terminar uma partida"},
  };
  for (const Expected& expected : kExpected) {
    localization::SetActiveLanguage(kPortugueseBrazilKey);
    Check(std::string_view(Tr(expected.text)) == expected.portuguese, std::string(expected.english) + " in Portuguese");
    localization::SetActiveLanguage(kDefaultLanguage);
    Check(std::string_view(Tr(expected.text)) == expected.english, std::string(expected.english) + " in English");
  }
  Check(std::string_view(kMatchEndFadeSetting) == "ssf2t_match_end_music_fade", "the setting's name");
}

void TestStarts() {
  std::printf("a start with each kind of settings file\n");
  Session session;
  const rex::SettingBase* setting = FindSetting(kMatchEndFadeSetting);
  Check(setting && setting->GetDefaultText() == "true", "the default is On");
  Check(session.InGame() && session.Shown(), "no settings file is On");
  session.StartWith("# an older version's file\nssf2t_enable_akuma = true\n");
  Check(session.InGame() && session.Shown() && Settings().enable_akuma.Get(), "a file from before the option is On");
  for (const bool on : {false, true}) {
    session.StartWith(std::string("ssf2t_match_end_music_fade = ") + (on ? "true\n" : "false\n"));
    Check(session.InGame() == on && session.Shown() == on, on ? "a start with On" : "a start with Off");
  }
  for (const char* text : {"\"loud\"", "\"\"", "2.5", "[1]"}) {
    session.StartWith("ssf2t_match_end_music_fade = " + std::string(text) + "\nssf2t_enable_akuma = true\n");
    Check(session.InGame() && session.Shown(), std::string("an invalid value is On: ") + text);
    Check(Settings().enable_akuma.Get(), std::string("and spoils no other setting: ") + text);
  }
}

struct Pad {
  const char* name;
  ImGuiKey up, down, left, right, accept;
};
constexpr Pad kPads[] = {
    {"keyboard", ImGuiKey_UpArrow, ImGuiKey_DownArrow, ImGuiKey_LeftArrow, ImGuiKey_RightArrow, ImGuiKey_Enter},
    {"controller", ImGuiKey_GamepadDpadUp, ImGuiKey_GamepadDpadDown, ImGuiKey_GamepadDpadLeft,
     ImGuiKey_GamepadDpadRight, ImGuiKey_GamepadFaceDown}};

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
      Check(screen.off_focused || screen.on_focused, "down reaches the row" + with);
      screen.Press(pad.down);
      Check(screen.last_focused, "down leaves the row" + with);
      screen.Press(pad.up);
      Check(screen.off_focused || screen.on_focused, "up comes back to the row" + with);
      if (screen.off_focused) screen.Press(pad.right);
      Check(screen.on_focused, "right reaches On" + with);
      screen.Press(pad.accept);
      Check(session.Shown(), "On stays On" + with);
      screen.Press(pad.left);
      Check(screen.off_focused, "left reaches Off" + with);
      screen.Press(pad.accept);
      Check(!session.Shown(), "Off is chosen" + with);
      screen.Press(pad.right);
      screen.Press(pad.accept);
      Check(session.Shown(), "On is chosen again" + with);
      screen.Press(pad.left);
      screen.Press(pad.accept);
      Check(!session.Shown() && screen.left_launcher == 0, "choosing neither plays nor quits" + with);
    }
    Check(session.InGame(), "nothing changes in the game before Play" + with);
    Check(session.settings.Save(), "the choice is saved" + with);
    Check(!session.settings.RuntimeChanged() && !session.settings.WindowChanged(), "the choice needs no restart" + with);
    session.settings.Apply();
    Check(!session.InGame(), "Play hands Off to the game" + with);
    const std::string saved = ReadFile(session.file);
    Check(Count(saved, "ssf2t_match_end_music_fade = false\n") == 1 && Count(saved, "match_end_music_fade") == 1,
          "one line in the file" + with);
    Check(Count(saved, "# mine\nssf2t_enable_akuma = true\n") == 1, "the rest of the file stays" + with);
    session.Start();
    Check(!session.InGame() && !session.Shown(), "the next start keeps Off" + with);
    session.settings.ResetToDefaults();
    Check(session.Shown(), "Reset all settings goes back to On" + with);
    Check(session.settings.Save(), "the reset is saved" + with);
    session.settings.Apply();
    Check(session.InGame(), "the reset reaches the game" + with);
    session.Start();
    Check(session.InGame() && session.Shown(), "the next start keeps the reset" + with);
  }
}

void TestThePage() {
  std::printf("the Gameplay page, with Online Play on and off\n");
  Session session;
  for (const char* online : {"true", "false"}) {
    session.StartWith("ssf2t_match_end_music_fade = false\nssf2t_online_enabled = " + std::string(online) + "\n");
    Check(Settings().online_enabled.Get() == (std::string_view(online) == "true"), "Online Play is read");
    Screen screen(session.settings);
    session.settings.Apply();
    Check(!session.InGame() && !session.Shown(), std::string("Off stands with Online Play ") + online);
  }
  const std::string launcher = ReadFile(fs::path(SSF2T_SOURCE_DIR) / "src/launcher.cpp");
  const size_t page = launcher.find("static void PageGameplay("), end = launcher.find("void PageAchievements(", page);
  const size_t row = launcher.find(
      "\n    ui.Toggle(kMatchEndFadeLabel, kMatchEndFadeHelp, kMatchEndFadeSetting, kDefaultMatchEndFade, \"Off\", \"On\");\n");
  const size_t online = launcher.find("kOnlineEnabledSetting", page);
  Check(page != std::string::npos && end != std::string::npos && page < row && row < online && online < end,
        "the row is always on the Gameplay page");
  Check(Count(launcher, "kMatchEndFadeSetting") == 1, "the row is there once");
  const std::string hook = ReadFile(fs::path(SSF2T_SOURCE_DIR) / "src/match_end_fade_hook.cpp");
  Check(Count(hook, "Settings().match_end_music_fade.Get()") == 2, "the game's hook reads the setting");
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
  TestTexts();
  TestStarts();
  TestChoosing();
  TestThePage();
  TestLayout();
  rex::GetSettingsRegistry().Unregister(Settings());
  std::printf("%d checks, %d failures\n", g_checks, g_failures);
  return g_failures == 0 ? 0 : 1;
}
