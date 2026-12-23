#pragma once

#include <cstddef>
#include <cstdint>
#include <memory>
#include <vector>

#include <imgui.h>

struct ImGuiContext;

namespace ssf2t {

struct DecodedImage {
  std::vector<uint8_t> rgba;
  int width = 0;
  int height = 0;

  bool ok() const { return width > 0 && height > 0 && rgba.size() == size_t(width) * size_t(height) * 4; }
};

// Decodes a PNG to tightly packed RGBA. Empty on failure.
DecodedImage DecodePng(const uint8_t* data, size_t size);

// An RGBA texture on the UI system's ImGui context. Create and destroy it on the UI thread while that context is
// current (inside a dialog's Draw), and destroy it before the UI system is released. The renderer uploads it with the
// next frame: Ref() draws at once, Id() is empty until then.
class UiTexture {
 public:
  // Null when no ImGui context is current or the image is empty.
  static std::unique_ptr<UiTexture> Create(const DecodedImage& image);
  ~UiTexture();

  UiTexture(const UiTexture&) = delete;
  UiTexture& operator=(const UiTexture&) = delete;

  int width() const { return data_.Width; }
  int height() const { return data_.Height; }
  ImTextureRef Ref() { return data_.GetTexRef(); }
  ImTextureID Id() const { return data_.GetTexID(); }

 private:
  UiTexture() = default;

  ImTextureData data_;
  ImGuiContext* context_ = nullptr;
};

}  // namespace ssf2t
