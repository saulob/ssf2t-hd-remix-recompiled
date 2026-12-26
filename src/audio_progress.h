#pragma once

#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <string>

#include "crash_text.h"

namespace ssf2t {

inline constexpr int64_t kAudioStallMs = 2000;
inline constexpr int64_t kFramesPausedMs = 500;
inline constexpr int kMostAudioStallsLogged = 4;

inline int64_t AudioClockMs() {
  return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
}

// How far the game's mixer is. Its threads write it, and the frame, the log and the crash report read it without a lock.
struct AudioProgress {
  std::atomic<uint64_t> passes{0};
  std::atomic<int64_t> last_pass_ms{0};
  std::atomic<int> waiting{0};  // threads that wait for the other one at the end of a pass

  void Pass(int64_t now_ms) {
    last_pass_ms.store(now_ms, std::memory_order_relaxed);
    passes.fetch_add(1, std::memory_order_release);
  }
};
inline AudioProgress g_audio_progress;

inline void WriteAudioProgress(CrashWriter& writer, const AudioProgress& progress, int64_t now_ms) {
  const uint64_t passes = progress.passes.load(std::memory_order_acquire);
  if (passes == 0) return;
  const int64_t ago = now_ms - progress.last_pass_ms.load(std::memory_order_relaxed);
  writer.Dec(passes);
  writer.Text(" passes, last ");
  writer.Dec(uint64_t(ago > 0 ? ago : 0));
  writer.Text(" ms ago, ");
  writer.Dec(uint64_t(progress.waiting.load(std::memory_order_relaxed)));
  writer.Text(" waiting");
}

// Notices a mixer that stands still while the game goes on. One thread calls it with every frame.
class AudioWatch {
 public:
  // A line for the log, or nothing.
  std::string Frame(const AudioProgress& progress, int64_t now_ms) {
    if (now_ms - last_frame_ms_ > kFramesPausedMs) frames_since_ms_ = now_ms;
    last_frame_ms_ = now_ms;
    const uint64_t passes = progress.passes.load(std::memory_order_acquire);
    if (passes == 0) return {};
    const int64_t last_pass_ms = progress.last_pass_ms.load(std::memory_order_relaxed);
    if (stalled_) {
      if (passes == stalled_at_) return {};
      stalled_ = false;
      return logged_ <= kMostAudioStallsLogged ? "Audio engine: goes on after " + Seconds(last_pass_ms - stalled_since_ms_) : "";
    }
    const int64_t since = last_pass_ms > frames_since_ms_ ? last_pass_ms : frames_since_ms_;
    if (now_ms - since < kAudioStallMs) return {};
    stalled_ = true;
    stalled_at_ = passes;
    stalled_since_ms_ = last_pass_ms;
    if (++logged_ > kMostAudioStallsLogged) return {};
    char state[96];
    CrashWriter writer(state, sizeof(state));
    WriteAudioProgress(writer, progress, now_ms);
    writer.Finish();
    return std::string("Audio engine: stands still while the game goes on, ") + state;
  }

 private:
  static std::string Seconds(int64_t ms) {
    char text[32];
    std::snprintf(text, sizeof(text), "%.1f s", double(ms) / 1000);
    return text;
  }

  int64_t last_frame_ms_ = 0, frames_since_ms_ = 0, stalled_since_ms_ = 0;
  uint64_t stalled_at_ = 0;
  int logged_ = 0;
  bool stalled_ = false;
};

}  // namespace ssf2t
