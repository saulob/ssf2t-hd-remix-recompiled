// The runtime's audio system with synthetic frames, on an output device in memory. No sound card is opened.
// Run: ssf2t_audio_output_tests stereo|surround|sdl3|mutations

#include <array>
#include <cmath>
#include <cstdio>
#include <functional>
#include <limits>
#include <numbers>
#include <set>
#include <string>
#include <thread>
#include <vector>

#if defined(_WIN32)
#include <windows.h>
#endif

#include <rex/platform/process.h>

#include "capture_audio.h"

namespace {

using ssf2t::test::Capture;
using ssf2t::test::Pcm;

constexpr size_t kPeriod = rex::apu::kAudioChannelSamples;
constexpr uint32_t kChannels = rex::apu::kAudioFrameChannels;
constexpr double kPi = std::numbers::pi;

using Frame = std::array<float, rex::apu::kAudioFrameSamples>;
using Levels = std::array<double, kChannels>;  // FL, FR, C, LFE, SL, SR

enum class Mutation { kNone, kSwapSides, kNoFold, kExtraGain, kRepeatPeriod, kLosePeriod, kNotFinite, kCopyLeft };
Mutation g_mutation = Mutation::kNone;

int g_checks = 0;
int g_failures = 0;
std::set<std::string> g_failed;

void Expect(bool ok, const char* what, int line) {
  ++g_checks;
  if (ok) return;
  ++g_failures;
  g_failed.insert(what);
  if (g_mutation == Mutation::kNone) std::printf("  FAIL line %d: %s\n", line, what);
}
#define EXPECT(condition, what) Expect(static_cast<bool>(condition), what, __LINE__)

// Every channel has its own whole number of cycles per period, so no two channels look alike.
double Tone(uint32_t channel, size_t sample) {
  return std::sin(2.0 * kPi * double((channel + 2) * (sample % kPeriod)) / double(kPeriod));
}

Frame MakeFrame(const Levels& levels) {
  Frame frame{};
  for (uint32_t channel = 0; channel < kChannels; ++channel) {
    for (size_t n = 0; n < kPeriod; ++n) frame[channel * kPeriod + n] = float(levels[channel] * Tone(channel, n));
  }
  return frame;
}

void Mutate(Pcm& pcm) {
  const size_t period = kPeriod * pcm.channels;
  std::vector<float>& s = pcm.samples;
  switch (g_mutation) {
    case Mutation::kNone: break;
    case Mutation::kSwapSides:
      for (size_t i = 0; i < s.size(); i += pcm.channels) std::swap(s[i], s[i + 1]);
      break;
    case Mutation::kNoFold:
      for (float& sample : s) sample /= 0.58578644f;
      break;
    case Mutation::kExtraGain:
      for (float& sample : s) sample *= 1.01f;
      break;
    case Mutation::kRepeatPeriod:
      if (s.size() >= 2 * period) std::copy_n(s.begin(), period, s.begin() + std::ptrdiff_t(period));
      break;
    case Mutation::kLosePeriod:
      std::fill_n(s.begin(), std::min(period, s.size()), 0.0f);
      break;
    case Mutation::kNotFinite:
      if (!s.empty()) s[s.size() / 2] = std::numeric_limits<float>::quiet_NaN();
      break;
    case Mutation::kCopyLeft:
      for (size_t i = 0; i < s.size(); i += pcm.channels) s[i + 1] = s[i];
      break;
  }
}

class Output {
 public:
  explicit Output(rex::apu::IAudioSystem& audio) : audio_(audio) {}

  rex::apu::AudioStreamID Open() {
    auto stream = audio_.OpenStream([this] { ++played; });
    EXPECT(stream, "a stream opens");
    return stream ? *stream : rex::apu::AudioStreamID{};
  }
  bool Submit(rex::apu::AudioStreamID stream, const Frame& frame) {
    return static_cast<bool>(audio_.Submit(stream, rex::apu::AudioFrame(frame)));
  }
  Pcm Pull(size_t periods) {
    Pcm pcm = Capture().Pull(periods);
    Mutate(pcm);
    return pcm;
  }
  Pcm Play(rex::apu::AudioStreamID stream, const std::vector<Frame>& frames) {
    for (const Frame& frame : frames) EXPECT(Submit(stream, frame), "a frame is queued");
    return Pull(frames.size());
  }

  std::atomic<int> played{0};

 private:
  rex::apu::IAudioSystem& audio_;
};

// What a 5.1 frame is on the output: a stereo output gets center and surrounds at -3 dB, no LFE, and one common factor
// that keeps a full-scale front, center and surround from clipping.
double Expected(const Levels& levels, uint32_t channels, uint32_t channel, size_t sample) {
  if (channels == kChannels) return levels[channel] * Tone(channel, sample);
  constexpr double kSide = std::numbers::sqrt2 / 2.0;
  constexpr double kScale = 1.0 / (1.0 + std::numbers::sqrt2 / 2.0);
  return kScale * (levels[channel] * Tone(channel, sample) + kSide * levels[2] * Tone(2, sample) +
                   kSide * levels[4 + channel] * Tone(4 + channel, sample));
}

// The mix is a few single-precision operations on values up to 1, so its error stays well under 2^-20.
constexpr double kExact = 1.0 / (1 << 20);

double LargestError(const Pcm& pcm, size_t first_period, const std::vector<Levels>& periods, double gain = 1.0) {
  if (pcm.frames() < (first_period + periods.size()) * kPeriod) return std::numeric_limits<double>::infinity();
  double worst = 0;
  for (size_t p = 0; p < periods.size(); ++p) {
    for (size_t n = 0; n < kPeriod; ++n) {
      for (uint32_t c = 0; c < pcm.channels; ++c) {
        const double got = pcm.at((first_period + p) * kPeriod + n, c);
        if (!std::isfinite(got)) return std::numeric_limits<double>::infinity();
        worst = std::max(worst, std::fabs(got - gain * Expected(periods[p], pcm.channels, c, n)));
      }
    }
  }
  return worst;
}

bool Silent(const Pcm& pcm) { return pcm.Finite() && pcm.Peak() == 0.0; }

void Channels(Output& output, rex::apu::IAudioSystem& audio, uint32_t channels) {
  const auto stream = output.Open();
  const std::array<const char*, kChannels> names{"front left", "front right", "center", "LFE", "left surround",
                                                 "right surround"};
  for (uint32_t source = 0; source < kChannels; ++source) {
    Levels levels{};
    levels[source] = 0.5;
    const Pcm pcm = output.Play(stream, {MakeFrame(levels), MakeFrame(levels)});
    EXPECT(LargestError(pcm, 0, {levels, levels}) < kExact, names[source]);
    if (channels != 2 || g_mutation != Mutation::kNone) continue;
    const double left = pcm.Rms(0), right = pcm.Rms(1);
    std::printf("  %-14s alone: left RMS %.6f, right RMS %.6f, peak %.6f\n", names[source], left, right, pcm.Peak());
  }
  const Levels asymmetric{0.40, 0.10, 0.20, 0.30, 0.05, 0.25};
  EXPECT(LargestError(output.Play(stream, {MakeFrame(asymmetric)}), 0, {asymmetric}) < kExact,
         "an asymmetric 5.1 frame keeps every channel at its place and level");
  const Levels mirrored{0.10, 0.40, 0.20, 0.30, 0.25, 0.05};
  EXPECT(LargestError(output.Play(stream, {MakeFrame(mirrored)}), 0, {mirrored}) < kExact,
         "the mirrored frame is the mirrored output");
  const Levels full{1.0, 1.0, 1.0, 1.0, 1.0, 1.0};
  const Pcm loud = output.Play(stream, {MakeFrame(full)});
  EXPECT(loud.Finite() && loud.Peak() <= 1.0, "a full-scale frame stays in range");
  audio.CloseStream(stream);
}

void Volume(Output& output, rex::apu::IAudioSystem& audio) {
  const auto stream = output.Open();
  const Levels tone{0.5, 0.25, 0, 0, 0, 0};
  const std::vector<Frame> three(3, MakeFrame(tone));
  const auto set = [&](double gain) { EXPECT(audio.GetSettings().gain.Set(gain), "the volume is set"); };
  double reference = 0;
  for (const double gain : {1.0, 0.5, 0.0, 1.0, 0.25, 1.0}) {
    set(gain);
    const Pcm pcm = output.Play(stream, three);
    // The first period moves to the new volume.
    EXPECT(LargestError(pcm, 1, {tone, tone}, gain) < kExact, "the volume is applied and restored exactly");
    const double rms = pcm.Rms(0);
    if (reference == 0) reference = rms;
    if (g_mutation == Mutation::kNone) std::printf("  volume %.2f: left RMS %.6f\n", gain, rms);
  }
  EXPECT(audio.GetSettings().mute.Set(true), "mute is set");
  output.Play(stream, three);
  const int muted_from = output.played;
  EXPECT(Silent(output.Play(stream, three)), "mute is silent");
  EXPECT(output.played - muted_from == int(three.size()), "a muted frame is consumed and gives its credit back");
  EXPECT(audio.GetSettings().mute.Set(false), "mute is cleared");
  EXPECT(LargestError(output.Play(stream, three), 1, {tone, tone}) < kExact, "the level returns after mute");
  for (int i = 0; i < 200; ++i) {
    if (LargestError(output.Play(stream, {MakeFrame(tone)}), 0, {tone}) >= kExact) {
      EXPECT(false, "the level does not drift over 200 repeats");
      break;
    }
  }
  audio.CloseStream(stream);
}

void Continuity(Output& output, rex::apu::IAudioSystem& audio, uint32_t max_frames) {
  const auto stream = output.Open();
  std::vector<Levels> levels;
  std::vector<Frame> frames;
  for (uint32_t i = 0; i < max_frames; ++i) {
    levels.push_back({0.1 * (i + 1), 0.8 - 0.1 * i, 0, 0, 0, 0});
    frames.push_back(MakeFrame(levels.back()));
  }
  int before = output.played;
  for (const Frame& frame : frames) EXPECT(output.Submit(stream, frame), "the queue takes its depth in frames");
  EXPECT(!output.Submit(stream, frames[0]), "a full queue refuses a frame and does not wait");
  EXPECT(LargestError(output.Pull(max_frames), 0, levels) < kExact, "frames play once each and in order");
  EXPECT(output.played - before == int(max_frames), "every played frame gives one credit back");

  const uint64_t underruns = audio.GetStats().underruns;
  before = output.played;
  EXPECT(Silent(output.Pull(5)), "an empty queue is silence, not old sound");
  EXPECT(audio.GetStats().underruns == underruns + 5 && output.played == before, "an underrun gives no credit back");
  EXPECT(LargestError(output.Play(stream, frames), 0, levels) < kExact, "sound returns whole after an underrun");

  const auto second = output.Open();
  const Levels a{0.3, 0, 0, 0, 0, 0}, b{0, 0.2, 0.1, 0, 0, 0}, sum{0.3, 0.2, 0.1, 0, 0, 0};
  EXPECT(output.Submit(stream, MakeFrame(a)) && output.Submit(second, MakeFrame(b)), "two streams queue");
  EXPECT(LargestError(output.Pull(1), 0, {sum}) < kExact, "two streams add up");
  audio.CloseStream(second);

  Frame bad = MakeFrame(a);
  bad[10] = std::numeric_limits<float>::quiet_NaN();
  Frame infinite = MakeFrame(a);
  infinite[kPeriod + 3] = std::numeric_limits<float>::infinity();
  const Pcm guarded = output.Play(stream, {bad, infinite, MakeFrame(a), MakeFrame(a), MakeFrame(a)});
  EXPECT(guarded.Finite(), "samples that are not finite never reach the output");
  EXPECT(LargestError(guarded, 3, {a, a}) < kExact, "the level returns after samples that are not finite");
  audio.CloseStream(stream);
}

void Restarts(Output& output, rex::apu::IAudioSystem& audio) {
  const Levels tone{0.5, 0.25, 0, 0, 0, 0};
  const Frame frame = MakeFrame(tone);
  bool steady = true, silent = true;
  for (int i = 0; i < 300; ++i) {
    const auto stream = output.Open();
    output.Submit(stream, frame);
    output.Submit(stream, frame);
    steady &= LargestError(output.Pull(1), 0, {tone}) < kExact;
    audio.CloseStream(stream);
    silent &= Silent(output.Pull(1));
  }
  EXPECT(steady, "300 reopened streams play at one level");
  EXPECT(silent, "a closed stream leaves nothing behind");
}

void DeviceLoss(Output& output, rex::apu::IAudioSystem& audio) {
  const auto stream = output.Open();
  const Levels tone{0.5, 0.25, 0, 0, 0, 0};
  const Frame frame = MakeFrame(tone);
  const int opens = Capture().opens;
  const int before = output.played;
  Capture().lost = true;
  int submitted = 0;
  const bool reopened = ssf2t::test::WaitUntil(
      [&] {
        if (output.Submit(stream, frame)) ++submitted;
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
        return Capture().opens.load() > opens;
      },
      std::chrono::seconds(10));
  EXPECT(reopened, "a lost device is opened again");
  EXPECT(output.played - before > 20, "credits keep coming back while there is no device");
  output.Pull(16);
  EXPECT(LargestError(output.Play(stream, {frame, frame}), 0, {tone, tone}) < kExact,
         "sound returns whole on the new device");
  audio.CloseStream(stream);
}

struct Session {
  explicit Session(const char* driver) : app("ssf2t_audio_output_tests", driver), started(app.Start()) {}
  ~Session() {
    if (started) (void)app.Shutdown();
  }
  ssf2t::test::AudioApp app;
  bool started;
};

int Finish(const char* mode, Session& session) {
  EXPECT(session.app.Shutdown() == 0, "the audio system stops with streams open");
  session.started = false;
  std::printf("%s: %d checks, %d failures\n", mode, g_checks, g_failures);
  return g_checks > 0 && g_failures == 0 ? 0 : 1;
}

int Device(uint32_t channels) {
  Capture().supported_channels = channels;
  Session session("capture");
  if (!session.started) return std::printf("setup failed: runtime modules\n"), 1;
  rex::apu::IAudioSystem& audio = session.app.audio();
  EXPECT(audio.GetOutputChannels() == channels, "the title is told the channels of the device");
  Output output(audio);
  std::printf("channels\n");
  Channels(output, audio, channels);
  std::printf("volume\n");
  Volume(output, audio);
  std::printf("continuity, restarts and device loss\n");
  Continuity(output, audio, audio.GetSettings().max_queued_frames.Get());
  Restarts(output, audio);
  DeviceLoss(output, audio);
  output.Open();
  return Finish(channels == 2 ? "stereo" : "surround", session);
}

// The real SDL3 driver on SDL's silent device, which takes any number of channels.
int Sdl3() {
  (void)rex::platform::SetEnvironmentValue("SDL_AUDIO_DRIVER", "dummy");
  Session session("sdl3");
  if (!session.started) return std::printf("setup failed: the sdl3 driver did not start\n"), 1;
  rex::apu::IAudioSystem& audio = session.app.audio();
  EXPECT(audio.GetOutputChannels() == kChannels, "an output that takes 6 channels keeps them");
  Output output(audio);
  const auto stream = output.Open();
  const Frame silence{};
  EXPECT(ssf2t::test::WaitUntil(
             [&] {
               output.Submit(stream, silence);
               std::this_thread::sleep_for(std::chrono::milliseconds(1));
               return output.played >= 100;
             },
             std::chrono::seconds(10)),
         "SDL's callback keeps playing frames");
  return Finish("sdl3", session);
}

int Mutations() {
  Capture().supported_channels = 2;
  Session session("capture");
  if (!session.started) return std::printf("setup failed: runtime modules\n"), 1;
  rex::apu::IAudioSystem& audio = session.app.audio();
  Output output(audio);
  int missed = 0;
  using Checks = std::set<std::string>;
  const auto with = [](Checks checks, const Checks& more) {
    checks.insert(more.begin(), more.end());
    return checks;
  };
  const Checks sequence{"frames play once each and in order", "sound returns whole after an underrun"};
  const Checks sides = with(sequence, {"front left", "front right", "left surround", "right surround",
                                       "an asymmetric 5.1 frame keeps every channel at its place and level",
                                       "the mirrored frame is the mirrored output", "two streams add up"});
  const Checks after_bad{"the level returns after samples that are not finite"};
  const Checks level = with(with(sides, after_bad), {"center", "a full-scale frame stays in range"});
  // The center plays alike on both sides, a stereo output has no LFE, and a repeated period only shows where the periods
  // differ.
  const struct {
    Mutation mutation;
    const char* name;
    Checks caught;
  } mutations[] = {
      {Mutation::kNone, "unchanged output", {}},
      {Mutation::kSwapSides, "left and right swapped", with(sides, after_bad)},
      {Mutation::kNoFold, "no stereo fold (+4.65 dB)", level},
      {Mutation::kExtraGain, "1% louder", level},
      {Mutation::kRepeatPeriod, "a period played twice", sequence},
      {Mutation::kLosePeriod, "a period lost", with(sides, {"center"})},
      {Mutation::kNotFinite, "a NaN sample",
       with(sides, {"center", "LFE", "a full-scale frame stays in range", "an empty queue is silence, not old sound",
                    "samples that are not finite never reach the output"})},
      {Mutation::kCopyLeft, "left copied to the right", with(sides, after_bad)},
  };
  for (const auto& [mutation, name, caught] : mutations) {
    g_mutation = mutation;
    g_checks = g_failures = 0;
    g_failed.clear();
    Channels(output, audio, 2);
    Continuity(output, audio, audio.GetSettings().max_queued_frames.Get());
    const bool right = g_failed == caught;
    std::printf("%s: %d of %d checks fail%s\n", name, g_failures, g_checks, right ? "" : " - WRONG");
    for (const std::string& check : g_failed) {
      if (!right && !caught.count(check)) std::printf("  not expected: %s\n", check.c_str());
    }
    for (const std::string& check : caught) {
      if (!g_failed.count(check)) std::printf("  not caught: %s\n", check.c_str());
    }
    missed += !right;
  }
  g_mutation = Mutation::kNone;
  g_checks = 1;
  g_failures = missed;
  return Finish("mutations", session);
}

}  // namespace

int main(int argc, char** argv) {
#if defined(_WIN32)
  SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX);
#endif
  std::setvbuf(stdout, nullptr, _IONBF, 0);
  const std::string mode = argc == 2 ? argv[1] : "";
  if (mode == "stereo") return Device(2);
  if (mode == "surround") return Device(6);
  if (mode == "sdl3") return Sdl3();
  if (mode == "mutations") return Mutations();
  std::printf("usage: %s stereo|surround|sdl3|mutations\n", argv[0]);
  return 2;
}
