#pragma once

#include <cmath>

#include <imgui.h>

namespace ssf2t {

// The pages are laid out in logical pixels, and SDL clips in whole ones: turning the frame into device pixels first
// keeps text and clip edges exact at 125 % or 225 %.
inline void ScaleDrawData(ImDrawData& data, float scale) {
  data.DisplaySize = ImVec2(data.DisplaySize.x * scale, data.DisplaySize.y * scale);
  data.FramebufferScale = ImVec2(1.0f, 1.0f);
  if (scale == 1.0f) {
    return;
  }
  for (ImDrawList* list : data.CmdLists) {
    for (ImDrawVert& vertex : list->VtxBuffer) {
      vertex.pos.x *= scale;
      vertex.pos.y *= scale;
    }
    for (ImDrawCmd& command : list->CmdBuffer) {
      ImVec4& clip = command.ClipRect;
      clip = ImVec4(std::floor(clip.x * scale), std::floor(clip.y * scale), std::ceil(clip.z * scale),
                    std::ceil(clip.w * scale));
    }
  }
}

}  // namespace ssf2t
