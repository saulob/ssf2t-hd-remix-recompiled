#pragma once

#include <cstddef>
#include <cstdint>
#include <filesystem>

#include "character/akuma_portrait.h"

namespace ssf2t::character {

enum class UltraPortrait : uint8_t { kEvilRyu = 0, kViolentKen = 1 };

inline constexpr int kUltraPortraitCount = 2;
inline constexpr char kUltraPortraitFile[] = "ultra_portraits.bin";
inline constexpr int kUltraFrameBand = 6;

inline bool UltraPortraitVisible(bool enabled, bool select_active, bool renderer_ready, bool texture_ready) {
  return enabled && select_active && renderer_ready && texture_ready;
}

PortraitImage ParseUltraPortrait(const uint8_t* file, size_t size, UltraPortrait which);
PortraitImage LoadUltraPortrait(const std::filesystem::path& file, UltraPortrait which);

// Copies the original roster frame over the outer band of the art.
void ApplyRosterFrame(PortraitImage& art, const PortraitImage& frame);

}  // namespace ssf2t::character
