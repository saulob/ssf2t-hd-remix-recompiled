#pragma once

#include <cstdint>

namespace ssf2t {

// The frame's Swap queues its wait for the vblank ahead of the packet that hands the picture to the host, which holds a
// finished picture for one more vblank. The wait goes behind that packet instead, where Direct3D's own asynchronous
// swap has it: the flip, the fence and the pace of the game stay as they are.
struct Base013SwapOrder {
  static constexpr uint32_t kSynchronize = 0x839AA130;
  static constexpr uint32_t kFrameReturn = 0x823F752C;  // where the frame's call to kSynchronize returns
  static constexpr uint32_t kWait = 0x839A9C48;
  static constexpr uint32_t kResetBinMask = 0x839AA748;
  static constexpr uint32_t kFlip = 0x839A9ED0;
  static constexpr uint32_t kFlipWithState = 0x839A9F50;
};
struct TitleUpdate023SwapOrder {
  static constexpr uint32_t kSynchronize = 0x839AA890;
  static constexpr uint32_t kFrameReturn = 0x823F7C9C;
  static constexpr uint32_t kWait = 0x839AA3A8;
  static constexpr uint32_t kResetBinMask = 0x839AAEA8;
  static constexpr uint32_t kFlip = 0x839AA630;
  static constexpr uint32_t kFlipWithState = 0x839AA6B0;
};

inline constexpr uint32_t kDeviceSwapFlags = 23980;  // in the device
inline constexpr uint32_t kSwapWaitsAtTheFlip = 4;

}  // namespace ssf2t
