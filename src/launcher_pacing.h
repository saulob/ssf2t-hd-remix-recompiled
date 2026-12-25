#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <optional>
#include <string>
#include <string_view>

namespace ssf2t {

inline constexpr int64_t kNsPerSecond = 1'000'000'000;
inline constexpr int64_t kNsPerMs = 1'000'000;

enum class LoopState { kActive, kBusy, kIdle, kUnfocused, kSuspended };
inline constexpr size_t kLoopStateCount = 5;

inline const char* LoopStateName(LoopState state) {
  constexpr const char* kNames[] = {"active", "busy", "idle", "unfocused", "minimized"};
  return kNames[size_t(state)];
}

// Frames per second of each state; 0 draws nothing.
inline constexpr int TargetHz(LoopState state) {
  constexpr int kHz[] = {60, 30, 15, 5, 0};
  return kHz[size_t(state)];
}

struct LoopInputs {
  bool visible = true;  // not minimized, hidden or fully covered
  bool focused = true;
  bool busy = false;  // an operation shows its progress
};

struct FrameWait {
  bool draw = false;
  int64_t wait_ns = 0;
};

// When the launcher draws, on a monotonic clock. The display's refresh rate has no say in it.
class LauncherPacer {
 public:
  static constexpr int64_t kIdleAfterNs = 3 * kNsPerSecond;
  // The longest wait while nothing is drawn: the launcher's operations are still served.
  static constexpr int64_t kSuspendedWaitNs = 100 * kNsPerMs;
  // A deadline this close is met now, so a display that already paced the frame adds no second wait.
  static constexpr int64_t kSlackNs = kNsPerMs;

  void Interaction(int64_t now) { interacted_at_ = now; }
  void Refresh() { refresh_ = true; }
  void FocusLost() { interacted_at_.reset(); }

  LoopState StateFor(const LoopInputs& inputs, int64_t now) const {
    if (!inputs.visible) {
      return LoopState::kSuspended;
    }
    if (interacted_at_ && now - *interacted_at_ < kIdleAfterNs) {
      return LoopState::kActive;
    }
    if (!inputs.focused) {
      return LoopState::kUnfocused;
    }
    return inputs.busy ? LoopState::kBusy : LoopState::kIdle;
  }

  FrameWait Next(const LoopInputs& inputs, int64_t now) {
    state_ = StateFor(inputs, now);
    if (state_ == LoopState::kSuspended) {
      refresh_ = true;
      return {false, kSuspendedWaitNs};
    }
    const int64_t interval = kNsPerSecond / TargetHz(state_);
    const int64_t least = kNsPerSecond / TargetHz(LoopState::kActive);
    const int64_t due = slot_ ? *slot_ + (refresh_ ? least : interval) : now;
    const int64_t early = due - now;
    if (early > kSlackNs && early <= interval + kSlackNs) {
      return {false, early};
    }
    refresh_ = false;
    slot_ = early <= kSlackNs && -early < interval ? due : now;
    return {true, 0};
  }

  LoopState state() const { return state_; }

 private:
  std::optional<int64_t> slot_;  // when the last frame was due
  std::optional<int64_t> interacted_at_;
  LoopState state_ = LoopState::kIdle;
  bool refresh_ = true;
};

// Tells a mouse that moved from an event that repeats its position.
class PointerMotion {
 public:
  bool Moved(float x, float y) {
    const bool moved = !known_ || x != x_ || y != y_;
    known_ = true;
    x_ = x;
    y_ = y;
    return moved;
  }

 private:
  bool known_ = false;
  float x_ = 0.0f;
  float y_ = 0.0f;
};

// Which controller input is the player's. A stick that rests off centre, or a button that sticks, is not.
class ControllerActivity {
 public:
  static constexpr size_t kSticks = 4;
  static constexpr float kEngage = 0.35f;
  static constexpr float kRelease = 0.20f;
  static constexpr int64_t kHoldNs = 10 * kNsPerSecond;

  bool Note(uint32_t buttons, const std::array<float, kSticks>& sticks, int64_t now) {
    uint32_t held = buttons << kSticks;
    for (size_t i = 0; i < kSticks; ++i) {
      const bool engaged = (held_ & (1u << i)) != 0;
      if (sticks[i] >= (engaged ? kRelease : kEngage)) {
        held |= 1u << i;
      }
    }
    if (held != held_) {
      held_ = held;
      changed_at_ = now;
      return true;
    }
    return held != 0 && now - changed_at_ < kHoldNs;
  }

 private:
  uint32_t held_ = 0;
  int64_t changed_at_ = 0;
};

struct FrameTimes {
  int64_t build_ns = 0;
  int64_t present_ns = 0;  // drawing and presenting
};

struct LoopTotals {
  int64_t elapsed_ns = 0;
  int64_t frames = 0;
  int64_t build_ns = 0;
  int64_t present_ns = 0;
  int64_t wait_ns = 0;
  int64_t wakeups = 0;
  int64_t cpu_ns = 0;

  double Fps() const { return elapsed_ns > 0 ? double(frames) * double(kNsPerSecond) / double(elapsed_ns) : 0.0; }
  // Against drawing at the active rate all along.
  int64_t FramesAvoided() const {
    return std::max<int64_t>(0, elapsed_ns / (kNsPerSecond / TargetHz(LoopState::kActive)) - frames);
  }
};

// Adds up what the loop did in each state. A state is reported once, after it has lasted long enough to mean something.
class LoopMonitor {
 public:
  static constexpr int64_t kReportNs = 5 * kNsPerSecond;

  // Call once per turn of the loop; `cpu` is the thread's processor time so far, -1 when unknown.
  std::optional<LoopState> Turn(LoopState state, int64_t now, int64_t cpu) {
    if (turned_at_) {
      LoopTotals& totals = totals_[size_t(state_)];
      totals.elapsed_ns += std::max<int64_t>(0, now - *turned_at_);
      if (cpu >= 0 && cpu_ >= 0) {
        totals.cpu_ns += cpu - cpu_;
      }
    }
    turned_at_ = now;
    cpu_ = cpu;
    state_ = state;
    for (size_t i = 0; i < kLoopStateCount; ++i) {
      if (!reported_[i] && totals_[i].elapsed_ns >= kReportNs) {
        reported_[i] = true;
        return LoopState(i);
      }
    }
    return std::nullopt;
  }

  void Drawn(const FrameTimes& times) {
    LoopTotals& totals = totals_[size_t(state_)];
    ++totals.frames;
    totals.build_ns += times.build_ns;
    totals.present_ns += times.present_ns;
  }

  void Waited(int64_t ns) {
    LoopTotals& totals = totals_[size_t(state_)];
    ++totals.wakeups;
    totals.wait_ns += ns;
  }

  const LoopTotals& totals(LoopState state) const { return totals_[size_t(state)]; }

 private:
  std::array<LoopTotals, kLoopStateCount> totals_{};
  std::array<bool, kLoopStateCount> reported_{};
  std::optional<int64_t> turned_at_;
  int64_t cpu_ = -1;
  LoopState state_ = LoopState::kIdle;
};

inline std::string LoopTotalsLine(LoopState state, const LoopTotals& totals) {
  const double frames = double(std::max<int64_t>(1, totals.frames));
  char line[320];
  std::snprintf(line, sizeof line,
                "Launcher loop: %s, target %d FPS, %.1f FPS measured over %.1f s, %lld frames drawn, %lld avoided, "
                "build %.2f ms, present %.2f ms, waited %.1f s in %lld waits, thread CPU %.2f s",
                LoopStateName(state), TargetHz(state), totals.Fps(), double(totals.elapsed_ns) / double(kNsPerSecond),
                static_cast<long long>(totals.frames), static_cast<long long>(totals.FramesAvoided()),
                double(totals.build_ns) / frames / double(kNsPerMs),
                double(totals.present_ns) / frames / double(kNsPerMs),
                double(totals.wait_ns) / double(kNsPerSecond), static_cast<long long>(totals.wakeups),
                double(totals.cpu_ns) / double(kNsPerSecond));
  return line;
}

}  // namespace ssf2t
