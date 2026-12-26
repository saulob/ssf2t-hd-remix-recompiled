// Bug report SSF2-CJUTR7: what the log and a crash report say about the audio engine and the processors, on a clock the
// test controls. No audio, no window.

#include <algorithm>
#include <array>
#include <cstdint>
#include <string>
#include <vector>

#if defined(_WIN32)
#include <windows.h>
#else
#include <sched.h>
#endif

#include "audio_progress.h"
#include "crash_report.h"
#include "diagnostics.h"
#include "sdk_component.h"
#include "system_info.h"

using ssf2t::AudioProgress;
using ssf2t::AudioWatch;
using ssf2t::test::Check;

namespace {

constexpr char kQuiet[] = "an engine that plays, or has not started, writes nothing";
constexpr char kOneLine[] = "a mixer that stands still while the game goes on writes one line, two seconds later";
constexpr char kRecovers[] = "a mixer that goes on writes how long it stood";
constexpr char kPauses[] = "a game that stands still itself is no stall of the audio";
constexpr char kSlowPicture[] = "a stall is also seen at a few frames a second";
constexpr char kLimit[] = "a log is never filled with stalls";
constexpr char kCrash[] = "a crash report has the passes, the age of the last one and who waits, whole";
constexpr char kProcessors[] = "the log says how many processors there are, how many may be used and who places the threads";
constexpr char kUsable[] = "the processors that may be used follow the process";

// The mixer makes 187.5 passes a second.
struct Game {
  AudioProgress progress{};
  AudioWatch watch{};
  std::vector<std::string> lines{};
  double now_ms = 5000, next_pass_ms = 5000;
  bool mixes = true;

  void Run(double seconds, double frame_ms = 1000.0 / 60) {
    for (const double end = now_ms + seconds * 1000; now_ms < end;) {
      now_ms += frame_ms;
      if (mixes) {
        for (; next_pass_ms <= now_ms; next_pass_ms += 1000.0 / 187.5) progress.Pass(int64_t(next_pass_ms));
      } else {
        next_pass_ms = now_ms;
      }
      if (std::string line = watch.Frame(progress, int64_t(now_ms)); !line.empty()) lines.push_back(std::move(line));
    }
  }
  void Stall(double seconds, double frame_ms = 1000.0 / 60) {
    mixes = false;
    Run(seconds, frame_ms);
    mixes = true;
    Run(1, frame_ms);
  }
};

bool Has(const std::string& text, const char* part) { return text.find(part) != std::string::npos; }

void Playing() {
  Game silent;
  silent.mixes = false;
  silent.Run(600);
  Check(silent.lines.empty(), kQuiet);
  Game playing;
  playing.Run(3600);
  Check(playing.lines.empty(), kQuiet);
  playing.Stall(1.5);
  Check(playing.lines.empty(), kQuiet);
}

void Stalling() {
  Game game;
  game.Run(10);
  const uint64_t passes = game.progress.passes;
  game.progress.waiting = 2;
  game.mixes = false;
  game.Run(1.9);
  Check(game.lines.empty(), kOneLine);
  game.Run(600);
  Check(game.lines.size() == 1 && game.lines[0].starts_with("Audio engine: stands still while the game goes on, ") &&
            Has(game.lines[0], (std::to_string(passes) + " passes, last 20").c_str()) && Has(game.lines[0], " ms ago, 2 waiting"),
        kOneLine);
  game.mixes = true;
  game.Run(60);
  Check(game.lines.size() == 2 && game.lines[1].starts_with("Audio engine: goes on after 60") && game.lines[1].ends_with(" s"), kRecovers);
}

void GameStandsStill() {
  Game game;
  for (int i = 0; i < 50; ++i) {
    game.Run(5);
    game.now_ms += 30000;  // a load, a dragged window or a suspended machine: no frames and no sound
    game.next_pass_ms = game.now_ms + 100;
  }
  Check(game.lines.empty(), kPauses);
  Game slow;
  slow.Run(5, 300);
  slow.Stall(5, 300);
  Check(slow.lines.size() == 2, kSlowPicture);
}

void ManyStalls() {
  Game game;
  for (int i = 0; i < 1000; ++i) game.Stall(3);
  Check(game.lines.size() == 2 * size_t(ssf2t::kMostAudioStallsLogged), kLimit);
}

std::string CrashText(const AudioProgress& progress, int64_t now_ms) {
  char text[sizeof(ssf2t::CrashReport::runtime_audio)];
  ssf2t::CrashWriter writer(text, sizeof(text));
  ssf2t::WriteAudioProgress(writer, progress, now_ms);
  writer.Finish();
  return text;
}

void CrashLine() {
  AudioProgress progress;
  Check(CrashText(progress, 1000).empty(), kCrash);
  progress.Pass(400);
  progress.waiting = 1;
  Check(CrashText(progress, 1000) == "1 passes, last 600 ms ago, 1 waiting", kCrash);
  Check(CrashText(progress, 100) == "1 passes, last 0 ms ago, 1 waiting", kCrash);
  progress.passes = UINT64_MAX;
  progress.last_pass_ms = 0;
  progress.waiting = 6;
  Check(CrashText(progress, INT64_MAX).ends_with(" ms ago, 6 waiting"), kCrash);
}

void Processors() {
  struct Machine {
    int logical, usable;
    bool bound;
  };
  for (const Machine& machine : {Machine{1, 1, false}, {2, 2, false}, {4, 4, false}, {4, 1, false}, {6, 6, true}, {8, 8, true},
                                 {8, 2, true}, {16, 16, true}, {32, 32, true}}) {
    const std::string text = ssf2t::ProcessorsText(machine.logical, machine.usable, false);
    Check(ssf2t::ProcessorsText(machine.logical, machine.usable, true).ends_with("game threads=placed by the system"), kProcessors);
    Check(text.starts_with("logical processors=" + std::to_string(machine.logical) + " | usable=" + std::to_string(machine.usable) + " | ") &&
              text.ends_with(machine.bound ? "game threads=one processor each" : "game threads=placed by the system"),
          kProcessors);
  }
}

// Of this process alone, and last.
void KeepToOneProcessor() {
  const int before = ssf2t::UsableProcessorCount();
  Check(before >= 1, kUsable);
#if defined(_WIN32)
  DWORD_PTR process = 0, system = 0;
  GetProcessAffinityMask(GetCurrentProcess(), &process, &system);
  const bool kept = SetProcessAffinityMask(GetCurrentProcess(), process & (~process + 1)) != 0;
#else
  cpu_set_t process, one;
  CPU_ZERO(&one);
  sched_getaffinity(0, sizeof(process), &process);
  for (int i = 0; i < CPU_SETSIZE && CPU_COUNT(&one) == 0; ++i) {
    if (CPU_ISSET(i, &process)) CPU_SET(i, &one);
  }
  const bool kept = sched_setaffinity(0, sizeof(one), &one) == 0;
#endif
  Check(kept && ssf2t::UsableProcessorCount() == 1, kUsable);
}

}  // namespace

int main() {
  ssf2t::test::Watchdog watchdog(std::chrono::seconds(100));
  Playing();
  Stalling();
  GameStandsStill();
  ManyStalls();
  CrashLine();
  Processors();
  KeepToOneProcessor();
  return ssf2t::test::Finish("audio progress", {}, {
      {"stall_unseen", {kOneLine, kRecovers, kSlowPicture, kLimit}},
      {"line_every_frame", {kOneLine, kRecovers, kSlowPicture, kLimit}},
      {"pause_taken_for_stall", {kPauses}},
      {"stalls_without_limit", {kLimit}},
      {"processors_all_usable", {kUsable}},
  });
}
