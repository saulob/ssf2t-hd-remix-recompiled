#pragma once

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <numeric>
#include <span>
#include <string>
#include <thread>
#include <vector>

#include <rex/app_info.h>
#include <rex/apu/audio_driver.h>
#include <rex/apu/audio_system.h>
#include <rex/driver.h>
#include <rex/driver_context.h>
#include <rex/driver_module.h>
#include <rex/driver_registration.h>
#include <rex/hid/input_system.h>
#include <rex/module.h>

#include "title_runtime_support.h"

namespace ssf2t::test {

// Interleaved samples as the output device receives them.
struct Pcm {
  uint32_t channels = 2;
  std::vector<float> samples;

  size_t frames() const { return samples.size() / channels; }
  float at(size_t frame, uint32_t channel) const { return samples[frame * channels + channel]; }

  double Energy(uint32_t channel) const {
    double sum = 0;
    for (size_t i = channel; i < samples.size(); i += channels) sum += double(samples[i]) * samples[i];
    return sum;
  }
  double Rms(uint32_t channel) const { return frames() ? std::sqrt(Energy(channel) / double(frames())) : 0.0; }
  double Peak() const {
    double peak = 0;
    for (const float sample : samples) peak = std::max(peak, std::fabs(double(sample)));
    return peak;
  }
  bool Finite() const {
    return std::all_of(samples.begin(), samples.end(), [](float sample) { return std::isfinite(sample); });
  }
  size_t Clipped() const {
    return size_t(std::count_if(samples.begin(), samples.end(), [](float s) { return std::fabs(s) >= 1.0f; }));
  }
};

inline double Decibels(double energy, double reference) { return 10.0 * std::log10(energy / reference); }

// One side of a recording, from the first to the last sample that is heard.
inline std::vector<float> Sounding(const Pcm& pcm, uint32_t channel) {
  std::vector<float> side(pcm.frames());
  for (size_t i = 0; i < side.size(); ++i) side[i] = pcm.at(i, channel);
  const auto heard = [](float sample) { return std::fabs(sample) >= 1e-4f; };
  side.erase(std::find_if(side.rbegin(), side.rend(), heard).base(), side.end());
  side.erase(side.begin(), std::find_if(side.begin(), side.end(), heard));
  return side;
}

// The gain `sound` has on each side of a stereo recording, wherever it starts and whatever else plays with it: the
// least-squares fit at the position that matches best.
inline std::array<double, 2> Contribution(const Pcm& mix, const std::vector<float>& sound) {
  if (sound.empty() || mix.channels != 2 || mix.frames() < sound.size()) return {};
  std::vector<float> sum(mix.frames());
  for (size_t i = 0; i < sum.size(); ++i) sum[i] = mix.at(i, 0) + mix.at(i, 1);
  const auto match = [&](size_t at, size_t from, size_t count) {
    std::array<float, 8> lanes{};
    for (size_t i = from; i + lanes.size() <= from + count; i += lanes.size()) {
      for (size_t lane = 0; lane < lanes.size(); ++lane) lanes[lane] += sum[at + i + lane] * sound[i + lane];
    }
    return std::accumulate(lanes.begin(), lanes.end(), 0.0f);
  };
  const auto best = [&](size_t first, size_t last, size_t from, size_t count) {
    size_t found = first;
    float highest = match(first, from, count);
    for (size_t at = first + 1; at <= last; ++at) {
      if (const float value = match(at, from, count); value > highest) highest = value, found = at;
    }
    return found;
  };

  constexpr size_t kProbe = 8192, kAround = 512;
  const size_t probe = std::min(kProbe, sound.size()), last = sum.size() - sound.size();
  size_t loudest = 0;
  double most = -1;
  for (size_t from = 0; from + probe <= sound.size(); from += 256) {
    double energy = 0;
    for (size_t i = from; i < from + probe; ++i) energy += double(sound[i]) * sound[i];
    if (energy > most) most = energy, loudest = from;
  }
  size_t at = best(0, last, loudest, probe);
  if (probe < sound.size()) at = best(at > kAround ? at - kAround : 0, std::min(last, at + kAround), 0, sound.size());

  std::array<double, 2> gains{};
  double energy = 0;
  for (size_t i = 0; i < sound.size(); ++i) {
    energy += double(sound[i]) * sound[i];
    for (uint32_t side = 0; side < 2; ++side) gains[side] += double(mix.at(at + i, side)) * sound[i];
  }
  for (double& gain : gains) gain /= energy;
  return gains;
}

// An output device in memory. Nothing pulls from it until the test does, so no sound card is opened.
class CaptureDevice {
 public:
  std::atomic<uint32_t> supported_channels{2};
  std::atomic<bool> lost{false};
  std::atomic<int> opens{0};

  Pcm Pull(size_t periods) {
    std::lock_guard lock(mutex_);
    Pcm pcm;
    pcm.channels = channels_;
    if (!fill_) return pcm;
    pcm.samples.assign(periods * rex::apu::kAudioChannelSamples * channels_, 0.0f);
    fill_(std::span<float>(pcm.samples), channels_);
    return pcm;
  }

  uint32_t Open(uint32_t channels, rex::apu::AudioFill fill) {
    std::lock_guard lock(mutex_);
    fill_ = std::move(fill);
    channels_ = std::min(channels, supported_channels.load());
    lost = false;
    ++opens;
    return channels_;
  }
  void Close() {
    std::lock_guard lock(mutex_);
    fill_ = nullptr;
  }

 private:
  std::mutex mutex_;
  rex::apu::AudioFill fill_;
  uint32_t channels_ = 2;
};

inline CaptureDevice& Capture() {
  static CaptureDevice device;
  return device;
}

class CaptureDriver final : public rex::apu::IAudioDriver {
 public:
  std::string_view GetName() const override { return "capture"; }
  rex::Result<void> Initialize(rex::IDriverContext&) override { return rex::Ok(); }
  void Shutdown() override { Capture().Close(); }
  rex::Result<rex::u32> OpenDevice(rex::u32 channels, rex::apu::AudioFill fill) override {
    return Capture().Open(channels, std::move(fill));
  }
  void CloseDevice() override { Capture().Close(); }
  bool IsDeviceLost() const override { return Capture().lost; }
};

inline std::unique_ptr<rex::IDriver> CreateCaptureDriver() { return std::make_unique<CaptureDriver>(); }

class CaptureProvider final : public rex::Module, public rex::IDriverModule {
 public:
  REX_MODULE_NAME("capture")
  REX_SERVES(rex::IDriverModule)

  std::span<const rex::DriverRegistration> GetDrivers() const override { return kDrivers; }

 private:
  static constexpr std::array<rex::DriverRegistration, 1> kDrivers = {
      rex::DriverRegistration{rex::DriverType::kAudio, "capture", {}, &CreateCaptureDriver}};
};

// The runtime's real audio system on the named driver, without a window, graphics or controllers.
class AudioApp final : public HeadlessApp {
 public:
  AudioApp(const char* name, std::string driver) : HeadlessApp(name), driver_(std::move(driver)) {}

  rex::apu::IAudioSystem& audio() { return GetAudio(); }

 protected:
  rex::AppSysRequirements GetRequirements() const override {
    rex::AppSysRequirements needs;
    needs.audio = true;
    return needs;
  }
  rex::Result<void> OnConfigure(rex::SettingsRegistry&) override {
    REX_TRY_VOID(GetInput().GetSettings().drivers.SetText(rex::SettingLayer::kTitle, "none"));
    return GetAudio().GetSettings().driver.SetText(rex::SettingLayer::kTitle, driver_);
  }
  void OnRegisterModules(std::vector<rex::IModule*>& modules) override {
    App::OnRegisterModules(modules);
    modules.push_back(&provider_);
  }

 private:
  std::string driver_;
  CaptureProvider provider_;
};

inline bool WaitUntil(const std::function<bool()>& done, std::chrono::milliseconds limit) {
  const auto end = std::chrono::steady_clock::now() + limit;
  while (!done()) {
    if (std::chrono::steady_clock::now() >= end) return done();
    std::this_thread::yield();
  }
  return true;
}

// Plays the device as fast as the title fills it, one period at a time, and records on request.
class CapturePump {
 public:
  static constexpr uint32_t kReadyFrames = 4;

  explicit CapturePump(rex::apu::IAudioSystem& audio) : audio_(audio), thread_([this] { Run(); }) {}
  ~CapturePump() {
    stop_ = true;
    thread_.join();
  }

  // Records from now until `done` accepts what came, or for `limit` periods.
  void Start(size_t limit, std::function<bool(const Pcm& all, const Pcm& last)> done = {}) {
    std::lock_guard lock(mutex_);
    recorded_ = {};
    done_ = std::move(done);
    left_ = limit;
  }
  Pcm Wait() {
    std::unique_lock lock(mutex_);
    if (!finished_.wait_for(lock, std::chrono::seconds(20), [this] { return left_ == 0; })) ++stalls_;
    left_ = 0;
    return std::move(recorded_);
  }
  Pcm Stop() {
    std::lock_guard lock(mutex_);
    left_ = 0;
    return std::move(recorded_);
  }

  void SetPaused(bool paused) {
    std::lock_guard lock(pull_mutex_);
    paused_ = paused;
  }

  // Times the title left the device waiting for two seconds or a recording did not end.
  int stalls() const { return stalls_; }
  uint64_t periods() const { return periods_; }

 private:
  void Run() {
    while (!stop_) {
      if (paused_ || audio_.GetStats().open_streams == 0) {
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
        continue;
      }
      const bool ready = WaitUntil(
          [this] {
            const rex::apu::AudioStats stats = audio_.GetStats();
            return stop_ || paused_ || stats.open_streams == 0 || stats.queued_frames >= kReadyFrames;
          },
          std::chrono::seconds(2));
      Pcm pcm;
      {
        std::lock_guard lock(pull_mutex_);
        if (stop_ || paused_ || audio_.GetStats().open_streams == 0) continue;
        pcm = Capture().Pull(1);
      }
      if (!ready) ++stalls_;
      ++periods_;
      std::lock_guard lock(mutex_);
      if (left_ == 0) continue;
      recorded_.channels = pcm.channels;
      recorded_.samples.insert(recorded_.samples.end(), pcm.samples.begin(), pcm.samples.end());
      if (--left_ == 0 || (done_ && done_(recorded_, pcm))) {
        left_ = 0;
        finished_.notify_all();
      }
    }
  }

  rex::apu::IAudioSystem& audio_;
  std::mutex mutex_;
  std::mutex pull_mutex_;
  std::condition_variable finished_;
  std::function<bool(const Pcm&, const Pcm&)> done_;
  Pcm recorded_;
  size_t left_ = 0;
  std::atomic<int> stalls_{0};
  std::atomic<uint64_t> periods_{0};
  std::atomic<bool> paused_{false};
  std::atomic<bool> stop_{false};
  std::thread thread_;
};

}  // namespace ssf2t::test
