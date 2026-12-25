#include "launcher_sdl.h"

#include <cstring>

namespace launcher_sdl {
namespace {

constexpr char kSoftware[] = "software";

// SDL_RenderPresent answers true even when the driver refused, so its refusal is only the error it leaves.
bool Refused(const char* call, const std::string& renderer) {
  State& state = Get();
  const bool chosen = state.refused_renderer == "*" ||
                      (state.refused_renderer.empty() ? renderer != kSoftware : renderer == state.refused_renderer);
  if (state.refused_call != call || !chosen || state.refusals <= 0) return false;
  --state.refusals;
  SDL_SetError("%s was refused", call);
  return true;
}

std::string NameOf(SDL_Renderer* renderer) {
  const auto found = Get().renderers.find(renderer);
  return found == Get().renderers.end() ? "" : found->second;
}

std::string NameOf(SDL_Texture* texture) { return NameOf(SDL_GetRendererFromTexture(texture)); }

std::string NameOf(SDL_Window* window) { return NameOf(SDL_GetRenderer(window)); }

}  // namespace

State& Get() {
  static State state;
  return state;
}

void Reset() { Get() = {}; }

SDL_Window* MakeWindow(const char* title, int width, int height, SDL_WindowFlags flags) {
  const char* driver = SDL_GetCurrentVideoDriver();
  if (!driver || std::strcmp(driver, "dummy") != 0) {
    SDL_SetError("a suite must not open a real window");
    return nullptr;
  }
  SDL_Window* window = SDL_CreateWindow(title, width, height, flags);
  Get().windows += window ? 1 : 0;
  return window;
}

void DestroyWindow(SDL_Window* window) {
  --Get().windows;
  SDL_DestroyWindow(window);
}

SDL_WindowFlags GetWindowFlags(SDL_Window* window) { return SDL_GetWindowFlags(window) | Get().more_flags; }

float GetWindowDisplayScale(SDL_Window*) { return Get().scale; }

float GetDisplayContentScale(SDL_DisplayID) { return Get().scale; }

SDL_Surface* GetWindowSurface(SDL_Window* window) {
  return Refused("GetWindowSurface", NameOf(window)) ? nullptr : SDL_GetWindowSurface(window);
}

SDL_Renderer* CreateRenderer(SDL_Window* window, const char* name) {
  State& state = Get();
  state.opened += (state.opened.empty() ? "" : " ") + std::string(name);
  if (state.creating) state.creating(name);
  if (Refused("CreateRenderer", name)) return nullptr;
  SDL_Renderer* renderer = SDL_CreateRenderer(window, kSoftware);
  if (renderer) state.renderers[renderer] = name;
  return renderer;
}

void DestroyRenderer(SDL_Renderer* renderer) {
  Get().renderers.erase(renderer);
  SDL_DestroyRenderer(renderer);
}

const char* GetRendererName(SDL_Renderer* renderer) {
  const auto found = Get().renderers.find(renderer);
  return found == Get().renderers.end() ? kSoftware : found->second.c_str();
}

bool SetRenderVSync(SDL_Renderer*, int vsync) {
  Get().vsync = vsync;
  return true;
}

SDL_Texture* CreateTexture(SDL_Renderer* renderer, SDL_PixelFormat format, SDL_TextureAccess access, int width, int height) {
  if (Refused("CreateTexture", NameOf(renderer))) return nullptr;
  SDL_Texture* texture = SDL_CreateTexture(renderer, format, access, width, height);
  Get().textures += texture ? 1 : 0;
  Get().textures_created += texture ? 1 : 0;
  return texture;
}

void DestroyTexture(SDL_Texture* texture) {
  Get().textures -= texture ? 1 : 0;
  SDL_DestroyTexture(texture);
}

bool UpdateTexture(SDL_Texture* texture, const SDL_Rect* rect, const void* pixels, int pitch) {
  ++Get().uploads;
  return !Refused("UpdateTexture", NameOf(texture)) && SDL_UpdateTexture(texture, rect, pixels, pitch);
}

bool RenderClear(SDL_Renderer* renderer) {
  return !Refused("RenderClear", NameOf(renderer)) && SDL_RenderClear(renderer);
}

bool RenderTexture(SDL_Renderer* renderer, SDL_Texture* texture, const SDL_FRect* from, const SDL_FRect* to) {
  return !Refused("RenderTexture", NameOf(renderer)) && SDL_RenderTexture(renderer, texture, from, to);
}

bool RenderPresent(SDL_Renderer* renderer) {
  ++Get().presents;
  const bool presented = SDL_RenderPresent(renderer);
  Refused("RenderPresent", NameOf(renderer));
  return presented;
}

}  // namespace launcher_sdl
