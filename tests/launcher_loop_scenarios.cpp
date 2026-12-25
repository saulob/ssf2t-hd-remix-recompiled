// The launcher's loop under a clock the scenarios drive: how often it draws, waits and serves its operations, and how
// soon it answers. No window and no real time.

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <functional>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include <SDL3/SDL_events.h>

#include "launcher_events.h"
#include "launcher_loop.h"
#include "launcher_scenarios.h"

namespace ssf2t::test {
namespace {

using launcher_scenarios::Result;

constexpr int64_t kSecond = kNsPerSecond;
constexpr int64_t kMs = kNsPerMs;
constexpr int64_t kDrawCost = kMs / 2;
constexpr int64_t kShortestWait = kMs / 20;
constexpr int64_t kFrame = kSecond / 60;
constexpr int kRefreshRates[] = {60, 75, 90, 120, 144, 165, 240, 360};

struct TimedEvent {
  int64_t at;
  LoopEvents events;
};

struct Press {
  int64_t from;
  int64_t to;
};

LoopEvents Interaction() { return {.interaction = true}; }

class TestView final : public LauncherView {
 public:
  explicit TestView(const int64_t& now) : now_(now) {}

  bool open() const override { return open_; }
  void RequestClose() override { open_ = false; }
  void Tick() override {
    ++ticks;
    if (work_until > 0 && now_ >= work_until) work_until = 0;
    if (close_at && now_ >= *close_at) open_ = false;
  }
  bool Busy() const override { return work_until > 0; }
  bool PollController(int64_t now) override {
    if (!controller) return false;
    uint32_t buttons = held_buttons;
    for (size_t i = 0; i < presses.size(); ++i) {
      if (now >= presses[i].from && now < presses[i].to) {
        buttons |= 2;
        if (std::find(seen.begin(), seen.end(), i) == seen.end()) seen.push_back(i);
      }
    }
    return activity_.Note(buttons, sticks, now);
  }
  bool ControllerConnected() const override { return controller; }
  void Draw() override {
    if (!open_) ++drawn_after_close;
  }

  bool controller = false;
  uint32_t held_buttons = 0;
  std::array<float, ControllerActivity::kSticks> sticks{};
  std::vector<Press> presses;
  std::vector<size_t> seen;
  int64_t work_until = 0;
  std::optional<int64_t> close_at;
  int64_t ticks = 0;
  int64_t drawn_after_close = 0;

 private:
  const int64_t& now_;
  bool open_ = true;
  ControllerActivity activity_;
};

class TestPlatform final : public LauncherPlatform {
 public:
  int64_t Now() override { return now; }
  int64_t ThreadCpu() override { return -1; }
  LoopEvents TakeEvents() override {
    LoopEvents all;
    for (; next_ < events.size() && events[next_].at <= now; ++next_) {
      const LoopEvents& one = events[next_].events;
      all.close |= one.close;
      all.interaction |= one.interaction;
      all.refresh |= one.refresh;
      all.focus_lost |= one.focus_lost;
    }
    return all;
  }
  LoopInputs Window() override { return window(now); }
  void Wait(int64_t ns) override {
    ++waits;
    int64_t until = now + std::max(ns, kShortestWait);
    if (next_ < events.size() && events[next_].at < until) until = std::max(now, events[next_].at);
    now = until;
  }
  FrameTimes Draw(LauncherView& view) override {
    frames.push_back(now);
    view.Draw();
    now += kDrawCost;
    if (vsync_hz > 0) {
      const double period = double(kSecond) / vsync_hz;
      now = int64_t((double(int64_t(double(now) / period)) + 1.0) * period);
    }
    return {kDrawCost, 0};
  }

  int64_t now = 0;
  int vsync_hz = 0;
  std::vector<TimedEvent> events;
  std::function<LoopInputs(int64_t)> window = [](int64_t) { return LoopInputs{}; };
  std::vector<int64_t> frames;
  int64_t waits = 0;

 private:
  size_t next_ = 0;
};

struct Rig {
  TestPlatform platform;
  TestView view{platform.now};
  LauncherLoop loop{platform, view, nullptr};
  bool ended = false;

  void RunUntil(int64_t end) {
    while (!ended && platform.now < end) ended = !loop.Turn();
  }
  int FramesIn(int64_t from, int64_t to) const {
    return int(std::count_if(platform.frames.begin(), platform.frames.end(),
                             [&](int64_t at) { return at >= from && at < to; }));
  }
  // The fewest and the most frames in any whole second.
  std::pair<int, int> PerSecond(int from, int to) const {
    std::pair<int, int> range{1 << 30, 0};
    for (int second = from; second < to; ++second) {
      const int frames = FramesIn(second * kSecond, (second + 1) * kSecond);
      range = {std::min(range.first, frames), std::max(range.second, frames)};
    }
    return range;
  }
  int64_t FirstFrameAfter(int64_t at) const {
    const auto found = std::lower_bound(platform.frames.begin(), platform.frames.end(), at);
    return found == platform.frames.end() ? INT64_MAX : *found - at;
  }
};

std::vector<TimedEvent> MovingMouse(int64_t until) {
  std::vector<TimedEvent> events;
  for (int64_t at = 0; at < until; at += 4 * kMs) events.push_back({at, Interaction()});
  return events;
}

std::function<LoopInputs(int64_t)> Always(LoopInputs inputs) {
  return [inputs](int64_t) { return inputs; };
}

void ActiveLimit(Result& result) {
  Rig rig;
  rig.platform.events = MovingMouse(10 * kSecond);
  rig.RunUntil(10 * kSecond);
  const auto [least, most] = rig.PerSecond(0, 10);
  result.Check(most <= 61 && rig.platform.frames.size() <= 601, "a launcher in use never draws more than 60 FPS");
  result.Check(least >= 59, "a launcher in use draws 60 FPS");
}

void RefreshRates(Result& result) {
  bool limited = true;
  bool smooth = true;
  for (const int hz : kRefreshRates) {
    Rig rig;
    rig.platform.vsync_hz = hz;
    rig.platform.events = MovingMouse(10 * kSecond);
    rig.RunUntil(10 * kSecond);
    const auto [least, most] = rig.PerSecond(0, 10);
    std::printf("  %d Hz: %d to %d frames per second\n", hz, least, most);
    limited = limited && most <= 61;
    smooth = smooth && least >= 59;
  }
  result.Check(limited, "the display's refresh rate does not raise the limit");
  result.Check(smooth, "a display that paces the frames adds no second wait");
}

void Idle(Result& result) {
  Rig rig;
  rig.platform.events = {{0, Interaction()}};
  rig.RunUntil(60 * kSecond);
  const auto active = rig.PerSecond(0, 3);
  const auto idle = rig.PerSecond(4, 60);
  result.Check(active.first >= 59, "the launcher stays at 60 FPS for three seconds after it was used");
  result.Check(idle.first >= 14 && idle.second <= 16, "an untouched launcher draws 15 FPS");
}

void Unfocused(Result& result) {
  Rig rig;
  rig.platform.window = Always({.focused = false});
  rig.RunUntil(60 * kSecond);
  const auto frames = rig.PerSecond(1, 60);
  result.Check(frames.first >= 4 && frames.second <= 6, "a launcher behind another window draws 5 FPS");
  result.Check(rig.platform.waits <= 60 * 15, "a launcher behind another window sleeps between frames");

  Rig leaving;
  leaving.platform.events = {{0, Interaction()}, {kSecond, {.refresh = true, .focus_lost = true}}};
  leaving.platform.window = [](int64_t now) { return LoopInputs{.focused = now < kSecond}; };
  leaving.RunUntil(10 * kSecond);
  result.Check(leaving.PerSecond(2, 10).second <= 6, "losing the focus ends the active rate at once");
  result.Check(leaving.FirstFrameAfter(kSecond) <= kFrame + kMs, "the look without focus is drawn at once");
}

void Minimized(Result& result) {
  Rig rig;
  rig.platform.window = Always({.visible = false, .focused = false});
  rig.RunUntil(600 * kSecond);
  result.Check(rig.platform.frames.empty(), "nothing is drawn while minimized");
  result.Check(rig.view.ticks >= 5900 && rig.view.ticks <= 6001, "installs, downloads and the network go on while minimized");
}

void Sleeping(Result& result) {
  for (const LoopInputs inputs : {LoopInputs{}, LoopInputs{.busy = true}}) {
    Rig rig;
    rig.platform.window = Always(inputs);
    if (inputs.busy) rig.view.work_until = 60 * kSecond;
    rig.RunUntil(10 * kSecond);
    if (inputs.busy) {
      const auto frames = rig.PerSecond(1, 10);
      result.Check(frames.first >= 29 && frames.second <= 31, "progress is drawn at 30 FPS");
    } else {
      result.Check(rig.platform.waits <= 10 * 40, "the launcher sleeps between frames");
    }
  }
}

void Wake(Result& result) {
  int64_t slowest = 0;
  for (const bool focused : {true, false}) {
    Rig rig;
    rig.platform.window = Always({.focused = focused});
    for (int i = 0; i < 20; ++i) rig.platform.events.push_back({5 * kSecond + i * 4037 * kMs, Interaction()});
    rig.RunUntil(90 * kSecond);
    for (const TimedEvent& click : rig.platform.events) {
      slowest = std::max(slowest, rig.FirstFrameAfter(click.at));
    }
  }
  std::printf("  slowest answer: %.1f ms\n", double(slowest) / double(kMs));
  result.Check(slowest <= kFrame + kMs, "a click is answered within one frame");
}

void Restore(Result& result) {
  Rig rig;
  constexpr int64_t kBack = 70 * kSecond;
  rig.platform.events = {{0, Interaction()}, {kBack, Interaction()}};
  rig.platform.window = [](int64_t now) { return LoopInputs{.visible = now < 10 * kSecond || now >= kBack}; };
  rig.RunUntil(75 * kSecond);
  result.Check(rig.FirstFrameAfter(kBack) <= kMs, "a restored window is drawn at once");
  result.Check(rig.FramesIn(kBack, kBack + kSecond / 10) <= 7, "no frames are made up for after a restore");
}

void ControllerPresses(Result& result) {
  Rig rig;
  rig.view.controller = true;
  for (int i = 0; i < 20; ++i) {
    const int64_t at = 5 * kSecond + i * 1037 * kMs;
    rig.view.presses.push_back({at, at + 30 * kMs});
  }
  rig.RunUntil(30 * kSecond);
  result.Check(rig.view.seen.size() == rig.view.presses.size(), "no short press of a controller is missed");
}

void ControllerAnswer(Result& result) {
  Rig rig;
  const Press press{10 * kSecond + 20 * kMs, 10 * kSecond + 60 * kMs};
  rig.view.controller = true;
  rig.view.presses = {press};
  rig.RunUntil(20 * kSecond);
  result.Check(rig.FirstFrameAfter(press.from) <= 2 * kFrame, "the first command of a controller is answered at once");
  result.Check(rig.PerSecond(14, 20).second <= 16, "a controller at rest lets the launcher go idle");
}

void NotInteraction(Result& result) {
  Rig drift;
  drift.view.controller = true;
  drift.view.sticks = {0.12f, 0.0f, 0.18f, 0.0f};
  drift.RunUntil(30 * kSecond);
  result.Check(drift.PerSecond(4, 30).second <= 16, "a stick that rests off centre does not keep the launcher active");

  Rig stuck;
  stuck.view.controller = true;
  stuck.view.held_buttons = 1;
  stuck.view.sticks = {0.9f, 0.0f, 0.0f, 0.0f};
  stuck.RunUntil(60 * kSecond);
  result.Check(stuck.PerSecond(20, 60).second <= 16, "a stuck button does not keep the launcher active");

  ControllerActivity stick;
  result.Check(!stick.Note(0, {0.30f, 0, 0, 0}, 0) && stick.Note(0, {0.40f, 0, 0, 0}, kMs) &&
                   stick.Note(0, {0.10f, 0, 0, 0}, 2 * kMs) && !stick.Note(0, {0.25f, 0, 0, 0}, 3 * kMs),
               "pushing and letting go of a stick is activity, its noise is not");

  PointerMotion pointer;
  const auto moved = [&pointer](float x, float y) {
    SDL_Event event{};
    event.type = SDL_EVENT_MOUSE_MOTION;
    event.motion.x = x;
    event.motion.y = y;
    LoopEvents events;
    NoteEvent(event, pointer, events);
    return events.interaction;
  };
  result.Check(moved(10, 10) && !moved(10, 10) && moved(11, 10) && !moved(11, 10),
               "only a mouse that moved is activity, not a repeated position");
}

void EventMeanings(Result& result) {
  const auto note = [](uint32_t type) {
    PointerMotion pointer;
    SDL_Event event{};
    event.type = type;
    LoopEvents events;
    NoteEvent(event, pointer, events);
    return events;
  };
  for (const uint32_t type :
       {SDL_EVENT_MOUSE_BUTTON_DOWN, SDL_EVENT_MOUSE_WHEEL, SDL_EVENT_KEY_DOWN, SDL_EVENT_TEXT_INPUT, SDL_EVENT_FINGER_DOWN,
        SDL_EVENT_WINDOW_RESIZED, SDL_EVENT_WINDOW_PIXEL_SIZE_CHANGED, SDL_EVENT_WINDOW_RESTORED, SDL_EVENT_WINDOW_SHOWN,
        SDL_EVENT_WINDOW_FOCUS_GAINED, SDL_EVENT_WINDOW_DISPLAY_CHANGED, SDL_EVENT_WINDOW_DISPLAY_SCALE_CHANGED}) {
    result.Check(note(type).interaction, "event " + std::to_string(type) + " wakes the launcher");
  }
  result.Check(note(SDL_EVENT_QUIT).close && note(SDL_EVENT_WINDOW_CLOSE_REQUESTED).close, "Alt+F4 and the close button close");
  result.Check(note(SDL_EVENT_WINDOW_FOCUS_LOST).focus_lost, "losing the focus is told apart");
  result.Check(note(SDL_EVENT_WINDOW_EXPOSED).refresh && !note(SDL_EVENT_WINDOW_EXPOSED).interaction,
               "a covered window that shows again is drawn, not kept active");
  for (const uint32_t type : {SDL_EVENT_CLIPBOARD_UPDATE, SDL_EVENT_AUDIO_DEVICE_ADDED, SDL_EVENT_WINDOW_MOVED}) {
    const LoopEvents events = note(type);
    result.Check(!events.interaction && !events.refresh && !events.close,
                 "event " + std::to_string(type) + " does not wake the launcher");
  }
}

void PlayEnds(Result& result) {
  Rig rig;
  rig.view.close_at = 2 * kSecond;
  rig.RunUntil(10 * kSecond);
  result.Check(rig.ended, "accepting Play ends the launcher's loop");
}

void Closing(Result& result) {
  for (const LoopInputs inputs : {LoopInputs{}, LoopInputs{.focused = false}, LoopInputs{.visible = false}}) {
    Rig rig;
    rig.platform.window = Always(inputs);
    rig.platform.events = {{5 * kSecond + 7 * kMs, {.close = true}}};
    rig.RunUntil(10 * kSecond);
    result.Check(rig.ended && rig.platform.now <= 5 * kSecond + 8 * kMs, "a window that is closed during a wait ends at once");
    result.Check(rig.view.drawn_after_close == 0, "nothing is drawn after the launcher closed");
  }
}

void OneHour(Result& result) {
  struct Case {
    const char* name;
    LoopInputs inputs;
    int fps;
  };
  for (const Case& c : {Case{"idle", {}, 15}, Case{"unfocused", {.focused = false}, 5}, Case{"minimized", {.visible = false}, 0}}) {
    Rig rig;
    rig.platform.window = Always(c.inputs);
    rig.RunUntil(3600 * kSecond);
    std::printf("  one hour %s: %zu frames, %lld waits, %lld ticks\n", c.name, rig.platform.frames.size(),
                static_cast<long long>(rig.platform.waits), static_cast<long long>(rig.view.ticks));
    const std::string name = c.name;
    result.Check(std::abs(int(rig.platform.frames.size()) - 3600 * c.fps) <= 60, "one hour " + name + " keeps its rate");
    result.Check(rig.platform.waits <= 3600 * (c.fps + 11), "one hour " + name + " wakes only to draw and to serve");
    result.Check(rig.view.ticks >= 3600 * 9, "one hour " + name + " serves the operations");
  }
}

void LongGap(Result& result) {
  Rig rig;
  rig.platform.events = {{0, Interaction()}};
  rig.RunUntil(10 * kSecond);
  constexpr int64_t kAwake = 8 * 3600 * kSecond;
  rig.platform.now = kAwake;
  rig.RunUntil(kAwake + 10 * kSecond);
  result.Check(rig.FramesIn(kAwake, kAwake + kSecond) <= 16, "a computer that slept for hours makes up for no frames");
  result.Check(rig.FramesIn(kAwake + 5 * kSecond, kAwake + 6 * kSecond) >= 14, "and goes on at its rate");
}

void LiveResize(Result& result) {
  Rig rig;
  rig.RunUntil(kSecond);
  const size_t before = rig.platform.frames.size();
  for (int64_t end = rig.platform.now + kSecond; rig.platform.now < end; rig.platform.now += kMs) rig.loop.DrawNow();
  const size_t drawn = rig.platform.frames.size() - before;
  result.Check(drawn >= 50 && drawn <= 61, "a window being resized is drawn at 60 FPS at most");
}

void Totals(Result& result) {
  int reports = 0;
  TestPlatform platform;
  TestView view(platform.now);
  LauncherLoop loop(platform, view, [&](LoopState, const LoopTotals&) { ++reports; });
  while (platform.now < 3600 * kSecond && loop.Turn()) {
  }
  const LoopTotals& idle = loop.monitor().totals(LoopState::kIdle);
  result.Check(reports == 1, "a state is reported once, not every frame");
  result.Check(idle.frames == int64_t(platform.frames.size()) && idle.wakeups == platform.waits,
               "the totals count what was drawn and waited");
  result.Check(idle.Fps() > 14.0 && idle.Fps() < 16.0 && idle.FramesAvoided() > 3600 * 40, "the totals give the measured rate");
  const std::string line = LoopTotalsLine(LoopState::kIdle, idle);
  result.Check(line.find("idle, target 15 FPS") != std::string::npos && line.find("avoided") != std::string::npos &&
                   line.find('%') == std::string::npos,
               "the log line gives counts and times, no estimate");
}

constexpr launcher_scenarios::Scenario kScenarios[] = {
    {"active_limit", ActiveLimit},
    {"refresh_rates", RefreshRates},
    {"idle", Idle},
    {"unfocused", Unfocused},
    {"minimized", Minimized},
    {"sleeping", Sleeping},
    {"wake", Wake},
    {"restore", Restore},
    {"controller_presses", ControllerPresses},
    {"controller_answer", ControllerAnswer},
    {"not_interaction", NotInteraction},
    {"event_meanings", EventMeanings},
    {"play_ends", PlayEnds},
    {"closing", Closing},
    {"one_hour", OneHour},
    {"long_gap", LongGap},
    {"live_resize", LiveResize},
    {"totals", Totals},
};

}  // namespace

std::span<const launcher_scenarios::Scenario> Scenarios() { return kScenarios; }

}  // namespace ssf2t::test
