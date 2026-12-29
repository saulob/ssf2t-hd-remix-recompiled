#pragma once

#include <algorithm>
#include <cstdint>
#include <functional>
#include <utility>

#include "launcher_pacing.h"

namespace ssf2t {

// The launcher's pages and the operations behind them, whatever draws them.
class LauncherView {
 public:
  virtual ~LauncherView() = default;

  virtual bool open() const = 0;
  virtual void RequestClose() = 0;
  // Installs, downloads, the network and settings to save. Also called while nothing is drawn.
  virtual void Tick() = 0;
  // An operation shows its progress.
  virtual bool Busy() const = 0;
  // Feeds the controllers to ImGui. True when the player used one.
  virtual bool PollController(int64_t now) = 0;
  // A controller is connected and has to be read between frames.
  virtual bool ControllerConnected() const = 0;
  // The controller navigates also while another window has the focus.
  virtual bool ControllerInBackground() const { return false; }
  // Inside an ImGui frame.
  virtual void Draw() = 0;
};

struct LoopEvents {
  bool close = false;
  bool interaction = false;  // the player did something: draw at the active rate
  bool refresh = false;      // what is on screen is out of date
  bool focus_lost = false;
};

// The window the loop runs on; the tests script it.
class LauncherPlatform {
 public:
  virtual ~LauncherPlatform() = default;

  virtual int64_t Now() = 0;
  virtual int64_t ThreadCpu() = 0;  // -1 when unknown
  virtual LoopEvents TakeEvents() = 0;
  virtual LoopInputs Window() = 0;
  // Returns early for a new event, which stays queued.
  virtual void Wait(int64_t ns) = 0;
  virtual FrameTimes Draw(LauncherView& view) = 0;
};

class LauncherLoop {
 public:
  static constexpr int64_t kTickNs = 100 * kNsPerMs;
  static constexpr int64_t kControllerNs = 16 * kNsPerMs;

  using Report = std::function<void(LoopState, const LoopTotals&)>;

  LauncherLoop(LauncherPlatform& platform, LauncherView& view, Report report)
      : platform_(platform), view_(view), report_(std::move(report)) {}

  void Run() {
    while (Turn()) {
    }
  }

  // Handles what arrived, then draws one frame or waits. False once the launcher has closed.
  bool Turn() {
    const LoopEvents events = platform_.TakeEvents();
    const int64_t now = platform_.Now();
    if (events.focus_lost) pacer_.FocusLost();
    if (events.interaction) pacer_.Interaction(now);
    if (events.refresh || events.interaction) pacer_.Refresh();
    if (events.close) view_.RequestClose();
    if (view_.PollController(now)) {
      pacer_.Interaction(now);
    }
    if (!ticked_ || now - ticked_at_ >= kTickNs) {
      ticked_ = true;
      ticked_at_ = now;
      view_.Tick();
    }
    if (!view_.open()) {
      return false;
    }
    const LoopInputs inputs = Inputs();
    const FrameWait next = pacer_.Next(inputs, now);
    NoteTurn(now);
    if (next.draw) {
      monitor_.Drawn(platform_.Draw(view_));
      return view_.open();
    }
    int64_t wait = std::min(next.wait_ns, ticked_at_ + kTickNs - now);
    if (inputs.visible && (inputs.focused || view_.ControllerInBackground()) && view_.ControllerConnected()) {
      wait = std::min(wait, kControllerNs);
    }
    platform_.Wait(wait);
    monitor_.Waited(platform_.Now() - now);
    return true;
  }

  // While the window system holds the thread, as during a resize.
  void DrawNow() {
    const int64_t now = platform_.Now();
    pacer_.Interaction(now);
    if (view_.open() && pacer_.Next(Inputs(), now).draw) {
      NoteTurn(now);
      monitor_.Drawn(platform_.Draw(view_));
    }
  }

  const LoopMonitor& monitor() const { return monitor_; }
  LoopState state() const { return pacer_.state(); }

 private:
  LoopInputs Inputs() {
    LoopInputs inputs = platform_.Window();
    inputs.busy = view_.Busy();
    return inputs;
  }

  void NoteTurn(int64_t now) {
    if (const auto due = monitor_.Turn(pacer_.state(), now, platform_.ThreadCpu()); due && report_) {
      report_(*due, monitor_.totals(*due));
    }
  }

  LauncherPlatform& platform_;
  LauncherView& view_;
  Report report_;
  LauncherPacer pacer_;
  LoopMonitor monitor_;
  bool ticked_ = false;
  int64_t ticked_at_ = 0;
};

}  // namespace ssf2t
