#pragma once

#include <filesystem>
#include <functional>
#include <memory>
#include <optional>
#include <string>

#include "clipboard.h"
#include "file_browser.h"
#include "trg/file_dialog.h"

struct ImGuiInputTextCallbackData;

namespace trg {
class Ui;
}

namespace ssf2t {

// Asks the player for a file or folder: the desktop's own dialog when one works, otherwise the browser this draws
// over the launcher. Cancelling either one ends the request.
class FilePicker {
 public:
  using NativeDialog = std::function<trg::dialog::Report(const trg::dialog::Request&, const trg::dialog::CancelFlag*)>;
  using Picked = std::function<void(const std::filesystem::path&)>;

  struct Setup {
    NativeDialog native;
    bool native_on_ui_thread = false;  // Windows: the dialog belongs to the thread that owns the window
    CompatibleFile compatible;
    PlaceSources places;
    std::function<ClipboardText()> clipboard;
    std::function<void(const std::string&)> log;  // never given a path
    ReadFault fault;
  };

  enum class Focus { kBack, kUp, kRefresh, kPath, kPlaces, kList, kHidden, kAll, kOpen, kCancel };

  explicit FilePicker(Setup setup);
  ~FilePicker();
  FilePicker(const FilePicker&) = delete;
  FilePicker& operator=(const FilePicker&) = delete;

  // `title` is English text. False while another request is open.
  bool Open(PickKind kind, const char* title, Picked picked);
  void Draw(trg::Ui& ui);  // every frame, over the launcher
  // Hands over the desktop dialog's answer while nothing is drawn, as with the launcher minimized.
  void Poll();

  bool active() const { return phase_ != Phase::kClosed; }
  const FileBrowser* browser() const { return browser_.get(); }  // null unless the built-in browser is open
  Focus focus() const { return focus_; }

 private:
  enum class Phase { kClosed, kNative, kBuiltIn, kDone };
  enum class Direction { kNone, kUp, kDown, kLeft, kRight };
  struct NativeRun;

  void Log(const std::string& line) const;
  void TakeNativeReport();
  void OnNative(const trg::dialog::Report& report);
  void UseBuiltIn();
  void Cancel();
  void Choose(const std::filesystem::path& path, const std::string& backend);
  void Deliver();
  void Finish();

  void DrawWaiting(trg::Ui& ui);
  void DrawBrowser(trg::Ui& ui);
  void DrawToolbar(trg::Ui& ui);
  void DrawPlaces(trg::Ui& ui, float width, float height);
  void DrawList(trg::Ui& ui, float height);
  void DrawActions(trg::Ui& ui);
  bool Button(trg::Ui& ui, const char* label, Focus focus, float width, bool enabled = true, bool accent = false);
  void Outline(trg::Ui& ui, Focus focus) const;

  Direction HeldDirection() const;
  Direction StepDirection(bool& first);
  void HandleKeys();
  void MoveFocus(Direction direction, bool first);
  void CycleFocus(int step);
  void Press(Focus focus);
  static int EditPath(ImGuiInputTextCallbackData* data);

  Setup setup_;
  Phase phase_ = Phase::kClosed;
  PickKind kind_ = PickKind::kFile;
  std::string title_;
  Picked picked_;
  std::shared_ptr<NativeRun> native_;
  std::unique_ptr<FileBrowser> browser_;
  std::optional<std::filesystem::path> result_;
  std::filesystem::path last_folder_;
  bool popup_ = false;
  bool open_popup_ = false;
  bool ignore_input_ = false;
  bool nav_was_visible_ = false;

  Focus focus_ = Focus::kList;
  Direction held_ = Direction::kNone;
  float repeat_in_ = 0.0f;
  size_t place_ = 0;
  int page_rows_ = 1;
  std::filesystem::path drawn_folder_;
  std::optional<size_t> drawn_selection_;

  std::string path_text_;
  std::string path_before_;
  std::optional<std::string> paste_;
  bool edit_path_ = false;
  bool editing_path_ = false;
};

}  // namespace ssf2t
