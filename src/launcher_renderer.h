#pragma once

#include <algorithm>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <sstream>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace ssf2t {

// The values of --launcher-renderer.
inline constexpr std::string_view kRendererAuto = "auto";
inline constexpr std::string_view kRendererSoftware = "software";
inline constexpr std::string_view kRendererDirect3D11 = "direct3d11";

// Auto written on the command line: acceleration is tried whatever an earlier start left behind.
inline constexpr std::string_view kRendererAutoAgain = "auto again";

inline std::optional<std::string_view> ParseLauncherRenderer(std::string_view value, bool windows) {
  for (const std::string_view known : {kRendererAuto, kRendererSoftware, kRendererDirect3D11}) {
    if (value == known && (windows || known != kRendererDirect3D11)) {
      return known;
    }
  }
  return std::nullopt;
}

// SDL's renderer names, in the order they are tried. Never Vulkan or Direct3D 12: those belong to the game.
inline std::vector<std::string_view> LauncherRendererOrder(std::string_view request, bool windows) {
  if (request == kRendererSoftware) {
    return {kRendererSoftware};
  }
  if (windows) {
    return {kRendererDirect3D11, kRendererSoftware};
  }
  return {"opengl", "opengles2", kRendererSoftware};
}

inline bool IsAccelerated(std::string_view renderer) { return renderer != kRendererSoftware; }

// SDL unloads these right after the device's last release, while a driver thread may still return through them.
inline std::vector<std::string_view> SystemModulesFor(std::string_view renderer) {
  if (renderer == kRendererDirect3D11) {
    return {"d3d11.dll", "dxgi.dll"};
  }
  return {};
}

enum class RendererStage { kModules, kWindow, kCreate, kTexture, kClear, kDraw, kPresent, kImGui, kLauncherFrame };

inline const char* RendererStageName(RendererStage stage) {
  constexpr const char* kNames[] = {"modules", "window",  "create", "texture",       "clear",
                                    "draw",    "present", "imgui",  "launcher_frame"};
  return kNames[size_t(stage)];
}

struct RendererFailure {
  RendererStage stage = RendererStage::kCreate;
  std::string reason;
};

using RendererStep = std::function<void(RendererStage)>;

// What one attempt does, in order. Each call returns why it failed, or nothing.
struct RendererAttemptCalls {
  using Call = std::function<std::optional<std::string>()>;
  Call modules, window, create, texture, clear, draw, present, imgui;
};

inline std::optional<RendererFailure> RunRendererAttempt(const RendererAttemptCalls& calls, const RendererStep& reached) {
  const std::pair<RendererStage, const RendererAttemptCalls::Call*> steps[] = {
      {RendererStage::kModules, &calls.modules}, {RendererStage::kWindow, &calls.window},
      {RendererStage::kCreate, &calls.create},   {RendererStage::kTexture, &calls.texture},
      {RendererStage::kClear, &calls.clear},     {RendererStage::kDraw, &calls.draw},
      {RendererStage::kPresent, &calls.present}, {RendererStage::kImGui, &calls.imgui},
  };
  for (const auto& [stage, call] : steps) {
    reached(stage);
    if (std::optional<std::string> reason = (*call)()) {
      return RendererFailure{stage, std::move(*reason)};
    }
  }
  return std::nullopt;
}

// A driver that ends the process, or never returns, reports no failure. What an accelerated attempt was doing is
// therefore on disk while it runs, and Auto leaves acceleration out once a start is found unfinished.
enum class RecordState { kNone, kStarted, kHung, kInterrupted };

struct RendererRecord {
  RecordState state = RecordState::kNone;
  std::string renderer;
  std::string stage;
  std::string version;  // the port version that wrote it

  bool operator==(const RendererRecord&) const = default;
};

inline const char* RecordStateName(RecordState state) {
  constexpr const char* kNames[] = {"none", "started", "hung", "interrupted"};
  return kNames[size_t(state)];
}

inline std::string RecordText(const RendererRecord& record) {
  if (record.state == RecordState::kNone) {
    return "state=none\n";
  }
  return std::string("state=") + RecordStateName(record.state) + " renderer=" + record.renderer +
         " stage=" + record.stage + " version=" + record.version + "\n";
}

// Text RecordText did not write reads as no record.
inline RendererRecord ParseRecord(std::string_view text) {
  RendererRecord record;
  std::istringstream words{std::string(text)};
  std::string word;
  while (words >> word) {
    const size_t equals = word.find('=');
    if (equals == std::string::npos) {
      return {};
    }
    const std::string key = word.substr(0, equals);
    const std::string value = word.substr(equals + 1);
    if (key == "state") {
      for (const RecordState state : {RecordState::kStarted, RecordState::kHung, RecordState::kInterrupted}) {
        if (value == RecordStateName(state)) record.state = state;
      }
    } else if (key == "renderer") {
      record.renderer = value;
    } else if (key == "stage") {
      record.stage = value;
    } else if (key == "version") {
      record.version = value;
    }
  }
  const bool whole = record.state != RecordState::kNone && !record.renderer.empty() && !record.stage.empty() &&
                     !record.version.empty() && text.ends_with('\n');
  return whole ? record : RendererRecord{};
}

enum class JournalAccess {
  kOwned,        // held by this process until it closes the journal
  kBusy,         // another process holds it: that launcher is starting, or stuck
  kUnavailable,  // it cannot be written
};

// The record's file, one per installation.
class RendererJournal {
 public:
  virtual ~RendererJournal() = default;
  virtual JournalAccess access() const = 0;
  virtual RendererRecord Read() const = 0;
  virtual bool Write(const RendererRecord& record) = 0;
};

enum class SkipReason { kNone, kCrashed, kHung, kEarlier, kOtherInstance, kOtherInstanceHung };

struct RendererPlan {
  std::string requested;
  std::vector<std::string_view> order;
  RendererRecord found;
  SkipReason skip = SkipReason::kNone;
  std::string version;
};

// A record of another version is ignored, so an update tries acceleration again. So does any
// --launcher-renderer value.
inline RendererPlan PlanLauncherRenderer(std::string_view requested, bool windows, const RendererJournal& journal,
                                         std::string_view version) {
  RendererPlan plan;
  plan.requested = std::string(requested);
  plan.order = LauncherRendererOrder(requested, windows);
  plan.version = std::string(version);
  if (journal.access() != JournalAccess::kUnavailable) {
    plan.found = journal.Read();
    if (plan.found.version != version) {
      plan.found = {};
    }
  }
  if (requested != kRendererAuto) {
    return plan;
  }
  if (journal.access() == JournalAccess::kBusy) {
    plan.skip = plan.found.state == RecordState::kHung ? SkipReason::kOtherInstanceHung : SkipReason::kOtherInstance;
  } else if (plan.found.state == RecordState::kStarted) {
    plan.skip = SkipReason::kCrashed;
  } else if (plan.found.state == RecordState::kHung) {
    plan.skip = SkipReason::kHung;
  } else if (plan.found.state == RecordState::kInterrupted) {
    plan.skip = SkipReason::kEarlier;
  }
  if (plan.skip != SkipReason::kNone) {
    std::erase_if(plan.order, IsAccelerated);
  }
  return plan;
}

// Keeps the record of one accelerated attempt up to date. Overdue() may come from another thread.
class AttemptRecorder {
 public:
  AttemptRecorder(RendererJournal& journal, std::string_view renderer, std::string_view version)
      : journal_(journal),
        record_{RecordState::kStarted, std::string(renderer), RendererStageName(RendererStage::kModules),
                std::string(version)} {}

  bool Reached(RendererStage stage) {
    const std::lock_guard lock(mutex_);
    record_.state = RecordState::kStarted;
    record_.stage = RendererStageName(stage);
    return !open_ || journal_.Write(record_);
  }

  void Overdue() {
    const std::lock_guard lock(mutex_);
    if (open_) {
      record_.state = RecordState::kHung;
      journal_.Write(record_);
    }
  }

  void Finish(const RendererRecord& left) {
    const std::lock_guard lock(mutex_);
    if (std::exchange(open_, false)) {
      journal_.Write(left);
    }
  }

 private:
  std::mutex mutex_;
  RendererJournal& journal_;
  RendererRecord record_;
  bool open_ = true;
};

struct RendererAttempt {
  std::string name;
  std::optional<RendererFailure> failure;
};

struct RendererSelection {
  std::vector<RendererAttempt> attempts;
  std::string effective;  // empty when none opened
  std::unique_ptr<AttemptRecorder> unconfirmed;  // until ConfirmLauncherRenderer
  bool journal_failed = false;

  bool opened() const { return !effective.empty(); }
  bool fallback() const { return opened() && attempts.size() > 1; }
};

// Tries the plan's renderers until `open` accepts one; `discard` releases what a failed attempt left open before the
// next one starts. `watch` sees the recorder of the attempt in progress, and null once none is.
inline RendererSelection SelectLauncherRenderer(
    const RendererPlan& plan, RendererJournal& journal,
    const std::function<std::optional<RendererFailure>(std::string_view, const RendererStep&)>& open,
    const std::function<void()>& discard, const std::function<void(AttemptRecorder*)>& watch = [](AttemptRecorder*) {}) {
  RendererSelection selection;
  const bool owned = journal.access() == JournalAccess::kOwned;
  RendererRecord earlier;
  if (owned && plan.found.state != RecordState::kNone) {
    earlier = plan.found;
    earlier.state = RecordState::kInterrupted;
    if (plan.found != earlier && !journal.Write(earlier)) {
      selection.journal_failed = true;
    }
  }
  for (const std::string_view name : plan.order) {
    std::unique_ptr<AttemptRecorder> recorder;
    if (owned && IsAccelerated(name)) {
      recorder = std::make_unique<AttemptRecorder>(journal, name, plan.version);
    }
    watch(recorder.get());
    const RendererStep reached = [&](RendererStage stage) {
      if (recorder && !recorder->Reached(stage)) {
        selection.journal_failed = true;
      }
    };
    std::optional<RendererFailure> failure = open(name, reached);
    selection.attempts.push_back({std::string(name), failure});
    if (!failure) {
      reached(RendererStage::kLauncherFrame);
      selection.effective = std::string(name);
      selection.unconfirmed = std::move(recorder);
      return selection;
    }
    watch(nullptr);
    if (recorder) {
      recorder->Finish(earlier);
    }
    discard();
  }
  return selection;
}

// The launcher's own first frame is on screen, or the launcher closed in an orderly way.
inline void ConfirmLauncherRenderer(RendererSelection& selection) {
  if (selection.unconfirmed) {
    selection.unconfirmed->Finish({});
    selection.unconfirmed.reset();
  }
}

// A present may fail once while a display changes. A renderer that keeps failing is replaced.
class PresentFailures {
 public:
  static constexpr int kLimit = 3;

  bool Note(bool presented) {
    failures_ = presented ? 0 : failures_ + 1;
    return failures_ >= kLimit;
  }

 private:
  int failures_ = 0;
};

inline std::string RendererPlanLine(const RendererPlan& plan) {
  std::string order;
  for (const std::string_view name : plan.order) {
    order += (order.empty() ? "" : ", ") + std::string(name);
  }
  return "Launcher renderer: requested " + plan.requested + ", trying " + order;
}

// Empty when nothing was left out.
inline std::string RendererSkipLine(const RendererPlan& plan) {
  const std::string where = plan.found.renderer.empty() ? "" : " (" + plan.found.renderer + ", " + plan.found.stage + ")";
  switch (plan.skip) {
    case SkipReason::kNone:
      return {};
    case SkipReason::kCrashed:
      return "Launcher renderer: the last start ended while opening the graphics" + where + ", using software";
    case SkipReason::kHung:
      return "Launcher renderer: the last start stopped responding while opening the graphics" + where +
             ", using software";
    case SkipReason::kEarlier:
      return "Launcher renderer: an earlier start did not finish opening the graphics" + where + ", using software";
    case SkipReason::kOtherInstance:
      return "Launcher renderer: another launcher is starting, using software";
    case SkipReason::kOtherInstanceHung:
      return "Launcher renderer: another launcher is not responding" + where + ", using software";
  }
  return {};
}

inline std::string RendererAttemptLine(const RendererAttempt& attempt) {
  if (!attempt.failure) {
    return "Launcher renderer: " + attempt.name + " opened";
  }
  return "Launcher renderer: " + attempt.name + " failed at " + RendererStageName(attempt.failure->stage) + ": " +
         attempt.failure->reason;
}

// What the player reads when no renderer opened.
inline std::string RendererFailureText(const RendererSelection& selection) {
  std::string text = "The launcher window could not be drawn.";
  for (const RendererAttempt& attempt : selection.attempts) {
    if (attempt.failure) {
      text += "\n" + attempt.name + ": " + attempt.failure->reason;
    }
  }
  return text;
}

}  // namespace ssf2t
