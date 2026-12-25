#pragma once

#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "window_placement.h"

namespace ssf2t {

// TRG Launcher takes UTF-8 paths.
std::string Utf8(const std::filesystem::path& path);
std::filesystem::path PathFromUtf8(const std::string& utf8);

// The folder the player sees the port in: the executable's, or the AppImage's.
std::filesystem::path PortFolder();

// Caches the current run's log file and installs the crash handlers (the unhandled exception filter on Windows,
// fatal signal handlers on Linux) that append a CRASH REPORT block to it.
void InstallCrashReports();

// The architecture this build runs as ("x86-64", "arm64", ...), for the startup log line.
const char* ArchitectureName();

// The graphics backend the xenos GPU plugin uses here.
const char* GraphicsBackendName();

struct UiFontFiles {
  std::filesystem::path regular, semibold, bold;
};
UiFontFiles FindUiFonts();

// Gives the window the application icon. Windows takes it from the executable's resources already; on Linux SDL
// does not, so the AppImage's icon is loaded.
void ApplyWindowIcon();

// Names the application to the Linux desktop: SDL uses it as the Wayland app_id and the X11 WM_CLASS class. It has to
// be set before the window is created. A no-op on Windows.
void SetApplicationId();

// Linux: tells the player, in a window that needs no GPU, that graphics could not start; the SDK only logs it. A no-op
// on Windows.
void ReportGraphicsFailure();

// True while Shift is held. On Linux SDL only knows the keyboard once a window has focus.
bool ShiftHeld();

struct MonitorInfo {
  int left = 0, top = 0;                // physical pixels
  int width = 0, height = 0;
  int work_width = 0, work_height = 0;  // without the taskbar
  float scale = 1.0f;                   // display scaling
  bool primary = false;
  int refresh_hz = 0;                   // current mode, 0 when unavailable
};

// In the order ReXGlue's `monitor` setting numbers them: SDL's display order.
std::vector<MonitorInfo> ListMonitors();

// The display a `monitor` setting names. 0 (Default) and 1 are the primary display.
MonitorInfo MonitorForSetting(int monitor);

// Logs when the window did not open on the display the monitor setting names.
void CheckWindowDisplay(void* native_window, int monitor);

// Display work areas in screen pixels.
std::vector<Rect> WorkAreas();

// The native window's state, or nothing when the handle is not a window.
std::optional<WindowState> QueryWindowState(void* native_handle);

// Puts the window at the placement: the restored rectangle first, then maximized when asked.
void ApplyWindowPlacement(void* native_handle, const WindowPlacement& placement);

}  // namespace ssf2t
