#include "modal_dialog.h"

#include <atomic>
#include <cstddef>

#include "window_host.h"

namespace ssf2t {
namespace {

constexpr ImGuiConfigFlags kNavFlags = ImGuiConfigFlags_NavEnableKeyboard | ImGuiConfigFlags_NavEnableGamepad;

std::atomic<ModalDialog*> g_open{nullptr};

}  // namespace

bool ModalDialog::AnyOpen() {
  return g_open.load(std::memory_order_acquire) != nullptr;
}

ModalDialog::ModalDialog(rex::ui::IUISystem& ui) : ui_(ui) {
  g_open.store(this, std::memory_order_release);
  ::SetCursorOverlayOpen(true);
}

ModalDialog::~ModalDialog() {
  ModalDialog* self = this;
  g_open.compare_exchange_strong(self, nullptr, std::memory_order_acq_rel);
  ::SetCursorOverlayOpen(false);
}

bool ModalDialog::Draw(ImGuiIO& io) {
  if (!started_) {
    started_ = true;
    saved_nav_flags_ = io.ConfigFlags & kNavFlags;
    saved_has_gamepad_ = io.BackendFlags & ImGuiBackendFlags_HasGamepad;
    io.ConfigFlags |= kNavFlags;
  }
  gamepad_.Update(io);
  TrackPressedKeys();
  if (!close_.requested() && (ImGui::IsKeyPressed(ImGuiKey_GamepadFaceRight, false) ||
                              ImGui::IsKeyPressed(ImGuiKey_Escape, false))) {
    close_.Request();
  }
  if (close_.requested()) {
    return !close_.Step(pressed_.any(), ImGui::GetTime());
  }
  DrawContent(io);
  return true;
}

void ModalDialog::OnClose() {
  ImGuiIO& io = ImGui::GetIO();
  gamepad_.Release(io);
  io.ConfigFlags = (io.ConfigFlags & ~kNavFlags) | saved_nav_flags_;
  io.BackendFlags = (io.BackendFlags & ~ImGuiBackendFlags_HasGamepad) | saved_has_gamepad_;
}

// The keys and buttons that went down while the dialog was open, until they come up again.
void ModalDialog::TrackPressedKeys() {
  for (int key = ImGuiKey_NamedKey_BEGIN; key < ImGuiKey_NamedKey_END; ++key) {
    if (key >= ImGuiKey_MouseLeft && key <= ImGuiKey_MouseWheelY) {
      continue;
    }
    const size_t index = size_t(key - ImGuiKey_NamedKey_BEGIN);
    if (ImGui::IsKeyPressed(ImGuiKey(key), false)) {
      pressed_.set(index);
    } else if (!ImGui::IsKeyDown(ImGuiKey(key))) {
      pressed_.reset(index);
    }
  }
}

}  // namespace ssf2t
