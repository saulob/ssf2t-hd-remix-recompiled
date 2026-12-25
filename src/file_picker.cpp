#include "file_picker.h"

#include <algorithm>
#include <cfloat>
#include <chrono>
#include <condition_variable>
#include <cstdlib>
#include <mutex>
#include <system_error>
#include <thread>
#include <utility>

#include <imgui.h>
#include <imgui_internal.h>

#include "localization/ui_text.h"
#include "platform.h"
#include "trg/launcher.h"

namespace ssf2t {
namespace {

constexpr char kPopup[] = "##file_picker";
constexpr float kStickThreshold = 0.5f;
constexpr float kRepeatDelay = 0.35f;
constexpr float kRepeatRate = 0.06f;
constexpr ImGuiWindowFlags kPanelFlags = ImGuiWindowFlags_NoNav | ImGuiWindowFlags_NoSavedSettings;

bool Pressed(ImGuiKey key) { return ImGui::IsKeyPressed(key, false); }

bool AcceptPressed() {
  return Pressed(ImGuiKey_Enter) || Pressed(ImGuiKey_KeypadEnter) || Pressed(ImGuiKey_Space) || Pressed(ImGuiKey_GamepadFaceDown);
}

const char* IsSet(const char* variable) {
  const char* value = std::getenv(variable);
  return value && *value ? "yes" : "no";
}

// What decides which dialogs can work, for the log.
std::string DesktopFacts() {
  return std::string("X11 ") + IsSet("DISPLAY") + ", Wayland " + IsSet("WAYLAND_DISPLAY") + ", session bus " +
         IsSet("DBUS_SESSION_BUS_ADDRESS") + ", runtime folder " + IsSet("XDG_RUNTIME_DIR") + ", AppImage " + IsSet("APPDIR") +
         ", library path set " + IsSet("LD_LIBRARY_PATH");
}

// Names are drawn, never used as ImGui labels: one may hold "##".
void DrawName(const std::string& text, ImVec2 min, ImVec2 max, const ImVec4& color) {
  const ImVec4 clip(min.x, min.y, max.x, max.y);
  const ImVec2 at(min.x, min.y + (max.y - min.y - ImGui::GetFontSize()) * 0.5f);
  ImGui::GetWindowDrawList()->AddText(ImGui::GetFont(), ImGui::GetFontSize(), at, trg::Col(color), text.data(),
                                      text.data() + text.size(), 0.0f, &clip);
}

void DrawFolderIcon(ImVec2 min, float size, const ImVec4& color) {
  ImDrawList* draw = ImGui::GetWindowDrawList();
  const float rounding = size * 0.12f;
  draw->AddRectFilled(ImVec2(min.x, min.y + size * 0.12f), ImVec2(min.x + size * 0.45f, min.y + size * 0.5f), trg::Col(color), rounding);
  draw->AddRectFilled(ImVec2(min.x, min.y + size * 0.26f), ImVec2(min.x + size, min.y + size * 0.88f), trg::Col(color), rounding);
}

// Keeps row `index` of `height` inside the current child window.
void ScrollToRow(size_t index, float height) {
  const float top = float(index) * height;
  const float view = ImGui::GetWindowHeight() - ImGui::GetStyle().WindowPadding.y * 2.0f;
  if (top < ImGui::GetScrollY()) {
    ImGui::SetScrollY(top);
  } else if (top + height > ImGui::GetScrollY() + view) {
    ImGui::SetScrollY(top + height - view);
  }
}

}  // namespace

// Shared with the thread the dialog runs on, which outlives the request when a dialog does not close.
struct FilePicker::NativeRun {
  trg::dialog::CancelFlag cancel{false};
  std::mutex mutex;
  std::condition_variable ended;
  std::optional<trg::dialog::Report> report;
};

FilePicker::FilePicker(Setup setup) : setup_(std::move(setup)) {}

FilePicker::~FilePicker() {
  if (!native_) return;
  // Long enough for an open dialog to be closed before the program leaves.
  native_->cancel = true;
  std::unique_lock lock(native_->mutex);
  native_->ended.wait_for(lock, std::chrono::seconds(1), [this] { return native_->report.has_value(); });
}

void FilePicker::Log(const std::string& line) const {
  if (setup_.log) setup_.log("File picker: " + line);
}

// ------------------------------------------------------------- request --

bool FilePicker::Open(PickKind kind, const char* title, Picked picked) {
  if (active()) return false;
  kind_ = kind;
  title_ = title;
  picked_ = std::move(picked);
  result_.reset();
  nav_was_visible_ = ImGui::GetIO().NavVisible;
  phase_ = Phase::kNative;
  const trg::dialog::Request request{Tr(title), {{Tr("Xbox 360 package"), "*"}}, kind == PickKind::kFolder};
  if (setup_.native_on_ui_thread) {
    Log("requested, opening the system's dialog");
    OnNative(setup_.native(request, nullptr));
    return true;
  }

  Log("requested, trying the system's dialogs (" + DesktopFacts() + ")");
  native_ = std::make_shared<NativeRun>();
  popup_ = open_popup_ = true;
  try {
    std::thread([run = native_, native = setup_.native, request] {
      trg::dialog::Report report = native(request, &run->cancel);
      const std::lock_guard lock(run->mutex);
      run->report = std::move(report);
      run->ended.notify_all();
    }).detach();
  } catch (const std::system_error&) {
    UseBuiltIn();
  }
  return true;
}

void FilePicker::OnNative(const trg::dialog::Report& report) {
  native_.reset();
  Log(trg::dialog::DescribeAttempts(report));
  const trg::dialog::Outcome outcome = report.result.outcome;
  if (outcome == trg::dialog::Outcome::kSelected) Choose(PathFromUtf8(report.result.path), report.backend);
  else if (outcome == trg::dialog::Outcome::kCancelled) Cancel();
  else UseBuiltIn();
}

void FilePicker::UseBuiltIn() {
  if (native_) native_->cancel = true;
  native_.reset();
  Log("using the launcher's own picker");
  const auto report = [this](const std::error_code& ec, bool partial) {
    Log(std::string(partial ? "a folder was listed only in part (" : "a path could not be read (") + ec.category().name() +
        " error " + std::to_string(ec.value()) + ")");
  };
  browser_ = std::make_unique<FileBrowser>(
      FileBrowser::Options{kind_, setup_.compatible, setup_.places, last_folder_, setup_.fault, report});
  phase_ = Phase::kBuiltIn;
  focus_ = Focus::kList;
  place_ = 0;
  drawn_folder_.clear();
  drawn_selection_.reset();
  edit_path_ = editing_path_ = false;
  paste_.reset();
  if (!popup_) popup_ = open_popup_ = true;
  ignore_input_ = true;
}

void FilePicker::Cancel() {
  Log("cancelled by the player");
  phase_ = Phase::kDone;
}

void FilePicker::Choose(const std::filesystem::path& path, const std::string& backend) {
  Log("selected with " + backend);
  last_folder_ = path.parent_path();
  result_ = path;
  phase_ = Phase::kDone;
}

void FilePicker::Finish() {
  if (native_) native_->cancel = true;
  native_.reset();
  browser_.reset();
  popup_ = open_popup_ = false;
  phase_ = Phase::kClosed;
  // The picker's own windows hide the cursor that shows which button the player came from.
  if (nav_was_visible_) ImGui::SetNavCursorVisible(true);
  Deliver();
}

void FilePicker::Deliver() {
  const Picked picked = std::exchange(picked_, nullptr);
  if (const auto path = std::exchange(result_, std::nullopt); path && picked) picked(*path);
}

void FilePicker::TakeNativeReport() {
  if (!native_) return;
  const std::shared_ptr<NativeRun> run = native_;
  std::optional<trg::dialog::Report> report;
  {
    const std::lock_guard lock(run->mutex);
    report.swap(run->report);
  }
  if (report) OnNative(*report);
}

void FilePicker::Poll() {
  TakeNativeReport();
  if (result_) Deliver();
}

// -------------------------------------------------------------- window --

void FilePicker::Draw(trg::Ui& ui) {
  TakeNativeReport();
  if (browser_ && phase_ == Phase::kBuiltIn) {
    browser_->Poll();
    if (browser_->chosen()) Choose(*browser_->chosen(), "the launcher's own picker");
  }

  if (popup_) {
    if (std::exchange(open_popup_, false)) {
      ImGui::OpenPopup(kPopup);
      ignore_input_ = true;
    }
    const float s = ui.scale();
    const ImGuiViewport* viewport = ImGui::GetMainViewport();
    const ImVec2 size(std::min(980 * s, viewport->Size.x - 32 * s), std::min(620 * s, viewport->Size.y - 32 * s));
    ImGui::SetNextWindowPos(viewport->GetCenter(), ImGuiCond_Always, ImVec2(0.5f, 0.5f));
    ImGui::SetNextWindowSize(size);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(24 * s, 20 * s));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, 12 * s);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 1.0f);
    ImGui::PushStyleColor(ImGuiCol_PopupBg, ui.theme().panel);
    ImGui::PushStyleColor(ImGuiCol_Border, ui.theme().border_panel);
    const bool visible =
        ImGui::BeginPopupModal(kPopup, nullptr, kPanelFlags | ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove);
    ImGui::PopStyleColor(2);
    ImGui::PopStyleVar(3);
    if (visible) {
      if (phase_ == Phase::kNative) DrawWaiting(ui);
      else if (phase_ == Phase::kBuiltIn) DrawBrowser(ui);
      if (phase_ == Phase::kDone) ImGui::CloseCurrentPopup();
      ImGui::EndPopup();
    } else if (phase_ != Phase::kDone && !ImGui::IsPopupOpen(kPopup)) {
      Cancel();
    }
  }
  if (phase_ == Phase::kDone) Finish();
}

void FilePicker::Outline(trg::Ui& ui, Focus focus) const {
  if (focus_ != focus) return;
  const float s = ui.scale();
  const ImVec2 min = ImGui::GetItemRectMin(), max = ImGui::GetItemRectMax();
  ImGui::GetWindowDrawList()->AddRect(ImVec2(min.x - 2 * s, min.y - 2 * s), ImVec2(max.x + 2 * s, max.y + 2 * s),
                                      trg::Col(ui.theme().accent), ImGui::GetStyle().FrameRounding + 2 * s, 0, 2 * s);
}

bool FilePicker::Button(trg::Ui& ui, const char* label, Focus focus, float width, bool enabled, bool accent) {
  ImGui::BeginDisabled(!enabled);
  const bool pressed = accent ? ui.AccentButton(label, ImVec2(width, 0)) : ImGui::Button(Tr(label), ImVec2(width, 0));
  ImGui::EndDisabled();
  if (pressed) focus_ = focus;
  Outline(ui, focus);
  return pressed;
}

// The dialog may be behind a fullscreen launcher or out of a controller's reach, so there is always a way on.
void FilePicker::DrawWaiting(trg::Ui& ui) {
  if (std::exchange(ignore_input_, false)) {
    focus_ = Focus::kOpen;
    held_ = HeldDirection();
  } else if (Pressed(ImGuiKey_Escape) || Pressed(ImGuiKey_GamepadFaceRight)) {
    Cancel();
  } else if (AcceptPressed()) {
    focus_ == Focus::kCancel ? Cancel() : UseBuiltIn();
  } else {
    bool first = false;
    if (StepDirection(first) != Direction::kNone || Pressed(ImGuiKey_Tab)) {
      focus_ = focus_ == Focus::kOpen ? Focus::kCancel : Focus::kOpen;
    }
  }
  if (phase_ != Phase::kNative) return;

  ImGui::PushFont(ui.fonts().bold, ImGui::GetFontSize() * 1.2f);
  ImGui::TextUnformatted(Tr("Waiting for the system's file dialog"));
  ImGui::PopFont();
  ImGui::Dummy(ImVec2(0, 6 * ui.scale()));
  ImGui::TextWrapped("%s", Tr("Choose the file in the window your system opened. If you cannot see or use it, "
                              "continue with the launcher's own file picker."));
  ImGui::Dummy(ImVec2(0, 10 * ui.scale()));
  if (Button(ui, "Use the launcher's file picker", Focus::kOpen, -FLT_MIN, true, true)) UseBuiltIn();
  if (Button(ui, "Cancel", Focus::kCancel, -FLT_MIN) && phase_ == Phase::kNative) Cancel();
}

void FilePicker::DrawBrowser(trg::Ui& ui) {
  const float s = ui.scale();
  HandleKeys();
  if (phase_ != Phase::kBuiltIn) return;

  ImGui::PushFont(ui.fonts().bold, ImGui::GetFontSize() * 1.1f);
  ImGui::TextUnformatted(kind_ == PickKind::kFile ? Tr("Select a file") : Tr("Select a folder"));
  ImGui::PopFont();
  ImGui::PushStyleColor(ImGuiCol_Text, ui.theme().dim);
  ImGui::TextWrapped("%s", Tr(title_.c_str()));
  ImGui::PopStyleColor();
  ImGui::Dummy(ImVec2(0, 2 * s));
  DrawToolbar(ui);
  ImGui::Dummy(ImVec2(0, 2 * s));
  if (const char* notice = browser_->notice()) {
    ImGui::PushStyleColor(ImGuiCol_Text, ui.theme().warn_dot);
    ImGui::TextWrapped("%s", Tr(notice));
    ImGui::PopStyleColor();
  }

  const float spacing = ImGui::GetStyle().ItemSpacing.y;
  const float footer = ImGui::GetFrameHeight() * 2 + ImGui::GetTextLineHeight() + spacing * 4;
  const float height = std::max(ImGui::GetContentRegionAvail().y - footer, 60 * s);
  DrawPlaces(ui, 230 * s, height);
  ImGui::SameLine();
  DrawList(ui, height);
  DrawActions(ui);
}

void FilePicker::DrawToolbar(trg::Ui& ui) {
  if (Button(ui, "Back", Focus::kBack, 0, browser_->can_go_back())) browser_->GoBack();
  ImGui::SameLine();
  if (Button(ui, "Go up", Focus::kUp, 0, browser_->can_go_up())) browser_->GoUp();
  ImGui::SameLine();
  if (Button(ui, "Refresh", Focus::kRefresh, 0)) browser_->Refresh();
  ImGui::SameLine();

  if (!editing_path_) path_text_ = path_before_ = DisplayName(browser_->folder());
  if (editing_path_ && setup_.clipboard && (ImGui::IsKeyDown(ImGuiKey_LeftCtrl) || ImGui::IsKeyDown(ImGuiKey_RightCtrl)) &&
      Pressed(ImGuiKey_V)) {
    const ClipboardText clipboard = setup_.clipboard();
    if (clipboard.kind == ClipboardText::Kind::kText) paste_ = clipboard.text.substr(0, clipboard.text.find_first_of("\r\n"));
  }
  if (std::exchange(edit_path_, false)) ImGui::SetKeyboardFocusHere();
  ImGui::SetNextItemWidth(-FLT_MIN);
  const bool entered = ImGui::InputTextWithHint(
      "##path", Tr("Type or paste a path"), path_text_.data(), path_text_.capacity() + 1,
      ImGuiInputTextFlags_EnterReturnsTrue | ImGuiInputTextFlags_AutoSelectAll | ImGuiInputTextFlags_CallbackResize |
          ImGuiInputTextFlags_CallbackAlways,
      EditPath, this);
  editing_path_ = ImGui::IsItemActive();
  if (editing_path_) focus_ = Focus::kPath;
  if (!editing_path_) paste_.reset();
  Outline(ui, Focus::kPath);
  if (entered) {
    if (path_text_ == path_before_) browser_->Refresh();
    else browser_->GoToTyped(path_text_);
    focus_ = Focus::kList;
  }
}

int FilePicker::EditPath(ImGuiInputTextCallbackData* data) {
  auto* picker = static_cast<FilePicker*>(data->UserData);
  if (data->EventFlag == ImGuiInputTextFlags_CallbackResize) {
    picker->path_text_.resize(size_t(data->BufTextLen));
    data->Buf = picker->path_text_.data();
  } else if (picker->paste_) {
    const std::string text = *std::exchange(picker->paste_, std::nullopt);
    data->DeleteChars(0, data->BufTextLen);
    data->InsertChars(0, text.c_str());
  }
  return 0;
}

void FilePicker::DrawPlaces(trg::Ui& ui, float width, float height) {
  const trg::Theme& theme = ui.theme();
  const float s = ui.scale();
  const std::vector<Place>& places = browser_->places();
  ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(0, 0));
  ImGui::BeginChild("##places", ImVec2(width, height), ImGuiChildFlags_Borders, kPanelFlags);
  const float row = ImGui::GetTextLineHeight() + 12 * s;
  for (size_t i = 0; i < places.size(); ++i) {
    ImGui::PushID(int(i));
    if (ImGui::Selectable("##place", places[i].path == browser_->folder(), 0, ImVec2(0, row))) {
      place_ = i;
      focus_ = Focus::kList;
      browser_->GoTo(places[i].path);
    }
    const ImVec2 min = ImGui::GetItemRectMin(), max = ImGui::GetItemRectMax();
    DrawName(places[i].translated ? Tr(places[i].label) : places[i].label, ImVec2(min.x + 8 * s, min.y), ImVec2(max.x - 4 * s, max.y),
             theme.text);
    if (i == place_) Outline(ui, Focus::kPlaces);
    ImGui::PopID();
  }
  if (focus_ == Focus::kPlaces) ScrollToRow(place_, row);
  ImGui::EndChild();
  ImGui::PopStyleVar();
}

void FilePicker::DrawList(trg::Ui& ui, float height) {
  const trg::Theme& theme = ui.theme();
  const float s = ui.scale();
  ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(0, 0));
  ImGui::BeginChild("##list", ImVec2(0, height), ImGuiChildFlags_Borders, kPanelFlags);
  const float row_height = ImGui::GetTextLineHeight() + 12 * s;
  page_rows_ = std::max(1, int((ImGui::GetWindowHeight() - ImGui::GetStyle().WindowPadding.y * 2) / row_height));
  bool open = false;
  ImGuiListClipper clipper;
  clipper.Begin(int(browser_->row_count()), row_height);
  while (clipper.Step()) {
    for (int i = clipper.DisplayStart; i < clipper.DisplayEnd; ++i) {
      const FolderEntry& entry = browser_->row(size_t(i));
      const bool selected = browser_->selected() == size_t(i);
      ImGui::PushID(i);
      if (ImGui::Selectable("##row", selected, ImGuiSelectableFlags_AllowDoubleClick, ImVec2(0, row_height))) {
        browser_->Select(size_t(i));
        focus_ = Focus::kList;
        open = open || ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left);
      }
      ImVec2 min = ImGui::GetItemRectMin(), max = ImGui::GetItemRectMax();
      if (selected) Outline(ui, Focus::kList);
      const float icon = ImGui::GetTextLineHeight();
      if (entry.folder) DrawFolderIcon(ImVec2(min.x + 8 * s, min.y + (row_height - icon) * 0.5f), icon, theme.accent);
      min.x += 16 * s + icon;
      max.x -= 8 * s;
      if (!entry.folder) {
        const std::string size = FormatFileSize(entry.size);
        const float width = ImGui::CalcTextSize(size.c_str()).x;
        DrawName(size, ImVec2(max.x - width, min.y), max, theme.dim);
        max.x -= width + 12 * s;
      }
      DrawName(entry.label, min, max, entry.folder || entry.compatible ? theme.text : theme.dim);
      ImGui::PopID();
    }
  }
  if (browser_->row_count() == 0) {
    if (const char* message = browser_->message()) ImGui::TextWrapped("%s", Tr(message));
  }
  const std::optional<size_t> selection = browser_->selected();
  if (selection && (selection != drawn_selection_ || browser_->folder() != drawn_folder_)) ScrollToRow(*selection, row_height);
  drawn_selection_ = selection;
  drawn_folder_ = browser_->folder();
  ImGui::EndChild();
  ImGui::PopStyleVar();
  if (browser_->row_count() == 0) Outline(ui, Focus::kList);
  if (open) browser_->Activate();
}

void FilePicker::DrawActions(trg::Ui& ui) {
  const trg::Theme& theme = ui.theme();
  const float s = ui.scale();
  bool hidden = browser_->show_hidden();
  if (ImGui::Checkbox(Tr("Show hidden files"), &hidden)) Press(Focus::kHidden);
  Outline(ui, Focus::kHidden);
  if (kind_ == PickKind::kFile) {
    ImGui::SameLine(0, 24 * s);
    bool all = browser_->show_all();
    if (ImGui::Checkbox(Tr("All files"), &all)) Press(Focus::kAll);
    Outline(ui, Focus::kAll);
  }

  const char* accept = kind_ == PickKind::kFile ? "Open##picker" : "Select this folder";
  const float padding = ImGui::GetStyle().FramePadding.x * 2;
  const float accept_width = std::max(130 * s, ImGui::CalcTextSize(Tr(accept), nullptr, true).x + padding);
  const float cancel_width = std::max(130 * s, ImGui::CalcTextSize(Tr("Cancel")).x + padding);
  const float gap = 10 * s;
  const ImVec2 at = ImGui::GetCursorScreenPos();
  const float text_width = ImGui::GetContentRegionAvail().x - accept_width - cancel_width - gap * 2;
  const char* message = browser_->message();
  if (message && browser_->row_count() > 0) {
    DrawName(Tr(message), at, ImVec2(at.x + text_width, at.y + ImGui::GetFrameHeight()), browser_->reading() ? theme.dim : theme.warn_dot);
  } else if (browser_->selected()) {
    DrawName(browser_->row(*browser_->selected()).label, at, ImVec2(at.x + text_width, at.y + ImGui::GetFrameHeight()), theme.dim);
  }
  ImGui::SetCursorScreenPos(ImVec2(at.x + text_width + gap, at.y));
  if (Button(ui, accept, Focus::kOpen, accept_width, true, true)) browser_->Confirm();
  ImGui::SameLine(0, gap);
  if (Button(ui, "Cancel", Focus::kCancel, cancel_width)) Cancel();
  ImGui::PushStyleColor(ImGuiCol_Text, theme.dim);
  ImGui::TextUnformatted(Tr("Enter / A: open     Backspace / Y: go up     B: back     Esc: cancel"));
  ImGui::PopStyleColor();
}

// --------------------------------------------------------------- input --
// The picker moves its own focus: ImGui's navigation cannot scroll to rows the list does not draw.

FilePicker::Direction FilePicker::HeldDirection() const {
  const auto down = [](ImGuiKey key, ImGuiKey pad) { return ImGui::IsKeyDown(key) || ImGui::IsKeyDown(pad); };
  if (down(ImGuiKey_UpArrow, ImGuiKey_GamepadDpadUp)) return Direction::kUp;
  if (down(ImGuiKey_DownArrow, ImGuiKey_GamepadDpadDown)) return Direction::kDown;
  if (down(ImGuiKey_LeftArrow, ImGuiKey_GamepadDpadLeft)) return Direction::kLeft;
  if (down(ImGuiKey_RightArrow, ImGuiKey_GamepadDpadRight)) return Direction::kRight;

  Direction direction = Direction::kNone;
  float strongest = kStickThreshold;
  const std::pair<ImGuiKey, Direction> sticks[] = {{ImGuiKey_GamepadLStickUp, Direction::kUp},
                                                   {ImGuiKey_GamepadLStickDown, Direction::kDown},
                                                   {ImGuiKey_GamepadLStickLeft, Direction::kLeft},
                                                   {ImGuiKey_GamepadLStickRight, Direction::kRight}};
  for (const auto& [key, towards] : sticks) {
    const ImGuiKeyData& data = ImGui::GetIO().KeysData[key - ImGuiKey_NamedKey_BEGIN];
    if (data.Down && data.AnalogValue > strongest) {
      strongest = data.AnalogValue;
      direction = towards;
    }
  }
  return direction;
}

FilePicker::Direction FilePicker::StepDirection(bool& first) {
  const Direction direction = HeldDirection();
  first = direction != held_;
  held_ = direction;
  if (direction == Direction::kNone) return direction;
  if (first) {
    repeat_in_ = kRepeatDelay;
    return direction;
  }
  repeat_in_ -= ImGui::GetIO().DeltaTime;
  if (repeat_in_ > 0) return Direction::kNone;
  repeat_in_ = kRepeatRate;
  return direction;
}

void FilePicker::HandleKeys() {
  if (std::exchange(ignore_input_, false)) {
    held_ = HeldDirection();
    return;
  }
  if (editing_path_) {
    if (Pressed(ImGuiKey_Tab)) {
      ImGui::ClearActiveID();
      editing_path_ = false;
      CycleFocus(1);
    }
    return;
  }
  bool first = false;
  if (const Direction direction = StepDirection(first); direction != Direction::kNone) MoveFocus(direction, first);
  if (Pressed(ImGuiKey_Escape)) {
    Cancel();
  } else if (Pressed(ImGuiKey_GamepadFaceRight)) {
    browser_->can_go_back() ? browser_->GoBack() : Cancel();
  } else if (Pressed(ImGuiKey_Backspace) || Pressed(ImGuiKey_GamepadFaceUp)) {
    browser_->GoUp();
  } else if (Pressed(ImGuiKey_Tab)) {
    CycleFocus(ImGui::IsKeyDown(ImGuiKey_LeftShift) || ImGui::IsKeyDown(ImGuiKey_RightShift) ? -1 : 1);
  } else if (AcceptPressed()) {
    Press(focus_);
  } else if (focus_ == Focus::kList) {
    const int all = int(browser_->row_count());
    if (ImGui::IsKeyPressed(ImGuiKey_PageDown)) browser_->Move(page_rows_);
    if (ImGui::IsKeyPressed(ImGuiKey_PageUp)) browser_->Move(-page_rows_);
    if (Pressed(ImGuiKey_Home)) browser_->Move(-all);
    if (Pressed(ImGuiKey_End)) browser_->Move(all);
  }
}

// Holding a direction runs through a list but stops at its end: only a new press leaves it.
void FilePicker::MoveFocus(Direction direction, bool first) {
  const int down = direction == Direction::kDown ? 1 : direction == Direction::kUp ? -1 : 0;
  const int right = direction == Direction::kRight ? 1 : direction == Direction::kLeft ? -1 : 0;
  const size_t place_count = browser_->places().size();
  switch (focus_) {
    case Focus::kList: {
      const std::optional<size_t> before = browser_->selected();
      if (down) browser_->Move(down);
      if (!first) break;
      if (down && browser_->selected() == before) focus_ = down < 0 ? Focus::kPath : Focus::kHidden;
      if (right < 0 && place_count > 0) focus_ = Focus::kPlaces;
      if (right > 0) focus_ = Focus::kOpen;
      break;
    }
    case Focus::kPlaces:
      if (right > 0) focus_ = Focus::kList;
      if (down < 0 && place_ > 0) --place_;
      else if (down > 0 && place_ + 1 < place_count) ++place_;
      else if (down && first) focus_ = down < 0 ? Focus::kBack : Focus::kHidden;
      break;
    case Focus::kBack:
    case Focus::kUp:
    case Focus::kRefresh:
    case Focus::kPath:
      if (down > 0) focus_ = Focus::kList;
      if (right) focus_ = Focus(std::clamp(int(focus_) + right, int(Focus::kBack), int(Focus::kPath)));
      break;
    case Focus::kHidden:
    case Focus::kAll:
    case Focus::kOpen:
    case Focus::kCancel:
      if (down < 0) focus_ = Focus::kList;
      if (right) focus_ = Focus(std::clamp(int(focus_) + right, int(Focus::kHidden), int(Focus::kCancel)));
      if (focus_ == Focus::kAll && kind_ == PickKind::kFolder) focus_ = right > 0 ? Focus::kOpen : Focus::kHidden;
      break;
  }
}

void FilePicker::CycleFocus(int step) {
  constexpr int kCount = int(Focus::kCancel) + 1;
  do {
    focus_ = Focus((int(focus_) + step + kCount) % kCount);
  } while ((focus_ == Focus::kAll && kind_ == PickKind::kFolder) || (focus_ == Focus::kPlaces && browser_->places().empty()));
}

void FilePicker::Press(Focus focus) {
  focus_ = focus;
  switch (focus) {
    case Focus::kBack: browser_->GoBack(); break;
    case Focus::kUp: browser_->GoUp(); break;
    case Focus::kRefresh: browser_->Refresh(); break;
    case Focus::kPath: edit_path_ = true; break;
    case Focus::kPlaces:
      if (place_ < browser_->places().size()) browser_->GoTo(browser_->places()[place_].path);
      focus_ = Focus::kList;
      break;
    case Focus::kList: browser_->Activate(); break;
    case Focus::kHidden: browser_->SetShowHidden(!browser_->show_hidden()); break;
    case Focus::kAll: browser_->SetShowAll(!browser_->show_all()); break;
    case Focus::kOpen: browser_->Confirm(); break;
    case Focus::kCancel: Cancel(); break;
  }
}

}  // namespace ssf2t
