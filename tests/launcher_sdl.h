#pragma once

#include <cstdint>
#include <functional>
#include <map>
#include <string>

#include <SDL3/SDL.h>

// Between the launcher's host and SDL, so a scenario can refuse a call. Every renderer it creates is SDL's software one
// on the dummy video driver, whatever its name: no window appears and no graphics driver is loaded.
namespace launcher_sdl {

struct State {
  std::string refused_call;      // the name without SDL_, such as "RenderPresent"
  std::string refused_renderer;  // empty: the accelerated ones, *: all
  int refusals = 1 << 30;

  std::map<SDL_Renderer*, std::string> renderers;
  int windows = 0;
  int textures = 0;
  int textures_created = 0;
  int uploads = 0;
  int presents = 0;
  int vsync = 0;
  std::string opened;  // every renderer asked for, in order

  float scale = 1.0f;
  SDL_WindowFlags more_flags = 0;
  std::function<void(const std::string& renderer)> creating;
};

State& Get();
void Reset();

SDL_Window* MakeWindow(const char* title, int width, int height, SDL_WindowFlags flags);
void DestroyWindow(SDL_Window* window);
SDL_WindowFlags GetWindowFlags(SDL_Window* window);
float GetWindowDisplayScale(SDL_Window* window);
float GetDisplayContentScale(SDL_DisplayID display);
SDL_Surface* GetWindowSurface(SDL_Window* window);
SDL_Renderer* CreateRenderer(SDL_Window* window, const char* name);
void DestroyRenderer(SDL_Renderer* renderer);
const char* GetRendererName(SDL_Renderer* renderer);
bool SetRenderVSync(SDL_Renderer* renderer, int vsync);
SDL_Texture* CreateTexture(SDL_Renderer* renderer, SDL_PixelFormat format, SDL_TextureAccess access, int width, int height);
void DestroyTexture(SDL_Texture* texture);
bool UpdateTexture(SDL_Texture* texture, const SDL_Rect* rect, const void* pixels, int pitch);
bool RenderClear(SDL_Renderer* renderer);
bool RenderTexture(SDL_Renderer* renderer, SDL_Texture* texture, const SDL_FRect* from, const SDL_FRect* to);
bool RenderPresent(SDL_Renderer* renderer);

}  // namespace launcher_sdl
