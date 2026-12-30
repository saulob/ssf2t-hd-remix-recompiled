#pragma once

#include <functional>

struct SDL_Window;

namespace ssf2t {

// Waits until the player closes a window that has nothing but a text: any key, mouse button or controller button, or the
// window's own close button. Needs no renderer. `draw` runs whenever the system asks for the picture again.
void WaitForNoticeToClose(SDL_Window* window, const std::function<void()>& draw);

}  // namespace ssf2t
