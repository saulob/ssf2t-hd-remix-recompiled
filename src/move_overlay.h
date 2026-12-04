#pragma once

#include <array>
#include <cstdint>
#include <filesystem>
#include <string>
#include <string_view>

#include "game_files.h"
#include "guest_memory.h"
#include "netplay/fight_snapshot.h"

namespace rex::ui {
class ImGuiDrawer;
class ImmediateDrawer;
}  // namespace rex::ui

namespace ssf2t {

inline constexpr char kMoveOverlayKey[] = "F5";

// What a fighter is doing, read from its fighter. The offsets are the same in both game images.
struct FighterAction {
  int character = -1;
  uint8_t state = 0;
  uint8_t step = 0;
  uint8_t move = 0;
  uint8_t button = 0;
  uint8_t strength = 0;
  uint8_t stance = 0;
};

inline constexpr uint32_t kActionStateOffset = 0x03;
inline constexpr uint32_t kActionStepOffset = 0x04;
inline constexpr uint32_t kActionButtonOffset = 0x186;
inline constexpr uint32_t kActionStrengthOffset = 0x187;
inline constexpr uint32_t kActionStanceOffset = 0x188;

inline constexpr uint8_t kStateCrouch = 2;
inline constexpr uint8_t kStateJump = 4;
inline constexpr uint8_t kStateBlock = 8;
inline constexpr uint8_t kStateNormal = 10;
inline constexpr uint8_t kStateSpecial = 12;
inline constexpr uint8_t kStateHit = 14;
inline constexpr uint8_t kJumpAttackStep = 6;
inline constexpr uint8_t kHitStunStep = 2;
inline constexpr uint8_t kKickButton = 2;
inline constexpr uint8_t kCrouchStance = 2;

// Each character keeps its special-move id (even, so the index is id / 2) at its own fighter byte. The names are the
// game's own move list text (CMD_* in the string table), checked in the game per id. Akuma, Evil Ryu and Violent Ken
// aren't mapped.
struct CharacterSpecials {
  uint32_t offset = 0;
  std::array<std::string_view, 8> names;
};
inline constexpr std::array<CharacterSpecials, online::kCharacterCount> kSpecials = {{
    {0x88, {"Hadoken", "Hurricane Kick", "Shoryuken", "Red Hadoken", "Super"}},  // Ryu
    {0x80, {"Torpedo", "Hundred Hand Slap", "Flying Butt", "Super", "Ochio Throw"}},  // E. Honda
    {0x86, {"Horizontal Roll", "Electricity", "Vertical Roll", "Rainbow Roll", "Super", "Hop", "Hop"}},  // Blanka
    {0x8B, {"Sonic Boom", "Flash Kick", "Super"}},  // Guile
    {0x88, {"Hadoken", "Hurricane Kick", "Shoryuken", "Super", "Special Kick 2", "Special Kick 1", "Special Kick 3"}},  // Ken
    {0x86, {"Aerial Spinning Bird Kick", "Lightning Legs", "Kikoken", "Spinning Bird Kick", "Super"}},  // Chun-Li
    {0x96, {"Slow Lariat", "Spinning Piledrive", "Running Grab", "Fast Lariat", "Super", "Green Hand"}},  // Zangief
    {0x92, {"Yoga Fire", "Yoga Flame", "Teleport", "Super", "Upward Yoga Flame"}},  // Dhalsim
    {0x98, {"Psycho Crusher", "Scissor Kicks", "Head Stomp", "Devil's Reverse", "Super"}},  // M. Bison
    {0x98, {"High Tiger", "Tiger Uppercut", "Low Tiger", "Tiger Knee", "Super"}},  // Sagat
    {0x87, {"Straight Rush", "Dashing Upper", "Turn Around Punch", "Buffalo Headbutt", "Super", "Low Rush",
            "Alt Dashing Upper"}},  // Balrog
    {0x94, {"Roll", "Off-the-Wall", "Double Backflip", "Off the Wall Rocket", "Single Backflip", "Super",
            "Flip Kick"}},  // Vega
    {0x90, {"Thrust Kick", "Cannon Drill", "Spinning Backfist", "Super", "Hooligan Throw"}},  // Cammy
    {0x8B, {"Hawk Uppercut", "Hawk Dive", "Storm Hammer", "Super"}},  // T.Hawk
    {0x98, {"Rekka Punch", "Flame Kick", "Super", "Flying Kicks"}},  // Fei Long
    {0x90, {"Dread Kick", "Machine Gun Upper", "Max Out", "Jackknife Maximum", "Super"}},  // Dee Jay
}};

inline std::string_view SpecialName(int character, uint8_t move) {
  if (character < 0 || size_t(character) >= kSpecials.size() || move % 2 != 0) return {};
  const auto& names = kSpecials[size_t(character)].names;
  return move / 2 < names.size() ? names[move / 2] : std::string_view{};
}

// "HP", "MK": the attack button by strength (0, 2, 4) and punch or kick.
inline std::string AttackButton(uint8_t button, uint8_t strength) {
  const char level = strength >= 4 ? 'H' : strength >= 2 ? 'M' : 'L';
  return std::string{level, button == kKickButton ? 'K' : 'P'};
}

// The overlay text for one fighter: a named special, the normal's stance and button, or the fighter's stance. Empty
// while the fighter stands, walks or recovers.
inline std::string MoveLabel(const FighterAction& a) {
  switch (a.state) {
    case kStateCrouch:
      return "Crouching";
    case kStateJump:
      return a.step == kJumpAttackStep ? "Jumping " + AttackButton(a.button, a.strength) : "Jumping";
    case kStateBlock:
      return "Blocking";
    case kStateNormal:
      return (a.stance == kCrouchStance ? "Crouching " : "Standing ") + AttackButton(a.button, a.strength);
    case kStateSpecial: {
      const std::string_view name = SpecialName(a.character, a.move);
      return name.empty() ? "Special" : std::string(name);
    }
    case kStateHit:
      return a.step == kHitStunStep ? "Hit" : "Knocked down";
    default:
      return {};
  }
}

template <typename Memory>
FighterAction ReadFighterAction(const Memory& memory, uint32_t fighter) {
  FighterAction a;
  a.character = netplay::FighterCharacter(memory, fighter);
  a.state = memory.U8(fighter + kActionStateOffset);
  a.step = memory.U8(fighter + kActionStepOffset);
  if (a.character >= 0) a.move = memory.U8(fighter + kSpecials[size_t(a.character)].offset);
  a.button = memory.U8(fighter + kActionButtonOffset);
  a.strength = memory.U8(fighter + kActionStrengthOffset);
  a.stance = memory.U8(fighter + kActionStanceOffset);
  return a;
}

// Adds the move text under each player name, in the game's own font, and its F5 toggle.
void CreateMoveOverlay(rex::ui::ImGuiDrawer* drawer, rex::ui::ImmediateDrawer* immediate_drawer,
                       const std::filesystem::path& game_dir, GuestVersion guest);

}  // namespace ssf2t
