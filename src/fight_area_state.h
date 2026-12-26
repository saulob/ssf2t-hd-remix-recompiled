#pragma once

#include <atomic>
#include <cstdint>
#include <cstdio>
#include <mutex>
#include <string>
#include <string_view>
#include <vector>

#include "crash_text.h"
#include "fight_area.h"

namespace ssf2t {

// What the fight area setting asked for.
enum class FightAreaRequest : uint8_t { kOriginal, kFill, kUnknown };

constexpr FightAreaRequest ReadFightAreaRequest(std::string_view setting) {
  return FightAreaFills(setting)          ? FightAreaRequest::kFill
         : setting == kFightAreaOriginal ? FightAreaRequest::kOriginal
                                         : FightAreaRequest::kUnknown;
}

constexpr const char* FightAreaRequestText(FightAreaRequest request) {
  switch (request) {
    case FightAreaRequest::kOriginal:
      return "Original";
    case FightAreaRequest::kFill:
      return "Fill 16:9";
    case FightAreaRequest::kUnknown:
      break;
  }
  return "unknown value";
}

constexpr const char* LoadedFightAreaText(FightAreaRequest request) {
  return FightAreaRequestText(request == FightAreaRequest::kFill ? FightAreaRequest::kFill : FightAreaRequest::kOriginal);
}

// What the renderer made of the last fight picture.
enum class FightAreaUse : uint8_t { kPending, kOriginal, kFill, kOtherCode, kNotWidescreen, kNoWindow };

constexpr const char* FightAreaUseText(FightAreaUse use) {
  switch (use) {
    case FightAreaUse::kPending:
      break;
    case FightAreaUse::kOriginal:
      return "Original";
    case FightAreaUse::kFill:
      return "Fill 16:9";
    case FightAreaUse::kOtherCode:
      return "Original (this game's drawing code is not the known one)";
    case FightAreaUse::kNotWidescreen:
      return "Original (the game does not draw for a widescreen display)";
    case FightAreaUse::kNoWindow:
      return "Original (the game did not set the fight's window)";
  }
  return "pending";
}

inline constexpr uint8_t kUnknownStage = 0xFF, kUnknownStyle = 3;

// The last fight picture, small enough to be one atomic word.
struct ArenaView {
  FightAreaUse use = FightAreaUse::kPending;
  uint8_t stage = kUnknownStage;
  uint8_t style = kUnknownStyle;
  bool ground_continues = false;
  bool layers_continue = false;

  bool operator==(const ArenaView&) const = default;

  constexpr uint32_t Pack() const {
    return uint32_t(use) | uint32_t(stage) << 8 | uint32_t(style) << 16 | uint32_t(ground_continues) << 18 |
           uint32_t(layers_continue) << 19;
  }
  static constexpr ArenaView Unpack(uint32_t word) {
    return {FightAreaUse(word & 0xFF), uint8_t(word >> 8), uint8_t(word >> 16 & 3), (word >> 18 & 1) != 0,
            (word >> 19 & 1) != 0};
  }
};

constexpr const char* ArenaStageName(uint8_t stage) {
  const Stage* known = FindStage(stage);
  return known ? known->name : "unknown";
}

constexpr const char* ArenaStyleName(uint8_t style) {
  return style == 0 ? "Classic" : style == 1 ? "HD Remix" : "unknown";
}

// The settings around the fight area, as the log shows them.
struct FightAreaSettings {
  FightAreaRequest request = FightAreaRequest::kOriginal;
  std::string source = "default";
  std::string aspect = "unknown";
  std::string presentation = "unknown";
  std::string guest = "unknown";
  std::string guest_size = "unknown";
  std::string internal_size = "unknown";
};

// The game's thread writes the picture without a lock; the settings change seldom and have one.
class FightAreaState {
 public:
  void Drew(const ArenaView& view) {
    view_.store(view.Pack(), std::memory_order_relaxed);
    pictures_.fetch_add(1, std::memory_order_release);
  }
  void SetOutput(int width, int height) {
    if (width > 0 && height > 0) output_.store(uint32_t(width) << 16 | (uint32_t(height) & 0xFFFF), std::memory_order_relaxed);
  }
  template <typename Change>
  void Configure(Change&& change) {
    std::lock_guard lock(mutex_);
    change(settings_);
    request_.store(settings_.request, std::memory_order_relaxed);
    revision_.fetch_add(1, std::memory_order_release);
  }

  uint32_t pictures() const { return pictures_.load(std::memory_order_acquire); }
  ArenaView view() const { return ArenaView::Unpack(view_.load(std::memory_order_relaxed)); }
  uint32_t output() const { return output_.load(std::memory_order_relaxed); }
  uint32_t revision() const { return revision_.load(std::memory_order_acquire); }
  FightAreaRequest request() const { return request_.load(std::memory_order_relaxed); }
  FightAreaSettings settings() const {
    std::lock_guard lock(mutex_);
    return settings_;
  }

 private:
  std::atomic<uint32_t> view_{0}, pictures_{0}, output_{0}, revision_{0};
  std::atomic<FightAreaRequest> request_{FightAreaRequest::kOriginal};
  mutable std::mutex mutex_;
  FightAreaSettings settings_;
};
inline FightAreaState g_fight_area_state;

inline std::string OutputText(uint32_t output) {
  return output == 0 ? "unknown" : std::to_string(output >> 16) + "x" + std::to_string(output & 0xFFFF);
}

inline std::string FightAreaLine(const FightAreaSettings& settings, FightAreaUse use) {
  return std::string("Runtime fight area: requested=") + FightAreaRequestText(settings.request) +
         " | loaded=" + LoadedFightAreaText(settings.request) + " | effective=" + FightAreaUseText(use) +
         " | aspect=" + settings.aspect + " | presentation=" + settings.presentation + " | source=" + settings.source +
         " | guest=" + settings.guest;
}

inline std::string ArenaLine(const FightAreaSettings& settings, const ArenaView& view, uint32_t output) {
  return std::string("Runtime arena: stage=") + ArenaStageName(view.stage) +
         (view.stage == kUnknownStage ? "" : " (" + std::to_string(view.stage) + ")") +
         " | style=" + ArenaStyleName(view.style) + " | fight area=" + FightAreaUseText(view.use) +
         " | guest=" + settings.guest_size + " | internal=" + settings.internal_size + " | output=" + OutputText(output);
}

inline std::string LeftArenaLine(const ArenaView& view) {
  return std::string("Runtime arena: none | last stage=") + ArenaStageName(view.stage) +
         " | last style=" + ArenaStyleName(view.style) + " | last fight area=" + FightAreaUseText(view.use);
}

// For detailed logging: the part of the stage the picture shows at both ends of the camera's way, in units of 640.
inline std::string ArenaDetailLine(const ArenaView& view) {
  const EdgeTrim trim = StageTrim(view.stage);
  const bool fill = view.use == FightAreaUse::kFill;
  const auto unit = [](float value) {
    char text[16];
    std::snprintf(text, sizeof(text), "%.2f", double(value));
    return std::string(text);
  };
  const float margin = fill ? 0.0f : kFightFillMargin;
  const float left = fill ? FightShift(0.0f, trim) : 0.0f, right = fill ? FightShift(1.0f, trim) : 0.0f;
  return "Arena detail: visible at the left limit=" + unit(left + margin) + ".." +
         unit(left + kFightCanvasWidth - margin) + " | at the right limit=" + unit(right + margin) + ".." +
         unit(right + kFightCanvasWidth - margin) + " of 640 | ground continued=" +
         (view.ground_continues ? "yes" : "no") + " | layers kept to the edge=" + (view.layers_continue ? "yes" : "no") +
         " | viewport and scissor=the game's";
}

// For the crash report: without the heap or a lock.
inline void WriteFightArea(CrashWriter& writer, const FightAreaState& state) {
  if (state.revision() == 0 && state.pictures() == 0) return;
  const ArenaView view = state.view();
  writer.Text("requested=");
  writer.Text(FightAreaRequestText(state.request()));
  writer.Text(" | effective=");
  writer.Text(FightAreaUseText(view.use));
  if (view.use != FightAreaUse::kPending) {
    writer.Text(" | last stage=");
    writer.Text(ArenaStageName(view.stage));
    writer.Text(" | style=");
    writer.Text(ArenaStyleName(view.style));
  }
  if (const uint32_t output = state.output(); output != 0) {
    writer.Text(" | output=");
    writer.Dec(output >> 16);
    writer.Char('x');
    writer.Dec(output & 0xFFFF);
  }
}

// Turns what changed since the last frame into lines for the log. One thread calls it with every frame.
class FightAreaWatch {
 public:
  static constexpr int kFramesOutsideAFight = 120;  // a fade between two rounds is no end of the fight

  std::vector<std::string> Frame(const FightAreaState& state) {
    const uint32_t pictures = state.pictures();
    if (pictures == pictures_) return in_arena_ && ++idle_frames_ >= kFramesOutsideAFight ? Leave() : std::vector<std::string>{};
    pictures_ = pictures;
    idle_frames_ = 0;
    const ArenaView view = state.view();
    const uint32_t output = state.output(), revision = state.revision();
    if (in_arena_ && view == view_ && output == output_ && revision == revision_) return {};

    const FightAreaSettings settings = state.settings();
    std::vector<std::string> lines;
    if (view.use != view_.use || revision != revision_) lines.push_back(FightAreaLine(settings, view.use));
    lines.push_back(ArenaLine(settings, view, output));
    if (!in_arena_ || view != view_) lines.push_back(ArenaDetailLine(view));
    in_arena_ = true;
    view_ = view, output_ = output, revision_ = revision;
    return lines;
  }

 private:
  std::vector<std::string> Leave() {
    in_arena_ = false;
    return {LeftArenaLine(view_)};
  }

  uint32_t pictures_ = 0, output_ = 0, revision_ = 0;
  int idle_frames_ = 0;
  bool in_arena_ = false;
  ArenaView view_;
};

}  // namespace ssf2t
