// The file picker over the real launcher in a headless ImGui context: the fallback of issue #2 down to the installer,
// keyboard, controller and mouse, focus, both languages and every display scale. No window, no system dialog.
// Run: ssf2t_file_picker_tests

#include <atomic>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <set>

#include <imgui.h>
#include <imgui_internal.h>

#include "file_picker.h"
#include "game_files.h"
#include "language_setting.h"
#include "localization/active_language.h"
#include "localization/ui_text.h"
#include "picker_test.h"
#include "platform.h"
#include "stfs.h"
#include "trg/launcher.h"

using namespace ssf2t;
using namespace picker_test;
using trg::dialog::CancelFlag;
using trg::dialog::Outcome;
using trg::dialog::Report;
using trg::dialog::Request;

namespace {

struct Settings : trg::SettingsStore {
  std::map<std::string, std::string, std::less<>> values;
  std::string Get(std::string_view key, std::string_view def) const override {
    const auto it = values.find(key);
    return it == values.end() || it->second.empty() ? std::string(def) : it->second;
  }
  void Set(std::string_view key, std::string value) override { values[std::string(key)] = std::move(value); }
  bool Save() override { return true; }
};

Report Answer(Outcome outcome, const std::string& path = {}) {
  return trg::dialog::RunBackends({{"zenity", [&] { return trg::dialog::Result{outcome, path, {}}; }}});
}

// What a system with no portal, zenity or kdialog gives: on Linux, from the real backends.
Report NoDialog(const Request& request, const CancelFlag* cancel) {
#if defined(__linux__)
  trg::dialog::LinuxSetup setup;
  setup.program_dirs.clear();
  return trg::dialog::RunBackends(trg::dialog::LinuxBackends(request, cancel, setup), cancel);
#else
  (void)request, (void)cancel;
  return Answer(Outcome::kUnavailable);
#endif
}

class Screen {
 public:
  explicit Screen(const TempTree& tree, FilePicker::NativeDialog native = NoDialog, float scale = 1.0f, bool on_ui_thread = false,
                  ReadFault fault = {})
      : picker(MakeSetup(tree, std::move(native), on_ui_thread, std::move(fault))) {
    context_ = ImGui::CreateContext();
    ImGuiIO& io = ImGui::GetIO();
    io.IniFilename = nullptr;
    io.DisplaySize = ImVec2(1280 * scale, 720 * scale);
    io.BackendFlags |= ImGuiBackendFlags_RendererHasTextures | ImGuiBackendFlags_HasGamepad;
    io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard | ImGuiConfigFlags_NavEnableGamepad;
    ImGui::GetStyle().FontScaleMain = scale;
    trg::LauncherConfig config;
    config.settings = &settings_;
    config.theme = trg::Theme::Midnight();
    config.branding.title = "TEST";
    config.pages = {{"Play", "", [this](trg::Ui&) { Page(); }, nullptr}};
    config.overlay = [this](trg::Ui& ui) { picker.Draw(ui); };
    launcher_ = std::make_unique<trg::Launcher>(std::move(config));
    Frames(3);
  }
  ~Screen() {
    launcher_.reset();
    ImGui::DestroyContext(context_);
  }

  void Frames(int count) {
    for (int i = 0; i < count; ++i) {
      ImGui::GetIO().DeltaTime = 1.0f / 60.0f;
      ImGui::NewFrame();
      if (launcher_->Frame() != trg::Result::kNone) ++launcher_reactions;
      ImGui::Render();
    }
  }
  void Press(ImGuiKey key) {
    ImGui::GetIO().AddKeyEvent(key, true);
    Frames(1);
    ImGui::GetIO().AddKeyEvent(key, false);
    Frames(2);
  }
  // The Install button with the focus, as after moving to it with a controller.
  void FocusInstall() {
    focus_install_ = true;
    Frames(2);
  }
  // Opens the picker from the button and waits for the built-in browser. False when it does not open.
  bool OpenBrowser() {
    FocusInstall();
    Press(ImGuiKey_GamepadFaceDown);
    WaitFor([&] { return picker.browser() || !picker.active(); }, [&] { Frames(1); });
    return Settle();
  }
  bool Settle() {
    if (!picker.browser()) return false;
    Check(WaitFor([&] { return !picker.browser() || (!picker.browser()->reading() && !picker.browser()->places().empty()); },
                  [&] { Frames(1); }),
          "the picker reads a folder in time");
    Frames(2);
    return picker.browser() != nullptr;
  }
  void PressAndSettle(ImGuiKey key) {
    Press(key);
    Settle();
  }
  std::string Selected() const {
    const FileBrowser* browser = picker.browser();
    return browser && browser->selected() ? browser->row(*browser->selected()).label : std::string();
  }
  fs::path Folder() const { return picker.browser() ? picker.browser()->folder() : fs::path(); }
  bool Logged(const std::string& text) const {
    return std::any_of(logs->begin(), logs->end(), [&](const std::string& line) { return line.find(text) != std::string::npos; });
  }
  ImGuiWindow* Window(const char* part) const {
    for (ImGuiWindow* window : context_->Windows) {
      if (window->Active && std::strstr(window->Name, part)) return window;
    }
    return nullptr;
  }
  ImVec2 RowCentre(int row) const {
    const ImGuiWindow* list = Window("##list");
    if (!list || !picker.browser() || picker.browser()->row_count() == 0) return ImVec2(-1, -1);
    const float height = list->ContentSize.y / float(picker.browser()->row_count());
    return ImVec2(list->Pos.x + list->Size.x * 0.3f, list->Pos.y + list->WindowPadding.y + height * (float(row) + 0.5f) - list->Scroll.y);
  }
  void Click(ImVec2 at, int times = 1) {
    ImGui::GetIO().AddMousePosEvent(at.x, at.y);
    Frames(2);
    for (int i = 0; i < times; ++i) {
      ImGui::GetIO().AddMouseButtonEvent(0, true);
      Frames(1);
      ImGui::GetIO().AddMouseButtonEvent(0, false);
      Frames(1);
    }
    Frames(1);
  }

  std::shared_ptr<std::vector<std::string>> logs = std::make_shared<std::vector<std::string>>();
  ClipboardText clipboard;
  std::vector<fs::path> picked;
  PickKind kind = PickKind::kFile;
  FilePicker picker;
  int launcher_reactions = 0;
  bool install_focused = false;

 private:
  FilePicker::Setup MakeSetup(const TempTree& tree, FilePicker::NativeDialog native, bool on_ui_thread, ReadFault fault) {
    FilePicker::Setup setup;
    setup.fault = std::move(fault);
    setup.native = std::move(native);
    setup.native_on_ui_thread = on_ui_thread;
    setup.compatible = stfs::IsPackageFile;
    setup.places = {tree.root(), tree.Folder("home/player"), {}};
    setup.clipboard = [this] { return clipboard; };
    setup.log = [logs = logs](const std::string& line) { logs->push_back(line); };
    return setup;
  }
  void Page() {
    if (ImGui::Button("Install Game")) {
      picker.Open(kind, "Select the Super Street Fighter II Turbo HD Remix Xbox Live Arcade package",
                  [this](const fs::path& path) { picked.push_back(path); });
    }
    if (std::exchange(focus_install_, false)) {
      ImGui::FocusItem();
      ImGui::SetNavCursorVisible(true);
    }
    install_focused = ImGui::IsItemFocused();
  }

  Settings settings_;
  ImGuiContext* context_ = nullptr;
  std::unique_ptr<trg::Launcher> launcher_;
  bool focus_install_ = false;
};

void TestIssue2() {
  const TempTree tree;
  const fs::path name(std::u8string(u8"Pacote do jogo é"));
  const fs::path package = tree.Package(fs::path("home/player/Downloads/My Games") / name);
  const fs::path game = tree.Folder("game");
  tree.File("game/default.xex", "installed");
  const auto before = tree.Snapshot();
  Screen screen(tree);

  Check(screen.OpenBrowser(), "issue 2: with no system dialog the launcher opens its own picker");
  screen.Press(ImGuiKey_Escape);
  Check(!screen.picker.active() && screen.picked.empty(), "Escape cancels the picker");
  Check(screen.install_focused && ImGui::GetIO().NavVisible, "closing the picker returns to the button that opened it");
  Check(tree.Snapshot() == before, "cancelling leaves the installed game as it was");

  if (!screen.OpenBrowser()) return;
  Check(screen.Folder() == tree.root() / "home/player/Downloads", "the picker starts in Downloads");
  screen.PressAndSettle(ImGuiKey_GamepadFaceDown);
  Check(screen.Folder() == package.parent_path() && screen.Selected() == Utf8(name), "the controller opens the selected folder");
  screen.Press(ImGuiKey_GamepadFaceDown);
  WaitFor([&] { return !screen.picker.active(); }, [&] { screen.Frames(1); }, 3);
  Check(!screen.picker.active(), "the controller confirms the selected package");
  Check(screen.picked == std::vector<fs::path>{package}, "issue 2: the chosen package reaches the installer");
  if (screen.picked.empty()) return;
  Check(InstallFromPackage(screen.picked[0], game, InstallKind::kGame).status == InstallStatus::kTrialPackage,
        "the installer's own checks read the chosen package");
  Check(tree.Snapshot() == before, "a refused package leaves the installed game as it was");

  Check(screen.Logged("trying the system's dialogs") && screen.Logged("unavailable") && screen.Logged("using the launcher's own picker") &&
            screen.Logged("cancelled by the player") && screen.Logged("selected with the launcher's own picker"),
        "the log tells which picker was used and why");
  Check(!screen.Logged("Pacote") && !screen.Logged("player/") && !screen.Logged(Utf8(tree.root())), "the log holds no path");
}

void TestNativeDialog() {
  const TempTree tree;
  const std::string path = Utf8(tree.Package("game.live"));
  for (const bool on_ui_thread : {false, true}) {
    Screen selected(tree, [&](const Request&, const CancelFlag*) { return Answer(Outcome::kSelected, path); }, 1.0f, on_ui_thread);
    Check(!selected.OpenBrowser() && selected.picked == std::vector<fs::path>{PathFromUtf8(path)} && !selected.picker.active(),
          "a working system dialog is used alone");
    Screen cancelled(tree, [](const Request&, const CancelFlag*) { return Answer(Outcome::kCancelled); }, 1.0f, on_ui_thread);
    Check(!cancelled.OpenBrowser() && cancelled.picked.empty() && !cancelled.picker.active(), "cancelling the system dialog opens nothing else");
    Screen failed(tree, [](const Request&, const CancelFlag*) { return Answer(Outcome::kFailed); }, 1.0f, on_ui_thread);
    Check(failed.OpenBrowser(), "a system dialog that fails is replaced");
  }
}

void TestWaitingForTheSystem() {
  const TempTree tree;
  tree.Package("home/player/Downloads/game");
  const auto calls = std::make_shared<std::atomic<int>>(0), stopped = std::make_shared<std::atomic<int>>(0);
  const auto ended = std::make_shared<std::atomic<int>>(0);
  const auto over = std::make_shared<std::atomic<bool>>(false);
  const auto hangs = [=](const Request&, const CancelFlag* cancel) {
    ++*calls;
    while (!*cancel && !*over) std::this_thread::sleep_for(std::chrono::milliseconds(1));
    if (*cancel) ++*stopped;
    ++*ended;
    return Answer(Outcome::kCancelled);
  };
  {
    Screen screen(tree, hangs);
    screen.FocusInstall();
    screen.Press(ImGuiKey_GamepadFaceDown);
    screen.Frames(5);
    Check(screen.picker.active() && !screen.picker.browser(), "the launcher waits for the system dialog and keeps drawing");
    Check(!screen.picker.Open(PickKind::kFile, "Select a file", [](const fs::path&) {}), "a second request while the picker is open is ignored");
    screen.Frames(5);
    screen.Press(ImGuiKey_GamepadFaceDown);
    Check(screen.Settle(), "a dialog out of reach can be left for the launcher's own");
    Check(WaitFor([&] { return *stopped == *calls; }, [&] { screen.Frames(1); }) && *calls == 1, "leaving the system dialog closes it");
  }
  {
    Screen screen(tree, hangs);
    screen.FocusInstall();
    screen.Press(ImGuiKey_Enter);
    screen.Frames(3);
    screen.Press(ImGuiKey_Escape);
    Check(!screen.picker.active() && screen.picked.empty(), "Escape ends the wait");
  }
  {
    Screen screen(tree, hangs);
    screen.FocusInstall();
    screen.Press(ImGuiKey_Enter);
    screen.Frames(3);
  }
  Check(WaitFor([&] { return *stopped == *calls; }, [] {}), "closing the launcher closes the system dialog");
  *over = true;
  Check(WaitFor([&] { return *ended == *calls; }, [] {}), "no dialog thread is left running");
}

void MakeFolders(const TempTree& tree) {
  for (int i = 0; i < 60; ++i) tree.Folder(fs::path("home/player/Downloads") / ("folder " + std::to_string(100 + i)));
  tree.Package("home/player/Downloads/game");
}

void TestController() {
  const TempTree tree;
  MakeFolders(tree);
  Screen screen(tree);
  if (!screen.OpenBrowser()) return Check(false, "the picker opens for the controller");
  screen.Press(ImGuiKey_GamepadDpadDown);
  Check(screen.Selected() == "folder 101", "the D-pad moves one entry");
  screen.Press(ImGuiKey_GamepadDpadUp);
  screen.Press(ImGuiKey_GamepadDpadUp);
  Check(screen.Selected() == "folder 100" && screen.picker.focus() == FilePicker::Focus::kPath, "going past the first entry reaches the toolbar");
  screen.Press(ImGuiKey_GamepadDpadDown);

  ImGui::GetIO().AddKeyAnalogEvent(ImGuiKey_GamepadLStickDown, true, 0.2f);
  screen.Frames(60);
  Check(screen.Selected() == "folder 100", "a stick barely moved does nothing");
  ImGui::GetIO().AddKeyAnalogEvent(ImGuiKey_GamepadLStickDown, true, 1.0f);
  screen.Frames(400);
  Check(screen.Selected() == "game" && screen.picker.focus() == FilePicker::Focus::kList, "a held stick runs to the last entry and stops");
  ImGui::GetIO().AddKeyAnalogEvent(ImGuiKey_GamepadLStickDown, false, 0.0f);
  screen.Frames(3);
  const ImGuiWindow* list = screen.Window("##list");
  Check(list && list->Scroll.y > 0 && list->Scroll.y >= list->ScrollMax.y - 1, "the list scrolls to the selection");

  screen.Press(ImGuiKey_GamepadDpadLeft);
  Check(screen.picker.focus() == FilePicker::Focus::kPlaces, "left reaches the places");
  screen.PressAndSettle(ImGuiKey_GamepadFaceDown);
  Check(screen.Folder() == screen.picker.browser()->places()[0].path && screen.picker.focus() == FilePicker::Focus::kList, "A opens a place");
  const fs::path place = screen.Folder();
  screen.PressAndSettle(ImGuiKey_GamepadFaceUp);
  Check(screen.Folder() == place.parent_path(), "Y goes up a folder");
  screen.PressAndSettle(ImGuiKey_GamepadFaceRight);
  Check(screen.Folder() == place, "B goes back");
  for (int i = 0; i < 5 && screen.picker.active(); ++i) screen.PressAndSettle(ImGuiKey_GamepadFaceRight);
  Check(!screen.picker.active() && screen.picked.empty(), "B cancels where there is nothing to go back to");
  Check(screen.launcher_reactions == 0, "the launcher ignores what is pressed in the picker");
}

void TestKeyboard() {
  const TempTree tree;
  MakeFolders(tree);
  tree.File("home/player/Downloads/notes.txt");
  const fs::path elsewhere = tree.Package("other place/typed game");
  Screen screen(tree);
  if (!screen.OpenBrowser()) return Check(false, "the picker opens for the keyboard");
  screen.Press(ImGuiKey_End);
  Check(screen.Selected() == "game", "End selects the last entry");
  screen.Press(ImGuiKey_Home);
  Check(screen.Selected() == "folder 100", "Home selects the first entry");
  screen.Press(ImGuiKey_PageDown);
  const std::string page = screen.Selected();
  Check(page > "folder 103" && page < "folder 159", "Page Down moves a page");
  screen.Press(ImGuiKey_PageUp);
  Check(screen.Selected() == "folder 100", "Page Up moves back");
  screen.PressAndSettle(ImGuiKey_Enter);
  Check(screen.Folder().filename() == "folder 100", "Enter opens the selected folder");
  screen.PressAndSettle(ImGuiKey_Backspace);
  Check(screen.Folder().filename() == "Downloads", "Backspace goes up a folder");

  std::set<FilePicker::Focus> visited;
  for (int i = 0; i < 10; ++i) {
    visited.insert(screen.picker.focus());
    screen.Press(ImGuiKey_Tab);
  }
  Check(visited.size() == 10 && screen.picker.focus() == FilePicker::Focus::kList, "Tab visits every control and comes back");
  screen.Press(ImGuiKey_Tab);
  screen.Press(ImGuiKey_Tab);
  Check(screen.picker.focus() == FilePicker::Focus::kAll, "Tab reaches All files");
  screen.Press(ImGuiKey_Enter);
  Check(screen.picker.browser()->show_all(), "Enter switches All files");

  screen.Press(ImGuiKey_UpArrow);
  screen.Press(ImGuiKey_Home);
  screen.Press(ImGuiKey_UpArrow);
  Check(screen.picker.focus() == FilePicker::Focus::kPath, "Up reaches the path");
  screen.Press(ImGuiKey_Enter);
  screen.Frames(2);
  ImGui::GetIO().AddInputCharactersUTF8("no such folder");
  screen.Frames(20);
  screen.Press(ImGuiKey_Escape);
  Check(screen.picker.active() && screen.Folder().filename() == "Downloads", "Escape leaves the path field, not the picker");

  screen.Press(ImGuiKey_Enter);
  screen.Frames(2);
  screen.clipboard = {ClipboardText::Kind::kText, "\"" + Utf8(elsewhere) + "\"\r\n"};
  ImGui::GetIO().AddKeyEvent(ImGuiKey_LeftCtrl, true);
  screen.Frames(1);
  screen.Press(ImGuiKey_V);
  ImGui::GetIO().AddKeyEvent(ImGuiKey_LeftCtrl, false);
  screen.Frames(2);
  screen.Press(ImGuiKey_Enter);
  WaitFor([&] { return !screen.picker.active(); }, [&] { screen.Frames(1); }, 3);
  Check(screen.picked == std::vector<fs::path>{elsewhere}, "a pasted path is chosen");
  Check(screen.launcher_reactions == 0, "the launcher ignores the keys typed in the picker");
}

void TestMouse() {
  const TempTree tree;
  MakeFolders(tree);
  const fs::path package = tree.Package("home/player/Downloads/folder 100/inside");
  Screen screen(tree);
  if (!screen.OpenBrowser()) return Check(false, "the picker opens for the mouse");
  screen.Click(screen.RowCentre(2));
  Check(screen.Selected() == "folder 102" && screen.Folder().filename() == "Downloads", "a click selects");
  ImGui::GetIO().AddMouseWheelEvent(0, -3);
  screen.Frames(5);
  const ImGuiWindow* list = screen.Window("##list");
  Check(list && list->Scroll.y > 0, "the wheel scrolls the list");
  ImGui::GetIO().AddMouseWheelEvent(0, 30);
  screen.Frames(60);
  screen.Click(screen.RowCentre(0), 2);
  screen.Settle();
  Check(screen.Folder().filename() == "folder 100", "a double click opens a folder");
  screen.Frames(30);
  screen.Click(screen.RowCentre(0), 2);
  WaitFor([&] { return !screen.picker.active(); }, [&] { screen.Frames(1); }, 3);
  Check(screen.picked == std::vector<fs::path>{package}, "a double click chooses a package");
}

void TestFolderPick() {
  const TempTree tree;
  MakeFolders(tree);
  Screen screen(tree);
  screen.kind = PickKind::kFolder;
  if (!screen.OpenBrowser()) return Check(false, "the picker opens for folders");
  screen.PressAndSettle(ImGuiKey_GamepadFaceDown);
  screen.Press(ImGuiKey_GamepadDpadRight);
  screen.Press(ImGuiKey_GamepadFaceDown);
  WaitFor([&] { return !screen.picker.active(); }, [&] { screen.Frames(1); }, 3);
  Check(screen.picked == std::vector<fs::path>{tree.root() / "home/player/Downloads/folder 100"}, "a folder is chosen with the controller");
}

// Simulated: while armed, every listing of Downloads stops after two entries.
ReadFault CutShort(const std::shared_ptr<std::atomic<bool>>& armed) {
  return [armed](const fs::path& folder, size_t entries) {
    return *armed && folder.filename() == "Downloads" && entries == 2 ? std::make_error_code(std::errc::io_error) : std::error_code();
  };
}

void TestReadFailures() {
  const TempTree tree;
  MakeFolders(tree);
  const auto armed = std::make_shared<std::atomic<bool>>(true);
  Screen screen(tree, NoDialog, 1.0f, false, CutShort(armed));
  if (!screen.OpenBrowser()) return Check(false, "the picker opens on a folder that fails");
  Check(screen.picker.browser()->notice() && screen.picker.browser()->row_count() == 2, "the picker says a folder is listed only in part");
  Check(screen.Logged("listed only in part") && !screen.Logged("player") && !screen.Logged(Utf8(tree.root())),
        "a partial listing is logged without its path");
  *armed = false;
  screen.Press(ImGuiKey_GamepadDpadUp);
  screen.Press(ImGuiKey_GamepadDpadLeft);
  screen.PressAndSettle(ImGuiKey_GamepadFaceDown);
  Check(screen.picker.browser()->row_count() == 61 && !screen.picker.browser()->notice(), "Refresh recovers with the controller");

  const auto closed = std::make_shared<std::atomic<bool>>(true);
  const auto entered = std::make_shared<std::atomic<int>>(0);
  {
    Screen slow(tree, NoDialog, 1.0f, false, [closed, entered](const fs::path&, size_t entries) {
      if (entries == 0) ++*entered;
      while (*closed) std::this_thread::sleep_for(std::chrono::milliseconds(1));
      return std::error_code();
    });
    slow.FocusInstall();
    slow.Press(ImGuiKey_GamepadFaceDown);
    Check(WaitFor([&] { return *entered == 1; }, [&] { slow.Frames(1); }) && slow.picker.browser() && slow.picker.browser()->reading(),
          "the launcher keeps drawing while a folder is read");
    slow.Press(ImGuiKey_Escape);
    Check(!slow.picker.active() && slow.picked.empty(), "the picker is cancelled while a folder is read");
  }
  *closed = false;
  Check(WaitFor([&] { return closed.use_count() == 1; }, [] {}), "a reading left behind by the picker ends");
}

void TestLayout() {
  const TempTree tree;
  MakeFolders(tree);
  tree.Folder("home/player/Downloads/" + std::string(180, 'w'));
  for (const char* language : {kDefaultLanguage, kPortugueseBrazilKey}) {
    localization::SetActiveLanguage(language);
    for (const float scale : {1.0f, 1.5f, 2.25f}) {
      for (const bool cut_short : {false, true}) {
        Screen screen(tree, NoDialog, scale, false, cut_short ? CutShort(std::make_shared<std::atomic<bool>>(true)) : ReadFault());
        const std::string where = std::string(" (") + language + ", " + std::to_string(int(scale * 100)) + "%" +
                                  (cut_short ? ", partial)" : ")");
        if (!screen.OpenBrowser()) {
          Check(false, "the picker opens" + where);
          continue;
        }
        const ImGuiWindow* window = ImGui::FindWindowByName("##file_picker");
        const ImVec2 display = ImGui::GetIO().DisplaySize;
        Check(window && window->Pos.x >= 0 && window->Pos.y >= 0 && window->Pos.x + window->Size.x <= display.x &&
                  window->Pos.y + window->Size.y <= display.y,
              "the picker fits the screen" + where);
        Check(window && window->ScrollMax.x < 1 && window->ScrollMax.y < 1 &&
                  window->ContentSize.x <= window->Size.x - window->WindowPadding.x * 2 + 1,
              "no control or text of the picker is cut" + where);
        const ImGuiWindow* list = screen.Window("##list");
        Check(list && list->Size.y > display.y * 0.35f, "the list has room" + where);
      }
    }
  }
  localization::SetActiveLanguage(kDefaultLanguage);
}

}  // namespace

int main() {
#if defined(__linux__)
  for (const char* name : {"PATH", "DBUS_SESSION_BUS_ADDRESS", "XDG_RUNTIME_DIR", "APPDIR"}) unsetenv(name);
#endif
  return Run("file picker", {
      {"issue 2", TestIssue2},
      {"native dialog", TestNativeDialog},
      {"waiting", TestWaitingForTheSystem},
      {"controller", TestController},
      {"keyboard", TestKeyboard},
      {"mouse", TestMouse},
      {"folder pick", TestFolderPick},
      {"read failures", TestReadFailures},
      {"layout", TestLayout},
  });
}
