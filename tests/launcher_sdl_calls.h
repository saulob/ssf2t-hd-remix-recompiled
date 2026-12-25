#pragma once

// Included ahead of the host's sources and the ImGui backends in the launcher's suites.
#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

#include "launcher_sdl.h"

#ifndef IMGUI_IMPL_API
#define IMGUI_IMPL_API
#endif

#define SDL_CreateWindow ::launcher_sdl::MakeWindow
#define SDL_DestroyWindow ::launcher_sdl::DestroyWindow
#define SDL_GetWindowFlags ::launcher_sdl::GetWindowFlags
#define SDL_GetWindowDisplayScale ::launcher_sdl::GetWindowDisplayScale
#define SDL_GetDisplayContentScale ::launcher_sdl::GetDisplayContentScale
#define SDL_GetWindowSurface ::launcher_sdl::GetWindowSurface
#define SDL_CreateRenderer ::launcher_sdl::CreateRenderer
#define SDL_DestroyRenderer ::launcher_sdl::DestroyRenderer
#define SDL_GetRendererName ::launcher_sdl::GetRendererName
#define SDL_SetRenderVSync ::launcher_sdl::SetRenderVSync
#define SDL_CreateTexture ::launcher_sdl::CreateTexture
#define SDL_DestroyTexture ::launcher_sdl::DestroyTexture
#define SDL_UpdateTexture ::launcher_sdl::UpdateTexture
#define SDL_RenderClear ::launcher_sdl::RenderClear
#define SDL_RenderTexture ::launcher_sdl::RenderTexture
#define SDL_RenderPresent ::launcher_sdl::RenderPresent
