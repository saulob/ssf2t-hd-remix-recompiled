#pragma once

#include <cstdint>
#include <map>
#include <memory>
#include <utility>

#include <rex/filesystem/xdbf.h>
#include <rex/title.h>

#include "ui_texture.h"

namespace ssf2t {

// Achievement icons by XDBF image id. The PNGs are decoded when added; the textures are created by GetIcon, which must
// run inside a dialog's Draw. Destroy it before the UI system is released.
class AchievementIconCache {
 public:
  void Clear() {
    textures_.clear();
    images_.clear();
  }

  void Add(uint32_t image_id, DecodedImage image) {
    if (image_id != 0 && image.ok()) {
      images_[image_id] = std::move(image);
    }
  }

  // Adds the icon of every achievement from an XDBF reader. Returns how many were found.
  int AddFromXdbf(const rex::filesystem::IXDBFReader& xdbf, uint32_t image_id) {
    if (image_id == 0 || images_.count(image_id)) {
      return images_.count(image_id) ? 1 : 0;
    }
    const rex::filesystem::XDBFBlock block = xdbf.GetEntry(rex::filesystem::XDBFSection::kImage, image_id);
    if (!block) {
      return 0;
    }
    Add(image_id, DecodePng(block.buffer, block.size));
    return images_.count(image_id) ? 1 : 0;
  }

  // Null when the achievement has no icon.
  UiTexture* GetIcon(const rex::Achievement& achievement) {
    auto texture = textures_.find(achievement.image_id);
    if (texture != textures_.end()) {
      return texture->second.get();
    }
    auto image = images_.find(achievement.image_id);
    if (image == images_.end()) {
      return nullptr;
    }
    UiTexture* result = textures_.emplace(achievement.image_id, UiTexture::Create(image->second)).first->second.get();
    return result;
  }

  int count() const { return int(images_.size()); }

 private:
  std::map<uint32_t, DecodedImage> images_;
  std::map<uint32_t, std::unique_ptr<UiTexture>> textures_;
};

}  // namespace ssf2t
