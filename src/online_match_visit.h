#pragma once

#include <cstdint>

namespace ssf2t {

// One visit to Online Match, from the menu item or an invite until the player is somewhere else, for the log.
class OnlineMatchVisit {
 public:
  void Begin() {
    *this = {};
    active_ = true;
  }
  void Open() {
    if (!active_) Begin();
    opened_ = true;
  }
  void Find() { Choose(find_); }
  void Create() { Choose(create_); }
  void Error(uint32_t code) {
    if (active_) error_ = code;
  }
  void End() { active_ = false; }

  // The Multiplayer menu is behind an Online Match that opened, and any other screen means that it did not open.
  bool EndsAt(bool multiplayer_menu) const { return active_ && opened_ == multiplayer_menu; }
  const char* Reason(bool to_main_menu) const { return !opened_ ? "not_opened" : to_main_menu ? "main_menu" : "player"; }

  bool active() const { return active_; }
  uint32_t find() const { return find_; }
  uint32_t create() const { return create_; }
  uint32_t error() const { return error_; }

 private:
  void Choose(uint32_t& count) {
    if (!active_) return;
    ++count;
    error_ = 0;
  }

  bool active_ = false;
  bool opened_ = false;
  uint32_t find_ = 0;
  uint32_t create_ = 0;
  uint32_t error_ = 0;
};

// The help bar was written for a screen: the Multiplayer menu, or another one.
void NoteMenuScreen(bool multiplayer_menu, const char* guest);

}  // namespace ssf2t
