#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <string_view>

#include "character/fighter_identity.h"
#include "character/select_mode.h"

namespace ssf2t::character {

inline constexpr char kCpuPaletteSetting[] = "ssf2t_cpu_palette";
inline constexpr char kCpuPaletteRemix[] = "remix";
inline constexpr char kCpuPaletteClassic[] = "classic";
inline constexpr char kCpuPaletteRandom[] = "random";
inline constexpr const char* kDefaultCpuPalette = kCpuPaletteRemix;
inline constexpr char kCpuPaletteLabel[] = "CPU Opponent Colors";
inline constexpr char kCpuPaletteHelp[] = "Changes the colors of CPU-controlled opponents in offline matches.";

enum class CpuPalette : uint8_t { kRemix, kClassic, kRandom };

struct CpuPaletteOption {
  CpuPalette palette;
  const char* value;
  const char* label;
};

inline constexpr CpuPaletteOption kCpuPaletteOptions[] = {
    {CpuPalette::kRemix, kCpuPaletteRemix, "HD Remix Default"},
    {CpuPalette::kClassic, kCpuPaletteClassic, "Classic SFII Colors"},
    {CpuPalette::kRandom, kCpuPaletteRandom, "Random Colors"},
};

constexpr const CpuPaletteOption& CpuPaletteFor(std::string_view value) {
  for (const CpuPaletteOption& option : kCpuPaletteOptions) {
    if (value == option.value) return option;
  }
  return kCpuPaletteOptions[0];
}

struct Base013CpuPalette {
  static constexpr uint32_t kMatchSetup = 0x82381388;
};

struct TitleUpdate023CpuPalette {
  static constexpr uint32_t kMatchSetup = 0x82381458;
};

inline constexpr int kKeepColour = -1;
inline constexpr int kFighterColours = 10;
// Akuma has two looks; his 0 to 9 repeat the first in Classic and have no HD art past 0.
inline constexpr int kAkumaColour = 10;
inline constexpr int kAkumaOtherColour = 11;
inline constexpr int kBlankaGuestCharacter = 2;

// Colours 8 and 9 are the game's own "old" pair, the ones from before Super; only Blanka's 9 has his green skin in HD.
constexpr int OriginalColour(int character) {
  if (character == kAkumaGuestCharacter) return kAkumaColour;
  return character == kBlankaGuestCharacter ? 9 : 8;
}

// Per fighter, the pairs too close to tell two sides apart: a mean CIE76 difference under 9 in the HD art or 5.5 in the
// Classic palettes.
inline constexpr std::array<std::string_view, 16> kLookAlikeColours = {
    "89", "08 09 15 16 18 19 56 58 59 68 69 89", "89", "03 13 24 27 47 59 89", "89", "06 08 09 35 79 89", "08", "",
    "89", "04 24 36 56 89", "", "89", "03 04 05 35 45 89", "03 05 07 12 15 17 19 29 47 59 67 89", "89", "89",
};

constexpr bool LooksAlike(int character, int first, int second) {
  if (first == second) return true;
  if (character == kAkumaGuestCharacter) return first != kAkumaOtherColour && second != kAkumaOtherColour;
  const std::string_view pairs = kLookAlikeColours[size_t(character)];
  for (size_t at = 0; at + 1 < pairs.size(); at += 3) {
    const int low = pairs[at] - '0', high = pairs[at + 1] - '0';
    if ((first == low && second == high) || (first == high && second == low)) return true;
  }
  return false;
}

// `rival` is the player's colour when both sides are the same fighter, kKeepColour otherwise.
constexpr int PickCpuColour(CpuPalette palette, int character, int rival, uint32_t roll) {
  if (palette == CpuPalette::kRemix || character < 0 || character > kAkumaGuestCharacter) return kKeepColour;
  const bool akuma = character == kAkumaGuestCharacter;
  const int first = akuma ? kAkumaColour : 0, last = akuma ? kAkumaOtherColour : kFighterColours - 1;
  std::array<int, kFighterColours + 2> free{};
  uint32_t count = 0;
  const auto offer = [&](int colour) {
    if (rival == kKeepColour || !LooksAlike(character, rival, colour)) free[count++] = colour;
  };
  if (palette == CpuPalette::kClassic) {
    const int original = OriginalColour(character);
    offer(original);
    if (!akuma) offer(original == 8 ? 9 : 8);
  }
  for (int colour = first; colour <= last; ++colour) offer(colour);
  return free[palette == CpuPalette::kRandom ? roll % count : 0];
}

// `players` has a bit per side a person plays; the Local Match sets it for both and the port holds the CPU's side.
constexpr int CpuPaletteSide(uint8_t game_mode, uint8_t players, int versus_cpu_side) {
  if (game_mode == kLocalVersusGameMode) return versus_cpu_side;
  if (game_mode != kArcadeGameMode) return -1;
  return players == 1 ? 1 : players == 2 ? 0 : -1;
}

}  // namespace ssf2t::character
