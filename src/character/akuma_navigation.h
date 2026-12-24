#pragma once

#include <cstdint>

#include "character/select_mode.h"

namespace ssf2t::character {

inline constexpr uint8_t kAkumaSelect = 32;

inline constexpr uint8_t kAkumaClassicCarrier = 0;
inline constexpr uint8_t kAkumaWindowOpen = 2;
inline constexpr uint16_t kAkumaCommitButtons = 0x70;

// Classic has no cursor route to Akuma: locking his cell opens the secret's own commit window on the Ryu slot, and the
// guest's window call runs the commit. Only that call reads the buttons, and the secret itself never leaves live on the
// Akuma cell with the window open, so the original Start and three punches path stays out of this.
constexpr bool ClassicAkumaLocks(bool classic, bool available, uint8_t live) {
  return classic && available && live == kAkumaSelect;
}

constexpr bool ClassicAkumaCommitDue(bool classic, uint8_t live, uint8_t window, uint8_t hidden) {
  return classic && live == kAkumaSelect && window == kAkumaWindowOpen && hidden == 0;
}

}  // namespace ssf2t::character
