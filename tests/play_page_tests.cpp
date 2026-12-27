// SSF2-3HBC4R: what the Play page says and offers for each state of the installed game, on the real launcher in a headless
// ImGui context, with keyboard and controller, both languages and every display scale. Run: ssf2t_play_page_tests

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <map>
#include <memory>
#include <string>
#include <string_view>
#include <utility>

#include <imgui.h>
#include <imgui_internal.h>

#include "language_setting.h"
#include "localization/active_language.h"
#include "localization/ui_text.h"
#include "play_page.h"
#include "trg/launcher.h"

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

class NoSettings final : public trg::SettingsStore {
 public:
  std::string Get(std::string_view, std::string_view def) const override { return std::string(def); }
  void Set(std::string_view, std::string) override {}
  bool Save() override { return true; }
};

struct State {
  const char* name;
  GameFiles files;
  GuestVersion guest;
};
constexpr State kStates[] = {
    {"ready", GameFiles::kReady, GuestVersion::kBase013},
    {"ready with the Title Update", GameFiles::kReady, GuestVersion::kTitleUpdate023},
    {"unlicensed", GameFiles::kUnlicensed, GuestVersion::kBase013},
    {"unlicensed with the Title Update", GameFiles::kUnlicensed, GuestVersion::kTitleUpdate023},
    {"missing", GameFiles::kMissing, GuestVersion::kBase013},
    {"unsupported", GameFiles::kUnsupported, GuestVersion::kBase013},
    {"unsupported Title Update", GameFiles::kUpdateUnsupported, GuestVersion::kBase013},
    {"Title Update alone", GameFiles::kUpdateOnly, GuestVersion::kBase013},
};
constexpr HostGuests kBothImages{true};

class Screen {
 public:
  Screen(const State& state, float scale) : playable_(state.files == GameFiles::kReady) {
    check_.state = state.files;
    check_.guest = state.guest;
    card_ = DescribePlayCard(check_, kBothImages);
    problem_ = DescribeGameFilesProblem(check_, kBothImages);
    buttons_ = DescribeGameButtons(check_, kBothImages);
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
    config.settings = &settings_;
    config.theme = trg::Theme::Midnight();
    config.branding.title = "TEST";
    config.pages = {{"Play", "", [this](trg::Ui& ui) { Page(ui); }, nullptr}};
    config.can_play = [this] { return trg::PlayCheck{playable_, card_.title}; };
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
      const trg::Result result = launcher_->Frame();
      played += result == trg::Result::kPlay;
      quit += result == trg::Result::kQuit;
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

  const char* Cut() const {
    if (title_width_ > card_room_) return "the card's title";
    if (detail_width_ > card_room_) return "the card's detail";
    if (button_width_ > button_room_) return "a button";
    for (const ImGuiWindow* window : context_->Windows) {
      if (!window->Active || !std::strstr(window->Name, "##page_body")) continue;
      return window->ScrollMax.x > 0.0f || window->ScrollMax.y > 0.0f ? "the page" : nullptr;
    }
    return "everything: there is no page";
  }
  const PlayCardText& card() const { return card_; }
  const std::string& problem() const { return problem_; }

  int game_clicks = 0, update_clicks = 0, played = 0, quit = 0;

 private:
  void Page(trg::Ui& ui) {
    ui.Row("First");
    ImGui::Button("first", ImVec2(-FLT_MIN, 0));
    if (std::exchange(focus_first_, false)) {
      ImGui::FocusItem();
      ImGui::SetNavCursorVisible(true);
    }
    button_room_ = ImGui::GetItemRectSize().x - ImGui::GetStyle().FramePadding.x * 2;
    button_width_ = std::max(ImGui::CalcTextSize(Tr(buttons_.game_label).c_str()).x,
                             ImGui::CalcTextSize(Tr(buttons_.update_label).c_str()).x);
    ui.EndRows();

    card_room_ = ImGui::GetContentRegionAvail().x - 80 * ui.scale();
    detail_width_ = ImGui::CalcTextSize(card_.detail.c_str()).x;
    ImGui::PushFont(ui.fonts().semibold, 0.0f);
    title_width_ = ImGui::CalcTextSize(card_.title.c_str()).x;
    ImGui::PopFont();

    GameFilesCard(ui, card_, playable_);
    if (!playable_) ui.Help(problem_.c_str());
    ui.Row("Game package");
    const PackageClicks clicks = PackageButtons(ui, buttons_);
    game_clicks += clicks.game;
    update_clicks += clicks.update;
    ui.EndRows();
  }

  NoSettings settings_;
  bool playable_;
  GameCheck check_;
  PlayCardText card_;
  std::string problem_;
  GameButtons buttons_;
  ImGuiContext* context_ = nullptr;
  std::unique_ptr<trg::Launcher> launcher_;
  bool focus_first_ = false;
  float card_room_ = 0, title_width_ = 0, detail_width_ = 0, button_room_ = 0, button_width_ = 0;
};

void TestLayout() {
  std::printf("every state in both languages at every display scale\n");
  std::map<std::string, std::string> english;
  for (const char* language : {kDefaultLanguage, kPortugueseBrazilKey}) {
    localization::SetActiveLanguage(language);
    for (const State& state : kStates) {
      for (const float scale : {1.0f, 1.5f, 2.25f}) {
        const Screen screen(state, scale);
        const std::string where = std::string(state.name) + " in " + language + " at " + std::to_string(int(scale * 100)) + "%";
        const char* cut = screen.Cut();
        Check(!cut, where + ": " + (cut ? cut : "") + " does not fit");
        Check(screen.problem().empty() == (state.files == GameFiles::kReady), where + ": a refused install says why");
        const std::string text = screen.card().title + screen.problem();
        if (std::string_view(language) == kDefaultLanguage) {
          english[state.name] = text;
        } else {
          Check(text != english[state.name], where + ": it is translated");
        }
      }
    }
  }
  localization::SetActiveLanguage(kDefaultLanguage);
}

struct Pad {
  const char* name;
  ImGuiKey down, accept;
};
constexpr Pad kPads[] = {{"keyboard", ImGuiKey_DownArrow, ImGuiKey_Enter},
                         {"controller", ImGuiKey_GamepadDpadDown, ImGuiKey_GamepadFaceDown}};

void TestFixingTheInstall() {
  std::printf("the package buttons with keyboard and controller\n");
  for (const State& state : kStates) {
    for (const Pad& pad : kPads) {
      const std::string where = std::string(state.name) + " with the " + pad.name;
      Screen screen(state, 1.0f);
      screen.FocusFirst();
      screen.Press(pad.down);
      screen.Press(pad.accept);
      Check(screen.game_clicks == 1 && screen.update_clicks == 0, where + ": the game can be installed again");
      screen.Press(pad.down);
      screen.Press(pad.accept);
      Check(screen.game_clicks == 1 && screen.update_clicks == 1, where + ": the Title Update can be changed");
      Check(screen.played == 0, where + ": neither button starts the game");
    }
  }
}

void TestPlayAndQuit() {
  std::printf("Play starts a ready install alone, and the launcher always closes\n");
  for (const State& state : kStates) {
    Screen screen(state, 1.0f);
    screen.Press(ImGuiKey_GamepadStart);
    screen.Press(ImGuiKey_Enter);
    Check((screen.played > 0) == (state.files == GameFiles::kReady), std::string(state.name) + ": Play");
    Check(screen.quit == 0, std::string(state.name) + ": Play does not close the launcher");
    screen.Press(ImGuiKey_Escape);
    Check(screen.quit == 1, std::string(state.name) + ": the launcher closes");
  }
}

}  // namespace

int main() {
  TestLayout();
  TestFixingTheInstall();
  TestPlayAndQuit();
  std::printf("%d checks, %d failures\n", g_checks, g_failures);
  return g_failures == 0 ? 0 : 1;
}
