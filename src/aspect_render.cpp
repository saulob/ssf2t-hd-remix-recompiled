#include <string>

#include "aspect_ratio.h"
#include "settings.h"

namespace ssf2t {

void ApplyAspectRatio(rex::SettingLayer layer) {
  const AspectRatio aspect = ParseAspectRatio(Settings().aspect_ratio.Get());
  SetSettingText("ui.video_mode_width", std::to_string(VideoModeWidth(aspect)), layer);
  SetSettingText("ui.video_mode_height", std::to_string(kVideoModeHeight), layer);
}

}  // namespace ssf2t
