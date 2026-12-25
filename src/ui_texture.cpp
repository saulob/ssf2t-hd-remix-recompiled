#include "ui_texture.h"

#include <cstring>
#include <utility>
#include <vector>

#include <rex/ui/image_decode.h>

#include <imgui_internal.h>

namespace ssf2t {
namespace {

ImGuiContext* g_owned_context = nullptr;
std::function<void(ImTextureID)> g_release;

}  // namespace

DecodedImage DecodePng(const uint8_t* data, size_t size) {
  DecodedImage image;
  if (!data || size == 0) {
    return image;
  }
  int width = 0;
  int height = 0;
  std::vector<rex::u8> pixels = rex::ui::DecodeImageRGBA(data, size, width, height);
  if (pixels.empty() || width <= 0 || height <= 0) {
    return image;
  }
  image.rgba.assign(pixels.begin(), pixels.end());
  image.width = width;
  image.height = height;
  return image;
}

std::unique_ptr<UiTexture> UiTexture::Create(const DecodedImage& image) {
  ImGuiContext* context = ImGui::GetCurrentContext();
  if (!context || !image.ok()) {
    return nullptr;
  }
  std::unique_ptr<UiTexture> texture(new UiTexture());
  texture->context_ = context;
  texture->data_.Create(ImTextureFormat_RGBA32, image.width, image.height);
  std::memcpy(texture->data_.GetPixels(), image.rgba.data(), image.rgba.size());
  texture->data_.UseColors = true;
  ImGui::RegisterUserTexture(&texture->data_);
  return texture;
}

UiTexture::~UiTexture() {
  if (!context_) {
    return;
  }
  ImGuiContext* previous = ImGui::GetCurrentContext();
  ImGui::SetCurrentContext(context_);
  ImGui::UnregisterUserTexture(&data_);
  if (context_ == g_owned_context) {
    ImGui::GetPlatformIO().Textures.find_erase(&data_);
    if (data_.GetTexID() != ImTextureID_Invalid) {
      g_release(data_.GetTexID());
    }
  }
  ImGui::SetCurrentContext(previous);
}

void UiTexture::SetOwner(ImGuiContext* context, std::function<void(ImTextureID)> release) {
  g_owned_context = context;
  g_release = std::move(release);
}

}  // namespace ssf2t
