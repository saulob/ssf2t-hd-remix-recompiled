#include "launcher_host.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <iterator>
#include <utility>

#include <SDL3/SDL.h>
#include <imgui_internal.h>

#include <rex/ui/style.h>

#include "dpi.h"
#include "launcher_draw_data.h"
#include "launcher_events.h"
#include "launcher_journal.h"
#include "local_session_window.h"
#include "third_party/imgui-backends/imgui_impl_sdl3.h"
#include "third_party/imgui-backends/imgui_impl_sdlrenderer3.h"
#include "ui_texture.h"

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <ctime>
#endif

namespace ssf2t {
namespace {

#if defined(_WIN32)
constexpr bool kWindows = true;
#else
constexpr bool kWindows = false;
#endif

constexpr std::chrono::seconds kOverdueAfter{15};
constexpr float kMaxDeltaSeconds = 0.25f;
constexpr int kProbeSize = 64;

// Set only while the launcher is open. NO_SIGNAL_HANDLERS and AUTO_UPDATE_JOYSTICKS leave the signals to the runtime and
// the controllers to ImGuiGamepad; with acceleration allowed, SDL presents software frames through OpenGL on Linux.
constexpr std::pair<const char*, const char*> kLauncherHints[] = {
    {SDL_HINT_NO_SIGNAL_HANDLERS, "1"},
    {SDL_HINT_AUTO_UPDATE_JOYSTICKS, "0"},
    {SDL_HINT_FRAMEBUFFER_ACCELERATION, "0"},
};

std::string SdlError() {
  const char* error = SDL_GetError();
  return error && *error ? error : "unknown error";
}

Rect ToRect(const SDL_Rect& rect) { return {rect.x, rect.y, rect.x + rect.w, rect.y + rect.h}; }

std::vector<Rect> UsableDisplayAreas() {
  std::vector<Rect> areas;
  int count = 0;
  SDL_DisplayID* displays = SDL_GetDisplays(&count);
  for (int i = 0; displays && i < count; ++i) {
    SDL_Rect usable{};
    if (SDL_GetDisplayUsableBounds(displays[i], &usable) && usable.w > 0 && usable.h > 0) {
      areas.push_back(ToRect(usable));
    }
  }
  SDL_free(displays);
  return areas;
}

float DisplayScale(SDL_DisplayID display) { return ValidDpiScale(SDL_GetDisplayContentScale(display)); }

#if defined(_WIN32)

// Loads the system's own copy, whatever lies in the program's folder, and keeps it until the process ends.
std::optional<std::string> KeepSystemModule(std::string_view name) {
  const std::wstring wide(name.begin(), name.end());
  HMODULE module = LoadLibraryExW(wide.c_str(), nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
  if (!module || !GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_PIN, wide.c_str(), &module)) {
    return std::string(name) + " could not be loaded";
  }
  wchar_t folder[MAX_PATH];
  const UINT folder_length = GetSystemDirectoryW(folder, MAX_PATH);
  std::wstring file(32768, L'\0');
  file.resize(GetModuleFileNameW(module, file.data(), DWORD(file.size())));
  std::error_code ec;
  const bool system_copy =
      folder_length > 0 && folder_length < MAX_PATH &&
      std::filesystem::equivalent(std::filesystem::path(file).parent_path(), std::wstring(folder, folder_length), ec);
  if (!system_copy || ec) {
    return std::string(name) + " is not the system's copy";
  }
  return std::nullopt;
}

#else

std::optional<std::string> KeepSystemModule(std::string_view) { return std::nullopt; }

#endif

decltype(ImGuiPlatformIO::Platform_SetImeDataFn) g_set_ime_data = nullptr;
float g_ime_scale = 1.0f;

void SetScaledImeData(ImGuiContext* context, ImGuiViewport* viewport, ImGuiPlatformImeData* data) {
  ImGuiPlatformImeData scaled = *data;
  scaled.InputPos = ImVec2(data->InputPos.x * g_ime_scale, data->InputPos.y * g_ime_scale);
  scaled.InputLineHeight = data->InputLineHeight * g_ime_scale;
  if (g_set_ime_data) {
    g_set_ime_data(context, viewport, &scaled);
  }
}

}  // namespace

OverdueTimer::OverdueTimer(std::chrono::milliseconds limit, std::function<void()> overdue)
    : thread_([this, limit, overdue = std::move(overdue)] {
        std::unique_lock lock(mutex_);
        while (!stopping_) {
          const uint64_t seen = restarts_;
          if (changed_.wait_for(lock, limit, [&] { return stopping_ || restarts_ != seen; })) {
            continue;
          }
          lock.unlock();
          overdue();
          lock.lock();
          changed_.wait(lock, [&] { return stopping_ || restarts_ != seen; });
        }
      }) {}

OverdueTimer::~OverdueTimer() {
  {
    const std::lock_guard lock(mutex_);
    stopping_ = true;
  }
  changed_.notify_all();
  thread_.join();
}

void OverdueTimer::Restart() {
  {
    const std::lock_guard lock(mutex_);
    ++restarts_;
  }
  changed_.notify_all();
}

void LauncherHost::Log(const std::string& line) const {
  if (options_.log && !line.empty()) {
    options_.log(line);
  }
}

void LauncherHost::Watch(AttemptRecorder* recorder) {
  overdue_.reset();
  if (recorder) {
    overdue_ = std::make_unique<OverdueTimer>(kOverdueAfter, [recorder] { recorder->Overdue(); });
  }
}

bool LauncherHost::Open(LauncherHostOptions options) {
  options_ = std::move(options);
  failure_.clear();
  opened_at_ = Now();
  for (const auto& [hint, value] : kLauncherHints) {
    SDL_SetHint(hint, value);
  }
  if (!SDL_InitSubSystem(SDL_INIT_VIDEO)) {
    failure_ = "The launcher could not open a window.\n" + SdlError();
    Log(failure_);
    Close();
    return false;
  }
  video_ = true;

  journal_ = OpenRendererJournal(options_.journal);
  const RendererPlan plan = PlanLauncherRenderer(options_.renderer, kWindows, *journal_, options_.version);
  Log(RendererSkipLine(plan));
  Log(RendererPlanLine(plan));
  selection_ = SelectLauncherRenderer(
      plan, *journal_,
      [this](std::string_view name, const RendererStep& reached) {
        Log("Launcher renderer: opening " + std::string(name));
        return OpenRenderer(name, reached);
      },
      [this] {
        ReleaseWindow();
        ReleaseContext();
      },
      [this](AttemptRecorder* recorder) { Watch(recorder); });
  for (const RendererAttempt& attempt : selection_.attempts) {
    Log(RendererAttemptLine(attempt));
  }
  if (journal_->access() == JournalAccess::kUnavailable || selection_.journal_failed) {
    Log("Launcher renderer: the recovery file could not be written");
  }
  if (!selection_.opened()) {
    failure_ = RendererFailureText(selection_);
    Close();
    return false;
  }
  SDL_AddEventWatch(OnEventWatch, this);
  int width = 0;
  int height = 0;
  SDL_GetWindowSizeInPixels(window_, &width, &height);
  char line[192];
  std::snprintf(line, sizeof line, "Launcher window: %dx%d at %.0f %%, %s, %s, opened in %lld ms", width, height,
                double(scale_) * 100.0, SDL_GetCurrentVideoDriver(), selection_.effective.c_str(),
                static_cast<long long>((Now() - opened_at_) / kNsPerMs));
  Log(line);
  return true;
}

std::optional<RendererFailure> LauncherHost::OpenRenderer(std::string_view name, const RendererStep& reached) {
  RendererAttemptCalls calls;
  calls.modules = [name]() -> std::optional<std::string> {
    for (const std::string_view module : SystemModulesFor(name)) {
      if (auto reason = KeepSystemModule(module)) {
        return reason;
      }
    }
    return std::nullopt;
  };
  calls.window = [this] { return OpenWindow(); };
  calls.create = [this, name]() -> std::optional<std::string> {
    renderer_ = SDL_CreateRenderer(window_, std::string(name).c_str());
    return renderer_ ? std::nullopt : std::optional(SdlError());
  };
  calls.texture = [this]() -> std::optional<std::string> {
    probe_ = SDL_CreateTexture(renderer_, SDL_PIXELFORMAT_RGBA32, SDL_TEXTUREACCESS_STATIC, kProbeSize, kProbeSize);
    const std::vector<uint32_t> pixels(size_t(kProbeSize) * kProbeSize, 0xff000000u);
    const bool uploaded = probe_ && SDL_UpdateTexture(probe_, nullptr, pixels.data(), kProbeSize * 4) &&
                          SDL_SetTextureBlendMode(probe_, SDL_BLENDMODE_BLEND);
    return uploaded ? std::nullopt : std::optional(SdlError());
  };
  calls.clear = [this]() -> std::optional<std::string> {
    const bool cleared = SDL_SetRenderDrawColor(renderer_, 0, 0, 0, 255) && SDL_RenderClear(renderer_);
    return cleared ? std::nullopt : std::optional(SdlError());
  };
  calls.draw = [this]() -> std::optional<std::string> {
    const bool drawn = SDL_RenderTexture(renderer_, probe_, nullptr, nullptr) && SDL_FlushRenderer(renderer_);
    return drawn ? std::nullopt : std::optional(SdlError());
  };
  calls.present = [this]() -> std::optional<std::string> {
    const bool presented = PresentFrame();
    const std::string reason = SdlError();
    SDL_DestroyTexture(std::exchange(probe_, nullptr));
    return presented ? std::nullopt : std::optional(reason);
  };
  calls.imgui = [this] { return OpenImGui(); };
  return RunRendererAttempt(calls, [&](RendererStage stage) {
    if (overdue_) {
      overdue_->Restart();
    }
    reached(stage);
  });
}

std::optional<std::string> LauncherHost::OpenWindow() {
  const SDL_DisplayID primary = SDL_GetPrimaryDisplay();
  SDL_Rect usable{};
  if (primary == 0 || !SDL_GetDisplayUsableBounds(primary, &usable)) {
    return "no display: " + SdlError();
  }
  const float scale = DisplayScale(primary);
  const DpiWindowSize size =
      FitWindowToWorkArea(options_.width, options_.height, usable.w, usable.h, scale, options_.max_share);
  window_ = SDL_CreateWindow(options_.title.c_str(), ScaleLogicalToPhysical(size.width, scale),
                             ScaleLogicalToPhysical(size.height, scale),
                             SDL_WINDOW_RESIZABLE | SDL_WINDOW_HIGH_PIXEL_DENSITY | SDL_WINDOW_HIDDEN);
  if (!window_) {
    return SdlError();
  }
  SDL_SetWindowPosition(window_, SDL_WINDOWPOS_CENTERED_DISPLAY(primary), SDL_WINDOWPOS_CENTERED_DISPLAY(primary));
  PlaceWindow();
  if (options_.window_created) {
    options_.window_created();
  }
  return std::nullopt;
}

// Before the window is first shown, so it never appears in one place and moves to another.
void LauncherHost::PlaceWindow() {
  const PreShowPlan plan = PlanPreShow(options_.placement, UsableDisplayAreas());
  if (plan.normal) {
#if defined(_WIN32)
    const HWND window = static_cast<HWND>(NativeWindow());
    // Entering a display with another scale resizes the window; the second call has the last word.
    for (int i = 0; i < 2 && window; ++i) {
      SetWindowPos(window, nullptr, plan.normal->left, plan.normal->top, plan.normal->width(), plan.normal->height(),
                   SWP_NOZORDER | SWP_NOACTIVATE);
    }
#else
    SDL_SetWindowSize(window_, plan.normal->width(), plan.normal->height());
    SDL_SetWindowPosition(window_, plan.normal->left, plan.normal->top);
#endif
  }
  if (options_.slot && !plan.normal) {
    int width = 0;
    int height = 0;
    SDL_GetWindowSize(window_, &width, &height);
    (void)local_session::PlaceWindow(window_, *options_.slot, width, height, false);
  }
  if (plan.maximized) {
    SDL_MaximizeWindow(window_);
  }
  if (options_.fullscreen) {
    SDL_SetWindowFullscreen(window_, true);
  }
}

float LauncherHost::ContentScale() const {
  const float scale = ValidDpiScale(SDL_GetWindowDisplayScale(window_));
  int width = 0;
  if (!options_.slot || !SDL_GetWindowSizeInPixels(window_, &width, nullptr)) {
    return scale;
  }
  return local_session::LauncherScale(scale, width);
}

// On Windows in physical pixels, as the saved placement is.
WindowPlacement LauncherHost::CurrentPlacement() const {
  WindowPlacement placement = options_.placement;
  placement.maximized = (SDL_GetWindowFlags(window_) & SDL_WINDOW_MAXIMIZED) != 0;
  if (placement.maximized || Fullscreen()) {
    return placement;
  }
#if defined(_WIN32)
  RECT rect{};
  if (GetWindowRect(static_cast<HWND>(NativeWindow()), &rect)) {
    placement.normal = {rect.left, rect.top, rect.right, rect.bottom};
  }
#else
  int x = 0, y = 0, width = 0, height = 0;
  if (SDL_GetWindowPosition(window_, &x, &y) && SDL_GetWindowSize(window_, &width, &height)) {
    placement.normal = {x, y, x + width, y + height};
  }
#endif
  return placement;
}

// ImGui draws a first frame of its own, which uploads the font atlas and goes through both backends.
std::optional<std::string> LauncherHost::OpenImGui() {
  scale_ = ContentScale();
  if (!context_) {
    IMGUI_CHECKVERSION();
    context_ = ImGui::CreateContext();
    ImGui::SetCurrentContext(context_);
    open_in_shell_ = ImGui::GetPlatformIO().Platform_OpenInShellFn;
    ImGuiIO& io = ImGui::GetIO();
    io.IniFilename = nullptr;
    io.LogFilename = nullptr;
    io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard | ImGuiConfigFlags_NavEnableGamepad;
    const rex::ui::Style style;
    rex::ui::ApplyDefaultStyle(ImGui::GetStyle(), style.palette, style.metrics);
    io.Fonts->AddFontDefault();
    if (options_.load_fonts) {
      options_.load_fonts(io.Fonts, scale_);
    }
    UiTexture::SetOwner(context_, [this](ImTextureID id) {
      retired_.push_back(reinterpret_cast<SDL_Texture*>(static_cast<intptr_t>(id)));
    });
  } else if (options_.scale_changed) {
    options_.scale_changed(scale_);
  }
  ImGuiPlatformIO& platform = ImGui::GetPlatformIO();
  platform_backend_ = ImGui_ImplSDL3_InitForSDLRenderer(window_, renderer_);
  if (!platform_backend_) {
    return "the ImGui window backend did not start";
  }
  // SDL is built without its URL support, and the launcher reads the controllers itself.
  platform.Platform_OpenInShellFn = open_in_shell_;
  ImGui_ImplSDL3_SetGamepadMode(ImGui_ImplSDL3_GamepadMode_Manual, nullptr, 0);
  g_set_ime_data = std::exchange(platform.Platform_SetImeDataFn, SetScaledImeData);
  renderer_backend_ = ImGui_ImplSDLRenderer3_Init(renderer_);
  if (!renderer_backend_) {
    return "the ImGui renderer backend did not start";
  }
  BeginFrame();
  ImGui::GetBackgroundDrawList()->AddText(ImVec2(0.0f, 0.0f), IM_COL32_BLACK, "SSF2T");
  ImGui::Render();
  if (!PresentFrame()) {
    return SdlError();
  }
  for (const ImTextureData* texture : ImGui::GetPlatformIO().Textures) {
    if (texture->Status == ImTextureStatus_OK && texture->GetTexID() == ImTextureID_Invalid) {
      return "the font texture was not created";
    }
  }
  ConfigureVsync();
  return std::nullopt;
}

// SDL only imitates VSync for software frames, with a wait of its own on top of the pacer's.
void LauncherHost::ConfigureVsync() {
  const bool vsync = IsAccelerated(SDL_GetRendererName(renderer_)) && SDL_SetRenderVSync(renderer_, 1);
  if (!vsync) {
    SDL_SetRenderVSync(renderer_, 0);
  }
  Log(std::string("Launcher renderer: VSync ") + (vsync ? "on" : "off"));
}

void LauncherHost::DestroyRetiredTextures() {
  for (SDL_Texture* texture : std::exchange(retired_, {})) {
    SDL_DestroyTexture(texture);
  }
}

// The pixels stay with ImGui, which asks for new textures on the next frame.
void LauncherHost::ReleaseTextures() {
  DestroyRetiredTextures();
  for (ImTextureData* texture : ImGui::GetPlatformIO().Textures) {
    if (texture->GetTexID() != ImTextureID_Invalid) {
      texture->SetStatus(ImTextureStatus_WantDestroy);
      ImGui_ImplSDLRenderer3_UpdateTexture(texture);
    }
  }
}

void LauncherHost::ReleaseWindow() {
  if (context_) {
    ImGui::SetCurrentContext(context_);
    if (renderer_backend_) {
      ReleaseTextures();
      ImGui_ImplSDLRenderer3_Shutdown();
    }
    if (platform_backend_) {
      ImGui_ImplSDL3_Shutdown();
    }
  }
  renderer_backend_ = platform_backend_ = false;
  if (probe_) {
    SDL_DestroyTexture(std::exchange(probe_, nullptr));
  }
  if (renderer_) {
    SDL_DestroyRenderer(std::exchange(renderer_, nullptr));
  }
  if (window_) {
    SDL_DestroyWindow(std::exchange(window_, nullptr));
  }
  shown_ = false;
}

void LauncherHost::ReleaseContext() {
  if (context_) {
    UiTexture::SetOwner(nullptr, nullptr);
    ImGui::DestroyContext(std::exchange(context_, nullptr));
  }
}

void LauncherHost::Close() {
  SDL_RemoveEventWatch(OnEventWatch, this);
  ReleaseWindow();
  ReleaseContext();
  Confirm();
  if (std::exchange(video_, false)) {
    SDL_FlushEvent(SDL_EVENT_QUIT);
    SDL_QuitSubSystem(SDL_INIT_VIDEO);
  }
  // The game's window shares this SDL and starts from its defaults. The mouse hints are the ImGui backend's.
  for (const auto& [hint, value] : kLauncherHints) {
    SDL_ResetHint(hint);
  }
  SDL_ResetHint(SDL_HINT_MOUSE_FOCUS_CLICKTHROUGH);
  SDL_ResetHint(SDL_HINT_MOUSE_AUTO_CAPTURE);
}

void LauncherHost::Confirm() {
  overdue_.reset();
  ConfirmLauncherRenderer(selection_);
  journal_.reset();
}

void LauncherHost::Run(LauncherView& view) {
  LauncherLoop loop(*this, view,
                    [this](LoopState state, const LoopTotals& totals) { Log(LoopTotalsLine(state, totals)); });
  loop_ = &loop;
  while (!renderer_gone_ && loop.Turn()) {
  }
  loop_ = nullptr;
  for (size_t i = 0; i < kLoopStateCount; ++i) {
    const LoopTotals& totals = loop.monitor().totals(LoopState(i));
    if (totals.elapsed_ns >= LoopMonitor::kReportNs) {
      Log("At close: " + LoopTotalsLine(LoopState(i), totals));
    }
  }
}

void* LauncherHost::NativeWindow() const {
  return window_ ? SDL_GetPointerProperty(SDL_GetWindowProperties(window_), SDL_PROP_WINDOW_WIN32_HWND_POINTER, nullptr)
                 : nullptr;
}

bool LauncherHost::Fullscreen() const { return window_ && (SDL_GetWindowFlags(window_) & SDL_WINDOW_FULLSCREEN) != 0; }

void LauncherHost::SetFullscreen(bool fullscreen) {
  if (window_) {
    SDL_SetWindowFullscreen(window_, fullscreen);
  }
}

int64_t LauncherHost::Now() { return int64_t(SDL_GetTicksNS()); }

int64_t LauncherHost::ThreadCpu() {
#if defined(_WIN32)
  FILETIME created, ended, kernel, user;
  if (!GetThreadTimes(GetCurrentThread(), &created, &ended, &kernel, &user)) {
    return -1;
  }
  const auto ticks = [](const FILETIME& time) {
    return (int64_t(time.dwHighDateTime) << 32) | int64_t(time.dwLowDateTime);
  };
  return (ticks(kernel) + ticks(user)) * 100;
#else
  timespec time{};
  return clock_gettime(CLOCK_THREAD_CPUTIME_ID, &time) == 0 ? int64_t(time.tv_sec) * kNsPerSecond + time.tv_nsec : -1;
#endif
}

float LauncherHost::PointerScale() const {
  const float density = SDL_GetWindowPixelDensity(window_);
  return (density > 0.0f ? density : 1.0f) / scale_;
}

// SDL gives the pointer in window coordinates.
void LauncherHost::ScaleNewPointerEvents(int first) const {
  ImVector<ImGuiInputEvent>& queue = context_->InputEventsQueue;
  const float scale = PointerScale();
  for (int i = first; i < queue.Size; ++i) {
    if (queue[i].Type == ImGuiInputEventType_MousePos && queue[i].MousePos.PosX != -FLT_MAX) {
      queue[i].MousePos.PosX *= scale;
      queue[i].MousePos.PosY *= scale;
    }
  }
}

LoopEvents LauncherHost::TakeEvents() {
  LoopEvents events;
  SDL_PumpEvents();
  if (renderer_gone_) {
    return events;  // lost while a resize held the thread: ImGui has no backend left
  }
  SDL_Event event;
  // The controllers' events belong to ImGuiGamepad.
  while (SDL_PeepEvents(&event, 1, SDL_GETEVENT, SDL_EVENT_FIRST, SDL_EVENT_JOYSTICK_AXIS_MOTION - 1) > 0 ||
         SDL_PeepEvents(&event, 1, SDL_GETEVENT, SDL_EVENT_FINGER_DOWN, SDL_EVENT_LAST) > 0) {
    const int queued = context_->InputEventsQueue.Size;
    ImGui_ImplSDL3_ProcessEvent(&event);
    ScaleNewPointerEvents(queued);
    NoteEvent(event, pointer_, events);
    if (event.type == SDL_EVENT_RENDER_DEVICE_RESET) {
      ReleaseTextures();
    } else if (event.type == SDL_EVENT_RENDER_DEVICE_LOST) {
      device_lost_ = true;
    }
  }
  return events;
}

LoopInputs LauncherHost::Window() {
  const SDL_WindowFlags flags = SDL_GetWindowFlags(window_);
  LoopInputs inputs;
  inputs.visible = !shown_ || (flags & (SDL_WINDOW_MINIMIZED | SDL_WINDOW_HIDDEN | SDL_WINDOW_OCCLUDED)) == 0;
  inputs.focused = (flags & SDL_WINDOW_INPUT_FOCUS) != 0;
  if (!inputs.visible && journal_) {
    Confirm();  // drawn once and waiting out of sight, not stuck
  }
  return inputs;
}

void LauncherHost::Wait(int64_t ns) {
  SDL_WaitEventTimeout(nullptr, Sint32(std::max<int64_t>(1, ns / kNsPerMs)));
}

void LauncherHost::BeginFrame() {
  if (const float scale = ContentScale(); scale != scale_) {
    scale_ = scale;
    if (options_.scale_changed) {
      options_.scale_changed(scale);
    }
  }
  g_ime_scale = 1.0f / PointerScale();
  ImGuiIO& io = ImGui::GetIO();
  const int queued = context_->InputEventsQueue.Size;
  const ImGuiBackendFlags gamepad = io.BackendFlags & ImGuiBackendFlags_HasGamepad;
  ImGui_ImplSDLRenderer3_NewFrame();
  ImGui_ImplSDL3_NewFrame();
  ScaleNewPointerEvents(queued);
  io.BackendFlags |= gamepad;
  io.DeltaTime = std::min(io.DeltaTime, kMaxDeltaSeconds);
  int width = 0;
  int height = 0;
  SDL_GetWindowSizeInPixels(window_, &width, &height);
  io.DisplaySize = ImVec2(float(width) / scale_, float(height) / scale_);
  io.DisplayFramebufferScale = ImVec2(1.0f, 1.0f);
  ImGui::NewFrame();
}

// SDL_RenderPresent answers true even when the driver refused the frame; only the error it leaves says so.
bool LauncherHost::PresentFrame() {
  if (renderer_backend_) {
    ImDrawData& data = *ImGui::GetDrawData();
    ScaleDrawData(data, scale_);
    if (!SDL_SetRenderDrawColor(renderer_, 0, 0, 0, 255) || !SDL_RenderClear(renderer_)) {
      return false;
    }
    ImGui_ImplSDLRenderer3_RenderDrawData(&data, renderer_);
  }
  SDL_ClearError();
  const bool presented = SDL_RenderPresent(renderer_);
  if (!IsAccelerated(SDL_GetRendererName(renderer_))) {
    return presented && SDL_GetWindowSurface(window_) != nullptr;
  }
  return presented && *SDL_GetError() == '\0';
}

void LauncherHost::Show() {
  shown_ = true;
  SDL_ShowWindow(window_);
}

FrameTimes LauncherHost::Draw(LauncherView& view) {
  FrameTimes times;
  if (drawing_ || renderer_gone_) {
    return times;
  }
  drawing_ = true;
  const int64_t begin = Now();
  BeginFrame();
  view.Draw();
  ImGui::Render();
  const int64_t built = Now();
  const bool presented = PresentFrame();
  DestroyRetiredTextures();
  times = {built - begin, Now() - built};
  if (!shown_) {
    Log("Launcher: first frame after " + std::to_string((Now() - opened_at_) / kNsPerMs) + " ms");
    Show();
  } else if (presented && ++visible_frames_ == 2) {
    Confirm();
  }
  if (present_failures_.Note(presented) || device_lost_) {
    Log("Launcher renderer: " + selection_.effective + " stopped working: " + SdlError());
    renderer_gone_ = !ReplaceRenderer();
  }
  drawing_ = false;
  return times;
}

// A window that a Direct3D swap chain has drawn cannot show software frames, so the window is replaced as well.
bool LauncherHost::ReplaceRenderer() {
  device_lost_ = false;
  present_failures_ = {};
  overdue_.reset();
  if (selection_.unconfirmed) {
    selection_.unconfirmed->Finish({RecordState::kInterrupted, selection_.effective,
                                    RendererStageName(RendererStage::kLauncherFrame), options_.version});
    selection_.unconfirmed.reset();
  }
  if (!IsAccelerated(selection_.effective)) {
    failure_ = "The launcher window could no longer be drawn.";
    return false;
  }
  options_.placement = CurrentPlacement();
  options_.fullscreen = Fullscreen();
  ReleaseWindow();
  const std::optional<RendererFailure> failure = OpenRenderer(kRendererSoftware, [](RendererStage) {});
  selection_.attempts.push_back({std::string(kRendererSoftware), failure});
  Log(RendererAttemptLine(selection_.attempts.back()));
  if (failure) {
    selection_.effective.clear();
    failure_ = RendererFailureText(selection_);
    return false;
  }
  selection_.effective = std::string(kRendererSoftware);
  return true;
}

// Windows keeps the thread while the player drags a border; SDL then asks for frames through the event watch.
bool LauncherHost::OnEventWatch(void* self, SDL_Event* event) {
  LauncherHost& host = *static_cast<LauncherHost*>(self);
  if (event->type == SDL_EVENT_WINDOW_EXPOSED && event->window.data1 != 0 && host.loop_ && !host.drawing_) {
    host.loop_->DrawNow();
  }
  return true;
}

}  // namespace ssf2t
