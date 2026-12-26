// Bug report SSF2-AMZHP5: what the log, a crash report and a bug report say about the fight area. The player's settings
// file goes through the port's own settings code, log file and bug report; the test plays the renderer. No window.
//
// Run: ssf2t_arena_log_tests
//      ssf2t_arena_log_defect_tests --defect=<name>

#include <chrono>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <initializer_list>
#include <iterator>
#include <memory>
#include <sstream>
#include <string>
#include <string_view>
#include <vector>

#include <rex/logging/log_category.h>
#include <rex/logging/logger.h>
#include <rex/settings_registry.h>

#include "aspect_ratio.h"
#include "bug_report.h"
#include "crash_report.h"
#include "defect_switch.h"
#include "diagnostics.h"
#include "fight_area_state.h"
#include "game_files.h"
#include "graphics_adapters.h"
#include "infinite_time.h"
#include "log_filter.h"
#include "log_scrubber.h"
#include "native_checks.h"
#include "platform.h"
#include "port_settings.h"
#include "setting_access.h"
#include "settings.h"
#include "system_info.h"

namespace fs = std::filesystem;

namespace {
bool g_hook_fills = false;
ssf2t::GuestVersion g_guest = ssf2t::GuestVersion::kBase013;
}  // namespace

// The machine and the game's hooks, which the settings code also talks to.
namespace ssf2t {
void ApplyAspectRatio(rex::SettingLayer) {}
void SetFightAreaFill(bool fill) { g_hook_fills = fill; }
void SetInfiniteTimeEnabled(bool) {}
std::vector<GraphicsAdapter> ListGraphicsAdapters() { return {}; }
GraphicsAdapterDetails EffectiveGraphicsAdapter(int) { return {.index = 0, .name = "Test card", .known = true}; }
GameCheck CheckGameFiles(const fs::path&) { return {.state = GameFiles::kReady, .guest = g_guest}; }
std::string OsDescription() { return "Test system"; }
std::string CpuDescription() { return "Test processor"; }
int LogicalProcessorCount() { return 8; }
int UsableProcessorCount() { return 8; }
const char* GraphicsBackendName() { return "Test"; }
}  // namespace ssf2t

using namespace ssf2t;
using namespace ssf2t::test;

namespace {

constexpr char kStart[] = "the start of a session names the setting, what was loaded of it, where it came from and pending as its effect";
constexpr char kChosen[] = "every value of Fight Area is told apart from every aspect ratio and presentation";
constexpr char kUnknownValue[] = "a missing or unknown value is logged as what it is and plays as Original";
constexpr char kEffect[] = "the effect is what the renderer did, not what was asked for";
constexpr char kArena[] = "the arena's line names the stage, the style and the resolutions of the last picture";
constexpr char kOnce[] = "a line is written when something changes and never with every frame";
constexpr char kLeft[] = "a fight that ended is not shown as the current one";
constexpr char kMinimal[] = "Minimal logging keeps the two lines, and only Detailed has the details";
constexpr char kReport[] = "a shortened bug report keeps the last known fight area, arena, aspect ratio and presentation";
constexpr char kStale[] = "a shortened bug report never gives an old arena for the last one";
constexpr char kOthers[] = "the lines about the GPU, the processor and the sound are still there, each once";
constexpr char kPreview[] = "what the player reads before sending is what is sent";
constexpr char kPrivate[] = "the lines hold nothing private";
constexpr char kCrash[] = "a crash report has the fight area, whole";
constexpr char kQuiet[] = "the suite's own output stays short whatever the port logs";

const DefectCase<const char*> kDefects[] = {
    {"startup_line_lost", "startup_line_lost", {kStart}},
    {"always_on", "always_on", {kUnknownValue}},
    {"from_the_aspect_ratio", "from_the_aspect_ratio", {kChosen}},
    {"presentation_for_aspect", "presentation_for_aspect", {kChosen}},
    {"wish_as_effect", "wish_as_effect", {kEffect}},
    {"old_settings_kept", "old_settings_kept", {kEffect}},
    {"old_stage_kept", "old_stage_kept", {kArena}},
    {"line_every_frame", "line_every_frame", {kOnce}},
    {"never_left", "never_left", {kLeft}, {}, {kOnce}, "the line of the end is one of those counted"},
    {"lost_when_shortened", "lost_when_shortened", {kReport}, {}, {kStale, kOthers, kPreview}, "the lines are nowhere in the report"},
    {"only_the_start_searched", "only_the_start_searched", {kStale}},
    {"other_lines_lost", "other_lines_lost", {kOthers}},
    {"new_lines_unread", "new_lines_unread", {kOthers}, {}, {kReport, kStale, kPreview}, "none of the lines are then found"},
    {"preview_differs", "preview_differs", {kPreview}},
    {"not_scrubbed", "not_scrubbed", {kPrivate}},
    {"crash_field_lost", "crash_field_lost", {kCrash}},
    {"console_flood", "console_flood", {kQuiet}},
};
const DefectCase<const char*>* g_case = nullptr;

bool Has(std::string_view text, std::string_view part) { return text.find(part) != std::string_view::npos; }
size_t Count(std::string_view text, std::string_view part) {
  size_t count = 0;
  for (size_t at = text.find(part); at != std::string_view::npos; at = text.find(part, at + part.size())) ++count;
  return count;
}

std::string ReadFile(const fs::path& path) {
  std::ifstream in(path, std::ios::binary);
  std::ostringstream text;
  text << in.rdbuf();
  std::string all = text.str();
  std::erase(all, '\r');
  return all;
}

// At most three lines of the log, after its first `skip` ones.
std::string Sample(const std::string& log, size_t skip) {
  size_t at = 0;
  for (size_t line = 0; line < skip && at < log.size(); ++line) at = log.find('\n', at) + 1;
  std::string sample;
  for (int line = 0; line < 3 && at < log.size(); ++line) {
    const size_t end = log.find('\n', at) + 1;
    sample += "    " + log.substr(at, end - at);
    at = end;
  }
  return sample;
}

// The last line of the log that holds `part`, from there on.
std::string LastWith(const std::string& log, std::string_view part) {
  const size_t at = log.rfind(part);
  return at == std::string::npos ? std::string() : log.substr(at, log.find('\n', at) - at);
}

constexpr StartupWindowInfo kWindow{.configured_width = 1600, .configured_height = 900, .output_width = 1920, .output_height = 1080,
                                    .fullscreen = true};

ArenaView Drawn(uint8_t stage, FightAreaUse use = FightAreaUse::kFill, uint8_t style = 1) {
  const bool fill = use == FightAreaUse::kFill;
  return {.use = use, .stage = stage, .style = style, .ground_continues = fill, .layers_continue = fill};
}

// One run of the program with this settings file, from its start to the end of its log.
class Session {
 public:
  explicit Session(const std::string& settings_file, bool detailed = false) {
    static int number = 0;
    dir_ = fs::temp_directory_path() / ("ssf2t_arena_log_" + std::to_string(Unique()) + "_" + std::to_string(++number));
    std::error_code ec;
    fs::remove_all(dir_, ec);
    fs::create_directories(dir_);
    for (const char* key : {kFightAreaSetting, "ssf2t_aspect_ratio", "present_letterbox", "resolution_scale"}) {
      if (rex::SettingBase* setting = FindSetting(key)) (void)setting->Reset();
    }
    std::ofstream(dir_ / "shipped.toml") << "# the shipped settings\n";
    std::ofstream(dir_ / "settings.toml", std::ios::binary) << settings_file;
    LoadPlayerSettings(dir_ / "settings.toml");
    (void)Settings().detailed_logging.Set(rex::SettingLayer::kRuntime, detailed);
    log_ = dir_ / "ssf2t_hd_remix_001.log";
    Expect(AttachSessionLog(log_), kStart, "the log file");
    REX_LOGGER().Flush();
    fs::resize_file(log_, 0, ec);  // a new sink first gets the lines of the sessions before it
    ApplyDetailedLogging();
    settings_.Capture(dir_ / "settings.toml", dir_ / "shipped.toml");
    // Only this session's state counts.
    std::destroy_at(&state_);
    std::construct_at(&state_);
  }
  ~Session() {
    CloseLogFile();
    std::error_code ec;
    fs::remove_all(dir_, ec);
  }

  void Choose(const char* key, const char* value) { settings_.Set(key, value); }
  void Play() {
    settings_.Apply();
    LogStartupDiagnostics(settings_, {.width = 1920, .height = 1080, .scale = 1.0f, .refresh_hz = 60}, 1, dir_, kWindow);
  }
  // The hook of the scene and the one of the frame's swap.
  void Frames(const ArenaView& view, int count) {
    for (int i = 0; i < count; ++i) {
      state_.Drew(view);
      Swap();
    }
  }
  void Menu(int frames) {
    for (int i = 0; i < frames; ++i) Swap();
  }
  // Lines of a long session, after the last one of the log and in its form.
  void GoesOn(size_t lines) const {
    REXLOG_INFO("a routine line");
    const std::string log = Log();
    const size_t end = log.rfind("a routine line"), start = log.rfind('\n', end) + 1;
    const std::string stamp = log.substr(start, end - start);
    std::ofstream file(log_, std::ios::binary | std::ios::app);
    for (size_t i = 0; i < lines; ++i) {
      file << stamp << "a routine line of a long session, which says nothing about it, number " << i << '\n';
    }
  }
  std::string Log() const {
    REX_LOGGER().Flush();
    return ReadFile(log_);
  }
  const fs::path& file() const { return log_; }
  FightAreaState& state() { return state_; }

 private:
  static uint64_t Unique() { return uint64_t(std::chrono::steady_clock::now().time_since_epoch().count()); }
  void Swap() {
    for (const std::string& line : watch_.Frame(state_)) REXLOG_INFO("{}", line);
  }

  fs::path dir_, log_;
  GameSettings settings_;
  FightAreaState& state_ = g_fight_area_state;
  FightAreaWatch watch_;
};

// The player of the report: every setting it lists, and Fill 16:9.
constexpr char kPlayer[] =
    "ssf2t_fight_area = \"fill_16_9\"\nssf2t_aspect_ratio = \"16:9\"\npresent_letterbox = false\nresolution_scale = 2\n"
    "swap_post_effect = \"fxaa_extreme\"\nssf2t_msaa_compatibility = true\nanisotropic_override = 4\n";

void StartOfASession() {
  {
    Session session(kPlayer);
    session.Play();
    const std::string log = session.Log();
    const std::string line = LastWith(log, "Runtime fight area:");
    Expect(line == "Runtime fight area: requested=Fill 16:9 | loaded=Fill 16:9 | effective=pending | aspect=16:9 Original | "
                   "presentation=Stretch | source=settings.toml | guest=Base013", kStart, line);
    Expect(LastWith(log, "Launcher Gameplay:").ends_with(" | Fight Area=Fill 16:9"), kStart, LastWith(log, "Launcher Gameplay:"));
    Expect(g_hook_fills, kStart, "the hook");
    Expect(!Has(log, "Runtime arena:"), kStart, "no arena before the first fight");
  }

  g_guest = GuestVersion::kTitleUpdate023;
  Session chosen("ssf2t_fight_area = \"original\"\n");
  chosen.Choose(kFightAreaSetting, kFightAreaFill);
  chosen.Play();
  const std::string changed = LastWith(chosen.Log(), "Runtime fight area:");
  Expect(Has(changed, "requested=Fill 16:9") && Has(changed, "source=launcher") && Has(changed, "guest=TU023"), kStart, changed);
  g_guest = GuestVersion::kBase013;
}

void EveryCombination() {
  for (const char* area : {kFightAreaOriginal, kFightAreaFill}) {
    for (const char* aspect : {"16:9", "16:10", "21:9", "32:9", "4:3", "5:4"}) {
      for (const bool letterbox : {true, false}) {
        Session session("ssf2t_fight_area = \"" + std::string(area) + "\"\nssf2t_aspect_ratio = \"" + aspect +
                        "\"\npresent_letterbox = " + (letterbox ? "true" : "false") + "\n");
        session.Play();
        const std::string log = session.Log();
        const std::string wanted = FightAreaFills(area) ? "Fill 16:9" : "Original";
        const std::string line = LastWith(log, "Runtime fight area:"), where = wanted + ", " + aspect + ": " + line;
        const std::string label = InfoFor(ParseAspectRatio(aspect)).label, shown = letterbox ? "Letterbox" : "Stretch";
        Expect(Has(line, "requested=" + wanted + " | loaded=" + wanted + " | ") && Has(line, " | aspect=" + label + " | ") &&
                   Has(line, " | presentation=" + shown + " | ") && LastWith(log, "Launcher Gameplay:").ends_with("Fight Area=" + wanted) &&
                   Has(LastWith(log, "Launcher Display:"), "Aspect Ratio=" + label + " | Presentation=" + shown),
               kChosen, where);
      }
    }
  }
}

void MissingAndUnknownValues() {
  struct File {
    const char *text, *requested, *source;
  };
  for (const File& file : {File{"", "Original", "default"}, {"ssf2t_fight_area = \"wide\"\n", "unknown value", "settings.toml"},
                           {"ssf2t_fight_area = \"\"\n", "unknown value", "settings.toml"},
                           {"[ssf2t]\nfight_area = \"original\"\n", "Original", "settings.toml"}}) {
    Session session(file.text);
    session.Play();
    const std::string log = session.Log(), line = LastWith(log, "Runtime fight area:");
    Expect(Has(line, std::string("requested=") + file.requested + " | loaded=Original | effective=pending") &&
               Has(line, std::string("source=") + file.source) && !g_hook_fills && !Has(log, "wide"),
           kUnknownValue, file.text + line);
  }
}

void Effects() {
  Session session(kPlayer);
  session.Play();
  session.Frames(Drawn(0), 5);
  Expect(Has(LastWith(session.Log(), "Runtime fight area:"), "effective=Fill 16:9 | "), kEffect, LastWith(session.Log(), "Runtime fight area:"));
  for (const FightAreaUse use : {FightAreaUse::kOtherCode, FightAreaUse::kNotWidescreen, FightAreaUse::kNoWindow, FightAreaUse::kOriginal}) {
    session.Frames(Drawn(0, use), 5);
    const std::string line = LastWith(session.Log(), "Runtime fight area:");
    Expect(Has(line, "requested=Fill 16:9 | loaded=Fill 16:9 | effective=Original") && Has(line, FightAreaUseText(use)), kEffect, line);
  }
  // The setting changes while the game runs, and the picture follows.
  (void)Settings().fight_area.Set(rex::SettingLayer::kRuntime, std::string(kFightAreaOriginal));
  ApplyFightArea();
  session.Frames(Drawn(0, FightAreaUse::kOriginal), 5);
  const std::string line = LastWith(session.Log(), "Runtime fight area:");
  Expect(Has(line, "requested=Original | loaded=Original | effective=Original | "), kEffect, line);
}

void Arenas() {
  Session session(kPlayer);
  session.Play();
  for (uint8_t stage = 0; stage < std::size(kStages); ++stage) {
    session.Frames(Drawn(stage), 3);
    const std::string line = LastWith(session.Log(), "Runtime arena:");
    Expect(line == "Runtime arena: stage=" + std::string(kStages[stage].name) + " (" + std::to_string(stage) +
                       ") | style=HD Remix | fight area=Fill 16:9 | guest=1280x720 | internal=2560x1440 | output=1920x1080",
           kArena, line);
  }
  session.Frames(Drawn(3, FightAreaUse::kFill, 0), 3);
  Expect(Has(LastWith(session.Log(), "Runtime arena:"), "stage=Guile (3) | style=Classic | "), kArena, "another style");
  session.state().SetOutput(1600, 900);
  session.Frames(Drawn(3, FightAreaUse::kFill, 0), 3);
  Expect(Has(LastWith(session.Log(), "Runtime arena:"), "output=1600x900"), kArena, "another window size");
  session.Frames(Drawn(kUnknownStage, FightAreaUse::kFill, kUnknownStyle), 3);
  Expect(Has(LastWith(session.Log(), "Runtime arena:"), "stage=unknown | style=unknown | "), kArena, "a stage the port does not know");
}

void Changes() {
  Session session(kPlayer, true);
  session.Play();
  session.Menu(600);
  const size_t before = Count(session.Log(), "\n");
  size_t frames = 0;
  std::string divergence;
  const auto fight = [&](int count) { session.Frames(Drawn(0), count), frames += size_t(count); };
  const auto written = [&](size_t wanted, const char* when) {
    const std::string log = session.Log();
    const size_t lines = Count(log, "\n") - before;
    const std::string found = std::to_string(lines) + " lines " + when + ", " + std::to_string(wanted) + " wanted";
    if (lines != wanted && divergence.empty()) divergence = found + ", the first too many:\n" + Sample(log, before + wanted);
    Expect(lines == wanted, kOnce, found);
    return lines;
  };
  fight(6000);
  written(3, "for a fight");
  for (int round = 0; round < 3; ++round) session.Menu(60), fight(3000);
  written(3, "with a pause between two rounds");

  session.Menu(4000);
  const size_t lines = written(4, "with the menu after it");
  std::printf("  %zu frames of a fight drawn, %zu lines written, 4 wanted\n", frames, lines);
  if (!divergence.empty()) std::printf("  first divergence: %s", divergence.c_str());
  const std::string line = LastWith(session.Log(), "Runtime arena:");
  Expect(line == "Runtime arena: none | last stage=Ryu | last style=HD Remix | last fight area=Fill 16:9", kLeft, line);
  session.Frames(Drawn(0), 300);
  Expect(Has(LastWith(session.Log(), "Runtime arena:"), "stage=Ryu (0) | style="), kLeft, "a rematch in the same arena");
}

void MinimalAndDetailed() {
  for (const bool detailed : {false, true}) {
    Session session(kPlayer, detailed);
    session.Play();
    session.Frames(Drawn(11), 600);
    const std::string log = session.Log(), where = detailed ? "Detailed" : "Minimal";
    Expect(Count(log, "Runtime fight area:") == 2 && Count(log, "Runtime arena:") == 1, kMinimal, where);
    Expect(Count(log, "Arena detail:") == (detailed ? 1u : 0u), kMinimal, where + ", the details");
    if (!detailed) continue;
    const std::string line = LastWith(log, "Arena detail:");
    Expect(Has(line, "visible at the left limit=16.25..656.25 | at the right limit=-18.00..622.00 of 640 | ground continued=yes | "
                     "layers kept to the edge=yes"), kMinimal, line);
  }
}

BugReportPackage ReportOf(const fs::path& file) {
  GameLog log;
  log.path = file;
  log.name = file.filename().string();
  PrivateFacts facts;
  facts.user_names = {"SauloB"};
  facts.profile_folders = {"C:\\Users\\SauloB"};
  const BuildResult built = BuildBugReport("There is black at the edges of the fight area", log, {}, facts);
  Expect(built.package.has_value(), kReport, "the report is built");
  return built.package.value_or(BugReportPackage{});
}

void ShortenedReports() {
  constexpr size_t kLines = 1000;
  for (const size_t filler : {size_t(1), size_t(4), size_t(40)}) {  // about 100 KB, 400 KB and 4 MB between the fights
    const std::string where = std::to_string(filler * kLines) + " lines in between";
    Session session(kPlayer, true);
    REXLOG_INFO("Swap chain: 1920x1080 | buffers=3 | present=flip discard | vsync=on");
    REXLOG_INFO("Audio output: driver=wasapi | 48000 Hz | 2 channels");
    REXLOG_INFO("Player settings: loaded from C:\\Users\\SauloB\\settings.toml");
    session.Play();
    session.Frames(Drawn(0), 3);
    session.GoesOn(filler * kLines);
    session.Frames(Drawn(3, FightAreaUse::kFill, 0), 3);
    session.GoesOn(filler * kLines);

    const BugReportPackage package = ReportOf(session.file());
    const std::string text = package.Value("log_text");
    Expect(package.Value("log_clipped") == "yes" && text.size() <= kMostLogBytes, kReport, where + ", the size");
    Expect(Has(LastWith(text, "Runtime fight area:"), "requested=Fill 16:9 | loaded=Fill 16:9 | effective=Fill 16:9 | aspect=16:9 Original | "
                                                      "presentation=Stretch"), kReport, where + ", the fight area");
    Expect(Has(LastWith(text, "Runtime arena:"), "internal=2560x1440 | output=1920x1080") &&
               Has(LastWith(text, "Launcher Gameplay:"), "Fight Area=Fill 16:9") &&
               Has(LastWith(text, "Launcher Display:"), "Aspect Ratio=16:9 Original | Presentation=Stretch"),
           kReport, where + ", the arena and the launcher's choices");
    Expect(Has(LastWith(text, "Runtime arena:"), "stage=Guile (3) | style=Classic") && !Has(text, "stage=Ryu"), kStale,
           where + ": " + LastWith(text, "Runtime arena:"));
    for (const char* mark : {"Runtime GPU:", "Runtime CPU:", "Runtime renderer:", "Runtime display:", "Swap chain:", "Audio output:",
                             "Runtime fight area:", "Runtime arena:"}) {
      Expect(Count(text, mark) == 1, kOthers, where + ", " + mark);
    }
    Expect(!Has(text, "SauloB"), kPrivate, where);
    Expect(Has(text, "Runtime arena:") && Has(BugReportPreviewText(package), text), kPreview, where);
  }
}

// The log of a version from before ReXGlue 0.15, whose lines start in another way.
void OlderLogs() {
  Session session("");
  session.Play();
  (void)session.Log();
  std::string text;
  const std::string stamp = "[2026-11-20 20:00:00.000] [info] [core] [t42] ";
  for (const char* line : {"Runtime GPU: selected=Automatic", "Runtime CPU: Test processor", "Audio output: driver=wasapi"}) {
    text += stamp + line + "\n";
  }
  for (int i = 0; i < 2000; ++i) text += stamp + "a routine line of a long session, which says nothing about it, number " + std::to_string(i) + "\n";
  const fs::path file = session.file().parent_path() / "ssf2t_hd_remix_002.log";
  std::ofstream(file, std::ios::binary) << text;
  const std::string sent = ReportOf(file).Value("log_text");
  for (const char* mark : {"Runtime GPU:", "Runtime CPU:", "Audio output:"}) {
    Expect(Count(sent, mark) == 1, kOthers, std::string("an older log, ") + mark);
  }
  Expect(!Has(sent, "Runtime fight area:") && !Has(sent, "Runtime arena:"), kStale, "an older log says nothing about it");
}

// A name in a line the summary takes along is still taken out.
void PrivateNames() {
  Session session(kPlayer, true);
  session.Play();
  REXLOG_INFO("Runtime arena: stage=the stage of SauloB in C:\\Users\\SauloB\\x");
  session.GoesOn(2000);
  const std::string text = ReportOf(session.file()).Value("log_text");
  Expect(Has(text, "Runtime arena:") && !Has(text, "SauloB"), kPrivate, LastWith(text, "Runtime arena:"));
}

std::string CrashField(const FightAreaState& state) {
  CrashReport report;
  CrashWriter writer(report.runtime_fight_area, sizeof(report.runtime_fight_area));
  WriteFightArea(writer, state);
  writer.Finish();
  static char text[16384];
  FormatCrashReport(report, text, sizeof(text));
  return LastWith(text, "fight area=");
}

void CrashReports() {
  Session session(kPlayer);
  Expect(CrashField(session.state()).empty(), kCrash, "before the settings are read");
  session.Play();
  Expect(CrashField(session.state()) == "fight area=requested=Fill 16:9 | effective=pending | output=1920x1080", kCrash, CrashField(session.state()));
  session.Frames(Drawn(8), 2);
  Expect(CrashField(session.state()) == "fight area=requested=Fill 16:9 | effective=Fill 16:9 | last stage=M. Bison | style=HD Remix | "
                                        "output=1920x1080", kCrash, CrashField(session.state()));
  session.state().SetOutput(16384, 16384);
  session.Frames(Drawn(1, FightAreaUse::kOtherCode), 2);
  Expect(CrashField(session.state()).ends_with(" | last stage=E. Honda | style=HD Remix | output=16384x16384"), kCrash, "the longest one");
}

constexpr int kFlood = 15000;
std::string g_program;

// What this program writes when the port logs with every frame: the run QuietOutput reads.
int Flood() {
  Session session("", true);
  session.Play();
  const size_t before = Count(session.Log(), "\n");
  for (int i = 0; i < kFlood; ++i) REXLOG_INFO("Runtime arena: a line with every frame");
  std::printf("logged %zu\n", Count(session.Log(), "\n") - before);
  return 0;
}

void QuietOutput() {
  std::string command = "\"" + g_program + "\" --flood";
  if (!g_defect.empty()) command += " --defect=" + std::string(g_defect);
#if defined(_WIN32)
  std::FILE* child = _popen(command.c_str(), "r");
#else
  std::FILE* child = popen(command.c_str(), "r");
#endif
  Expect(child != nullptr, kQuiet, "no run to read");
  if (!child) return;
  std::string output;
  char block[4096];
  for (size_t read; (read = std::fread(block, 1, sizeof(block), child)) > 0;) output.append(block, read);
#if defined(_WIN32)
  const int status = _pclose(child);
#else
  const int status = pclose(child);
#endif
  Expect(status == 0 && Has(output, "logged " + std::to_string(kFlood)) && output.size() < 16 * 1024, kQuiet,
         std::to_string(output.size()) + " bytes of output for " + std::to_string(kFlood) + " lines, status " + std::to_string(status));
}

void RunTests() {
  struct Test {
    void (*run)();
    std::initializer_list<const char*> checks;
  };
  for (const Test& test : {Test{StartOfASession, {kStart}}, {EveryCombination, {kChosen}}, {MissingAndUnknownValues, {kUnknownValue}},
                           {Effects, {kEffect}}, {Arenas, {kArena}}, {Changes, {kOnce, kLeft}}, {MinimalAndDetailed, {kMinimal}},
                           {ShortenedReports, {kReport, kStale, kOthers, kPreview}}, {OlderLogs, {kStale, kOthers}}, {PrivateNames, {kPrivate}}, {CrashReports, {kCrash}},
                           {QuietOutput, {kQuiet}}}) {
    if (Needs(g_case, test.checks)) test.run();
  }
}

}  // namespace

// The console would get every line, and whoever reads it would set the pace of the run. Errors still reach the output.
class ErrorEcho final : public rex::log::ILogSink {
 public:
  void Write(const rex::log::Message& message) override {
    if (message.level < rex::log::Level::kError || ++errors_ > 20) return;
    std::printf("  log error: %.*s\n", int(message.text.size()), message.text.data());
  }
  void Flush() override {}

 private:
  int errors_ = 0;
};

int main(int argc, char** argv) {
  NoCrashDialogs();
  g_program = fs::absolute(argv[0]).string();
  const bool flood = argc > 1 && std::string_view(argv[1]) == "--flood";
  const int options = flood ? argc - 2 : argc - 1;
  const std::string option = options > 0 ? argv[argc - 1] : "";
  for (const auto& known : kDefects) {
    if (option == std::string("--defect=") + known.name) g_case = &known;
  }
  if (options > 1 || (options == 1 && !g_case)) {
    std::printf("usage: %s [--defect=<name>], where <name> is one of:\n", argv[0]);
    for (const auto& known : kDefects) std::printf("  %s\n", known.name);
    return 2;
  }
  FailIfStuck(std::chrono::seconds(100));
  if (flood && g_case) g_defect = g_case->name;
  ErrorEcho errors;
  const auto echo = REX_LOGGER().AddSink(errors);
  if (!REX_LOGGER().console.Set(rex::SettingLayer::kTitle, DEFECT(console_flood))) return SetupFailed("the console sink");
  RegisterSettingAliases(rex::GetSettingsRegistry());
  if (!rex::GetSettingsRegistry().Register(Settings())) return SetupFailed("the settings");
  if (flood) return Flood();
  int baseline_failures = 0;
  if (g_case) {
    RunTests();
    baseline_failures = g_failures;
    g_defect = g_case->name;
    g_defective = true;
  }
  if (baseline_failures == 0) RunTests();
  std::printf("fight area in the log: %d checks, %d failures\n", g_checks, g_failures);
  return Verdict(g_case, baseline_failures);
}
