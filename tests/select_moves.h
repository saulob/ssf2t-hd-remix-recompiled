#pragma once

#include <cstdint>

#include "character/select_grid.h"

namespace ssf2t::character::test {

inline constexpr SecretCells kEveryone = {true, true, true};
inline constexpr SecretCells kEvilRyuOnly = {false, true, false};
inline constexpr SecretCells kViolentKenOnly = {false, false, true};

// Right from these cells is Evil Ryu, and Violent Ken.
inline constexpr uint8_t kBesideEvilRyu = 5;
inline constexpr uint8_t kBesideViolentKen = 14;

// One pad move as the navigation hook makes it; a move left to the guest changes nothing here.
inline uint8_t Move(UltraNavigation& ultra, int side, uint8_t live, PadDirection direction,
                    const SecretCells& cells = kEveryone) {
  return MoveOnGrid(ultra, side, live, direction, cells).value_or(live);
}

inline uint8_t EnterEvilRyu(UltraNavigation& ultra, int side) {
  return Move(ultra, side, kBesideEvilRyu, PadDirection::kRight);
}

inline uint8_t EnterViolentKen(UltraNavigation& ultra, int side) {
  return Move(ultra, side, kBesideViolentKen, PadDirection::kRight);
}

}  // namespace ssf2t::character::test
