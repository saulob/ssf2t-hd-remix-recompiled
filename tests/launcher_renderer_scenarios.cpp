// Which renderer the launcher opens: the order, the first-frame checks, the recovery after a start that never finished,
// the recovery file and the command line. The graphics calls answer what each scenario tells them to.

#include <chrono>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <vector>

#include "launcher_arguments.h"
#include "launcher_journal.h"
#include "launcher_renderer.h"
#include "launcher_scenarios.h"

namespace ssf2t::test {
namespace {

namespace fs = std::filesystem;
using launcher_scenarios::Result;
using Names = std::vector<std::string>;

constexpr char kVersion[] = "9.9.9";
constexpr RendererStage kStages[] = {RendererStage::kModules, RendererStage::kWindow,  RendererStage::kCreate,
                                     RendererStage::kTexture, RendererStage::kClear,   RendererStage::kDraw,
                                     RendererStage::kPresent, RendererStage::kImGui};

class MemoryJournal final : public RendererJournal {
 public:
  JournalAccess access() const override { return state; }
  RendererRecord Read() const override { return record; }
  bool Write(const RendererRecord& next) override {
    if (!writable) return false;
    record = next;
    history.push_back(next);
    return true;
  }

  JournalAccess state = JournalAccess::kOwned;
  RendererRecord record;
  bool writable = true;
  std::vector<RendererRecord> history;
};

// The graphics of a computer: what fails, what ends the process, and what is still open.
struct Computer {
  struct Crash {};

  bool windows = true;
  std::map<std::string, RendererStage> failures;
  std::map<std::string, RendererStage> crashes;
  bool crash_in_launcher_frame = false;
  MemoryJournal journal;

  Names tried;
  int open_attempts = 0;
  int leaked = 0;

  std::optional<RendererFailure> Open(std::string_view name, const RendererStep& reached) {
    const std::string renderer(name);
    tried.push_back(renderer);
    leaked += open_attempts;
    ++open_attempts;
    const auto call = [this, renderer](RendererStage stage) {
      return [this, renderer, stage]() -> std::optional<std::string> {
        const auto crash = crashes.find(renderer);
        if (crash != crashes.end() && crash->second == stage) throw Crash{};
        const auto failure = failures.find(renderer);
        if (failure != failures.end() && failure->second == stage) return "refused";
        return std::nullopt;
      };
    };
    return RunRendererAttempt({.modules = call(RendererStage::kModules),
                               .window = call(RendererStage::kWindow),
                               .create = call(RendererStage::kCreate),
                               .texture = call(RendererStage::kTexture),
                               .clear = call(RendererStage::kClear),
                               .draw = call(RendererStage::kDraw),
                               .present = call(RendererStage::kPresent),
                               .imgui = call(RendererStage::kImGui)},
                              reached);
  }

  RendererSelection Select(std::string_view request = kRendererAuto, std::string_view version = kVersion) {
    tried.clear();
    open_attempts = 0;
    leaked = 0;
    const RendererPlan plan = PlanLauncherRenderer(request, windows, journal, version);
    skip = plan.skip;
    return SelectLauncherRenderer(
        plan, journal, [this](std::string_view name, const RendererStep& reached) { return Open(name, reached); },
        [this] { --open_attempts; });
  }

  // One whole start: the launcher's own first frame included. Empty when the process ended before that.
  std::string Start(std::string_view request = kRendererAuto, std::string_view version = kVersion) {
    try {
      RendererSelection selection = Select(request, version);
      if (crash_in_launcher_frame && selection.opened() && IsAccelerated(selection.effective)) throw Crash{};
      ConfirmLauncherRenderer(selection);
      return selection.effective;
    } catch (const Crash&) {
      return {};
    }
  }

  SkipReason skip = SkipReason::kNone;
};

std::string Accelerated(bool windows) { return windows ? "direct3d11" : "opengl"; }

void WindowsOrder(Result& result) {
  Computer computer;
  result.Check(computer.Start() == "direct3d11", "Windows opens Direct3D 11 first");
  result.Check(computer.tried.size() == 1, "nothing else is tried once a renderer works");
}

void LinuxOrder(Result& result) {
  Computer computer;
  computer.windows = false;
  result.Check(computer.Start() == "opengl", "Linux opens an accelerated renderer first");
  computer.failures = {{"opengl", RendererStage::kCreate}};
  result.Check(computer.Start() == "opengles2", "Linux tries the other accelerated renderer next");
}

void SoftwareFallback(Result& result) {
  Computer computer;
  computer.failures = {{"direct3d11", RendererStage::kCreate}};
  const RendererSelection selection = computer.Select();
  result.Check(selection.effective == "software", "software opens when Direct3D 11 does not");
}

void NoVulkan(Result& result) {
  bool present = false;
  bool software_last = true;
  for (const bool windows : {true, false}) {
    for (const std::string_view request : {kRendererAuto, kRendererSoftware, kRendererDirect3D11}) {
      const auto order = LauncherRendererOrder(request, windows);
      for (const std::string_view name : order) {
        for (const std::string_view heavy : {"vulkan", "gpu", "direct3d12", "direct3d"}) present = present || name == heavy;
      }
      software_last = software_last && !order.empty() && order.back() == kRendererSoftware;
    }
  }
  result.Check(!present, "neither Vulkan nor Direct3D 12 is needed or tried");
  result.Check(software_last, "every order ends with software");
}

void StageFailures(Result& result) {
  for (const bool windows : {true, false}) {
    for (const RendererStage stage : kStages) {
      Computer computer;
      computer.windows = windows;
      computer.failures = {{"direct3d11", stage}, {"opengl", stage}, {"opengles2", stage}};
      const RendererSelection selection = computer.Select();
      const std::string at = std::string(" (") + RendererStageName(stage) + (windows ? ", Windows)" : ", Linux)");
      result.Check(selection.effective == "software" && selection.fallback(), "a failure leads to software" + at);
      result.Check(selection.attempts.front().failure && selection.attempts.front().failure->stage == stage,
                   "the failure is reported where it happened" + at);
      result.Check(computer.leaked == 0 && computer.open_attempts == 1,
                   "a failed attempt is released before the next one" + at);
      result.Check(computer.journal.record == RendererRecord{}, "a failure that was reported leaves no record" + at);
    }
  }
}

void AllUnavailable(Result& result) {
  Computer computer;
  computer.windows = false;
  computer.failures = {
      {"opengl", RendererStage::kCreate}, {"opengles2", RendererStage::kDraw}, {"software", RendererStage::kPresent}};
  const RendererSelection selection = computer.Select();
  result.Check(!selection.opened() && computer.tried == Names{"opengl", "opengles2", "software"},
               "each renderer is tried once, then the launcher gives up");
  result.Check(computer.open_attempts == 0, "nothing stays open after the last failure");
  const std::string text = RendererFailureText(selection);
  result.Check(text.find("could not be drawn") != std::string::npos && text.find("software: refused") != std::string::npos,
               "the message says what failed");
}

void CrashThenSoftware(Result& result) {
  for (const RendererStage stage : kStages) {
    Computer computer;
    computer.crashes = {{"direct3d11", stage}};
    if (computer.Start() != "") result.Check(false, "the crash ends the first start");
    if (computer.journal.record.state != RecordState::kStarted) result.Check(false, "the crash leaves its record");
    result.Check(computer.Start() == "software", "the start after a crash uses software");
  }
}

void CrashInLauncherFrame(Result& result) {
  Computer computer;
  computer.crash_in_launcher_frame = true;
  const std::string first = computer.Start();
  const std::string second = computer.Start();
  result.Check(first.empty() && second == "software", "a crash in the launcher's own first frame is remembered");
}

void NoCrashLoop(Result& result) {
  Computer computer;
  computer.crashes = {{"direct3d11", RendererStage::kCreate}};
  int crashes = 0;
  for (int start = 0; start < 10; ++start) crashes += computer.Start().empty() ? 1 : 0;
  result.Check(crashes == 1, "a driver that ends the process is tried once, not at every other start");
}

void Hang(Result& result) {
  Computer computer;
  AttemptRecorder recorder(computer.journal, "direct3d11", kVersion);
  recorder.Reached(RendererStage::kPresent);
  recorder.Overdue();
  result.Check(computer.journal.record.state == RecordState::kHung, "an attempt that takes too long is recorded as such");
  result.Check(computer.Start() == "software" && computer.skip == SkipReason::kHung, "the start after it uses software");

  Computer late;
  AttemptRecorder slow(late.journal, "direct3d11", kVersion);
  slow.Overdue();
  slow.Reached(RendererStage::kImGui);
  slow.Finish({});
  slow.Overdue();
  result.Check(late.journal.record == RendererRecord{}, "a slow attempt that ends well leaves no record");
}

void AccelerationReturns(Result& result) {
  Computer computer;
  computer.crashes = {{"direct3d11", RendererStage::kCreate}};
  computer.Start();
  result.Check(computer.Start(kRendererAuto, "9.9.10").empty(), "another version tries acceleration again");

  Computer repaired;
  repaired.crashes = {{"direct3d11", RendererStage::kCreate}};
  repaired.Start();
  repaired.crashes.clear();
  result.Check(repaired.Start() == "software", "the same version stays with software");
  result.Check(repaired.Start(kRendererDirect3D11) == "direct3d11", "a renderer asked for by name is tried");
  result.Check(repaired.Start() == "direct3d11", "and once it works, Auto uses it again");

  Computer linux_pc;
  linux_pc.windows = false;
  linux_pc.crashes = {{"opengl", RendererStage::kCreate}};
  linux_pc.Start();
  linux_pc.crashes.clear();
  result.Check(linux_pc.Start() == "software", "Linux stays with software too");
  result.Check(linux_pc.Start(kRendererAutoAgain) == "opengl", "Auto on the command line tries acceleration again");
  result.Check(linux_pc.Start() == "opengl", "and once it works, no argument is needed");
}

void SoftwareRequest(Result& result) {
  Computer computer;
  result.Check(computer.Start(kRendererSoftware) == "software" && computer.tried == Names{"software"},
               "asking for software tries nothing accelerated");
  result.Check(computer.journal.history.empty(), "software needs no record");

  Computer broken;
  broken.failures = {{"direct3d11", RendererStage::kCreate}};
  result.Check(broken.Start(kRendererDirect3D11) == "software", "Direct3D 11 by name still falls back");
}

void SecondInstance(Result& result) {
  Computer computer;
  computer.journal.state = JournalAccess::kBusy;
  computer.journal.record = {RecordState::kStarted, "direct3d11", "create", kVersion};
  const RendererRecord before = computer.journal.record;
  result.Check(computer.Start() == "software" && computer.skip == SkipReason::kOtherInstance,
               "a launcher started beside one that is starting uses software");
  computer.journal.record.state = RecordState::kHung;
  result.Check(computer.Start() == "software" && computer.skip == SkipReason::kOtherInstanceHung,
               "and says so when the other one is stuck");
  computer.journal.record.state = RecordState::kStarted;
  result.Check(computer.journal.record == before && computer.journal.history.empty(),
               "the record of the other launcher is left alone");
}

void UnwritableJournal(Result& result) {
  Computer computer;
  computer.journal.state = JournalAccess::kUnavailable;
  result.Check(computer.Start() == Accelerated(true), "without a recovery file the launcher still opens");
  Computer full;
  full.journal.writable = false;
  RendererSelection selection = full.Select();
  result.Check(selection.effective == "direct3d11" && selection.journal_failed, "a record that cannot be written is noticed");
}

void RecordText_(Result& result) {
  const RendererRecord record{RecordState::kInterrupted, "opengl", "present", "1.2.3"};
  result.Check(ParseRecord(RecordText(record)) == record, "a record is read back as it was written");
  for (const char* text : {"", "\n", "garbage", "state=started", "state=started renderer=opengl stage=draw version=1",
                           "state=what renderer=opengl stage=draw version=1\n", "state=started renderer= stage= version=\n"}) {
    result.Check(ParseRecord(text) == RendererRecord{}, "a damaged record counts as none: " + std::string(text));
  }
}

class TempFolder {
 public:
  TempFolder() {
    const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
    path_ = fs::temp_directory_path() / ("ssf2t_launcher_renderer_" + std::to_string(stamp));
    fs::create_directories(path_);
  }
  ~TempFolder() {
    std::error_code ec;
    fs::remove_all(path_, ec);
  }
  const fs::path& path() const { return path_; }

 private:
  fs::path path_;
};

void JournalFile(Result& result) {
  const TempFolder folder;
  const fs::path file = folder.path() / "user data" / "journal.txt";
  const RendererRecord record{RecordState::kStarted, "direct3d11", "create", kVersion};
  {
    const auto first = OpenRendererJournal(file);
    result.Check(first->access() == JournalAccess::kOwned && first->Write(record), "the first launcher owns the file");
    const auto second = OpenRendererJournal(file);
    result.Check(second->access() == JournalAccess::kBusy, "a second launcher sees that it is in use");
    result.Check(second->Read() == record, "and reads what the first one is doing");
    result.Check(!second->Write({}) && first->Read() == record, "and cannot change it");
  }
  {
    const auto next = OpenRendererJournal(file);
    result.Check(next->access() == JournalAccess::kOwned && next->Read() == record, "the record outlives its process");
    result.Check(next->Write({}) && next->Read() == RendererRecord{}, "a shorter record replaces a longer one");
  }
  std::ofstream(file, std::ios::binary) << std::string(4096, 'x');
  result.Check(OpenRendererJournal(file)->Read() == RendererRecord{}, "a file that is not a record counts as none");

  const auto refused = OpenRendererJournal(folder.path());
  result.Check(refused->access() == JournalAccess::kUnavailable && !refused->Write(record), "a file that cannot be opened is noticed");
}

void JournalOfEachInstall(Result& result) {
  const fs::path user = "user";
  const fs::path one = RendererJournalPath(user, fs::path("games") / "one");
  result.Check(one != RendererJournalPath(user, fs::path("games") / "two"), "each installation has its own record");
  result.Check(one == RendererJournalPath(user, fs::path("games") / "x" / ".." / "one"), "the same one always has the same");
  result.Check(one.parent_path() == user && one.filename().string().find("one") == std::string::npos,
               "it is in the player's folder and does not name the installation's");
}

struct Option {
  std::string_view name;
  std::optional<std::string_view> value;
};

void Arguments(Result& result) {
  const auto read = [](std::vector<Option> options, bool windows = true) { return ReadLauncherArguments(options, windows); };
  result.Check(read({}).renderer == kRendererAuto && !read({}).force && read({}).error.empty(), "nothing means Auto");
  result.Check(read({{"launcher-renderer", "auto"}}).renderer == kRendererAutoAgain, "Auto by name forgets an earlier start");
  for (const std::string_view value : {kRendererSoftware, kRendererDirect3D11}) {
    result.Check(read({{"launcher-renderer", value}}).renderer == value, "Windows takes " + std::string(value));
  }
  result.Check(read({{"launcher-renderer", "software"}}, false).error.empty(), "Linux takes software");
  result.Check(!read({{"launcher-renderer", "direct3d11"}}, false).error.empty(), "Linux refuses direct3d11");
  for (const std::string_view value : {"", "Software", "vulkan", "direct3d12", "software "}) {
    const LauncherArguments wrong = read({{"launcher-renderer", value}});
    result.Check(wrong.error.find("--launcher-renderer") != std::string::npos && wrong.renderer == kRendererAuto,
                 "a wrong value is explained: \"" + std::string(value) + "\"");
    result.Check(wrong.error_text && wrong.error == WithValue(wrong.error_text, value) &&
                     wrong.error.find("\"" + std::string(value) + "\"") != std::string::npos,
                 "the log names the wrong value: \"" + std::string(value) + "\"");
  }
  result.Check(!read({{"launcher-renderer", std::nullopt}}).error.empty(), "a missing value is explained");
  result.Check(read({{"launcher", std::nullopt}}).force, "--launcher shows the launcher");
  result.Check(read({{"ssf2t_skip_launcher", "true"}, {"launcher", std::nullopt}}).force &&
                   !read({{"launcher", std::nullopt}, {"ssf2t_skip_launcher", "true"}}).force,
               "the later of --launcher and --ssf2t_skip_launcher stands");
}

void PresentFailuresInARow(Result& result) {
  PresentFailures failures;
  result.Check(!failures.Note(false) && !failures.Note(false) && !failures.Note(true) && !failures.Note(false) &&
                   !failures.Note(false) && failures.Note(false),
               "a renderer is given up after three failed frames in a row, not after one");
}

void LogLines(Result& result) {
  Computer computer;
  computer.crashes = {{"direct3d11", RendererStage::kPresent}};
  computer.Start();
  const RendererPlan plan = PlanLauncherRenderer(kRendererAuto, true, computer.journal, kVersion);
  result.Check(RendererPlanLine(plan) == "Launcher renderer: requested auto, trying software", "the log names the request and the order");
  const std::string skipped = RendererSkipLine(plan);
  result.Check(skipped.find("direct3d11, present") != std::string::npos && skipped.find("software") != std::string::npos,
               "the log says why acceleration was left out");
  result.Check(RendererAttemptLine({"opengl", RendererFailure{RendererStage::kDraw, "no context"}}) ==
                   "Launcher renderer: opengl failed at draw: no context",
               "the log says why a renderer was given up");
}

constexpr launcher_scenarios::Scenario kScenarios[] = {
    {"windows_order", WindowsOrder},
    {"linux_order", LinuxOrder},
    {"software_fallback", SoftwareFallback},
    {"no_vulkan", NoVulkan},
    {"stage_failures", StageFailures},
    {"all_unavailable", AllUnavailable},
    {"crash_then_software", CrashThenSoftware},
    {"crash_in_launcher_frame", CrashInLauncherFrame},
    {"no_crash_loop", NoCrashLoop},
    {"hang", Hang},
    {"acceleration_returns", AccelerationReturns},
    {"software_request", SoftwareRequest},
    {"second_instance", SecondInstance},
    {"unwritable_journal", UnwritableJournal},
    {"record_text", RecordText_},
    {"journal_file", JournalFile},
    {"journal_of_each_install", JournalOfEachInstall},
    {"arguments", Arguments},
    {"present_failures", PresentFailuresInARow},
    {"log_lines", LogLines},
};

}  // namespace

std::span<const launcher_scenarios::Scenario> Scenarios() { return kScenarios; }

}  // namespace ssf2t::test
