#pragma once

#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <vector>

#include <imgui.h>

#include "launcher_loop.h"
#include "launcher_renderer.h"
#include "window_placement.h"

struct SDL_Renderer;
struct SDL_Texture;
struct SDL_Window;
union SDL_Event;

namespace ssf2t {

struct LauncherHostOptions {
  std::string title;
  int width = 0;  // logical
  int height = 0;
  double max_share = 1.0;  // of the display's work area
  WindowPlacement placement;  // where the player left the window
  std::optional<int> slot;    // without a placement: 0 the left half of the display, 1 the right half
  bool fullscreen = false;
  std::string renderer = std::string(kRendererAuto);
  std::string version;
  std::filesystem::path journal;
  std::function<void(ImFontAtlas*, float)> load_fonts;
  std::function<void(float)> scale_changed;
  std::function<void()> window_created;
  std::function<void(const std::string&)> log;
};

// Calls back when nothing restarted it for `limit`, from its own thread.
class OverdueTimer {
 public:
  OverdueTimer(std::chrono::milliseconds limit, std::function<void()> overdue);
  ~OverdueTimer();
  OverdueTimer(const OverdueTimer&) = delete;
  OverdueTimer& operator=(const OverdueTimer&) = delete;

  void Restart();

 private:
  std::mutex mutex_;
  std::condition_variable changed_;
  uint64_t restarts_ = 0;
  bool stopping_ = false;
  std::thread thread_;
};

// The launcher's window, renderer and ImGui context. It is closed before the game's window exists, so the game's
// renderer is never loaded for the launcher, nor the launcher's kept for the game.
class LauncherHost final : public LauncherPlatform {
 public:
  LauncherHost() = default;
  ~LauncherHost() override { Close(); }
  LauncherHost(const LauncherHost&) = delete;
  LauncherHost& operator=(const LauncherHost&) = delete;

  // False when no renderer opened: nothing is left open and failure() says why.
  bool Open(LauncherHostOptions options);
  void Close();
  // Until the view closes, or no renderer is left.
  void Run(LauncherView& view);

  const std::string& failure() const { return failure_; }
  const std::string& renderer() const { return selection_.effective; }
  const RendererSelection& selection() const { return selection_; }

  void* NativeWindow() const;
  bool Fullscreen() const;
  void SetFullscreen(bool fullscreen);
  float scale() const { return scale_; }

  int64_t Now() override;
  int64_t ThreadCpu() override;
  LoopEvents TakeEvents() override;
  LoopInputs Window() override;
  void Wait(int64_t ns) override;
  FrameTimes Draw(LauncherView& view) override;

 private:
  std::optional<RendererFailure> OpenRenderer(std::string_view name, const RendererStep& reached);
  std::optional<std::string> OpenWindow();
  std::optional<std::string> OpenImGui();
  void PlaceWindow();
  float ContentScale() const;
  WindowPlacement CurrentPlacement() const;
  void ReleaseWindow();
  void ReleaseContext();
  void ReleaseTextures();
  void DestroyRetiredTextures();
  bool ReplaceRenderer();
  void ConfigureVsync();

  void BeginFrame();
  bool PresentFrame();
  void Show();
  void ScaleNewPointerEvents(int first) const;
  float PointerScale() const;
  void Watch(AttemptRecorder* recorder);
  void Confirm();
  void Log(const std::string& line) const;
  static bool OnEventWatch(void* host, SDL_Event* event);

  LauncherHostOptions options_;
  std::unique_ptr<RendererJournal> journal_;
  std::unique_ptr<OverdueTimer> overdue_;
  RendererSelection selection_;
  std::string failure_;
  bool video_ = false;
  SDL_Window* window_ = nullptr;
  SDL_Renderer* renderer_ = nullptr;
  SDL_Texture* probe_ = nullptr;
  ImGuiContext* context_ = nullptr;
  decltype(ImGuiPlatformIO::Platform_OpenInShellFn) open_in_shell_ = nullptr;
  bool platform_backend_ = false;
  bool renderer_backend_ = false;
  std::vector<SDL_Texture*> retired_;
  float scale_ = 1.0f;
  bool shown_ = false;
  bool drawing_ = false;
  bool device_lost_ = false;
  bool renderer_gone_ = false;
  int visible_frames_ = 0;
  int64_t opened_at_ = 0;
  PresentFailures present_failures_;
  PointerMotion pointer_;
  LauncherLoop* loop_ = nullptr;
};

}  // namespace ssf2t
