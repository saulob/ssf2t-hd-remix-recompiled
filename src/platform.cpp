#include "platform.h"

#include <algorithm>
#include <cstdlib>
#include <filesystem>
#include <string>
#include <string_view>

#if defined(_WIN32)
#include <windows.h>
#include <shellscalingapi.h>

#include "trg/platform.h"
#else
#include <fstream>

#include <unistd.h>

#include <SDL3/SDL.h>
#include <imgui.h>

#include "notice_window.h"
#endif

#include <rex/logging/log_category.h>
#include <rex/platform/file.h>

#include "active_log.h"
#include "crash_report.h"
#include "dpi.h"
#include "localization/ui_text.h"
#include "window_host.h"

namespace ssf2t {
namespace {

#if defined(_WIN32)

BOOL CALLBACK AddMonitor(HMONITOR monitor, HDC, LPRECT, LPARAM user) {
  MONITORINFOEXW info{};
  info.cbSize = sizeof(info);
  if (!GetMonitorInfoW(monitor, &info)) {
    return TRUE;
  }
  MonitorInfo found;
  found.left = info.rcMonitor.left;
  found.top = info.rcMonitor.top;
  found.width = info.rcMonitor.right - info.rcMonitor.left;
  found.height = info.rcMonitor.bottom - info.rcMonitor.top;
  found.work_width = info.rcWork.right - info.rcWork.left;
  found.work_height = info.rcWork.bottom - info.rcWork.top;
  found.primary = (info.dwFlags & MONITORINFOF_PRIMARY) != 0;
  DEVMODEW mode{};
  mode.dmSize = sizeof(mode);
  if (EnumDisplaySettingsW(info.szDevice, ENUM_CURRENT_SETTINGS, &mode) && mode.dmDisplayFrequency > 1) {
    found.refresh_hz = int(mode.dmDisplayFrequency);
  }
  UINT dpi_x = 0;
  UINT dpi_y = 0;
  if (SUCCEEDED(GetDpiForMonitor(monitor, MDT_EFFECTIVE_DPI, &dpi_x, &dpi_y))) {
    found.scale = DpiScaleFromDpi(dpi_x);
  }
  reinterpret_cast<std::vector<MonitorInfo>*>(user)->push_back(found);
  return TRUE;
}

BOOL CALLBACK AddWorkArea(HMONITOR monitor, HDC, LPRECT, LPARAM user) {
  MONITORINFO info{};
  info.cbSize = sizeof(info);
  if (GetMonitorInfoW(monitor, &info)) {
    reinterpret_cast<std::vector<Rect>*>(user)->push_back(
        {info.rcWork.left, info.rcWork.top, info.rcWork.right, info.rcWork.bottom});
  }
  return TRUE;
}

#else

struct FontFamily {
  const char* regular;
  const char* semibold;
  const char* bold;
};
// The first family whose regular face exists wins.
constexpr FontFamily kFontFamilies[] = {
    {"/usr/share/fonts/truetype/noto/NotoSans-Regular.ttf", "/usr/share/fonts/truetype/noto/NotoSans-SemiBold.ttf",
     "/usr/share/fonts/truetype/noto/NotoSans-Bold.ttf"},
    {"/usr/share/fonts/noto/NotoSans-Regular.ttf", "/usr/share/fonts/noto/NotoSans-SemiBold.ttf",
     "/usr/share/fonts/noto/NotoSans-Bold.ttf"},
    {"/usr/share/fonts/google-noto/NotoSans-Regular.ttf", "/usr/share/fonts/google-noto/NotoSans-SemiBold.ttf",
     "/usr/share/fonts/google-noto/NotoSans-Bold.ttf"},
    {"/usr/share/fonts/truetype/NotoSans-Regular.ttf", "/usr/share/fonts/truetype/NotoSans-SemiBold.ttf",
     "/usr/share/fonts/truetype/NotoSans-Bold.ttf"},
    {"/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf", nullptr, "/usr/share/fonts/truetype/dejavu/DejaVuSans-Bold.ttf"},
    {"/usr/share/fonts/TTF/DejaVuSans.ttf", nullptr, "/usr/share/fonts/TTF/DejaVuSans-Bold.ttf"},
    {"/usr/share/fonts/dejavu/DejaVuSans.ttf", nullptr, "/usr/share/fonts/dejavu/DejaVuSans-Bold.ttf"},
    {"/usr/share/fonts/dejavu-sans-fonts/DejaVuSans.ttf", nullptr,
     "/usr/share/fonts/dejavu-sans-fonts/DejaVuSans-Bold.ttf"},
    {"/usr/share/fonts/truetype/DejaVuSans.ttf", nullptr, "/usr/share/fonts/truetype/DejaVuSans-Bold.ttf"},
    {"/usr/share/fonts/truetype/liberation/LiberationSans-Regular.ttf", nullptr,
     "/usr/share/fonts/truetype/liberation/LiberationSans-Bold.ttf"},
    {"/usr/share/fonts/liberation/LiberationSans-Regular.ttf", nullptr,
     "/usr/share/fonts/liberation/LiberationSans-Bold.ttf"},
};


constexpr char kApplicationId[] = "io.github.saulob.ssf2t-hd-remix";

// ReXGlue's native window handle is empty here, and the launcher is its only window.
SDL_Window* LauncherWindow() {
  int count = 0;
  SDL_Window** windows = SDL_GetWindows(&count);
  SDL_Window* window = windows && count > 0 ? windows[0] : nullptr;
  SDL_free(windows);
  return window;
}

#endif

}  // namespace

const char* ArchitectureName() {
#if defined(_M_ARM64)
  return "arm64";
#elif defined(_M_X64) || defined(__x86_64__)
  return "x86-64";
#elif defined(_M_IX86) || defined(__i386__)
  return "x86";
#else
  return "unknown";
#endif
}

const char* GraphicsBackendName() {
#if defined(_WIN32)
  return "Direct3D 12";
#else
  return "Vulkan";
#endif
}

void InstallCrashReports() {
  const std::filesystem::path file = ActiveLogFile();
  if (file.empty()) {
    REXLOG_WARN("Crash reporting disabled: the current log file could not be resolved");
    return;
  }
  std::error_code ec;
  const std::filesystem::path absolute = std::filesystem::absolute(file, ec);
  InstallCrashReporting(Utf8(ec ? file : absolute).c_str());
#if defined(_WIN32)
  REXLOG_INFO("Windows crash reporting enabled for current log.");
#else
  REXLOG_INFO("Linux crash reporting enabled for current log.");
#endif
}

UiFontFiles FindUiFonts() {
#if defined(_WIN32)
  wchar_t windows[MAX_PATH];
  const UINT length = GetWindowsDirectoryW(windows, MAX_PATH);
  const std::filesystem::path fonts =
      std::filesystem::path(length ? std::wstring(windows, length) : std::wstring(L"C:\\Windows")) / L"Fonts";
  return {fonts / "segoeui.ttf", fonts / "seguisb.ttf", fonts / "segoeuib.ttf"};
#else
  for (const FontFamily& family : kFontFamilies) {
    std::error_code ec;
    if (std::filesystem::exists(family.regular, ec)) {
      return {family.regular, family.semibold ? family.semibold : family.bold, family.bold};
    }
  }
  return {};
#endif
}

bool ShiftHeld() {
#if defined(_WIN32)
  return trg::ShiftHeld();
#else
  SDL_PumpEvents();
  return (SDL_GetModState() & SDL_KMOD_SHIFT) != 0;
#endif
}

#if defined(_WIN32)

// SDL builds its display list the same way: the primary display, then EnumDisplayMonitors order.
std::vector<MonitorInfo> ListMonitors() {
  std::vector<MonitorInfo> monitors;
  EnumDisplayMonitors(nullptr, nullptr, AddMonitor, reinterpret_cast<LPARAM>(&monitors));
  std::stable_partition(monitors.begin(), monitors.end(), [](const MonitorInfo& m) { return m.primary; });
  return monitors;
}

#else

// Sizes are SDL window coordinates, the units ReXGlue sizes its window in (logical size times the scale).
std::vector<MonitorInfo> ListMonitors() {
  std::vector<MonitorInfo> monitors;
  int count = 0;
  SDL_DisplayID* displays = SDL_GetDisplays(&count);
  const SDL_DisplayID primary = SDL_GetPrimaryDisplay();
  for (int i = 0; displays && i < count; ++i) {
    MonitorInfo found;
    SDL_Rect bounds{};
    if (SDL_GetDisplayBounds(displays[i], &bounds)) {
      found.left = bounds.x;
      found.top = bounds.y;
      found.width = found.work_width = bounds.w;
      found.height = found.work_height = bounds.h;
    }
    SDL_Rect usable{};
    if (SDL_GetDisplayUsableBounds(displays[i], &usable) && usable.w > 0 && usable.h > 0) {
      found.work_width = usable.w;
      found.work_height = usable.h;
    }
    if (const float scale = SDL_GetDisplayContentScale(displays[i]); scale > 0.0f) {
      found.scale = scale;
    }
    if (const SDL_DisplayMode* mode = SDL_GetCurrentDisplayMode(displays[i])) {
      found.refresh_hz = int(mode->refresh_rate + 0.5f);
    }
    found.primary = displays[i] == primary;
    monitors.push_back(found);
  }
  SDL_free(displays);
  return monitors;
}

#endif

MonitorInfo MonitorForSetting(int monitor) {
  const std::vector<MonitorInfo> monitors = ListMonitors();
  if (monitors.empty()) {
    return {};
  }
  if (monitor >= 1 && monitor <= int(monitors.size())) {
    return monitors[size_t(monitor - 1)];
  }
  const auto primary = std::find_if(monitors.begin(), monitors.end(), [](const MonitorInfo& m) { return m.primary; });
  return primary != monitors.end() ? *primary : monitors.front();
}

#if defined(_WIN32)

void ApplyWindowIcon() {}

void SetApplicationId() {}

void ReportGraphicsFailure() {}

std::vector<Rect> WorkAreas() {
  std::vector<Rect> areas;
  EnumDisplayMonitors(nullptr, nullptr, AddWorkArea, reinterpret_cast<LPARAM>(&areas));
  return areas;
}

std::optional<WindowState> QueryWindowState(void* native_handle) {
  const HWND window = static_cast<HWND>(native_handle);
  RECT rect;
  if (!window || !IsWindow(window) || !GetWindowRect(window, &rect)) {
    return std::nullopt;
  }
  WindowState state;
  state.rect = {rect.left, rect.top, rect.right, rect.bottom};
  state.minimized = IsIconic(window) != FALSE;
  state.maximized = IsZoomed(window) != FALSE;
  if (state.minimized) {
    WINDOWPLACEMENT placement{};
    placement.length = sizeof(placement);
    state.maximized = GetWindowPlacement(window, &placement) && (placement.flags & WPF_RESTORETOMAXIMIZED);
  }
  return state;
}

void ApplyWindowPlacement(void* native_handle, const WindowPlacement& placement) {
  const HWND window = static_cast<HWND>(native_handle);
  if (!window || !IsWindow(window)) {
    return;
  }
  ShowWindow(window, SW_RESTORE);
  SetWindowPos(window, nullptr, placement.normal.left, placement.normal.top, placement.normal.width(),
               placement.normal.height(), SWP_NOZORDER | SWP_NOACTIVATE);
  if (placement.maximized) {
    ShowWindow(window, SW_MAXIMIZE);
  }
}

void CheckWindowDisplay(void* native_window, int monitor) {
  const HWND hwnd = static_cast<HWND>(native_window);
  const MonitorInfo expected = MonitorForSetting(monitor);
  if (!hwnd || expected.width == 0) {
    return;
  }
  MONITORINFO actual{sizeof(actual)};
  if (!GetMonitorInfoW(MonitorFromWindow(hwnd, MONITOR_DEFAULTTONEAREST), &actual)) {
    return;
  }
  if (actual.rcMonitor.left != expected.left || actual.rcMonitor.top != expected.top) {
    REXLOG_WARN("Window opened on the display at ({}, {}), but monitor setting {} names ({}, {})",
                actual.rcMonitor.left, actual.rcMonitor.top, monitor, expected.left, expected.top);
  }
}

#else

void SetApplicationId() {
  SDL_SetAppMetadataProperty(SDL_PROP_APP_METADATA_IDENTIFIER_STRING, kApplicationId);
}

namespace {

struct Color {
  int r, g, b;
};

constexpr Color kPanel{0x2b, 0x2b, 0x2b};
constexpr Color kText{0xf0, 0xf0, 0xf0};

constexpr const char* kGraphicsFailureLines[] = {
    "The graphics system could not start.",
    "The game needs a working Vulkan graphics driver,",
    "such as Mesa (AMD and Intel) or the NVIDIA driver.",
    "Install or update it, or select another graphics card.",
    "The log folder next to the AppImage has the details.",
    "Press any button or key to return to the launcher.",
};
constexpr int kGraphicsFailureWidth = 520;
constexpr int kGraphicsFailureHeight = 152;
constexpr int kGraphicsFailureMargin = 16;
constexpr int kGraphicsFailureLineStep = 20;

class SoftwareText {
 public:
  SoftwareText() {
    ImFont* font = atlas_.AddFontDefault();
    baked_ = font->GetFontBaked(font->LegacySize);
    // Loading a glyph rewrites the atlas pixels, so every glyph is loaded before they are read.
    for (ImWchar c = kFirstGlyph; c <= kLastGlyph; ++c) {
      baked_->FindGlyph(c);
    }
    atlas_.GetTexDataAsAlpha8(&pixels_, &width_, &height_);
  }

  void Draw(SDL_Surface* surface, std::string_view text, int x, int y, Color color) const {
    float pen_x = float(x);
    for (size_t at = 0; at < text.size();) {
      const ImFontGlyph* glyph = baked_->FindGlyph(NextCharacter(text, at));
      DrawGlyph(surface, *glyph, int(pen_x), y, color);
      pen_x += glyph->AdvanceX;
    }
  }

 private:
  static constexpr ImWchar kFirstGlyph = 0x20;
  static constexpr ImWchar kLastGlyph = 0xff;

  // The UTF-8 character at `at`, which moves past it; '?' for one outside the loaded glyphs.
  static ImWchar NextCharacter(std::string_view text, size_t& at) {
    unsigned code = static_cast<unsigned char>(text[at++]);
    if ((code & 0xe0) == 0xc0 && at < text.size()) {
      code = (code & 0x1f) << 6 | (static_cast<unsigned char>(text[at++]) & 0x3f);
    } else if (code >= 0x80) {
      code = 0;
      while (at < text.size() && (static_cast<unsigned char>(text[at]) & 0xc0) == 0x80) {
        ++at;
      }
    }
    return code >= kFirstGlyph && code <= kLastGlyph ? ImWchar(code) : ImWchar('?');
  }

  void DrawGlyph(SDL_Surface* surface, const ImFontGlyph& glyph, int x, int y, Color color) const {
    if (!glyph.Visible) {
      return;
    }
    const int source_x = int(glyph.U0 * float(width_) + 0.5f);
    const int source_y = int(glyph.V0 * float(height_) + 0.5f);
    const int width = int(glyph.X1 - glyph.X0 + 0.5f);
    const int height = int(glyph.Y1 - glyph.Y0 + 0.5f);
    const int left = x + int(glyph.X0 + 0.5f);
    const int top = y + int(glyph.Y0 + 0.5f);
    for (int row = 0; row < height; ++row) {
      for (int column = 0; column < width; ++column) {
        const int alpha = pixels_[(source_y + row) * width_ + source_x + column];
        if (alpha != 0) {
          Blend(surface, left + column, top + row, color, alpha);
        }
      }
    }
  }

  static void Blend(SDL_Surface* surface, int x, int y, Color color, int alpha) {
    Uint8 r, g, b, a;
    if (x < 0 || y < 0 || x >= surface->w || y >= surface->h ||
        !SDL_ReadSurfacePixel(surface, x, y, &r, &g, &b, &a)) {
      return;
    }
    SDL_WriteSurfacePixel(surface, x, y, Uint8(r + (color.r - r) * alpha / 255),
                          Uint8(g + (color.g - g) * alpha / 255), Uint8(b + (color.b - b) * alpha / 255), 0xff);
  }

  ImFontAtlas atlas_;
  ImFontBaked* baked_ = nullptr;
  unsigned char* pixels_ = nullptr;
  int width_ = 0;
  int height_ = 0;
};

void FillRect(SDL_Surface* surface, const SDL_Rect& rect, Color color) {
  SDL_FillSurfaceRect(surface, &rect, SDL_MapSurfaceRGB(surface, Uint8(color.r), Uint8(color.g), Uint8(color.b)));
}

void DrawGraphicsFailure(SDL_Window* window, const SoftwareText& text) {
  SDL_Surface* surface = SDL_GetWindowSurface(window);
  if (!surface) {
    return;
  }
  FillRect(surface, {0, 0, surface->w, surface->h}, kPanel);
  int line_y = kGraphicsFailureMargin;
  for (const char* line : kGraphicsFailureLines) {
    text.Draw(surface, ssf2t::Tr(line), kGraphicsFailureMargin, line_y, kText);
    line_y += kGraphicsFailureLineStep;
  }
  SDL_UpdateWindowSurface(window);
}

void ShowGraphicsFailure() {
  const SoftwareText text;
  SDL_Window* window = SDL_CreateWindow(kWindowTitle, kGraphicsFailureWidth, kGraphicsFailureHeight, 0);
  if (!window) {
    REXLOG_ERROR("Could not create the graphics error window: {}", SDL_GetError());
    return;
  }
  if (!SDL_GetWindowSurface(window)) {
    REXLOG_ERROR("Could not get the graphics error window surface: {}", SDL_GetError());
    SDL_DestroyWindow(window);
    return;
  }
  DrawGraphicsFailure(window, text);
  WaitForNoticeToClose(window, [window, &text] { DrawGraphicsFailure(window, text); });
  SDL_DestroyWindow(window);
}

}  // namespace

// SDL's message box runs zenity first when it is installed, and zenity can block before any window appears.
void ReportGraphicsFailure() {
  SDL_SetHint(SDL_HINT_FRAMEBUFFER_ACCELERATION, "0");
  if (SDL_InitSubSystem(SDL_INIT_VIDEO)) {
    ShowGraphicsFailure();
    SDL_QuitSubSystem(SDL_INIT_VIDEO);
  } else {
    REXLOG_ERROR("Could not show the graphics error: {}", SDL_GetError());
  }
  SDL_ResetHint(SDL_HINT_FRAMEBUFFER_ACCELERATION);
}

void ApplyWindowIcon() {
  SDL_Window* window = LauncherWindow();
  if (!window) {
    return;
  }
  const std::filesystem::path icon_file = rex::platform::GetExecutableFolder() / ".." / "share" / "icons" /
                                          "hicolor" / "256x256" / "apps" / "ssf2t_hd_remix.png";
  if (SDL_Surface* icon = SDL_LoadPNG(Utf8(icon_file).c_str())) {
    SDL_SetWindowIcon(window, icon);
    SDL_DestroySurface(icon);
  }
}

std::vector<Rect> WorkAreas() {
  std::vector<Rect> areas;
  int count = 0;
  SDL_DisplayID* displays = SDL_GetDisplays(&count);
  for (int i = 0; displays && i < count; ++i) {
    SDL_Rect usable{};
    if (SDL_GetDisplayUsableBounds(displays[i], &usable) && usable.w > 0 && usable.h > 0) {
      areas.push_back({usable.x, usable.y, usable.x + usable.w, usable.y + usable.h});
    }
  }
  SDL_free(displays);
  return areas;
}

std::optional<WindowState> QueryWindowState(void*) {
  SDL_Window* window = LauncherWindow();
  if (!window) {
    return std::nullopt;
  }
  int x = 0;
  int y = 0;
  int width = 0;
  int height = 0;
  SDL_GetWindowPosition(window, &x, &y);
  SDL_GetWindowSize(window, &width, &height);
  const SDL_WindowFlags flags = SDL_GetWindowFlags(window);
  WindowState state;
  state.rect = {x, y, x + width, y + height};
  state.minimized = (flags & SDL_WINDOW_MINIMIZED) != 0;
  state.maximized = (flags & SDL_WINDOW_MAXIMIZED) != 0;
  return state;
}

void ApplyWindowPlacement(void*, const WindowPlacement& placement) {
  SDL_Window* window = LauncherWindow();
  if (!window) {
    return;
  }
  SDL_RestoreWindow(window);
  SDL_SyncWindow(window);
  SDL_SetWindowSize(window, placement.normal.width(), placement.normal.height());
  SDL_SetWindowPosition(window, placement.normal.left, placement.normal.top);
  if (placement.maximized) {
    SDL_MaximizeWindow(window);
  }
}

// ListMonitors is SDL's own display order here, so the monitor setting always names the right display.
void CheckWindowDisplay(void*, int) {}

#endif

}  // namespace ssf2t
