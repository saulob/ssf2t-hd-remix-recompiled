// The runtime's SDL3 audio driver (src/apu/sdl3/sdl3_audio_driver.cpp): the channels it opens for each backend and output.
//   ssf2t_audio_driver_tests scripted   SDL's answers for every backend, from a table
//   ssf2t_audio_driver_tests described  the line the log gets about the output, every time it opens
//   ssf2t_audio_driver_tests alsa       the real SDL on ALSA's null output, stereo and 5.1 (Linux)
//   ssf2t_audio_driver_tests pulse      the real SDL on a private PulseAudio server with null outputs (Linux)
// Nothing reaches a sound card.

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <format>
#include <fstream>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#if defined(__linux__)
#include <csignal>
#include <sys/wait.h>
#include <unistd.h>
#endif

#include <SDL3/SDL.h>
#include <rex/apu/audio_driver.h>
#include <rex/driver.h>
#include <rex/driver_context.h>
#include <rex/driver_module.h>
#include <rex/driver_registration.h>
#include <rex/logging/log_category.h>
#include <rex/platform/perf.h>

#include "sdk_component.h"

using ssf2t::test::Check;

namespace {

// How SDL answers about one output. ALSA, dummy and others know nothing before opening and SDL then reports 2 channels.
struct Output {
  const char* backend;
  std::optional<int> before_opening;
  std::optional<int> after_opening;  // empty: the request comes back
  bool format_after_opening = true;
};

struct ScriptedSdl {
  Output output{};
  std::vector<int> opened;
  int closed = 0;
  bool resumed = false;
};
ScriptedSdl* g_sdl = nullptr;
std::vector<std::string> g_lines;  // what the driver writes to the log

SDL_AudioStream* const kStream = reinterpret_cast<SDL_AudioStream*>(uintptr_t{0x10});
constexpr SDL_AudioDeviceID kDevice = 7;
constexpr char kDeviceName[] = "Living Room (Jane's headset)";
constexpr char kNoDeviceName[] = "the log never names the device";

}  // namespace

const char* TestGetCurrentAudioDriver() { return g_sdl ? g_sdl->output.backend : SDL_GetCurrentAudioDriver(); }
bool TestGetAudioDeviceFormat(SDL_AudioDeviceID device, SDL_AudioSpec* spec, int* frames) {
  if (!g_sdl) return SDL_GetAudioDeviceFormat(device, spec, frames);
  const Output& output = g_sdl->output;
  std::optional<int> channels = output.before_opening;
  if (device == kDevice) {
    channels.reset();
    if (output.format_after_opening) channels = output.after_opening.value_or(g_sdl->opened.back());
  }
  if (!channels) return false;
  *spec = {SDL_AUDIO_F32, *channels, 48000};
  if (frames) *frames = 512;
  return true;
}
const char* TestGetAudioDeviceName(SDL_AudioDeviceID device) { return g_sdl ? kDeviceName : SDL_GetAudioDeviceName(device); }
SDL_AudioStream* TestOpenAudioDeviceStream(SDL_AudioDeviceID device, const SDL_AudioSpec* spec,
                                           SDL_AudioStreamCallback callback, void* userdata) {
  if (!g_sdl) return SDL_OpenAudioDeviceStream(device, spec, callback, userdata);
  g_sdl->opened.push_back(spec->channels);
  return kStream;
}
SDL_AudioDeviceID TestGetAudioStreamDevice(SDL_AudioStream* stream) {
  return g_sdl ? kDevice : SDL_GetAudioStreamDevice(stream);
}
bool TestResumeAudioStreamDevice(SDL_AudioStream* stream) {
  return g_sdl ? g_sdl->resumed = true : SDL_ResumeAudioStreamDevice(stream);
}
void TestDestroyAudioStream(SDL_AudioStream* stream) {
  if (!g_sdl) return SDL_DestroyAudioStream(stream);
  ++g_sdl->closed;
}

#define SDL_GetCurrentAudioDriver TestGetCurrentAudioDriver
#define SDL_GetAudioDeviceName TestGetAudioDeviceName
#define SDL_GetAudioDeviceFormat TestGetAudioDeviceFormat
#define SDL_OpenAudioDeviceStream TestOpenAudioDeviceStream
#define SDL_GetAudioStreamDevice TestGetAudioStreamDevice
#define SDL_ResumeAudioStreamDevice TestResumeAudioStreamDevice
#define SDL_DestroyAudioStream TestDestroyAudioStream
#undef REX_DECLARE_MODULE
#define REX_DECLARE_MODULE(name)
#undef REXAPU_INFO
#define REXAPU_INFO(...) g_lines.push_back(std::format(__VA_ARGS__))
#include "apu/sdl3/sdl3_audio_driver.cpp"
#undef SDL_GetCurrentAudioDriver
#undef SDL_GetAudioDeviceName
#undef SDL_GetAudioDeviceFormat
#undef SDL_OpenAudioDeviceStream
#undef SDL_GetAudioStreamDevice
#undef SDL_ResumeAudioStreamDevice
#undef SDL_DestroyAudioStream

namespace {

using rex::apu::sdl3::SDL3AudioDriver;

struct Case {
  const char* name;
  Output output;
  int request;
  int expected;
};

// The answers before and after opening are the ones SDL 3.4.14 gives; the alsa and pulse modes check them on the real SDL.
const Case kCases[] = {
    {"WASAPI stereo", {"wasapi", 2, 2}, 6, 2},
    {"WASAPI 5.1", {"wasapi", 6, 6}, 6, 6},
    {"WASAPI 7.1", {"wasapi", 8, 8}, 6, 6},
    {"WASAPI quad", {"wasapi", 4, 4}, 6, 6},
    {"ALSA stereo", {"alsa", 2, 2}, 6, 2},
    {"ALSA 5.1", {"alsa", 2, 6}, 6, 6},
    {"ALSA 7.1", {"alsa", 2, 8}, 6, 6},
    {"ALSA output without a channel map", {"alsa", 2, std::nullopt}, 6, 6},
    {"PulseAudio stereo", {"pulseaudio", 2, std::nullopt}, 6, 2},
    {"PulseAudio mono", {"pulseaudio", 1, std::nullopt}, 6, 2},
    {"PulseAudio quad", {"pulseaudio", 4, std::nullopt}, 6, 6},
    {"PulseAudio 5.1", {"pulseaudio", 6, std::nullopt}, 6, 6},
    {"PulseAudio 7.1", {"pulseaudio", 8, std::nullopt}, 6, 6},
    {"PipeWire stereo", {"pipewire", 2, std::nullopt}, 6, 2},
    {"PipeWire 5.1", {"pipewire", 6, std::nullopt}, 6, 6},
    {"PipeWire 7.1", {"pipewire", 8, std::nullopt}, 6, 6},
    {"PulseAudio without a known output", {"pulseaudio", std::nullopt, std::nullopt}, 6, 6},
    {"PipeWire without a known output", {"pipewire", std::nullopt, std::nullopt}, 6, 6},
    {"no format before or after opening", {"alsa", std::nullopt, std::nullopt, false}, 6, 6},
    {"no backend name", {nullptr, 2, 6}, 6, 6},
    {"DirectSound 5.1", {"directsound", 2, std::nullopt}, 6, 6},
    {"stereo forced on 5.1", {"pulseaudio", 6, std::nullopt}, 2, 2},
    {"stereo forced on stereo", {"alsa", 2, 2}, 2, 2},
};

int Scripted() {
  for (const Case& test : kCases) {
    ScriptedSdl sdl;
    sdl.output = test.output;
    g_sdl = &sdl;
    SDL3AudioDriver driver;
    const auto channels = driver.OpenDevice(rex::u32(test.request), [](std::span<float>, rex::u32) {});
    const bool told = channels && int(*channels) == test.expected;
    const bool opened = !sdl.opened.empty() && sdl.opened.back() == test.expected && sdl.resumed;
    if (!told || !opened) std::printf("  %s: told %d, opened %d\n", test.name, channels ? int(*channels) : -1,
                                      sdl.opened.empty() ? -1 : sdl.opened.back());
    Check(told && opened, test.name);
    driver.CloseDevice();
    Check(sdl.closed == int(sdl.opened.size()), "every opened stream is closed");
    g_sdl = nullptr;
  }
  return ssf2t::test::Finish("audio driver, scripted", {"PulseAudio stereo", "PulseAudio mono", "PipeWire stereo"});
}

constexpr char kDescribed[] = "every opening tells the backend, the channels and the downmix in one line";

int Described() {
  struct Line {
    Output output;
    int request;
    std::string wanted;
  };
  const Line lines[] = {
      {{"wasapi", 2, 2}, 6,
       "backend=wasapi | requested=6 | opened=2 | device=2 (stereo) 48000 Hz SDL_AUDIO_F32LE | buffer=512 | downmix=runtime"},
      {{"wasapi", 1, 1}, 6,
       "backend=wasapi | requested=6 | opened=2 | device=1 (mono) 48000 Hz SDL_AUDIO_F32LE | buffer=512 | downmix=runtime"},
      {{"wasapi", 3, 3}, 6,
       "backend=wasapi | requested=6 | opened=6 | device=3 (2.1) 48000 Hz SDL_AUDIO_F32LE | buffer=512 | downmix=system"},
      {{"wasapi", 4, 4}, 6,
       "backend=wasapi | requested=6 | opened=6 | device=4 (quad) 48000 Hz SDL_AUDIO_F32LE | buffer=512 | downmix=system"},
      {{"wasapi", 6, 6}, 6,
       "backend=wasapi | requested=6 | opened=6 | device=6 (5.1) 48000 Hz SDL_AUDIO_F32LE | buffer=512 | downmix=off"},
      {{"wasapi", 8, 8}, 6,
       "backend=wasapi | requested=6 | opened=6 | device=8 (7.1) 48000 Hz SDL_AUDIO_F32LE | buffer=512 | downmix=off"},
      {{"wasapi", 2, 2}, 2,
       "backend=wasapi | requested=2 | opened=2 | device=2 (stereo) 48000 Hz SDL_AUDIO_F32LE | buffer=512 | downmix=off"},
      {{"alsa", 2, 2}, 6,
       "backend=alsa | requested=6 | opened=2 | device=2 (stereo) 48000 Hz SDL_AUDIO_F32LE | buffer=512 | downmix=runtime"},
      {{"pulseaudio", 2, std::nullopt}, 6,
       "backend=pulseaudio | requested=6 | opened=2 | device=2 (stereo) 48000 Hz SDL_AUDIO_F32LE | buffer=512 | downmix=runtime"},
      {{"pipewire", 8, std::nullopt}, 6,
       "backend=pipewire | requested=6 | opened=6 | device=6 (5.1) 48000 Hz SDL_AUDIO_F32LE | buffer=512 | downmix=off"},
      {{nullptr, std::nullopt, std::nullopt, false}, 6, "backend=unknown | requested=6 | opened=6 | device=unknown"},
  };
  for (const Line& line : lines) {
    ScriptedSdl sdl;
    sdl.output = line.output;
    g_sdl = &sdl;
    SDL3AudioDriver driver;
    for (int opening = 0; opening < 2; ++opening) {
      g_lines.clear();
      (void)driver.OpenDevice(rex::u32(line.request), [](std::span<float>, rex::u32) {});
      const std::string got = g_lines.empty() ? "nothing" : g_lines.front();
      const bool right = g_lines.size() == 1 && got == "Audio output: " + line.wanted;
      if (!right) std::printf("  %zu lines, the first: %s\n", g_lines.size(), got.c_str());
      Check(right, kDescribed);
      Check(std::ranges::none_of(g_lines, [](const std::string& text) { return text.contains(kDeviceName); }), kNoDeviceName);
    }
    driver.CloseDevice();
    g_sdl = nullptr;
  }
  return ssf2t::test::Finish("audio driver, described", {kDescribed, kNoDeviceName});
}

#if defined(__linux__)

class InlineContext final : public rex::IDriverContext {
 public:
  rex::ISettingsRegistry& GetSettingsRegistry() override { std::abort(); }
  rex::ILogger& GetLogger() override { std::abort(); }
  rex::Result<void> RunOnUIThread(rex::MoveOnlyFunction<void()> fn) override {
    fn();
    return rex::Ok();
  }
  void PostToUIThread(rex::MoveOnlyFunction<void()> fn) override { fn(); }
};

struct Opened {
  int before = -1;  // what SDL says about the output before the driver opens it
  int told = -1;
  bool played = false;
};

// Opens the default output with the real SDL and lets it pull sound.
Opened Open(const char* backend) {
  Opened result;
  InlineContext context;
  SDL3AudioDriver driver;
  if (const auto started = driver.Initialize(context); !started) {
    std::printf("  %s\n", started.error().message.c_str());
    return result;
  }
  const char* used = SDL_GetCurrentAudioDriver();
  if (used && std::string_view(used) == backend) {
    SDL_AudioSpec spec{};
    if (SDL_GetAudioDeviceFormat(SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK, &spec, nullptr)) result.before = spec.channels;
    std::atomic<int> pulls{0};
    std::atomic<bool> right_layout{true};
    const auto channels = driver.OpenDevice(6, [&](std::span<float> samples, rex::u32 count) {
      std::ranges::fill(samples, 0.0f);
      right_layout = right_layout && samples.size() % count == 0;
      ++pulls;
    });
    if (channels) {
      result.told = int(*channels);
      const auto end = std::chrono::steady_clock::now() + std::chrono::seconds(10);
      while (pulls == 0 && std::chrono::steady_clock::now() < end) std::this_thread::yield();
      result.played = pulls > 0 && right_layout;
    } else {
      std::printf("  %s\n", channels.error().message.c_str());
    }
  }
  driver.Shutdown();
  return result;
}

void CheckOutput(const char* name, const Opened& got, int before, int told) {
  std::printf("  %s: SDL says %d before opening, the title is told %d\n", name, got.before, got.told);
  Check(got.before == before, "SDL reports what the scripted table assumes");
  Check(got.told == told, name);
  Check(got.played, "the output pulls sound");
}

struct TempDir {
  TempDir() {
    std::string pattern = (std::filesystem::temp_directory_path() / "ssf2t-audio-XXXXXX").string();
    path = mkdtemp(pattern.data());
  }
  ~TempDir() {
    std::error_code error;
    std::filesystem::remove_all(path, error);
  }
  std::filesystem::path path;
};

int Alsa() {
  TempDir dir;
  const std::filesystem::path config = dir.path / "asound.conf";
  std::ofstream(config) << R"(
pcm.stereo { type null chmap [ "FL,FR" ] }
pcm.surround { type null chmap [ "FL,FR,FC,LFE,RL,RR" ] }
pcm.converted_stereo { type plug slave.pcm { type null chmap [ "FL,FR" ] } }
pcm.converted_surround { type plug slave.pcm { type null chmap [ "FL,FR,FC,LFE,RL,RR" ] } }
pcm.no_map { type null }
)";
  setenv("ALSA_CONFIG_PATH", config.c_str(), 1);
  SDL_SetHint(SDL_HINT_AUDIO_DRIVER, "alsa");
  const std::pair<const char*, int> outputs[] = {
      {"stereo", 2}, {"surround", 6}, {"converted_stereo", 2}, {"converted_surround", 6}, {"no_map", 6}};
  for (const auto& [name, channels] : outputs) {
    SDL_SetHint(SDL_HINT_AUDIO_ALSA_DEFAULT_PLAYBACK_DEVICE, name);
    CheckOutput(std::format("ALSA {}", name).c_str(), Open("alsa"), 2, channels);
  }
  return ssf2t::test::Finish("audio driver, ALSA", {});
}

class PulseServer {
 public:
  PulseServer(const std::filesystem::path& dir, int channels) {
    const std::string socket = (dir / std::format("pulse-{}", channels)).string();
    const std::string sink = std::format("module-null-sink sink_name=output channels={}", channels);
    const std::string protocol = "module-native-protocol-unix auth-anonymous=1 socket=" + socket;
    process_ = fork();
    if (process_ == 0) {
      if (!std::freopen("/dev/null", "w", stderr)) std::_Exit(126);
      execlp("pulseaudio", "pulseaudio", "-n", "--daemonize=no", "--exit-idle-time=-1", "--use-pid-file=no", "-L",
             sink.c_str(), "-L", protocol.c_str(), static_cast<char*>(nullptr));
      std::_Exit(127);
    }
    const auto end = std::chrono::steady_clock::now() + std::chrono::seconds(10);
    while (!std::filesystem::exists(socket) && std::chrono::steady_clock::now() < end &&
           waitpid(process_, nullptr, WNOHANG) == 0) {
      std::this_thread::sleep_for(std::chrono::milliseconds(20));
    }
    running_ = std::filesystem::exists(socket);
    setenv("PULSE_SERVER", ("unix:" + socket).c_str(), 1);
  }
  ~PulseServer() {
    kill(process_, SIGTERM);
    waitpid(process_, nullptr, 0);
  }
  bool running() const { return running_; }

 private:
  pid_t process_ = -1;
  bool running_ = false;
};

int Pulse() {
  TempDir dir;
  for (const char* name : {"XDG_RUNTIME_DIR", "XDG_CONFIG_HOME", "HOME"}) setenv(name, dir.path.c_str(), 1);
  SDL_SetHint(SDL_HINT_AUDIO_DRIVER, "pulseaudio");
  for (const auto& [output, told] : {std::pair{1, 2}, {2, 2}, {4, 6}, {6, 6}, {8, 6}}) {
    PulseServer server(dir.path, output);
    Check(server.running(), "a private PulseAudio server starts (install pulseaudio)");
    if (!server.running()) continue;
    CheckOutput(std::format("PulseAudio with {} channels", output).c_str(), Open("pulseaudio"), output, told);
  }
  return ssf2t::test::Finish("audio driver, PulseAudio", {"PulseAudio with 1 channels", "PulseAudio with 2 channels"});
}

#endif

}  // namespace

int main(int argc, char** argv) {
  std::setvbuf(stdout, nullptr, _IONBF, 0);
  ssf2t::test::Watchdog watchdog(std::chrono::seconds(100));
  const std::string_view mode = argc == 2 ? argv[1] : "";
  if (mode == "scripted") return Scripted();
  if (mode == "described") return Described();
#if defined(__linux__)
  if (mode == "alsa") return Alsa();
  if (mode == "pulse") return Pulse();
#endif
  std::printf("usage: %s scripted|described|alsa|pulse\n", argv[0]);
  return 2;
}
