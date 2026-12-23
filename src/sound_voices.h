#pragma once

#include <cstdint>

namespace ssf2t {

// The game keeps one 28-byte slot per sound effect. A slot's XAudio voice exists while its group (a fighter, a stage or
// the menus) is loaded.
struct Base013SoundVoices {
  static constexpr const char* kName = "base013";
  static constexpr uint32_t kSetSlotVolume = 0x823D4ED0;
  static constexpr uint32_t kLoadStageSounds = 0x823B5290;
  static constexpr uint32_t kCreateSlotVoice = 0x823D48B0;
  static constexpr uint32_t kLoadSoundGroup = 0x823D4AF0;
  static constexpr uint32_t kEffectSlots = 0x83C2AEE8;
  static constexpr uint32_t kLoadedFighters = 0x83C2A6CC;
  static constexpr uint32_t kFightActive = 0x83E09DB0;
};

struct TitleUpdate023SoundVoices {
  static constexpr const char* kName = "tu023";
  static constexpr uint32_t kSetSlotVolume = 0x823D5598;
  static constexpr uint32_t kLoadStageSounds = 0x823B52C0;
  static constexpr uint32_t kCreateSlotVoice = 0x823D4F80;
  static constexpr uint32_t kLoadSoundGroup = 0x823D51C0;
  static constexpr uint32_t kEffectSlots = 0x83C2B260;
  static constexpr uint32_t kLoadedFighters = 0x83C2AA44;
  static constexpr uint32_t kFightActive = 0x83E0A2C8;
};

inline constexpr uint32_t kEffectSlotCount = 512;
inline constexpr uint32_t kEffectSlotBytes = 28;
inline constexpr uint32_t kEffectSlotData = 4;
inline constexpr uint32_t kEffectSlotVoice = 12;
inline constexpr uint32_t kSoundFighters = 17;

template <typename G>
constexpr bool IsEffectSlot(uint32_t slot) {
  const uint32_t offset = slot - G::kEffectSlots;
  return offset < kEffectSlotCount * kEffectSlotBytes && offset % kEffectSlotBytes == 0;
}

}  // namespace ssf2t
