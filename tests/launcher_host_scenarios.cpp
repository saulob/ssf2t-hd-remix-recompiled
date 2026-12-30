// The launcher's real window host on SDL's dummy video driver: the renderer it ends up with, what it draws, what it
// uploads, and what it leaves behind for the game. launcher_sdl refuses the calls a scenario names. No window appears.

#include <atomic>
#include <chrono>
#include <cmath>
#include <filesystem>
#include <functional>
#include <iterator>
#include <memory>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>

#include <SDL3/SDL.h>
#include <imgui.h>

#include "launcher_draw_data.h"
#include "launcher_host.h"
#include "launcher_journal.h"
#include "launcher_scenarios.h"
#include "launcher_sdl.h"
#include "ui_texture.h"

namespace ssf2t::test {
namespace {

namespace fs = std::filesystem;
using launcher_scenarios::Result;

#if defined(_WIN32)
constexpr char kFirst[] = "direct3d11";
#else
constexpr char kFirst[] = "opengl";
#endif
constexpr float kScales[] = {1.0f, 1.25f, 1.5f, 1.75f, 2.0f, 2.25f};
constexpr ImU32 kRed = IM_COL32(255, 0, 0, 255);
constexpr ImU32 kGreen = IM_COL32(0, 255, 0, 255);

class TestView final : public LauncherView {
 public:
  bool open() const override { return open_ && (max_ticks == 0 || ticks < max_ticks); }
  void RequestClose() override { open_ = false; }
  void Tick() override { ++ticks; }
  bool Busy() const override { return false; }
  bool PollController(int64_t) override { return false; }
  bool ControllerConnected() const override { return false; }
  void Draw() override {
    ++draws;
    display = ImGui::GetIO().DisplaySize;
    clicked = clicked || ImGui::IsMouseClicked(ImGuiMouseButton_Left);
    ImDrawList* const list = ImGui::GetBackgroundDrawList();
    list->AddText(ImVec2(10, 10), IM_COL32_WHITE, "Super Street Fighter II Turbo HD Remix");
    list->AddRectFilled(ImVec2(100, 80), ImVec2(140, 120), kRed);
    if (image) list->AddImage(image->Ref(), ImVec2(160, 80), ImVec2(200, 120));
  }

  std::unique_ptr<UiTexture> image;
  ImVec2 display;
  bool clicked = false;
  int draws = 0;
  int ticks = 0;
  int max_ticks = 0;

 private:
  bool open_ = true;
};

DecodedImage GreenImage() {
  DecodedImage image;
  image.width = image.height = 8;
  for (int i = 0; i < image.width * image.height; ++i) image.rgba.insert(image.rgba.end(), {0, 255, 0, 255});
  return image;
}

// One launcher on the dummy driver, with a folder of its own for the recovery file.
struct Launcher {
  fs::path folder;
  LauncherHost host;
  TestView view;
  std::vector<std::string> log;
  std::function<void(const std::string&)> logged;
  std::function<void()> rescaled;
  int font_loads = 0;
  int rescales = 0;
  float last_scale = 0.0f;

  Launcher() {
    const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
    folder = fs::temp_directory_path() / ("ssf2t_launcher_host_" + std::to_string(stamp));
    fs::create_directories(folder);
    launcher_sdl::Reset();
    SDL_SetHint(SDL_HINT_VIDEO_DRIVER, "dummy");
  }
  ~Launcher() {
    view.image.reset();
    host.Close();
    std::error_code ec;
    fs::remove_all(folder, ec);
  }

  fs::path JournalFile() const { return folder / "journal.txt"; }

  bool Open(std::string_view renderer = kRendererAuto) {
    LauncherHostOptions options;
    options.title = "SSF2T";
    options.width = 800;
    options.height = 600;
    options.renderer = std::string(renderer);
    options.version = "9.9.9";
    options.journal = JournalFile();
    options.load_fonts = [this](ImFontAtlas*, float) { ++font_loads; };
    options.scale_changed = [this](float scale) {
      ++rescales;
      last_scale = scale;
      if (rescaled) rescaled();
    };
    options.log = [this](const std::string& line) {
      log.push_back(line);
      if (logged) logged(line);
    };
    return host.Open(std::move(options));
  }

  void Draw(int frames) {
    for (int i = 0; i < frames; ++i) {
      host.TakeEvents();
      host.Draw(view);
    }
  }

  static SDL_Window* Window() {
    int count = 0;
    SDL_Window** const windows = SDL_GetWindows(&count);
    SDL_Window* const window = windows && count > 0 ? windows[0] : nullptr;
    SDL_free(windows);
    return window;
  }

  // Whether the software renderer put this color on screen, at a position in device pixels.
  static bool Shows(ImU32 color, float x, float y) {
    SDL_Window* const window = Window();
    SDL_Surface* const surface = window ? SDL_GetWindowSurface(window) : nullptr;
    Uint8 r = 0, g = 0, b = 0;
    if (!surface || !SDL_ReadSurfacePixel(surface, int(x), int(y), &r, &g, &b, nullptr)) return false;
    const ImVec4 wanted = ImGui::ColorConvertU32ToFloat4(color);
    constexpr float kTolerance = 0.05f;
    return std::abs(float(r) / 255.0f - wanted.x) < kTolerance && std::abs(float(g) / 255.0f - wanted.y) < kTolerance &&
           std::abs(float(b) / 255.0f - wanted.z) < kTolerance;
  }

  bool Logged(std::string_view text) const {
    for (const std::string& line : log) {
      if (line.find(text) != std::string::npos) return true;
    }
    return false;
  }
};

bool NothingLeft() {
  const launcher_sdl::State& state = launcher_sdl::Get();
  return state.windows == 0 && state.renderers.empty() && state.textures == 0 && !SDL_WasInit(SDL_INIT_VIDEO) &&
         ImGui::GetCurrentContext() == nullptr;
}

void Opens(Result& result) {
  Launcher launcher;
  result.Check(launcher.Open(), "the launcher opens");
  result.Check(launcher.host.renderer() == kFirst && launcher_sdl::Get().opened == kFirst, "with the accelerated renderer alone");
  result.Check(launcher_sdl::Get().uploads >= 2 && launcher_sdl::Get().presents == 2,
               "after a test texture, the fonts and two test frames");
  result.Check(launcher_sdl::Get().vsync == 1, "with VSync");
  result.Check((SDL_GetWindowFlags(Launcher::Window()) & SDL_WINDOW_HIDDEN) != 0, "and the window still hidden");
  launcher.Draw(1);
  result.Check((SDL_GetWindowFlags(Launcher::Window()) & SDL_WINDOW_HIDDEN) == 0, "until the launcher has drawn its first frame");
  result.Check(launcher.Logged("opened in") && launcher.Logged("first frame after"), "the log has the start times");
}

void SoftwareOnly(Result& result) {
  Launcher launcher;
  result.Check(launcher.Open(kRendererSoftware) && launcher_sdl::Get().opened == "software",
               "asking for software opens nothing else");
  result.Check(launcher_sdl::Get().vsync == 0, "software frames get no imitated VSync");
}

void StageRefused(Result& result) {
  constexpr std::pair<const char*, RendererStage> kCalls[] = {
      {"CreateRenderer", RendererStage::kCreate}, {"CreateTexture", RendererStage::kTexture},
      {"UpdateTexture", RendererStage::kTexture}, {"RenderClear", RendererStage::kClear},
      {"RenderTexture", RendererStage::kDraw},    {"RenderPresent", RendererStage::kPresent},
  };
  for (const auto& [call, stage] : kCalls) {
    Launcher launcher;
    launcher_sdl::Get().refused_call = call;
    const std::string name = call;
    result.Check(launcher.Open() && launcher.host.renderer() == "software", "software opens when SDL refuses " + name);
    const auto& failure = launcher.host.selection().attempts.front().failure;
    result.Check(failure && failure->stage == stage && failure->reason.find("refused") != std::string::npos,
                 "the log has SDL's reason for " + name);
    launcher.Draw(2);
    result.Check(Launcher::Shows(kRed, 120, 100), "and the launcher is drawn after the refused " + name);
  }
}

void PresentRefused(Result& result) {
  Launcher launcher;
  launcher_sdl::Get().refused_call = "RenderPresent";
  launcher_sdl::Get().refusals = 1;
  result.Check(launcher.Open(), "one refused frame does not stop the launcher");
  const auto& failure = launcher.host.selection().attempts.front().failure;
  result.Check(failure && failure->stage == RendererStage::kPresent, "a first frame that was not presented is noticed");
}

void UploadRefused(Result& result) {
  Launcher launcher;
  launcher_sdl::Get().refused_call = "UpdateTexture";
  launcher_sdl::Get().refusals = 1;
  result.Check(launcher.Open(), "one refused texture does not stop the launcher");
  const auto& failure = launcher.host.selection().attempts.front().failure;
  result.Check(failure && failure->stage == RendererStage::kTexture, "a test texture that was not uploaded is noticed");
}

void Released(Result& result) {
  Launcher launcher;
  launcher_sdl::Get().refused_call = "RenderTexture";
  result.Check(launcher.Open() && launcher.host.renderer() == "software", "software opens after the refused draw");
  result.Check(launcher_sdl::Get().windows == 1 && launcher_sdl::Get().renderers.size() == 1,
               "a failed attempt leaves no window or renderer open");
}

void NothingWorks(Result& result) {
  Launcher launcher;
  launcher_sdl::Get().refused_call = "CreateRenderer";
  launcher_sdl::Get().refused_renderer = "*";
  result.Check(!launcher.Open(), "without any renderer the launcher does not open");
  result.Check(launcher.host.failure().find("software: CreateRenderer was refused") != std::string::npos,
               "and says why");
  result.Check(NothingLeft(), "and leaves nothing open");
}

void Closed(Result& result) {
  Launcher launcher;
  const bool opened = launcher.Open();
  launcher.view.image = UiTexture::Create(GreenImage());
  launcher.Draw(4);
  launcher.view.image.reset();
  launcher.host.Close();
  result.Check(opened && launcher.view.draws == 4, "the launcher was drawn before it closed");
  result.Check(NothingLeft(), "nothing of the launcher is left when the game starts");
}

void Reopened(Result& result) {
  Launcher launcher;
  for (int i = 0; i < 3; ++i) {
    const std::string time = " (" + std::to_string(i + 1) + ")";
    result.Check(launcher.Open(), "the launcher opens again" + time);
    launcher.Draw(3);
    launcher.host.Close();
    result.Check(NothingLeft(), "and closes whole" + time);
  }
  for (const char* hint : {SDL_HINT_NO_SIGNAL_HANDLERS, SDL_HINT_AUTO_UPDATE_JOYSTICKS, SDL_HINT_FRAMEBUFFER_ACCELERATION,
                           SDL_HINT_MOUSE_FOCUS_CLICKTHROUGH, SDL_HINT_MOUSE_AUTO_CAPTURE}) {
    result.Check(SDL_GetHint(hint) == nullptr, std::string("the game's window finds SDL's default for ") + hint);
  }
}

void FontsKept(Result& result) {
  Launcher launcher;
  launcher.Open();
  launcher.Draw(10);
  result.Check(launcher.font_loads == 1 && launcher.rescales == 0, "the fonts are not rebuilt while the scale stays");
  launcher_sdl::Get().scale = 1.5f;
  launcher.Draw(5);
  result.Check(launcher.last_scale == 1.5f && launcher.host.scale() == 1.5f, "a display with another scale gets its own fonts");
}

void OneRescale(Result& result) {
  Launcher launcher;
  launcher.Open();
  launcher.Draw(3);
  for (const float scale : kScales) {
    launcher_sdl::Get().scale = scale;
    launcher.Draw(5);
  }
  result.Check(launcher.rescales == int(std::size(kScales)) - 1, "each change of scale rebuilds the fonts once");
}

void TexturesKept(Result& result) {
  Launcher launcher;
  const bool opened = launcher.Open();
  launcher.view.image = UiTexture::Create(GreenImage());
  launcher.Draw(10);
  const int created = launcher_sdl::Get().textures_created;
  const int uploads = launcher_sdl::Get().uploads;
  launcher.Draw(30);
  result.Check(opened && launcher.view.draws == 40, "every frame was drawn");
  result.Check(launcher_sdl::Get().textures_created == created && launcher_sdl::Get().uploads == uploads,
               "fonts and images are uploaded once, not every frame");
}

void ImageReleased(Result& result) {
  Launcher launcher;
  launcher.Open();
  launcher.Draw(10);
  const int before = launcher_sdl::Get().textures;
  launcher.view.image = UiTexture::Create(GreenImage());
  launcher.Draw(2);
  result.Check(launcher_sdl::Get().textures == before + 1, "an image takes one texture");
  launcher.view.image.reset();
  launcher.Draw(1);
  result.Check(launcher_sdl::Get().textures == before, "which is released with it");
}

void Drawing(Result& result) {
  for (const float scale : kScales) {
    Launcher launcher;
    launcher_sdl::Get().scale = scale;
    launcher.Open(kRendererSoftware);
    launcher.view.image = UiTexture::Create(GreenImage());
    launcher.Draw(3);
    const std::string at = " at " + std::to_string(int(scale * 100)) + " %";
    int width = 0;
    int height = 0;
    SDL_GetWindowSizeInPixels(Launcher::Window(), &width, &height);
    result.Check(std::abs(launcher.view.display.x * scale - float(width)) < 1.0f &&
                     std::abs(launcher.view.display.y * scale - float(height)) < 1.0f,
                 "the pages are laid out in logical pixels" + at);
    result.Check(Launcher::Shows(kRed, 101.5f * scale, 81.5f * scale) && Launcher::Shows(kRed, 138.5f * scale, 118.5f * scale),
                 "a shape covers its whole place" + at);
    result.Check(Launcher::Shows(IM_COL32_BLACK, 97 * scale, 100 * scale) && Launcher::Shows(IM_COL32_BLACK, 143 * scale, 100 * scale),
                 "and nothing around it" + at);
    result.Check(Launcher::Shows(kGreen, 180 * scale, 100 * scale), "an image keeps its color" + at);
  }
}

void Resized(Result& result) {
  Launcher launcher;
  launcher.Open(kRendererSoftware);
  launcher.Draw(5);
  const int created = launcher_sdl::Get().textures_created;
  SDL_SetWindowSize(Launcher::Window(), 640, 480);
  result.Check(launcher.host.TakeEvents().interaction, "a resize is drawn at once");
  launcher.Draw(1);
  result.Check(launcher.view.display.x == 640.0f && launcher.view.display.y == 480.0f, "at the new size");
  result.Check(Launcher::Shows(kRed, 120, 100) && launcher_sdl::Get().textures_created == created, "with the same textures");
}

void FirstClick(Result& result) {
  Launcher launcher;
  launcher.Open();
  launcher.Draw(5);
  launcher.host.TakeEvents();
  SDL_Event click{};
  click.type = SDL_EVENT_MOUSE_BUTTON_DOWN;
  click.button.windowID = SDL_GetWindowID(Launcher::Window());
  click.button.button = SDL_BUTTON_LEFT;
  click.button.down = true;
  click.button.clicks = 1;
  SDL_PushEvent(&click);
  const int64_t before = launcher.host.Now();
  launcher.host.Wait(5 * kNsPerSecond);
  result.Check(launcher.host.Now() - before < 2 * kNsPerSecond, "a click ends the wait");
  const bool noticed = launcher.host.TakeEvents().interaction;
  launcher.host.Draw(launcher.view);
  result.Check(noticed && launcher.view.clicked, "the click that ended the wait reaches the launcher");
}

void MinimizedWindow(Result& result) {
  Launcher launcher;
  launcher.Open();
  launcher.Draw(1);
  launcher_sdl::Get().more_flags = SDL_WINDOW_MINIMIZED;
  const int presents = launcher_sdl::Get().presents;
  const int uploads = launcher_sdl::Get().uploads;
  launcher.view.max_ticks = 5;
  launcher.host.Run(launcher.view);
  result.Check(launcher_sdl::Get().presents == presents && launcher_sdl::Get().uploads == uploads && launcher.view.draws == 1,
               "a minimized launcher builds, uploads and presents nothing");
  result.Check(launcher.view.ticks == 5, "and serves its operations");
  result.Check(OpenRendererJournal(launcher.JournalFile())->Read() == RendererRecord{},
               "a launcher minimized before its second frame does not count as stuck");
}

void RendererLost(Result& result) {
  Launcher launcher;
  launcher.Open();
  launcher.view.image = UiTexture::Create(GreenImage());
  launcher.Draw(5);
  launcher_sdl::Get().refused_call = "RenderPresent";
  launcher.Draw(2);
  result.Check(launcher.host.renderer() == kFirst, "two refused frames are not the end of a renderer");
  launcher.Draw(1);
  result.Check(launcher.host.renderer() == "software", "the third one brings software");
  launcher.Draw(3);
  result.Check(launcher_sdl::Get().windows == 1 && launcher_sdl::Get().renderers.size() == 1, "in place of the old window");
  result.Check(Launcher::Shows(kRed, 120, 100) && Launcher::Shows(kGreen, 180, 100),
               "where the launcher goes on with its images");
}

// What SDL sends while the player drags a border.
void AskForFrame() {
  SDL_Event event{};
  event.type = SDL_EVENT_WINDOW_EXPOSED;
  event.window.windowID = SDL_GetWindowID(Launcher::Window());
  event.window.data1 = 1;
  SDL_PushEvent(&event);
}

void ResizeWhileReplaced(Result& result) {
  Launcher launcher;
  launcher.Open();
  launcher.Draw(5);
  int asked = 0;
  int drawn = 0;
  launcher_sdl::Get().refused_call = "RenderPresent";
  launcher_sdl::Get().creating = [](const std::string&) { std::this_thread::sleep_for(std::chrono::milliseconds(100)); };
  launcher.logged = [&](const std::string& line) {
    if (line.find("VSync") == std::string::npos) return;
    const int before = launcher.view.draws;
    AskForFrame();
    ++asked;
    drawn += launcher.view.draws - before;
  };
  launcher.view.max_ticks = 20;
  launcher.host.Run(launcher.view);
  result.Check(asked == 1 && launcher.host.renderer() == "software", "a resize asks for a frame while software takes over");
  result.Check(drawn == 0, "no frame is drawn into a renderer that is being replaced");
  result.Check(launcher.view.ticks == 20 && launcher.host.failure().empty(), "and the launcher goes on");
}

void NoRendererLeft(Result& result) {
  Launcher launcher;
  launcher.Open();
  launcher.Draw(5);
  launcher_sdl::Get().refused_call = "RenderPresent";
  launcher.rescaled = [] {
    launcher_sdl::Get().refused_call = "RenderClear";
    launcher_sdl::Get().refused_renderer = "*";
  };
  launcher.Draw(3);
  result.Check(!launcher.host.failure().empty(), "a launcher whose last renderer did not open says so");
  const int draws = launcher.view.draws;
  AskForFrame();
  const LoopEvents events = launcher.host.TakeEvents();
  launcher.host.Draw(launcher.view);
  result.Check(launcher.view.draws == draws, "a turn that was under way draws nothing more");
  result.Check(!events.refresh && !events.interaction, "and hands no event to ImGui");
}

void NothingLeftToDraw(Result& result) {
  {
    Launcher launcher;
    launcher.Open();
    launcher.Draw(5);
    launcher_sdl::Get().refused_call = "RenderPresent";
    launcher.view.max_ticks = 10;
    launcher.host.Run(launcher.view);
    result.Check(launcher.view.ticks == 10 && launcher.host.failure().empty(), "the launcher goes on with software");
  }
  Launcher launcher;
  launcher.Open(kRendererSoftware);
  launcher.Draw(5);
  launcher_sdl::Get().refused_call = "GetWindowSurface";
  launcher_sdl::Get().refused_renderer = "*";
  launcher.view.max_ticks = 50;
  launcher.host.Run(launcher.view);
  result.Check(launcher.view.ticks < 50 && !launcher.host.failure().empty(),
               "a launcher that cannot draw at all ends and says so");
}

void RecoveryRecord(Result& result) {
  Launcher launcher;
  RendererRecord while_creating;
  launcher_sdl::Get().creating = [&](const std::string&) {
    while_creating = OpenRendererJournal(launcher.JournalFile())->Read();
  };
  launcher.Open();
  result.Check(while_creating.state == RecordState::kStarted && while_creating.renderer == kFirst && while_creating.stage == "create",
               "the record names the renderer and the step while the driver runs");
  launcher.Draw(1);
  const RendererRecord first_frame = OpenRendererJournal(launcher.JournalFile())->Read();
  result.Check(first_frame.state == RecordState::kStarted && first_frame.stage == "launcher_frame", "it stays for the first frame");
  launcher.Draw(2);
  const auto free = OpenRendererJournal(launcher.JournalFile());
  result.Check(free->Read() == RendererRecord{} && free->access() == JournalAccess::kOwned,
               "and is gone, its file free, once the launcher is on screen");
}

void Overdue(Result& result) {
  using namespace std::chrono_literals;
  std::atomic<int> calls = 0;
  {
    OverdueTimer timer(20ms, [&] { ++calls; });
    for (int i = 0; i < 500 && calls == 0; ++i) std::this_thread::sleep_for(10ms);
    std::this_thread::sleep_for(100ms);
    result.Check(calls == 1, "an attempt that takes too long is reported once");
    timer.Restart();
    for (int i = 0; i < 500 && calls == 1; ++i) std::this_thread::sleep_for(10ms);
    result.Check(calls == 2, "and again when the next step takes too long");
  }
  const auto begin = std::chrono::steady_clock::now();
  { OverdueTimer timer(60s, [&] { ++calls; }); }
  result.Check(calls == 2 && std::chrono::steady_clock::now() - begin < 10s, "an attempt that ended is never reported");
}

void ScaledDrawData(Result& result) {
  ImGui::CreateContext();
  for (const float scale : kScales) {
    ImDrawList list(ImGui::GetDrawListSharedData());
    list.VtxBuffer.push_back(ImDrawVert{ImVec2(10.5f, 20.0f), ImVec2(0, 0), kRed});
    ImDrawCmd command{};
    command.ClipRect = ImVec4(10.3f, 20.3f, 30.3f, 40.3f);
    list.CmdBuffer.push_back(command);
    ImDrawData data;
    data.CmdLists.push_back(&list);
    data.DisplaySize = ImVec2(640, 360);
    ScaleDrawData(data, scale);
    const ImVec4 clip = list.CmdBuffer.back().ClipRect;
    const std::string at = " at " + std::to_string(int(scale * 100)) + " %";
    result.Check(list.VtxBuffer[0].pos.x == 10.5f * scale && data.DisplaySize.x == 640 * scale && data.FramebufferScale.x == 1.0f,
                 "a frame is turned into device pixels" + at);
    result.Check(clip.x <= 10.3f * scale && clip.y <= 20.3f * scale && clip.z >= 30.3f * scale && clip.w >= 40.3f * scale,
                 "a clip edge never cuts into its content" + at);
    result.Check(scale == 1.0f || (clip.x == std::floor(clip.x) && clip.w == std::floor(clip.w)), "and is a whole pixel" + at);
  }
  ImGui::DestroyContext();
}

constexpr launcher_scenarios::Scenario kScenarios[] = {
    {"opens", Opens},
    {"software_only", SoftwareOnly},
    {"stage_refused", StageRefused},
    {"present_refused", PresentRefused},
    {"upload_refused", UploadRefused},
    {"released", Released},
    {"nothing_works", NothingWorks},
    {"closed", Closed},
    {"reopened", Reopened},
    {"fonts_kept", FontsKept},
    {"one_rescale", OneRescale},
    {"textures_kept", TexturesKept},
    {"image_released", ImageReleased},
    {"drawing", Drawing},
    {"resized", Resized},
    {"first_click", FirstClick},
    {"minimized_window", MinimizedWindow},
    {"renderer_lost", RendererLost},
    {"resize_while_replaced", ResizeWhileReplaced},
    {"no_renderer_left", NoRendererLeft},
    {"nothing_left_to_draw", NothingLeftToDraw},
    {"recovery_record", RecoveryRecord},
    {"overdue", Overdue},
    {"scaled_draw_data", ScaledDrawData},
};

}  // namespace

std::span<const launcher_scenarios::Scenario> Scenarios() { return kScenarios; }

}  // namespace ssf2t::test
