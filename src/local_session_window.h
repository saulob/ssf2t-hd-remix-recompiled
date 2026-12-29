#pragma once

#include <SDL3/SDL.h>

#include "local_session.h"

namespace ssf2t::local_session {

// Puts a player's window in its half of the display's work area, once. A compositor that does not let programs place
// their windows (Wayland) keeps its own position and only takes the size.
inline bool PlaceWindow(SDL_Window* window, int slot, int width, int height, bool keep_shape) {
  SDL_Rect usable{};
  const SDL_DisplayID display = SDL_GetPrimaryDisplay();
  if (!window || display == 0 || !SDL_GetDisplayUsableBounds(display, &usable)) return false;
  Borders borders;
  if (!SDL_GetWindowBordersSize(window, &borders.top, &borders.left, &borders.bottom, &borders.right)) borders = {};
  const Rect area = ClientArea({usable.x, usable.y, usable.x + usable.w, usable.y + usable.h}, slot, borders, width,
                               height, keep_shape);
  SDL_SetWindowSize(window, area.width(), area.height());
  return SDL_SetWindowPosition(window, area.left, area.top);
}

}  // namespace ssf2t::local_session
