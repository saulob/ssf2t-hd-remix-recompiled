// Every page of the real launcher in each window it opens in, from 1280x720 to 2560x1440 and 100% to 225%, in English and
// Portuguese: all pages are listed and open with a click, nothing is cut at a side, and keyboard and controller bring
// every control into view. One ImGui context goes through all the sizes, as a resized window does. No window, no network.
// Run: ssf2t_launcher_pages_tests [--defect=<name in kProofs>]

#include "../src/launcher.cpp"

#include <cstdlib>
#include <set>
#include <string>
#include <thread>

#include <imgui_internal.h>

#include "defect_switch.h"
#include "defect_proof.h"
#include "native_checks.h"
#include "title_runtime_support.h"

namespace {

using namespace ssf2t;
using namespace ssf2t::test;

constexpr char kSetup[] = "the scenario is set up";
constexpr char kListed[] = "every page is listed in the sidebar";
constexpr char kOpens[] = "a click opens each page";
constexpr char kTitle[] = "the description under a page's title is not cut";
constexpr char kLabels[] = "no setting's name is cut";
constexpr char kWide[] = "a page is no wider than its window";
constexpr char kRoom[] = "a page has room to show a setting and its neighbours";
constexpr char kReached[] = "keyboard and controller reach the controls of a page";
constexpr char kFooter[] = "a message in the footer stays clear of the buttons";
constexpr char kExplained[] = "a Play that cannot start opens the page that explains it";
constexpr char kInView[] = "the focus stays in view on the way through a page";

const DefectProof kProofs[] = {
    {"last_pages_cut", {kListed, kOpens}},
    {"description_cut", {kTitle}},
    {"message_under_buttons", {kFooter}},
};

struct Display {
  int width, height;
  float scale;
};
constexpr Display kSmallest = {1920, 1080, 2.25f};  // 768x388 before its scale
constexpr Display kDisplays[] = {{1920, 1080, 1.0f},  {1920, 1080, 1.5f}, kSmallest,           {2560, 1440, 1.0f}, {2560, 1440, 1.5f},
                                 {2560, 1440, 2.25f}, {1366, 768, 1.0f},  {1280, 720, 1.0f}, kSmallest};
constexpr float kTaskbar = 48.0f;

class Pages {
 public:
  explicit Pages(const std::filesystem::path& folder) {
    context_ = ImGui::CreateContext();
    ImGuiIO& io = ImGui::GetIO();
    io.IniFilename = nullptr;
    io.BackendFlags |= ImGuiBackendFlags_RendererHasTextures | ImGuiBackendFlags_HasGamepad;
    io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard | ImGuiConfigFlags_NavEnableGamepad;
    LoadLauncherFonts(io.Fonts, 1.0f);
    LauncherPaths paths;
    paths.game_dir = folder / "game", paths.user_dir = folder / "user", paths.logs_dir = folder / "logs";
    for (const auto& each : {paths.game_dir, paths.user_dir, paths.logs_dir}) std::filesystem::create_directories(each);
    paths.settings_file = paths.user_dir / "settings.toml";
    settings_.Capture(paths.settings_file, folder / "shipped.toml");
    dialog_ = std::make_unique<LauncherDialog>(paths, settings_, LauncherCallbacks{}, host_);
  }
  ~Pages() {
    dialog_.reset();
    ImGui::DestroyContext(context_);
    trg::SetTranslator(nullptr);
  }

  void Walk(const Display& display, const char* language, bool every_control) {
    const int work = display.height - int(kTaskbar * display.scale);
    const DpiWindowSize size = FitWindowToWorkArea(kLauncherWindowSize.first, kLauncherWindowSize.second, display.width, work,
                                                   display.scale, kLauncherMaxShare);
    where_ = std::to_string(display.width) + "x" + std::to_string(display.height) + " at " +
             std::to_string(int(display.scale * 100)) + "%, " + language;
    settings_.Set(kLanguageSetting, language);
    ImGui::GetIO().DisplaySize = ImVec2(float(size.width), float(size.height));
    UpdateLauncherFonts(display.scale);
    Frames(3);

    const ImGuiWindow* sidebar = Window("##sidebar");
    if (!Expect(sidebar != nullptr, kSetup, where_)) return;
    Expect(sidebar->ScrollMax.y <= 0.5f, kListed, where_ + ": " + std::to_string(int(sidebar->ScrollMax.y)) + " px hidden");
    std::set<ImGuiID> opened;
    ImGuiID play_page = 0;
    for (size_t page = 0; page < kLauncherPages.size(); ++page) {
      Click(Row(*Window("##sidebar"), int(page)));
      const ImGuiWindow* body = Window("##page_body");
      if (!Expect(body != nullptr, kSetup, where_)) return;
      opened.insert(body->ID);
      if (kLauncherPages[page].page == LauncherPage::kPlay) play_page = body->ID;
      if (kLauncherPages[page].page == LauncherPage::kBugReport) WaitForLogs(*body);
      LooksWhole(*body, where_ + ", " + kLauncherPages[page].name);
      if (!every_control) continue;
      for (const ImGuiKey down : {ImGuiKey_DownArrow, ImGuiKey_GamepadDpadDown}) {
        const size_t reached = GoDown(down, where_ + ", " + kLauncherPages[page].name);
        Expect(reached > 0 || kLauncherPages[page].page == LauncherPage::kAchievements, kReached, where_ + ", " + kLauncherPages[page].name);
      }
    }
    Expect(opened.size() == kLauncherPages.size(), kOpens, where_ + ": " + std::to_string(opened.size()) + " pages");
    PlayWithoutGameFiles(play_page);
  }

 private:
  static constexpr float kFrame = 1.0f / 60.0f;

  static bool Expect(bool ok, const char* check, const std::string& where) {
    ssf2t::test::Expect(ok, check, where);
    return ok;
  }

  void Frames(int count, const std::function<void()>& first = nullptr) {
    for (int i = 0; i < count; ++i) {
      ImGui::GetIO().DeltaTime = step_;
      ImGui::NewFrame();
      if (i == 0 && first) first();
      dialog_->Draw();
      ImGui::Render();
      UploadTextures();
    }
  }

  // What a renderer answers to ImGui, without one.
  static void UploadTextures() {
    for (ImTextureData* texture : ImGui::GetPlatformIO().Textures) {
      if (texture->Status == ImTextureStatus_WantCreate) texture->SetTexID(ImTextureID(1));
      if (texture->Status == ImTextureStatus_WantDestroy) {
        if (texture->UnusedFrames == 0) continue;
        texture->SetTexID(ImTextureID_Invalid);
        texture->SetStatus(ImTextureStatus_Destroyed);
      } else {
        texture->SetStatus(ImTextureStatus_OK);
      }
    }
  }

  ImGuiWindow* Window(const char* name) const {
    for (ImGuiWindow* window : context_->Windows) {
      if (!window->Active) continue;
      const std::string_view full = window->Name;
      const size_t own = full.rfind('/');
      if (full.substr(own == std::string_view::npos ? 0 : own + 1).starts_with(name)) return window;
    }
    return nullptr;
  }

  // Start on the controller; the launcher answers with a message in the footer for five seconds.
  void PlayWithoutGameFiles(ImGuiID play_page) {
    const int buttons = DrawnOverTheButtons();
    ImGui::GetIO().AddKeyEvent(ImGuiKey_GamepadStart, true);
    Frames(1);
    ImGui::GetIO().AddKeyEvent(ImGuiKey_GamepadStart, false);
    Frames(3);
    const int with_message = DrawnOverTheButtons();
    Expect(buttons > 0 && with_message == buttons, kFooter,
           where_ + ": " + std::to_string(buttons) + " and " + std::to_string(with_message) + " points");
    const ImGuiWindow* body = Window("##page_body");
    Expect(body && body->ID == play_page, kExplained, where_);
    step_ = 6.0f;
    Frames(1);
    step_ = kFrame;
    Frames(1);
  }

  // How much is drawn where Quit, Save and Play are.
  int DrawnOverTheButtons() const {
    namespace layout = trg::layout;
    const ImGuiWindow* window = Window("##trg_launcher");
    if (!window) return 0;
    const ImVec2 size = ImGui::GetIO().DisplaySize;
    const float left = size.x - layout::kMargin - layout::kPlayWidth - 2 * (layout::kFooterButtonWidth + layout::kFooterGap);
    const float top = size.y - layout::kFooterHeight;
    return int(std::ranges::count_if(window->DrawList->VtxBuffer, [=](const ImDrawVert& at) {
      return at.pos.x >= left && at.pos.y >= top;
    }));
  }

  static ImVec2 Row(const ImGuiWindow& sidebar, int page) {
    namespace layout = trg::layout;
    const float row = layout::SidebarRowFor(int(kLauncherPages.size()), sidebar.Size.y);
    return ImVec2(sidebar.Pos.x + sidebar.Size.x * 0.5f,
                  sidebar.Pos.y + layout::kSidebarPadding + float(page) * (row + layout::kSidebarGap) + row * 0.5f);
  }

  void Click(ImVec2 at) {
    ImGuiIO& io = ImGui::GetIO();
    io.AddMousePosEvent(at.x, at.y);
    Frames(2);
    io.AddMouseButtonEvent(ImGuiMouseButton_Left, true);
    Frames(1);
    io.AddMouseButtonEvent(ImGuiMouseButton_Left, false);
    Frames(3);
    io.AddMousePosEvent(-FLT_MAX, -FLT_MAX);
    Frames(1);
  }

  void LooksWhole(const ImGuiWindow& body, const std::string& where) const {
    constexpr float kRounding = 1.0f, kLeastRoom = 100.0f;
    const ImGuiWindow* content = Window("##content");
    Expect(content && content->DC.CursorMaxPos.x <= content->InnerRect.Max.x + kRounding, kTitle, where);
    Expect(body.DC.CursorMaxPos.x <= body.InnerRect.Max.x + kRounding, kWide, where);
    Expect(body.InnerRect.GetHeight() >= kLeastRoom, kRoom, where + ": " + std::to_string(int(body.InnerRect.GetHeight())) + " px");
    for (int i = 0; i < context_->Tables.GetMapSize(); ++i) {
      const ImGuiTable* table = context_->Tables.TryGetMapData(i);
      if (!table || table->LastFrameActive != context_->FrameCount || table->ColumnsCount < 2) continue;
      const ImGuiTableColumn& name = table->Columns[0];
      Expect(name.ContentMaxXUnfrozen <= name.WorkMaxX + kRounding, kLabels, where);
    }
  }

  // Bug Report reads the game logs on another thread and shows only a short card until then.
  void WaitForLogs(const ImGuiWindow& body) {
    for (int i = 0; i < 2000 && body.ContentSize.y <= body.InnerRect.GetHeight(); ++i) {
      std::this_thread::sleep_for(std::chrono::milliseconds(1));
      Frames(1);
    }
  }

  // From the first control to the last one, a press at a time; the page scrolls along. Returns how many it reached.
  size_t GoDown(ImGuiKey down, const std::string& where) {
    ImGuiWindow* body = Window("##page_body");
    Frames(3, [body] {
      ImGui::SetScrollY(body, 0.0f);
      ImGui::FocusWindow(body);
      ImGui::NavInitWindow(body, true);
      ImGui::SetNavCursorVisible(true);
    });
    std::set<ImGuiID> visited;
    while (context_->NavId != 0 && context_->NavWindow && context_->NavIdIsAlive && visited.insert(context_->NavId).second) {
      const ImGuiWindow* window = context_->NavWindow;
      if (window != body && window->ParentWindow != body) break;
      const ImRect focus = ImGui::WindowRectRelToAbs(const_cast<ImGuiWindow*>(window), window->NavRectRel[ImGuiNavLayer_Main]);
      const ImRect& view = body->InnerRect;
      const float shown = std::min(focus.Max.y, view.Max.y) - std::max(focus.Min.y, view.Min.y);
      // The first item is placed by this walk, which scrolls nothing; a press brings every later one into view.
      if (visited.size() > 1 && !Expect(shown >= std::min(focus.GetHeight(), view.GetHeight()) * 0.9f, kInView,
                  where + ", item " + std::to_string(visited.size()) + ": " + std::to_string(int(shown)) + " of " +
                      std::to_string(int(focus.GetHeight())) + " px in a view of " + std::to_string(int(view.GetHeight())))) {
        break;
      }
      ImGui::GetIO().AddKeyEvent(down, true);
      Frames(1);
      ImGui::GetIO().AddKeyEvent(down, false);
      Frames(3);
    }
    return visited.size();
  }

  ImGuiContext* context_ = nullptr;
  GameSettings settings_;
  LauncherHost host_;
  std::unique_ptr<LauncherDialog> dialog_;
  std::string where_;
  float step_ = kFrame;
};

void WalkAll(const std::filesystem::path& folder, bool smallest_alone) {
  Pages pages(folder);
  for (const char* language : {"en-US", "pt-BR"}) {
    if (smallest_alone) pages.Walk(kSmallest, language, false);
    else for (const Display& display : kDisplays) pages.Walk(display, language, true);
  }
}

}  // namespace

int main(int argc, char** argv) {
  NoCrashDialogs();
  FailIfStuck(std::chrono::seconds(240));
  // Not a player's number: the launcher then starts no updater, which would ask GitHub.
#if defined(_WIN32)
  _putenv_s(local_session::kPlayerEnv, "none");
#else
  setenv(local_session::kPlayerEnv, "none", 1);
#endif
  HeadlessApp app("ssf2t_launcher_pages_tests");
  if (!app.Start() || !rex::GetSettingsRegistry().Register(Settings())) return SetupFailed("the port's settings");
  const std::filesystem::path folder = std::filesystem::temp_directory_path() / ("ssf2t_launcher_pages_" + RunTag());
  const std::string option = argc > 1 ? argv[1] : "";
  int code = 2;
  if (option.empty()) {
    WalkAll(folder, false);
    std::printf("%d checks, %d failures\n", g_checks, g_failures);
    code = g_failures == 0 ? 0 : 1;
  }
  for (const DefectProof& proof : kProofs) {
    if (option == "--defect=" + std::string(proof.name)) code = ProveDefect(proof, [&folder] { WalkAll(folder, true); }, g_failed);
  }
  std::error_code ignored;
  std::filesystem::remove_all(folder, ignored);
  rex::GetSettingsRegistry().Unregister(Settings());
  return app.Shutdown() == 0 ? code : 1;
}
