#pragma once

namespace rex::ui {
class IUISystem;
}  // namespace rex::ui

namespace ssf2t {

void CreateInfiniteTimeNotice(rex::ui::IUISystem& ui);
void ShowInfiniteTimeNotice(bool enabled, double seconds);
void ShowInfiniteTimeMessage(const char* text, double seconds);
void QueueStartupInfiniteTimeNotice(bool enabled);

}  // namespace ssf2t
