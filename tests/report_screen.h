// The Bug Report page in a headless launcher over a scripted service. No window, no network.
#pragma once

#include <imgui.h>
#include <imgui_internal.h>

#include "bug_report_page.h"
#include "localization/active_language.h"
#include "localization/ui_text.h"
#include "picker_test.h"
#include "report_service.h"
#include "trg/launcher.h"

namespace report_test {

namespace fs = std::filesystem;
using picker_test::TempTree;
using picker_test::WaitFor;

struct Settings : trg::SettingsStore {
  std::string Get(std::string_view, std::string_view def) const override { return std::string(def); }
  void Set(std::string_view key, std::string value) override { stored += std::string(key) + "=" + value + "\n"; }
  bool Save() override { return true; }
  void ResetToDefaults() override { stored.clear(); }
  std::string stored;
};

inline size_t Count(const std::string& text, std::string_view part) {
  size_t count = 0;
  for (size_t at = text.find(part); at != std::string::npos; at = text.find(part, at + part.size())) ++count;
  return count;
}
inline bool Has(const std::string& text, std::string_view part) { return Count(text, part) > 0; }

class Screen {
 public:
  explicit Screen(std::initializer_list<TrackedReport> reports, float scale = 1.0f) {
    ReportHistory history(tree.root() / "user" / kReportHistoryFile);
    for (const TrackedReport& report : reports) history.Add(report);
    Log(1, 9);
    Log(2, 8);
    Restart();

    context_ = ImGui::CreateContext();
    ImGuiIO& io = ImGui::GetIO();
    io.IniFilename = nullptr;
    io.DisplaySize = ImVec2(1280 * scale, 720 * scale);
    io.BackendFlags |= ImGuiBackendFlags_RendererHasTextures | ImGuiBackendFlags_HasGamepad;
    io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard | ImGuiConfigFlags_NavEnableGamepad;
    ImGui::GetStyle().FontScaleMain = scale;
    trg::SetTranslator(Tr);
    trg::LauncherConfig config;
    config.settings = &settings;
    config.theme = trg::Theme::Midnight();
    config.branding.title = "TEST";
    config.pages = {{"Bug Report", "", [this](trg::Ui& ui) { Page(ui); }, [this] { return page_->HasReportUpdates(); }}};
    launcher_ = std::make_unique<trg::Launcher>(std::move(config));
  }
  ~Screen() {
    launcher_.reset();
    ImGui::DestroyContext(context_);
    trg::SetTranslator(nullptr);
  }

  // A game log, last written `hours` ago.
  void Log(int number, int hours) {
    const fs::path path = tree.File("logs/ssf2t_hd_remix_00" + std::to_string(number) + ".log",
                                    "[2026-12-20 10:00:00.000] [info] [sys] [t2] Guest memory arena mapped\n");
    fs::last_write_time(path, fs::file_time_type::clock::now() - std::chrono::hours(hours));
  }
  // The launcher closed and opened again over the same folders.
  void Restart() {
    page_ = std::make_unique<BugReportPage>(
        BugReportPage::Places{tree.root() / "logs", tree.File("logs/ssf2t_hd_remix_900.log", "Launcher shown\n"), tree.root() / "user", {}});
  }
  // Another page of the launcher, then this one again.
  void LeaveAndReturn() {
    away_ = true;
    Frames(3);
    away_ = false;
    Frames(3);
  }
  void Frames(int count) {
    for (int i = 0; i < count; ++i) {
      ImGui::GetIO().DeltaTime = 1.0f / 60.0f;
      ImGui::NewFrame();
      launcher_->Frame();
      ImGui::Render();
    }
  }
  // Every text the page draws, off-screen rows included. Text drawn straight into the draw list is not part of it.
  std::string Text() {
    capture_ = true;
    Frames(1);
    return text_;
  }
  bool Until(std::string_view part, int seconds = 10) {
    return WaitFor([&] { return Has(Text(), part); }, [] {}, seconds);
  }
  bool UntilSent(const std::string& op, size_t count, int seconds = 10) {
    return WaitFor([&] { return service->Sent(op).size() >= count; }, [&] { Frames(1); }, seconds);
  }
  void Press(ImGuiKey key) {
    ImGui::GetIO().AddKeyEvent(key, true);
    Frames(1);
    ImGui::GetIO().AddKeyEvent(key, false);
    Frames(2);
  }
  // Moves the focus to a control of the page: the `index`-th of a list, or the one of the row named `row`.
  bool Focus(const char* label, int index = -1, const char* row = nullptr) {
    Frames(2);
    for (const ImGuiID scope : std::vector<ImGuiID>(scopes_)) {
      ImGuiID id = scope;
      if (row) id = ImGui::GetIDWithSeed(row, nullptr, id);
      if (index >= 0) id = ImGui::GetIDWithSeed(index, id);
      id = ImGui::GetIDWithSeed(Tr(label), nullptr, id);
      next_ = [id] {
        ImGui::SetFocusID(id, ImGui::GetCurrentContext()->CurrentWindow);
        ImGui::SetNavCursorVisible(true);
      };
      Frames(2);
      if (context_->NavId == id && context_->NavIdIsAlive) return true;
    }
    return false;
  }
  bool Activate(const char* label, int index = -1, const char* row = nullptr, ImGuiKey key = ImGuiKey_Enter) {
    if (!WaitFor([&] { return Focus(label, index, row); }, [] {}, 5)) return false;
    Press(key);
    return true;
  }
  // Goes to a control as a player does, one key at a time; the page scrolls along.
  bool Reach(const char* label, ImGuiKey direction) {
    const ImGuiID id = ImGui::GetIDWithSeed(Tr(label), nullptr, scopes_.front());
    for (int i = 0; i < 100 && context_->NavId != id; ++i) Press(direction);
    return context_->NavId == id;
  }
  // The description with the mouse alone: the wheel brings it into view, a click puts the cursor in it.
  bool ClickDescription() {
    ImGuiIO& io = ImGui::GetIO();
    const ImVec2 middle(io.DisplaySize.x * 0.6f, io.DisplaySize.y * 0.5f);
    for (int i = 0; i < 200 && !Box(); ++i) {
      io.AddMousePosEvent(middle.x, middle.y);
      io.AddMouseWheelEvent(0.0f, 1.0f);
      Frames(1);
    }
    Frames(30);
    const ImGuiWindow* box = Box();
    if (!box) return false;
    const ImVec2 center = box->InnerRect.GetCenter();
    io.AddMousePosEvent(center.x, center.y);
    Frames(1);
    io.AddMouseButtonEvent(ImGuiMouseButton_Left, true);
    Frames(1);
    io.AddMouseButtonEvent(ImGuiMouseButton_Left, false);
    Frames(1);
    return Typing();
  }
  bool Typing() const { return context_->ActiveId != 0 && context_->InputTextState.ID == context_->ActiveId; }
  void Type(const char* text) {
    ImGui::GetIO().AddInputCharactersUTF8(text);
    Frames(3);
  }
  void StopTyping() {
    next_ = [] { ImGui::ClearActiveID(); };
    Frames(2);
  }
  void Describe(const char* text) {
    // ImGui draws and activates a text box only while it is in view.
    if (Focus("##description")) {
      next_ = [] {
        ImGuiWindow* window = ImGui::GetCurrentContext()->CurrentWindow;
        ImGui::ScrollToRect(window, ImGui::WindowRectRelToAbs(window, window->NavRectRel[ImGuiNavLayer_Main]));
      };
      Frames(2);
    }
    Activate("##description");
    Type(text);
    StopTyping();
  }
  // Waits for the first list of logs and the first check, then opens the report the notice is about.
  // "Show" alone is also in the preview's row, which is there before the service answers.
  bool Show() {
    return Until(Tr("1. Report the problem")) && WaitFor([&] { return Has(Text(), Tr(Notice())); }, [] {}) &&
           Activate("Show", -1, Notice());
  }
  const char* Notice() { return Has(Text(), Tr("A report has a new reply")) ? "A report has a new reply" : "A report has an update"; }

  TempTree tree;
  std::shared_ptr<Service> service = std::make_shared<Service>();
  std::optional<bool> takes_dumps;
  float overflow = 0.0f;
  float scroll = 0.0f;
  Settings settings;

 private:
  // The description's text box while the page shows all of it.
  const ImGuiWindow* Box() const {
    for (const ImGuiWindow* window : context_->Windows) {
      if (window->WasActive && std::string_view(window->Name).find("##description") != std::string_view::npos &&
          window->ParentWindow->InnerRect.Contains(window->Rect())) {
        return window;
      }
    }
    return nullptr;
  }
  void Page(trg::Ui& ui) {
    if (away_) return;
    if (next_) std::exchange(next_, nullptr)();
    const bool capture = std::exchange(capture_, false);
    if (capture) ImGui::LogToBuffer();
    BugReportContext context;
    context.facts = {"0.4.1", "tu023", "Windows", "Windows 11", "0.16.0"};
    context.service = service->Config();
    context.service_takes_dumps = takes_dumps;
    page_->Draw(ui, context);
    if (capture) {
      text_ = context_->LogBuffer.c_str();
      ImGui::LogFinish();
    }
    const ImGuiWindow* window = context_->CurrentWindow;
    overflow = window->DC.CursorMaxPos.x - window->InnerRect.Max.x;
    scroll = window->Scroll.y;
    scopes_ = {window->IDStack.back()};
    for (int i = 0; i < context_->Tables.GetMapSize(); ++i) {
      if (const ImGuiTable* table = context_->Tables.TryGetMapData(i)) scopes_.push_back(table->ID);
    }
  }

  ImGuiContext* context_ = nullptr;
  std::unique_ptr<BugReportPage> page_;
  std::unique_ptr<trg::Launcher> launcher_;
  std::function<void()> next_;
  std::vector<ImGuiID> scopes_;
  std::string text_;
  bool capture_ = false;
  bool away_ = false;
};

}  // namespace report_test
