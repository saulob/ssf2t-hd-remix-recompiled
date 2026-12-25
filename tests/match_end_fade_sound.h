#pragma once

// The game's sounds as tones served from memory, and what the output device heard of them.

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <map>
#include <numbers>
#include <string>
#include <unordered_map>
#include <vector>

#include <rex/ppc/hook.h>

#include "capture_audio.h"
#include "guest_memory.h"
#include "updater/third_party/miniz/miniz.h"

namespace ssf2t::test::sound {

// The game's archive in memory: a tone per sound and per music, or the user's own files.
class Archive {
 public:
  bool Open(const std::filesystem::path& file) {
    in_.open(file, std::ios::binary);
    uint32_t header[2]{};
    in_.read(reinterpret_cast<char*>(header), sizeof header);
    if (!in_ || std::memcmp(header, "30GF", 4) != 0 || header[1] > 1u << 20) return false;
    entries_.resize(header[1]);
    in_.seekg(0x800);
    in_.read(reinterpret_cast<char*>(entries_.data()), std::streamsize(entries_.size() * sizeof(Entry)));
    return static_cast<bool>(in_);
  }

  bool real_music = false;
  bool real_effects = false;
  int real_served = 0;
  int music_hz = 2250;  // of the next music that is loaded
  uint32_t music_seconds = 60;

  // Every tone has whole cycles in a period of 256 samples, so one never shows up in the level of another.
  static constexpr uint32_t kRate = 48000;
  static constexpr int EffectHz(uint32_t sound) { return sound & 1 ? 3000 : 1500; }
  int (*effect_hz)(uint32_t sound) = EffectHz;

  std::vector<uint8_t> Read(std::string path) {
    std::ranges::replace(path, '\\', '/');
    int sound = -1;
    const bool effect = std::sscanf(path.c_str(), "sound/SFX_%x", &sound) == 1;
    if (effect && !real_effects) return MakeTone(effect_hz(uint32_t(sound)), kRate / 10);
    if (effect || real_music) {
      std::vector<uint8_t> file = ReadReal(path);
      real_served += !file.empty();
      if (!file.empty()) return file;
    }
    return effect ? MakeTone(effect_hz(uint32_t(sound)), kRate / 10) : MakeTone(music_hz, kRate * music_seconds);
  }

 private:
  struct Entry {
    uint32_t key, offset, size, flags;
  };

  static const std::vector<uint8_t>& MakeTone(int hz, uint32_t samples) {
    static std::map<std::pair<int, uint32_t>, std::vector<uint8_t>> tones;
    std::vector<uint8_t>& file = tones[{hz, samples}];
    if (!file.empty()) return file;
    file.reserve(46 + samples * 2);
    const auto word = [&file](uint32_t value, int bytes) {
      for (int i = 0; i < bytes; ++i) file.push_back(uint8_t(value >> 8 * i));
    };
    const auto text = [&file](const char* id) { file.insert(file.end(), id, id + 4); };
    text("RIFF"), word(38 + samples * 2, 4), text("WAVE");
    text("fmt "), word(18, 4), word(1, 2), word(1, 2), word(kRate, 4), word(kRate * 2, 4), word(2, 2), word(16, 2);
    word(0, 2), text("data"), word(samples * 2, 4);
    const double step = 2.0 * std::numbers::pi * hz / kRate;
    for (uint32_t i = 0; i < samples; ++i) word(uint32_t(int32_t(std::lround(8000.0 * std::sin(step * i)))), 2);
    return file;
  }

  std::vector<uint8_t> ReadReal(std::string path) {
    std::ranges::transform(path, path.begin(), [](unsigned char c) { return char(std::toupper(c)); });
    const auto key = uint32_t(mz_crc32(MZ_CRC32_INIT, reinterpret_cast<const uint8_t*>(path.data()), path.size()));
    const auto entry = std::ranges::find(entries_, key, &Entry::key);
    if (entry == entries_.end()) return {};
    std::vector<uint8_t> packed(entry->size);
    in_.clear();
    in_.seekg(entry->offset);
    in_.read(reinterpret_cast<char*>(packed.data()), std::streamsize(packed.size()));
    std::vector<uint8_t> file(size_t(32) << 20);
    auto size = mz_ulong(file.size());
    if (!in_ || mz_uncompress(file.data(), &size, packed.data(), mz_ulong(packed.size())) != MZ_OK) return {};
    file.resize(size);
    return file;
  }

  std::ifstream in_;
  std::vector<Entry> entries_;
};

inline Archive g_archive;
inline std::unordered_map<uint32_t, std::vector<uint8_t>> g_open_files;

inline void ServeOpen(PPCContext& ctx, uint8_t* base) {
  const uint32_t file = ctx.r3.u32;
  std::vector<uint8_t>& bytes = g_open_files[file];
  bytes = g_archive.Read(reinterpret_cast<const char*>(base + ctx.r4.u32));
  std::memset(base + file, 0, 28);
  ssf2t::StoreBE32(base, file + 8, uint32_t(bytes.size()));
  ctx.r3.u64 = 1;
}
inline void ServeRead(PPCContext& ctx, uint8_t* base) {
  const std::vector<uint8_t>& bytes = g_open_files[ctx.r3.u32];
  const size_t size = std::min<size_t>(ctx.r5.u32, bytes.size());
  std::memcpy(ssf2t::GuestHost(base, ctx.r4.u32), bytes.data(), size);
  ctx.r3.u64 = size;
}
inline void ServeClose(PPCContext& ctx) { g_open_files.erase(ctx.r3.u32); }

inline constexpr double kRate = Archive::kRate;
inline constexpr size_t kWindow = rex::apu::kAudioChannelSamples;
inline constexpr double kWindowSeconds = double(kWindow) / kRate;

// The level of a tone in every period, on the left unless another channel is given.
inline std::vector<double> Levels(const Pcm& pcm, int hz, size_t from = 0, uint32_t channel = 0) {
  std::vector<double> levels;
  for (size_t start = from; start + kWindow <= pcm.frames(); start += kWindow) {
    double sine = 0, cosine = 0;
    for (size_t i = 0; i < kWindow; ++i) {
      const double angle = 2.0 * std::numbers::pi * hz * double(i) / kRate, sample = pcm.at(start + i, channel);
      sine += sample * std::sin(angle), cosine += sample * std::cos(angle);
    }
    levels.push_back(2.0 * std::hypot(sine, cosine) / double(kWindow));
  }
  return levels;
}

inline double Median(std::vector<double> values) {
  if (values.empty()) return 0;
  std::ranges::nth_element(values, values.begin() + std::ptrdiff_t(values.size() / 2));
  return values[values.size() / 2];
}
inline double Highest(const std::vector<double>& values) { return values.empty() ? 0 : *std::ranges::max_element(values); }

inline double FadeAt(double seconds) {
  const double left = 1.0 - std::clamp(seconds / 1.5, 0.0, 1.0);
  return left * left;
}

struct Fit {
  double error = 1e9;  // the furthest the gains are from the curve
  double delay = 0;    // of the device
};

// The device plays a few periods later than the game asks, by how much depends on its queue.
inline Fit CurveError(const std::vector<double>& gains, double from) {
  Fit best;
  for (double tried = -0.02; tried <= 0.12; tried += 0.002) {
    double worst = 0;
    for (size_t i = 0; i < gains.size(); ++i) {
      worst = std::max(worst, std::fabs(gains[i] - FadeAt(double(i) * kWindowSeconds - from - tried)));
    }
    if (worst < best.error) best = {worst, tried};
  }
  return best;
}

inline std::vector<double> Gains(const std::vector<double>& levels, double full) {
  std::vector<double> gains(levels.size());
  std::ranges::transform(levels, gains.begin(), [full](double level) { return level / full; });
  return gains;
}

// The largest step no tone of this pitch makes by itself, from the second difference of its samples.
inline double LargestBreak(const Pcm& pcm, int hz, size_t from) {
  const double turn = 2.0 * std::cos(2.0 * std::numbers::pi * hz / kRate);
  double largest = 0;
  for (size_t i = std::max<size_t>(from, 1); i + 1 < pcm.frames(); ++i) {
    largest = std::max(largest, std::fabs(double(pcm.at(i + 1, 0)) - turn * pcm.at(i, 0) + pcm.at(i - 1, 0)));
  }
  return largest;
}

}  // namespace ssf2t::test::sound
