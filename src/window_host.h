#pragma once

#include <cstdint>
#include <functional>
#include <vector>

#include <imgui.h>

inline constexpr char kWindowTitle[] = "Super Street Fighter II Turbo HD Remix";

// The latest one-second sample of the game's swaps; all zero until the first one is measured.
struct GuestFrameStats {
  double fps = 0;
  double frame_time_ms = 0;
  uint64_t frame_count = 0;
};

namespace rex::hid {
class IInputSystem;
}  // namespace rex::hid

namespace rex::ui {
class IUISystem;
}  // namespace rex::ui

struct Hotkey {
  ImGuiKey key;
  std::function<void()> press;
};

// Hides the cursor while the game is played, keeps the game's input off while an overlay is open, switches the window
// mode on F11 and calls each of `hotkeys` once per press.
void AttachWindowHost(rex::ui::IUISystem& ui, rex::hid::IInputSystem& input, std::vector<Hotkey> hotkeys);
void DetachWindowHost();

struct DrawableSize {
  int width = 0;
  int height = 0;
};

// The current native client area in physical pixels: the extent the presenter draws into now, not the
// last size event cached by the window.
DrawableSize CurrentDrawableSize(rex::ui::IUISystem& ui);

void* WindowNativeHandle(rex::ui::IUISystem& ui);
float WindowContentScale(rex::ui::IUISystem& ui);

// Called by ModalDialog while an in-game overlay is open.
void SetCursorOverlayOpen(bool open);

GuestFrameStats GetGuestFrameStats();
