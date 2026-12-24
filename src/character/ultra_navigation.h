#pragma once

#include <array>
#include <atomic>
#include <cstdint>

#include "character/fighter_identity.h"

namespace ssf2t::character {

enum class PadDirection { kUp, kDown, kLeft, kRight };

inline constexpr uint8_t kEvilRyuCarrierLive = uint8_t(kRyuGuestCharacter);

// Unused guest ids 17..31 park the cursor offscreen; id 18 is moved onto the host cell while it is shown.
inline constexpr uint8_t kEvilRyuCursorLive = 18;

inline constexpr uint8_t kViolentKenCarrierLive = uint8_t(kKenGuestCharacter);
inline constexpr uint8_t kViolentKenCursorLive = 19;

// USF2 has no old-version Ultra fighter. Pure in guest state and the rollback-saved cell, so both peers agree on every
// frame.
constexpr bool UltraDropsOldVersion(bool on_ultra_cell, uint8_t old_version_flag) {
  return on_ultra_cell && old_version_flag != 0;
}

// Host-only Ultra cells. While one is selected the guest selection stays on its carrier, Ryu or Ken. Each cell has its
// own availability: online, the two are negotiated separately.
class UltraNavigation {
 public:
  bool OnEvilRyu(int side) const;
  bool OnViolentKen(int side) const;
  bool OnUltraCell(int side) const { return OnEvilRyu(side) || OnViolentKen(side); }
  void Select(int side, FighterIdentity identity);
  void Leave(int side);
  void Reset();
  uint8_t Mask() const { return mask_.load(std::memory_order_relaxed); }
  // Puts the cell selection back as a rollback saved it, requested identities included.
  void Restore(uint8_t mask);

 private:
  std::atomic<uint8_t> mask_{0};
};

struct SelectEntrySide {
  bool joined = false;
  bool played = false;
  int guest_character = -1;
  bool hidden = false;
};

struct SelectEntry {
  bool arcade = false;
  bool evil_ryu_available = false;
  bool violent_ken_available = false;
  std::array<SelectEntrySide, 2> sides{};
};

// A challenger joining an Arcade fight restarts Character Select for that side alone: the guest keeps the defender's
// carrier, and only the cell mask says whether that carrier is an Ultra fighter. Returns the bits the defender keeps.
uint8_t UltraMaskKeptByDefender(uint8_t mask, const SelectEntry& entry);

// The interactive player select only runs for human players, so a gap in it means a new Character Select; the shared
// select states also run between Arcade matches and must not end the player's choice.
class SelectSession {
 public:
  // Returns true when this touch starts a new session.
  bool Touch(int64_t now_ms);
  uint32_t id() const { return id_; }

 private:
  int64_t last_ms_ = 0;
  uint32_t id_ = 0;
};

inline constexpr int64_t kSelectSessionGapMilliseconds = 3000;

UltraNavigation& GlobalUltraNavigation();
SelectSession& GlobalSelectSession();

}  // namespace ssf2t::character
